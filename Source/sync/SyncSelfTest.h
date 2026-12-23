#pragma once

#include <juce_core/juce_core.h>
#include "../Library.h"
#include "SyncClient.h"
#include "SyncHost.h"
#include "SyncMerge.h"
#include "SyncPlan.h"

#if JUCE_WINDOWS
extern "C" __declspec(dllimport) int __stdcall K32GetProcessMemoryInfo(void* process, void* counters, unsigned long cb);
#endif

/**
 * --ui-sync-selftest=<dir>[|<vectors.json>]: the sync engine's headless test (docs/SYNC.md section 7).
 *   1. crypto known answers (SHA-256, HMAC-SHA256 RFC 4231, RSA-2048 PKCS#1 v1.5 round trip + PEM);
 *   2. every tests/sync/vectors.json case: plan (all table rows, first-sync modes), diff3, json_merge;
 *   3. manifest: excludes, safe paths, hash cache;
 *   4. loopback on 127.0.0.1: host + client with two temp libraries under <dir>/loop (a 50 MB WAV
 *      proves streaming), discovery, pairing (wrong code, right code), first sync, edits both ways,
 *      delete propagation, book.json songs merge, conflict copies (.dawproj, .wav), interrupted-sync
 *      resume, bad auth / unknown device / replay / clock / X-If-Sha256 409 / bad path, different library.
 * Writes <dir>/result.txt ("PASS n FAIL m" + one line per check) and returns the summary line.
 */
namespace Sync::SelfTest
{
    struct Report
    {
        int pass = 0, fail = 0;
        juce::StringArray lines;
        void check(const juce::String& name, bool ok, const juce::String& detail = {})
        {
            (ok ? pass : fail)++;
            lines.add((ok ? "PASS " : "FAIL ") + name + (detail.isNotEmpty() ? "  [" + detail + "]" : juce::String()));
            std::fprintf(stdout, "%s %s%s\n", ok ? "PASS" : "FAIL", name.toRawUTF8(), detail.isNotEmpty() ? ("  [" + detail + "]").toRawUTF8() : "");
            std::fflush(stdout);
        }
        void note(const juce::String& s) { lines.add("     " + s); std::fprintf(stdout, "     %s\n", s.toRawUTF8()); std::fflush(stdout); }
    };

    // ------------------------------------------------------------------ 1. crypto
    inline void cryptoTests(Report& rep)
    {
        rep.check("sha256('')", Crypto::sha256Hex(nullptr, 0) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        rep.check("sha256('abc')", Crypto::sha256Text("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        rep.check("sha256(448-bit msg)", Crypto::sha256Text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
                                         == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
        {
            juce::MemoryBlock million(1000000, false);
            million.fillWith('a');
            Crypto::Sha256 c;   // fed in odd-sized pieces: the incremental path
            for (size_t i = 0; i < million.getSize(); i += 777) c.update(static_cast<const char*>(million.getData()) + i, std::min<size_t>(777, million.getSize() - i));
            rep.check("sha256(1M 'a', streamed)", Crypto::hex(c.finish()) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        }
        {
            juce::MemoryBlock k(20, false); k.fillWith(0x0b);
            rep.check("hmac rfc4231 #1", Crypto::hmacHex(k, "Hi There") == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
            juce::MemoryBlock jefe("Jefe", 4);
            rep.check("hmac rfc4231 #2", Crypto::hmacHex(jefe, "what do ya want for nothing?") == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
            juce::MemoryBlock big(131, false); big.fillWith(0xaa);
            rep.check("hmac rfc4231 #6 (long key)", Crypto::hmacHex(big, "Test Using Larger Than Block-Size Key - Hash Key First")
                                                    == "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
        }
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const auto key = Crypto::generateRsa(2048);
        const auto genMs = juce::Time::getMillisecondCounterHiRes() - t0;
        rep.check("rsa-2048 keygen", key.isValid() && key.pub.bytes() == 256, juce::String(genMs, 0) + " ms");
        const auto pem = Crypto::publicKeyToPem(key.pub);
        Crypto::RsaPublicKey back;
        rep.check("rsa public key PEM round trip", pem.startsWith("-----BEGIN PUBLIC KEY-----\n") && Crypto::publicKeyFromPem(pem, back)
                                                   && Crypto::cmp(back.n, key.pub.n) == 0 && Crypto::cmp(back.e, key.pub.e) == 0);
        const auto secret = Crypto::randomBytes(32);
        const auto t1 = juce::Time::getMillisecondCounterHiRes();
        const auto enc = Crypto::rsaEncrypt(back, secret.getData(), secret.getSize());
        const auto dec = Crypto::rsaDecrypt(key, enc);
        const auto rsaMs = juce::Time::getMillisecondCounterHiRes() - t1;
        rep.check("rsa pkcs1 v1.5 encrypt/decrypt", enc.getSize() == 256 && dec == secret, juce::String(rsaMs, 0) + " ms");
        auto bad = enc; static_cast<uint8_t*>(bad.getData())[100] ^= 1;
        rep.check("rsa tampered ciphertext refused", Crypto::rsaDecrypt(key, bad).getSize() != 32 || Crypto::rsaDecrypt(key, bad) != secret);
        const auto enc2 = Crypto::rsaEncrypt(back, secret.getData(), secret.getSize());
        rep.check("rsa padding is random", enc2 != enc);
    }

    // ------------------------------------------------------------------ 2. shared vectors
    inline ShaMap mapOf(const juce::var& v) { return shasFromVar(v); }

    inline void vectorTests(Report& rep, const juce::File& vectorsFile)
    {
        const auto v = juce::JSON::parse(vectorsFile.loadFileAsString());
        rep.check("vectors.json loads", v.isObject(), vectorsFile.getFullPathName());
        if (!v.isObject()) return;
        int n = 0;
        if (auto* cases = v["plan"].getArray())
            for (auto& c : *cases)
            {
                const auto pl = plan(mapOf(c["base"]), mapOf(c["local"]), mapOf(c["remote"]), c["mode"].toString());
                juce::StringArray got, want;
                for (auto& a : pl.actions) got.add(a.op + " " + a.path);
                if (auto* w = c["actions"].getArray())
                    for (auto& a : *w) want.add(a[0].toString() + " " + a[1].toString());
                const bool baseOk = pl.base == mapOf(c["base_after"]);
                rep.check("plan: " + c["name"].toString(), got == want && baseOk,
                          got == want ? (baseOk ? juce::String() : "base differs") : "got " + got.joinIntoString(", "));
                ++n;
            }
        rep.note(juce::String(n) + " plan cases");
        if (auto* cases = v["diff3"].getArray())
            for (auto& c : *cases)
            {
                const auto m = Merge::diff3(c["base"].toString(), c["local"].toString(), c["remote"].toString());
                const bool wantClean = (bool) c["clean"];
                const bool ok = m.clean == wantClean && (!wantClean || m.text == c["result"].toString());
                rep.check("diff3: " + c["name"].toString(), ok, ok ? juce::String() : m.text.replace("\n", "\\n"));
            }
        if (auto* cases = v["json_merge"].getArray())
            for (auto& c : *cases)
            {
                juce::var got;
                if (c["fn"].toString() == "merge_keys")
                    got = Merge::mergeKeys(c["base"], c["local"], c["remote"]);
                else
                    got = Merge::mergeIdList(c["base"], c["local"], c["remote"], "id", c.getProperty("order_from", "local").toString(),
                                             Merge::preferAlways("local"), c.getProperty("dedupe_key", "").toString());
                // arrays keep order; objects compare by sorted keys
                const bool ok = Merge::canon(got) == Merge::canon(c["result"]);
                rep.check("json_merge: " + c["name"].toString(), ok, ok ? juce::String() : Merge::canon(got));
            }
    }

    // ------------------------------------------------------------------ helpers
    inline void writeText(const juce::File& f, const juce::String& s) { f.getParentDirectory().createDirectory(); f.replaceWithText(s); }

    /** A real PCM WAV of `dataBytes` of noise, written in 1 MB chunks. */
    inline void writeWav(const juce::File& f, juce::int64 dataBytes, int seed)
    {
        f.getParentDirectory().createDirectory();
        f.deleteFile();
        juce::FileOutputStream out(f);
        auto u32 = [&](uint32_t x) { out.writeInt((int) x); };
        auto u16 = [&](uint16_t x) { out.writeShort((short) x); };
        out.write("RIFF", 4); u32((uint32_t) (36 + dataBytes)); out.write("WAVE", 4);
        out.write("fmt ", 4); u32(16); u16(1); u16(2); u32(48000); u32(48000 * 6); u16(6); u16(24);
        out.write("data", 4); u32((uint32_t) dataBytes);
        juce::Random r(seed);
        juce::HeapBlock<uint8_t> buf(1 << 20);
        for (juce::int64 done = 0; done < dataBytes;)
        {
            const int n = (int) std::min<juce::int64>(1 << 20, dataBytes - done);
            for (int i = 0; i < n; i += 4) { const int x = r.nextInt(); std::memcpy(buf.get() + i, &x, (size_t) std::min(4, n - i)); }
            out.write(buf.get(), (size_t) n);
            done += n;
        }
    }

    inline Library::Book makeBook(const juce::File& root, const juce::String& title, Library::Kind kind, const juce::String& id, int songs)
    {
        Library::Book b;
        b.id = id;
        b.title = title;
        b.kind = kind;
        b.created = b.modified = juce::Time(2026, 11, 1, 12, 0);
        for (int i = 0; i < songs; ++i)
            b.songs.push_back({ id + "-s" + juce::String(i + 1), "Song " + juce::String(i + 1), "Song " + juce::String(i + 1).paddedLeft('0', 2) });
        b.folder = root.getChildFile(title);
        Library::saveBook(b);
        return b;
    }

    inline void writeSong(const juce::File& songFolder, const juce::String& tag)
    {
        writeText(songFolder.getChildFile("song.dawproj"),
                  "{\n  \"version\": 2,\n  \"tempo\": 120.0,\n  \"sources\": [\"audio/take1.wav\"],\n  \"note\": \"" + tag + "\"\n}\n");
    }

    /** Compares two libraries' synced files (same excludes as the engine). "" = identical. */
    inline juce::String treeDiff(const juce::File& a, const juce::File& b)
    {
        const auto ma = shas(build(a, TapeDeck::excludes(), false)), mb = shas(build(b, TapeDeck::excludes(), false));
        juce::StringArray diffs;
        for (auto& [p, s] : ma) { auto it = mb.find(p); if (it == mb.end()) diffs.add("only PC: " + p); else if (it->second != s) diffs.add("differs: " + p); }
        for (auto& [p, s] : mb) if (ma.count(p) == 0) diffs.add("only phone: " + p);
        return diffs.joinIntoString("; ");
    }

    /** This process's private bytes now (Windows; -1 elsewhere). */
    inline juce::int64 privateBytes()
    {
       #if JUCE_WINDOWS
        struct { unsigned long cb, faults; size_t peakWs, ws, qpp, qp, qpnp, qnp, pagefile, peakPagefile; } pmc{};
        pmc.cb = sizeof(pmc);
        if (K32GetProcessMemoryInfo((void*) (intptr_t) -1, &pmc, sizeof(pmc))) return (juce::int64) pmc.pagefile;
       #endif
        return -1;
    }

    /** A hand-made signed request (replay / clock tests): returns the status. */
    inline int rawSigned(int port, const juce::String& secretHex, const juce::String& device, const juce::String& method, const juce::String& target,
                         const juce::String& ts, const juce::String& nonce, const juce::StringPairArray& extra = {}, const juce::MemoryBlock& body = {})
    {
        juce::StreamingSocket s;
        if (!s.connect("127.0.0.1", port, 3000)) return -1;
        const auto bodySha = Crypto::sha256Hex(body);
        auto head = method + " " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " + juce::String((int) body.getSize()) + "\r\n"
                  + "X-Sync-Device: " + device + "\r\nX-Sync-Ts: " + ts + "\r\nX-Sync-Nonce: " + nonce + "\r\nX-Sync-Auth: "
                  + requestAuth(secretHex, method, target, bodySha, ts, nonce) + "\r\n";
        for (auto& k : extra.getAllKeys()) head += k + ": " + extra[k] + "\r\n";
        head += "\r\n";
        Http::writeAll(s, head, 3000);
        if (body.getSize() > 0) Http::writeAll(s, body.getData(), body.getSize(), 3000);
        juce::String rh; juce::MemoryBlock rest; bool tl = false;
        if (!Http::readHead(s, rh, rest, 5000, tl)) return -1;
        return juce::StringArray::fromTokens(Http::parseHead(rh).first, " ", "")[1].getIntValue();
    }

    // ------------------------------------------------------------------ 3. manifest
    inline void manifestTests(Report& rep, const juce::File& dir)
    {
        const auto root = dir.getChildFile("manifest");
        root.deleteRecursively();
        writeText(root.getChildFile("Book/book.json"), "{}");
        writeText(root.getChildFile("Book/Song 01/song.dawproj"), "x");
        writeText(root.getChildFile(".backups/old/book.json"), "x");
        writeText(root.getChildFile(".sync/library.json"), "{}");
        writeText(root.getChildFile("Book/Song 01/song.dawproj.sync-tmp"), "x");
        writeText(root.getChildFile("Book/Song 01/song.sync-tmp.dawproj"), "x");
        writeText(root.getChildFile("Book/Song 01/song.sync-bak.dawproj"), "x");
        rep.check("scratch name keeps the extension", scratchFor(root.getChildFile("Book/book.json")).getFileName() == "book.sync-tmp.json"
                                                      && scratchFor(root.getChildFile("Book/take.wav"), "sync-bak").getFileName() == "take.sync-bak.wav");
        writeText(root.getChildFile("Book/desktop.ini"), "x");
        writeText(root.getChildFile("Book/Song 01/.bleedref2.wav"), "x");
        writeText(root.getChildFile("Book/Song 01/old.bak"), "x");
        auto m = build(root, TapeDeck::excludes());
        juce::StringArray keys;
        for (auto& [p, e] : m) keys.add(p);
        rep.check("manifest lists synced files only", keys == juce::StringArray({ "Book/Song 01/song.dawproj", "Book/book.json" }), keys.joinIntoString(", "));
        rep.check("manifest sha", m["Book/book.json"].sha256 == Crypto::sha256Text("{}") && m["Book/book.json"].size == 2);
        rep.check("isSafeRel", isSafeRel("Book/Song 01/song.dawproj") && !isSafeRel("../x") && !isSafeRel("a//b") && !isSafeRel("/a")
                               && !isSafeRel("C:/x") && !isSafeRel("a\\b") && !isSafeRel(".sync/base-x.json") && !isSafeRel("Book/.backups/x")
                               && !isSafeRel("Book/Song 01/.bleedref1.wav", TapeDeck::excludes()) && isSafeRel("Book/Song 01/.bleedref1.wav"));
        // hash cache: an old file's cached sha is trusted (size+mtime) even if we poison the cache
        const auto f = root.getChildFile("Book/Song 01/song.dawproj");
        f.setLastModificationTime(juce::Time::getCurrentTime() - juce::RelativeTime::seconds(60));
        build(root, TapeDeck::excludes());
        auto cache = readJson(root.getChildFile(CACHE_FILE));
        rep.check("hash cache written", cache["Book/Song 01/song.dawproj"]["sha256"].toString() == Crypto::sha256Text("x"));
        cache["Book/Song 01/song.dawproj"].getDynamicObject()->setProperty("sha256", "cached");
        writeJsonAtomic(root.getChildFile(CACHE_FILE), cache);
        rep.check("hash cache hit (size+mtime)", build(root, TapeDeck::excludes())["Book/Song 01/song.dawproj"].sha256 == "cached");
        f.replaceWithText("yy");
        rep.check("hash cache miss after an edit", build(root, TapeDeck::excludes())["Book/Song 01/song.dawproj"].sha256 == Crypto::sha256Text("yy"));
        // move_to_deleted keeps the file
        rep.check("moveToDeleted", moveToDeleted(root, "Book/Song 01/song.dawproj") && !f.exists()
                                   && root.getChildFile(".backups/sync-deleted " + dateString() + "/Book/Song 01/song.dawproj").existsAsFile());
    }

    // ------------------------------------------------------------------ 4. loopback
    inline void loopbackTests(Report& rep, const juce::File& dir)
    {
        const auto base = dir.getChildFile("loop");
        base.deleteRecursively();
        const auto pc = base.getChildFile("PC/TapeDeck Library"), phone = base.getChildFile("Phone/TapeDeck Library");
        pc.createDirectory();
        phone.createDirectory();
        Pairing pcPair(base.getChildFile("PC/state/sync_pairs.json"), base.getChildFile("PC/state/sync_device.json"), "Isaac's PC");
        Pairing phPair(base.getChildFile("Phone/state/sync_pairs.json"), base.getChildFile("Phone/state/sync_device.json"), "Phone");

        // PC library: a single and an EP, small takes, one 50 MB take, files that never sync
        auto single = makeBook(pc, "First Light", Library::Kind::single, "book-single", 1);
        writeSong(single.songFolder(0), "pc v1");
        writeWav(single.songAudio(0).getChildFile("take1.wav"), 96000, 1);
        auto ep = makeBook(pc, "Night EP", Library::Kind::ep, "book-ep", 2);
        writeSong(ep.songFolder(0), "pc v1");
        const juce::int64 bigBytes = 50LL * 1024 * 1024;
        writeWav(ep.songAudio(0).getChildFile("big.wav"), bigBytes, 2);
        writeText(pc.getChildFile(".backups/older/book.json"), "{}");
        writeText(ep.songFolder(0).getChildFile(".bleedref1.wav"), "ref");
        writeText(pc.getChildFile("desktop.ini"), "x");

        Host host;
        host.setup(pc, pcPair);
        host.discoveryPort = 0;
        host.discoveryBind = "127.0.0.1";
        int syncedCalls = 0;
        juce::StringArray lastChanged;
        juce::CriticalSection cbLock;
        host.onSynced = [&](const juce::String&, const juce::StringArray& changed, const juce::String&)
        { const juce::ScopedLock sl(cbLock); ++syncedCalls; lastChanged = changed; };
        const bool started = host.start(0, "127.0.0.1");
        rep.check("host starts on 127.0.0.1", started, "port " + juce::String(host.port()));
        const int port = host.port();

        Client client;
        client.setup(phone, phPair);
        client.discoveryPort = host.discoveryBoundPort();
        client.timeoutMs = 20000;
        juce::int64 maxBytes = 0, maxPrivate = 0;
        client.onProgress = [&](int, int, const juce::String&, juce::int64 b, juce::int64)
        {
            maxBytes = std::max(maxBytes, b);
            maxPrivate = std::max(maxPrivate, privateBytes());
        };

        const auto found = client.discover(1000, { "127.0.0.1" });
        rep.check("discovery answers SUITE-SYNC?tapedeck", found.size() == 1 && found[0].port == port && found[0].name == "Isaac's PC"
                                                         && found[0].libraryId == pcPair.libraryInfo(pc)["library_id"].toString(),
                  found.empty() ? "no answer" : found[0].ip + ":" + juce::String(found[0].port));
        {
            client.prepare("127.0.0.1", port, {});
            auto h = client.request("GET", "/hello", {}, {}, false);
            const auto j = juce::JSON::parse(h.body.toString());
            rep.check("GET /hello (unsigned)", h.status == 200 && j["app"].toString() == "tapedeck" && j["device_id"].toString() == pcPair.deviceId()
                                               && !(bool) j["pairing"]);
        }
        auto pr = client.pair("127.0.0.1", port, "000000");
        rep.check("pairing closed refuses", !pr.ok && pr.error == "pairing_closed", pr.error);
        pcPair.setCodeForTest("123456");
        pr = client.pair("127.0.0.1", port, "654321");
        rep.check("wrong code refused (4 left)", !pr.ok && pr.error == "wrong_code" && pr.attemptsLeft == 4, pr.error + " " + juce::String(pr.attemptsLeft));
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        pr = client.pair("127.0.0.1", port, "123456");
        const auto pairMs = juce::Time::getMillisecondCounterHiRes() - t0;
        const auto pcId = pcPair.deviceId(), phId = phPair.deviceId();
        rep.check("pairing with the right code", pr.ok && pr.peerId == pcId && pr.name == "Isaac's PC", pr.error + " " + juce::String(pairMs, 0) + " ms");
        rep.check("both sides hold one 32-byte secret", phPair.getPair(pcId)["secret"].toString().length() == 64
                                                        && phPair.getPair(pcId)["secret"].toString() == pcPair.getPair(phId)["secret"].toString()
                                                        && phPair.getPair(pcId)["role"].toString() == "host" && pcPair.getPair(phId)["role"].toString() == "client");
        rep.check("pairing closes after a success", !pcPair.isPairingOpen());

        auto r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("first sync asks for a mode", !r.ok && r.error == "first_sync" && r.defaultMode == MODE_TAKE_REMOTE, r.error + " " + r.defaultMode);

        const auto memBefore = privateBytes();
        maxPrivate = memBefore;
        const auto t1 = juce::Time::getMillisecondCounterHiRes();
        r = client.syncPaired({}, MODE_TAKE_REMOTE, { "127.0.0.1" });
        const auto syncMs = juce::Time::getMillisecondCounterHiRes() - t1;
        const auto memAfter = maxPrivate;
        rep.check("first sync (USE THE PC'S LIBRARY)", r.ok && r.down == 6 && r.up == 0, r.message + " " + juce::String(syncMs, 0) + " ms");
        rep.check("libraries identical after first sync", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));
        rep.check("50 MB WAV arrived byte for byte", phone.getChildFile("Night EP/Song 01/audio/big.wav").getSize() == bigBytes + 44
                  && hashFile(phone.getChildFile("Night EP/Song 01/audio/big.wav")) == hashFile(pc.getChildFile("Night EP/Song 01/audio/big.wav")));
        rep.check("excluded files stay home", !phone.getChildFile("desktop.ini").exists() && !phone.getChildFile("Night EP/Song 01/.bleedref1.wav").exists()
                                              && !phone.getChildFile(".backups/older").exists());
        if (memBefore >= 0)
            rep.check("streamed: private memory during the 50 MB transfer grew < 24 MB", memAfter - memBefore < 24LL * 1024 * 1024,
                      juce::String((memAfter - memBefore) / 1024) + " KB");
        rep.check("progress reported bytes of the big file", maxBytes >= bigBytes, juce::String(maxBytes));
        rep.check("bases agree", readJson(phone.getChildFile(".sync/base-" + pcId + ".json")).isObject()
                                 && Merge::same(readJson(phone.getChildFile(".sync/base-" + pcId + ".json")), readJson(pc.getChildFile(".sync/base-" + phId + ".json"))));
        rep.check("phone adopted the PC's library id", phPair.libraryInfo(phone)["library_id"].toString() == pcPair.libraryInfo(pc)["library_id"].toString());
        rep.check("phone backed up before the first sync", phone.getChildFile(".backups").findChildFiles(juce::File::findDirectories, false, "before-first-sync *").size() == 1);
        rep.check("book.json object stored for later merges", phone.getChildFile(".sync/objects").getNumberOfChildFiles(juce::File::findFiles) == 2);

        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("second sync moves nothing", r.ok && r.up == 0 && r.down == 0 && r.deleted == 0, r.message);

        // edits both ways
        writeSong(phone.getChildFile("First Light/Song 01"), "phone v2");
        writeWav(pc.getChildFile("Night EP/Song 01/audio/take2.wav"), 48000, 3);
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("edits both ways (1 up, 1 down)", r.ok && r.up == 1 && r.down == 1, r.message);
        rep.check("identical after edits", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));
        {
            const juce::ScopedLock sl(cbLock);
            rep.check("host reports what changed", syncedCalls >= 1 && lastChanged == juce::StringArray("First Light/Song 01/song.dawproj"), lastChanged.joinIntoString(","));
        }

        // delete propagation, both directions
        phone.getChildFile("First Light/Song 01/audio/take1.wav").deleteFile();
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("phone delete reaches the PC", r.ok && r.deleted == 1 && !pc.getChildFile("First Light/Song 01/audio/take1.wav").exists(), r.message);
        rep.check("PC keeps it in .backups/sync-deleted", pc.getChildFile(".backups/sync-deleted " + dateString() + "/First Light/Song 01/audio/take1.wav").existsAsFile());
        pc.getChildFile("Night EP/Song 01/audio/take2.wav").deleteFile();
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("PC delete reaches the phone", r.ok && r.deleted == 1 && !phone.getChildFile("Night EP/Song 01/audio/take2.wav").exists()
                                                 && phone.getChildFile(".backups/sync-deleted " + dateString() + "/Night EP/Song 01/audio/take2.wav").existsAsFile(), r.message);
        rep.check("identical after deletes", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));

        // book.json changed on both: songs union by id
        {
            Library::Book a, b;
            Library::loadBook(phone.getChildFile("Night EP"), a);
            a.songs.push_back({ "song-phone", "Phone idea", "Song 03" });
            a.modified = juce::Time(2026, 11, 2, 12, 0);
            Library::saveBook(a);
            Library::loadBook(pc.getChildFile("Night EP"), b);
            b.songs.push_back({ "song-pc", "PC idea", "Song 04" });
            b.title = "Night EP";
            b.colour = 5;
            b.modified = juce::Time(2026, 11, 3, 12, 0);
            Library::saveBook(b);
            r = client.syncPaired({}, {}, { "127.0.0.1" });
            Library::Book m;
            Library::loadBook(pc.getChildFile("Night EP"), m);
            juce::StringArray ids;
            for (auto& s : m.songs) ids.add(s.id);
            rep.check("book.json merged: songs union by id", r.ok && r.merged == 1 && r.conflicts == 0
                      && ids == juce::StringArray({ "book-ep-s1", "book-ep-s2", "song-pc", "song-phone" }) && m.colour == 5, r.message + " " + ids.joinIntoString(","));
            rep.check("identical after book merge", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));
        }

        // conflicts: one song changed on both, one take recorded on both at one path
        writeSong(phone.getChildFile("Night EP/Song 01"), "phone v3");
        writeSong(pc.getChildFile("Night EP/Song 01"), "pc v3");
        writeWav(phone.getChildFile("Night EP/Song 02/audio/take1.wav"), 20000, 4);
        writeWav(pc.getChildFile("Night EP/Song 02/audio/take1.wav"), 24000, 5);
        const auto pcSongBytes = pc.getChildFile("Night EP/Song 01/song.dawproj").loadFileAsString();
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        const auto copy = "Night EP/Song 01/song (conflict Isaac's PC " + dateString() + ").dawproj";
        const auto wavCopy = "Night EP/Song 02/audio/take1 (conflict Isaac's PC " + dateString() + ").wav";
        rep.check("conflicts kept as copies (2)", r.ok && r.conflicts == 2 && r.notice.startsWith("2 files changed on both"), r.message + " / " + r.conflictPaths.joinIntoString(","));
        rep.check(".dawproj conflict: phone's wins, PC's copy beside it",
                  pc.getChildFile("Night EP/Song 01/song.dawproj").loadFileAsString().contains("phone v3")
                  && pc.getChildFile(copy).loadFileAsString() == pcSongBytes && phone.getChildFile(copy).loadFileAsString() == pcSongBytes, copy);
        rep.check(".wav conflict copy on both sides", pc.getChildFile(wavCopy).getSize() == 24044 && phone.getChildFile(wavCopy).getSize() == 24044
                                                      && phone.getChildFile("Night EP/Song 02/audio/take1.wav").getSize() == 20044);
        rep.check("identical after conflicts", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));

        // the PC is recording / playing: 503 busy, nothing changes, then it goes through
        {
            std::atomic<bool> pcBusy { true };
            host.isBusy = [&pcBusy] { return pcBusy.load(); };
            writeSong(phone.getChildFile("First Light/Song 01"), "phone while PC records");
            const auto pcBefore = pc.getChildFile("First Light/Song 01/song.dawproj").loadFileAsString();
            r = client.syncPaired({}, {}, { "127.0.0.1" });
            rep.check("PC recording: refused as pc_busy (503)", !r.ok && r.error == "pc_busy" && r.message.contains("recording or playing"), r.error + " / " + r.message);
            rep.check("PC recording: its files untouched", pc.getChildFile("First Light/Song 01/song.dawproj").loadFileAsString() == pcBefore);
            pcBusy = false;
            std::atomic<int> manifestRequests { 0 };
            host.onRequestStarted = [&manifestRequests](const juce::String&, const juce::String& target) { if (target.startsWith("/manifest")) ++manifestRequests; };
            r = client.syncPaired({}, {}, { "127.0.0.1" });
            host.onRequestStarted = nullptr;
            host.isBusy = nullptr;
            rep.check("after the take: the sync goes through", r.ok && r.up == 1, r.message);
            rep.check("request-started hook ran before the manifest", manifestRequests.load() >= 1, juce::String(manifestRequests.load()));
        }

        // interrupted sync, then resume
        for (int i = 0; i < 3; ++i) writeWav(pc.getChildFile("First Light/Song 01/audio/new" + juce::String(i) + ".wav"), 30000 + i, 10 + i);
        writeWav(phone.getChildFile("First Light/Song 01/audio/phone.wav"), 31000, 20);
        const auto phoneBase = phone.getChildFile(".sync/base-" + pcId + ".json").loadFileAsString();
        const auto pcBase = pc.getChildFile(".sync/base-" + phId + ".json").loadFileAsString();
        client.abortAfter = 2;
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        client.abortAfter = -1;
        rep.check("interrupted sync reports it", !r.ok && r.error == "interrupted", r.error);
        rep.check("interrupted sync keeps both bases", phone.getChildFile(".sync/base-" + pcId + ".json").loadFileAsString() == phoneBase
                                                       && pc.getChildFile(".sync/base-" + phId + ".json").loadFileAsString() == pcBase);
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("resume completes", r.ok, r.message);
        rep.check("identical after resume", treeDiff(pc, phone).isEmpty(), treeDiff(pc, phone));
        const auto leftovers = pc.findChildFiles(juce::File::findFiles, true, "*sync-tmp*").size() + phone.findChildFiles(juce::File::findFiles, true, "*sync-tmp*").size();
        rep.check("no .sync-tmp left behind", leftovers == 0, juce::String(leftovers));

        // bad auth
        const auto goodSecret = phPair.getPair(pcId)["secret"].toString();
        phPair.savePair(pcId, obj({ { "secret", Crypto::randomHex(32) } }));
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("wrong secret refused", !r.ok && r.error == "auth", r.error);
        phPair.savePair(pcId, obj({ { "secret", goodSecret } }));
        {
            Pairing stranger(base.getChildFile("Stranger/sync_pairs.json"), base.getChildFile("Stranger/sync_device.json"), "Stranger");
            stranger.savePair(pcId, phPair.getPair(pcId));
            Client c2;
            c2.setup(phone, stranger);
            r = c2.sync("127.0.0.1", port, pcId);
            rep.check("unpaired device refused", !r.ok && r.error == "auth", r.error);
        }
        {
            const auto ts = juce::String(nowSeconds());
            const int s1 = rawSigned(port, goodSecret, phId, "GET", "/manifest", ts, "aaaa");
            const int s2 = rawSigned(port, goodSecret, phId, "GET", "/manifest", ts, "aaaa");
            rep.check("replayed signature refused", s1 == 200 && s2 == 401, juce::String(s1) + " " + juce::String(s2));
            rep.check("clock 20 min off refused", rawSigned(port, goodSecret, phId, "GET", "/manifest", juce::String(nowSeconds() - 1200), "bbbb") == 401);
            rep.check("bad signature refused", rawSigned(port, Crypto::randomHex(32), phId, "GET", "/manifest", ts, "cccc") == 401);
            juce::StringPairArray h;
            juce::MemoryBlock body("new", 3);
            h.set("X-Sha256", Crypto::sha256Hex(body));
            h.set("X-If-Sha256", "-");   // "nothing there" - but there is
            rep.check("X-If-Sha256 mismatch -> 409", rawSigned(port, goodSecret, phId, "PUT", "/file?p=" + Http::uriEncode("First Light/book.json"), ts, "dddd", h, body) == 409);
            rep.check("path outside the library -> 400", rawSigned(port, goodSecret, phId, "GET", "/file?p=" + Http::uriEncode("../secret.txt"), ts, "eeee") == 400);
            rep.check("excluded path -> 400", rawSigned(port, goodSecret, phId, "GET", "/file?p=" + Http::uriEncode(".sync/library.json"), ts, "ffff") == 400);
            rep.check("PC file untouched by refused PUT", pc.getChildFile("First Light/book.json").loadFileAsString().contains("book-single"));
        }

        // a file this phone wrote but then can't see (Android scoped storage): stop, never delete it on the PC
        writeText(pc.getChildFile("First Light/notes.json"), "{\"n\": 1}");
        {
            const auto phoneBase0 = phone.getChildFile(".sync/base-" + pcId + ".json").loadFileAsString();
            client.afterDownloadForTest = [](const juce::File& f) { f.deleteFile(); };
            r = client.syncPaired({}, {}, { "127.0.0.1" });
            client.afterDownloadForTest = nullptr;
            rep.check("lost local write stops the sync", !r.ok && r.error == "local_write_lost", r.error + " " + r.message);
            rep.check("lost local write keeps the PC file", pc.getChildFile("First Light/notes.json").existsAsFile());
            rep.check("lost local write commits nothing", phone.getChildFile(".sync/base-" + pcId + ".json").loadFileAsString() == phoneBase0);
            r = client.syncPaired({}, {}, { "127.0.0.1" });
            rep.check("next sync recovers", r.ok && treeDiff(pc, phone).isEmpty(), r.message + " " + treeDiff(pc, phone));
        }

        // a PC that switched library: refuse instead of deleting everything
        const auto realLib = phPair.libraryInfo(phone)["library_id"].toString();
        phPair.setLibraryId(phone, newUuid());
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("different library refused", !r.ok && r.error == "different_library", r.error);
        phPair.setLibraryId(phone, realLib);
        r = client.syncPaired({}, {}, { "127.0.0.1" });
        rep.check("final sync clean", r.ok && r.up == 0 && r.down == 0 && treeDiff(pc, phone).isEmpty(), r.message);
        host.stop();
    }

    // ------------------------------------------------------------------ interop tools (tools/sync_interop_note.md)
    /** --ui-sync-host=<library>|<state dir>|<code>|<port>|<stop file>: runs a TapeDeck host on
        127.0.0.1 with a known pairing code until <stop file> exists (max 10 min). Prints
        SYNC_HOST_READY <port>. For running TrainLog's GDScript client against TapeDeck. */
    inline juce::String runHost(const juce::String& arg)
    {
        auto f = juce::StringArray::fromTokens(arg, "|", "");
        if (f.size() < 5) return "usage: <library>|<state dir>|<code>|<port>|<stop file>";
        const juce::File lib(f[0]), state(f[1]), stop(f[4]);
        lib.createDirectory();
        Pairing pairing(state.getChildFile("sync_pairs.json"), state.getChildFile("sync_device.json"), "TapeDeck PC");
        Host host;
        host.setup(lib, pairing);
        host.discoveryPort = -1;
        host.onRequest = [](const juce::String& m, const juce::String& t, int st)
        { std::fprintf(stdout, "HOST %s %s -> %d\n", m.toRawUTF8(), t.toRawUTF8(), st); std::fflush(stdout); };
        if (!host.start(f[3].getIntValue(), "127.0.0.1")) return "can't listen";
        pairing.setCodeForTest(f[2]);
        std::fprintf(stdout, "SYNC_HOST_READY %d\n", host.port());
        std::fflush(stdout);
        const auto t0 = juce::Time::getMillisecondCounter();
        while (!stop.existsAsFile() && juce::Time::getMillisecondCounter() - t0 < 600000u)
            juce::Thread::sleep(100);
        host.stop();
        return "stopped";
    }

    inline juce::String resultJson(const SyncResult& r)
    {
        return juce::JSON::toString(obj({ { "ok", r.ok }, { "up", r.up }, { "down", r.down }, { "deleted", r.deleted }, { "merged", r.merged },
                                          { "conflicts", r.conflicts }, { "error", r.error }, { "message", r.message } }), true);
    }

    /** --ui-sync-client=<library>|<state dir>|<host>|<port>|<code>|<mode>|<result file>[|<edit rel>]:
        pairs with a host (TrainLog's GDScript SyncHost, or TapeDeck's), syncs with <mode>, then (if
        given) appends a line to <edit rel> and syncs again. Writes one JSON line per step. */
    inline juce::String runClient(const juce::String& arg)
    {
        auto f = juce::StringArray::fromTokens(arg, "|", "");
        if (f.size() < 7) return "usage: <library>|<state dir>|<host>|<port>|<code>|<mode>|<result file>[|<edit rel>]";
        const juce::File lib(f[0]), state(f[1]), out(f[6]);
        lib.createDirectory();
        Pairing pairing(state.getChildFile("sync_pairs.json"), state.getChildFile("sync_device.json"), "TapeDeck Phone");
        Client client;
        client.setup(lib, pairing);
        juce::StringArray lines;
        const auto pr = client.pair(f[2], f[3].getIntValue(), f[4]);
        lines.add(juce::JSON::toString(obj({ { "step", "pair" }, { "ok", pr.ok }, { "error", pr.error }, { "peer", pr.peerId }, { "name", pr.name } }), true));
        if (pr.ok)
        {
            auto r = client.sync(f[2], f[3].getIntValue(), pr.peerId, f[5]);
            lines.add("{\"step\":\"sync1\",\"result\":" + resultJson(r) + "}");
            if (f.size() > 7 && r.ok)
            {
                const auto edit = lib.getChildFile(f[7]);
                edit.appendText("\nedited on the TapeDeck client\n");
                r = client.sync(f[2], f[3].getIntValue(), pr.peerId);
                lines.add("{\"step\":\"sync2\",\"result\":" + resultJson(r) + "}");
            }
        }
        out.replaceWithText(lines.joinIntoString("\n") + "\n");
        return lines.joinIntoString(" ");
    }

    inline juce::File findVectors()
    {
        auto d = juce::File::getSpecialLocation(juce::File::currentExecutableFile).getParentDirectory();
        for (int i = 0; i < 8 && d.exists(); ++i, d = d.getParentDirectory())
            if (d.getChildFile("tests/sync/vectors.json").existsAsFile())
                return d.getChildFile("tests/sync/vectors.json");
        return {};
    }

    /** arg = "<dir>[|<vectors.json>]". */
    inline juce::String run(const juce::String& arg)
    {
        const juce::File dir(arg.upToFirstOccurrenceOf("|", false, false).unquoted());
        auto vectors = arg.containsChar('|') ? juce::File(arg.fromFirstOccurrenceOf("|", false, false).unquoted()) : findVectors();
        dir.createDirectory();
        Report rep;
        cryptoTests(rep);
        vectorTests(rep, vectors);
        manifestTests(rep, dir);
        loopbackTests(rep, dir);
        const auto summary = "PASS " + juce::String(rep.pass) + " FAIL " + juce::String(rep.fail);
        dir.getChildFile("result.txt").replaceWithText(summary + "\n" + rep.lines.joinIntoString("\n") + "\n");
        return summary;
    }
}
