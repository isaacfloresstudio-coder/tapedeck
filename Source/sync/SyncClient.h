#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include "SyncHttp.h"
#include "SyncManifest.h"
#include "SyncMerge.h"
#include "SyncPairing.h"
#include "SyncPlan.h"

/**
 * The phone side of the suite sync (docs/SYNC.md sections 2-4), a port of TrainLog's
 * scripts/sync/sync_client.gd with the same requests, rounds and conflict handling, but
 * blocking (run it on a background thread) and streaming: uploads are read from disk and
 * downloads written to "<path>.sync-tmp" in 256 KB chunks, so a WAV is never held in memory.
 *
 * Usage (UI wiring, later; on a juce::Thread):
 *   Sync::Pairing pairing;  Sync::Client client;  client.setup(libraryRoot, pairing);
 *   client.onProgress = [](int done, int total, const String& path, int64 bytes, int64 bytesTotal) { ... };
 *   auto hosts = client.discover(1500);                       // [{ip, name, port, library_id}]
 *   auto p = client.pair(ip, port, "123456");                 // {ok, peerId, name, error, message}
 *   auto r = client.syncPaired();                             // finds the PC (broadcast, then last IP), syncs
 *   if (r.error == "first_sync") ask, then client.syncPaired({}, r.defaultMode or the chosen mode);
 *   show r.message ("SYNCED: 3 up, 5 down" or the error in plain words) and r.notice (conflicts).
 * client.cancel() makes the running sync stop at the next request ("interrupted"; nothing lost).
 */
namespace Sync
{
    struct SyncResult
    {
        bool ok = false;
        int up = 0, down = 0, deleted = 0, merged = 0, conflicts = 0;
        juce::StringArray conflictPaths, changed, notes;
        juce::String error, message, notice, defaultMode;
    };

    struct PairResult
    {
        bool ok = false;
        juce::String peerId, name, error, message;
        int attemptsLeft = 0;
        bool newCode = false;
    };

    /** A request body: memory, or a file streamed from disk. */
    struct RequestBody
    {
        const juce::MemoryBlock* memory = nullptr;
        juce::File file;               // streamed when set
        juce::String fileSha;          // sha256 of the file (hashed before sending)
    };

    class Client
    {
    public:
        static constexpr int MAX_ROUNDS = 5;

        std::function<void(int done, int total, const juce::String& path, juce::int64 bytesDone, juce::int64 bytesTotal)> onProgress;
        /** Self-test only: runs after a download lands (deleting the file there simulates Android
            hiding a file the app just wrote). */
        std::function<void(const juce::File&)> afterDownloadForTest;
        int timeoutMs = 15000;
        int discoveryPort = DISCOVERY_PORT;
        /** Test hook: after this many /file transfers the next one fails like a dropped connection. */
        int abortAfter = -1;

        void setup(const juce::File& libraryRoot, Pairing& p) { root = libraryRoot; pairing = &p; }
        void cancel() { cancelled = true; }

        /** Points request() at a paired host without syncing (tests, diagnostics). */
        bool prepare(const juce::String& hostIp, int hostPort, const juce::String& peerId)
        {
            const auto pr = pairing->getPair(peerId);
            host = hostIp;
            port = hostPort;
            secret = pr.isObject() ? pr["secret"].toString() : juce::String();
            deviceId = pairing->deviceId();
            cancelled = false;
            return secret.isNotEmpty();
        }

        static juce::String messageFor(const juce::String& code, const juce::String& detail = {})
        {
            const auto t = TapeDeck::APP_TITLE;
            if (code == "unreachable") return "Can't find your PC. Is " + t + " open on it and on the same Wi-Fi?";
            if (code == "not_paired") return "This phone isn't paired with a PC yet. On the PC open SETTINGS > SYNC WITH PHONE.";
            if (code == "auth") return "Your PC didn't accept this phone. Pair them again in SETTINGS > SYNC WITH PHONE on the PC.";
            if (code == "clock") return "The phone's clock and the PC's clock are more than 5 minutes apart. Fix the time on one of them.";
            if (code == "wrong_app") return "That PC is running a different app, not " + t + ".";
            if (code == "wrong_peer") return "A different PC answered. Pair with this one first.";
            if (code == "different_library") return "The PC has a different library open than the one this phone syncs with.";
            if (code == "first_sync") return "First sync with this PC: choose which library to keep.";
            if (code == "interrupted") return "The sync stopped halfway (the connection dropped). Nothing is lost: sync again.";
            if (code == "busy") return "Files kept changing during the sync. Sync again.";
            if (code == "busy_already") return "A sync is already running.";
            if (code == "pc_busy") return t + " on your PC is recording or playing. Sync again when it stops.";
            if (code == "wrong_code") return "That code isn't right. Check the code on the PC.";
            if (code == "pairing_closed") return "The PC isn't pairing right now. Open SETTINGS > SYNC WITH PHONE on the PC.";
            if (code == "bad_host") return "That PC didn't prove it knows the code. Try again.";
            if (code == "bad_mode") return "Unknown first-sync choice.";
            if (code == "local_write_lost") return "This phone wrote " + detail + " but can't see it afterwards (Android storage permission). Nothing was deleted; the sync stopped.";
            if (code == "unreadable") return "Can't read " + detail + " on this phone. Nothing was deleted; the sync stopped.";
            return "The sync failed: " + (detail.isNotEmpty() ? detail : code);
        }

        // ------------------------------------------------------------ HTTP
        struct Response
        {
            juce::String error, detail;   // error: "" | unreachable | interrupted | auth | error
            int status = 0;
            Http::Head headers;
            juce::MemoryBlock body;
            juce::String sha;
        };

        using Body = RequestBody;

        static juce::String fileTarget(const juce::String& p) { return "/file?p=" + Http::uriEncode(p); }

        /** One request on a fresh connection (public for tests). Signed requests send X-Sync-Device/-Ts/
            -Nonce/-Auth and check the response's X-Sync-Auth (every 200 must be signed). `toFile` streams
            a 200 body to that path. */
        Response request(const juce::String& method, const juce::String& target, const Body& body = {},
                         const juce::StringPairArray& headers = {}, bool isSigned = true, const juce::File& toFile = {},
                         const juce::String& progressPath = {})
        {
            Response r;
            if (cancelled) { r.error = "interrupted"; return r; }
            if (target.startsWith("/file"))
            {
                ++transfers;
                if (abortAfter >= 0 && transfers > abortAfter) { r.error = "interrupted"; return r; }
            }
            juce::StreamingSocket s;
            if (!s.connect(host, port, timeoutMs)) { r.error = "unreachable"; return r; }
            const bool fromFile = body.file != juce::File();
            const juce::int64 length = fromFile ? body.file.getSize() : (body.memory ? (juce::int64) body.memory->getSize() : 0);
            const auto bodySha = fromFile ? body.fileSha : (body.memory ? Crypto::sha256Hex(*body.memory) : Crypto::sha256Hex(nullptr, 0));
            juce::String head = method + " " + target + " HTTP/1.1\r\nHost: " + host + ":" + juce::String(port)
                              + "\r\nContent-Length: " + juce::String(length) + "\r\nConnection: close\r\n";
            juce::String auth;
            if (isSigned)
            {
                const auto ts = juce::String(nowSeconds());
                const auto nonce = Crypto::randomHex(8);
                auth = requestAuth(secret, method, target, bodySha, ts, nonce);
                head += "X-Sync-Device: " + deviceId + "\r\nX-Sync-Ts: " + ts + "\r\nX-Sync-Nonce: " + nonce + "\r\nX-Sync-Auth: " + auth + "\r\n";
            }
            for (auto& k : headers.getAllKeys()) head += k + ": " + headers[k] + "\r\n";
            head += "\r\n";
            bool wrote = Http::writeAll(s, head, timeoutMs);
            if (wrote && fromFile)
            {
                juce::FileInputStream in(body.file);
                juce::HeapBlock<char> buf((size_t) Http::CHUNK);
                juce::int64 sent = 0;
                while (wrote && in.openedOk() && sent < length && !cancelled)
                {
                    const int n = in.read(buf.get(), (int) std::min<juce::int64>(Http::CHUNK, length - sent));
                    if (n <= 0) break;
                    wrote = Http::writeAll(s, buf.get(), (size_t) n, timeoutMs);
                    sent += n;
                    report(progressPath, sent, length);
                }
                wrote = wrote && sent == length;
            }
            else if (wrote && body.memory && body.memory->getSize() > 0)
                wrote = Http::writeAll(s, body.memory->getData(), body.memory->getSize(), timeoutMs);
            // (a host may answer early, e.g. 401 before the body: still try to read its reply)
            juce::String respHead;
            juce::MemoryBlock rest;
            bool tooLarge = false;
            if (!Http::readHead(s, respHead, rest, wrote ? timeoutMs : 2000, tooLarge)) { r.error = "interrupted"; return r; }
            r.headers = Http::parseHead(respHead);
            auto first = juce::StringArray::fromTokens(r.headers.first, " ", "");
            if (first.size() < 2 || !first[0].startsWith("HTTP/")) { r.error = "interrupted"; return r; }
            r.status = first[1].getIntValue();
            const juce::int64 expected = r.headers.has("content-length") ? r.headers.get("content-length").getLargeIntValue() : -1;
            Crypto::Sha256 ctx;
            std::unique_ptr<juce::FileOutputStream> out;
            if (toFile != juce::File() && r.status == 200)
            {
                toFile.getParentDirectory().createDirectory();
                toFile.deleteFile();
                out = std::make_unique<juce::FileOutputStream>(toFile);
                if (!out->openedOk()) { r.error = "error"; r.detail = "can't write " + toFile.getFullPathName(); return r; }
            }
            juce::int64 got = 0;
            bool writeOk = true;
            auto feed = [&](const void* d, size_t n)
            {
                if (expected >= 0) n = (size_t) std::min<juce::int64>((juce::int64) n, expected - got);
                if (n == 0) return;
                ctx.update(d, n);
                got += (juce::int64) n;
                if (out) writeOk = writeOk && out->write(d, n);
                else r.body.append(d, n);
                if (out) report(progressPath, got, expected);
            };
            if (rest.getSize() > 0) feed(rest.getData(), rest.getSize());
            juce::HeapBlock<char> buf((size_t) Http::CHUNK);
            while ((expected < 0 || got < expected) && !cancelled)
            {
                const int n = Http::readSome(s, buf.get(), Http::CHUNK, timeoutMs);
                if (n <= 0) break;
                feed(buf.get(), (size_t) n);
            }
            s.close();
            if (out) { out->flush(); writeOk = writeOk && out->getStatus().wasOk(); out.reset(); }
            if (!writeOk) { r.error = "error"; r.detail = "can't write " + toFile.getFullPathName(); return r; }
            if ((expected >= 0 && got != expected) || cancelled) { r.error = "interrupted"; return r; }
            r.sha = Crypto::hex(ctx.finish());
            if (isSigned)
            {
                const bool good = constEq(responseAuth(secret, r.status, auth, r.sha), r.headers.get("x-sync-auth"));
                if (r.status == 200 && !good) { r.error = "auth"; return r; }
                if (r.status != 200 && r.status != 401 && !good) r.body.reset();   // an unsigned error: trust only the status
            }
            return r;
        }

        // ------------------------------------------------------------ discovery and pairing
        std::vector<FoundHost> discover(int timeoutMs_ = 1500, const juce::StringArray& targets = { "255.255.255.255" })
        {
            return probe(TapeDeck::APP, timeoutMs_, targets, discoveryPort);
        }

        /** Pairs with the PC at host:port using the code it shows (generates the RSA key: ~1 s). */
        PairResult pair(const juce::String& hostIp, int hostPort, const juce::String& code)
        {
            cancelled = false;
            host = hostIp;
            port = hostPort;
            const auto begin = Pairing::clientBegin();
            const auto me = pairing->device();
            auto r = postJsonRaw("/pair/start", obj({ { "app", TapeDeck::APP }, { "device_id", me["device_id"] }, { "device_name", me["device_name"] },
                                                     { "phone_nonce", begin.phoneNonce }, { "public_key", begin.publicKey } }), false);
            if (r.error.isNotEmpty()) return pairFail(r.error);
            const auto pc = juce::JSON::parse(r.body.toString());
            if (r.status != 200 || !pc.isObject()) return pairFail(pc.isObject() ? pc.getProperty("error", "error").toString() : juce::String("error"));
            const auto pr = Pairing::clientProof(code, begin, pc["pc_nonce"].toString());
            r = postJsonRaw("/pair/finish", obj({ { "device_id", me["device_id"] }, { "proof", pr } }), false);
            if (r.error.isNotEmpty()) return pairFail(r.error);
            const auto fin = juce::JSON::parse(r.body.toString());
            if (!fin.isObject()) return pairFail("error");
            if (r.status != 200)
            {
                auto out = pairFail(fin.getProperty("error", "error").toString());
                out.attemptsLeft = (int) fin.getProperty("attempts_left", 0);
                out.newCode = (bool) fin.getProperty("new_code", false);
                return out;
            }
            if (!Pairing::clientCheckReply(code, begin, pc["pc_nonce"].toString(), fin.getProperty("proof", "").toString())) return pairFail("bad_host");
            const auto sec = Pairing::clientSecret(begin, fin.getProperty("secret_enc", "").toString());
            if (sec.isEmpty()) return pairFail("bad_host");
            pairing->savePair(pc["device_id"].toString(), obj({ { "secret", sec }, { "name", pc["device_name"] }, { "app", TapeDeck::APP }, { "role", "host" },
                                                               { "library_id", pc["library_id"] }, { "last_ip", hostIp }, { "port", hostPort },
                                                               { "paired_at", dateTimeString() } }));
            PairResult ok;
            ok.ok = true;
            ok.peerId = pc["device_id"].toString();
            ok.name = pc["device_name"].toString();
            ok.message = "Paired with " + ok.name + ".";
            return ok;
        }

        /** The one tap: finds the paired PC (broadcast, then its last known address) and syncs. */
        SyncResult syncPaired(juce::String peerId = {}, const juce::String& firstMode = {}, const juce::StringArray& targets = { "255.255.255.255" })
        {
            cancelled = false;   // (a CANCEL of the last sync doesn't stop this one finding the PC)
            const auto all = pairing->pairs();
            if (peerId.isEmpty())
                if (auto* o = all.getDynamicObject())
                    for (auto& p : o->getProperties())
                        if (p.value["role"].toString() == "host" && p.value.getProperty("app", TapeDeck::APP).toString() == TapeDeck::APP)
                        { peerId = p.name.toString(); break; }
            const auto pr = pairing->getPair(peerId);
            if (!pr.isObject()) return fail({}, "not_paired");
            std::vector<std::pair<juce::String, int>> candidates;
            for (auto& h : discover(1000, targets)) candidates.push_back({ h.ip, h.port });
            if (pr["last_ip"].toString().isNotEmpty() && (int) pr.getProperty("port", 0) > 0)
                candidates.push_back({ pr["last_ip"].toString(), (int) pr["port"] });
            for (auto& [ip, p] : candidates)
            {
                host = ip;
                port = p;
                auto hello = request("GET", "/hello", {}, {}, false);
                const auto h = hello.error.isEmpty() ? juce::JSON::parse(hello.body.toString()) : juce::var();
                if (h.isObject() && h["device_id"].toString() == peerId)
                    return sync(ip, p, peerId, firstMode);
            }
            return fail({}, "unreachable");
        }

        SyncResult sync(const juce::String& hostIp, int hostPort, const juce::String& peerId, const juce::String& firstMode = {})
        {
            if (busy.exchange(true)) return fail({}, "busy_already");
            cancelled = false;
            auto res = runSync(hostIp, hostPort, peerId, firstMode);
            busy = false;
            return res;
        }

    private:
        juce::File root;
        Pairing* pairing = nullptr;
        juce::String host, secret, deviceId;
        int port = 0;
        int transfers = 0;
        std::atomic<bool> busy { false }, cancelled { false };

        void report(const juce::String& path, juce::int64 bytes, juce::int64 total)
        {
            if (onProgress && path.isNotEmpty()) onProgress(curDone, curTotal, path, bytes, total);
        }
        int curDone = 0, curTotal = 0;

        static PairResult pairFail(const juce::String& code)
        {
            PairResult r;
            r.error = code;
            r.message = messageFor(code);
            return r;
        }

        static SyncResult fail(SyncResult res, const juce::String& code, const juce::String& detail = {})
        {
            res.ok = false;
            res.error = code;
            res.message = messageFor(code, detail);
            return res;
        }

        Response postJsonRaw(const juce::String& target, const juce::var& data, bool isSigned)
        {
            const auto t = juce::JSON::toString(data, true);
            juce::MemoryBlock m(t.toRawUTF8(), t.getNumBytesAsUTF8());
            Body b;
            b.memory = &m;
            juce::StringPairArray h;
            h.set("Content-Type", "application/json");
            return request("POST", target, b, h, isSigned);
        }

        struct JsonReply { juce::String error, detail; juce::var data; };

        static JsonReply statusError(const Response& r)
        {
            const auto d = juce::JSON::parse(r.body.toString());
            const auto why = d.isObject() ? d.getProperty("error", "").toString() : juce::String();
            if (r.status == 401) return { why == "clock" ? "clock" : "auth", {}, {} };
            if (r.status == 503) return { "pc_busy", {}, {} };   // the PC is recording / playing
            return { "error", juce::String(r.status) + " " + why, {} };
        }

        JsonReply getJson(const juce::String& target)
        {
            auto r = request("GET", target);
            if (r.error.isNotEmpty()) return { r.error, r.detail, {} };
            if (r.status != 200) return statusError(r);
            auto d = juce::JSON::parse(r.body.toString());
            if (!d.isObject()) return { "error", "bad reply", {} };
            return { {}, {}, d };
        }

        JsonReply postJson(const juce::String& target, const juce::var& data)
        {
            auto r = postJsonRaw(target, data, true);
            if (r.error.isNotEmpty()) return { r.error, r.detail, {} };
            if (r.status != 200) return statusError(r);
            return { {}, {}, juce::JSON::parse(r.body.toString()) };
        }

        juce::String localSha(const juce::String& rel) const
        {
            const auto f = fileAt(root, rel);
            return f.existsAsFile() ? hashFile(f) : juce::String();
        }

        static juce::String ifSha(const juce::String& sha) { return sha.isEmpty() ? juce::String("-") : sha; }

        /** What one action did: error, sha (the new base value, "" = none), keepOld (re-plan next round). */
        struct Outcome { juce::String error, detail, sha; bool keepOld = false; };
        static Outcome keep() { Outcome o; o.keepOld = true; return o; }
        static Outcome fromResp(const Response& r) { return { r.error, r.detail, {}, false }; }
        static Outcome fromStatus(const Response& r) { const auto e = statusError(r); return { e.error, e.detail, {}, false }; }

        SyncResult runSync(const juce::String& hostIp, int hostPort, const juce::String& peerId, const juce::String& firstMode)
        {
            SyncResult res;
            const auto pr = pairing->getPair(peerId);
            if (!pr.isObject() || pr["secret"].toString().isEmpty()) return fail(res, "not_paired");
            host = hostIp;
            port = hostPort;
            secret = pr["secret"].toString();
            deviceId = pairing->deviceId();
            transfers = 0;
            const auto peerName = pr.getProperty("name", "PC").toString();
            auto r = getJson("/manifest");
            if (r.error.isNotEmpty()) return fail(res, r.error, r.detail);
            auto remote = r.data;
            if (remote["app"].toString() != TapeDeck::APP) return fail(res, "wrong_app");
            if (remote["device_id"].toString() != peerId) return fail(res, "wrong_peer");
            const auto lib = pairing->libraryInfo(root);
            const auto basePath = root.getChildFile(".sync/base-" + peerId + ".json");
            const auto stored = readJson(basePath);
            juce::String mode;
            if (!stored.isObject())
            {
                if (firstMode.isEmpty())
                {
                    res = fail(res, "first_sync");
                    res.defaultMode = TapeDeck::isStarterLibrary(root) ? MODE_TAKE_REMOTE : MODE_COMBINE;
                    return res;
                }
                if (!isFirstMode(firstMode)) return fail(res, "bad_mode");
                mode = firstMode;
                const auto stamp = stampString();
                // the side that is replaced is copied first (COMBINE BOTH: both sides, to be safe)
                if (mode == MODE_TAKE_REMOTE || mode == MODE_COMBINE)
                    backupLibrary(root, "before-first-sync " + stamp);
                if (mode == MODE_GIVE_LOCAL || mode == MODE_COMBINE)
                {
                    auto b = postJson("/backup", juce::var(new juce::DynamicObject()));
                    if (b.error.isNotEmpty()) return fail(res, b.error, b.detail);
                }
                // (TapeDeck has no singleton books to match by kind: no combine_probe_paths / prepare_combine)
            }
            else if (lib["library_id"].toString() != remote["library_id"].toString())
                return fail(res, "different_library");
            ShaMap working = stored.isObject() ? shasFromVar(stored) : ShaMap();
            juce::StringArray writtenHere;   // files this sync wrote locally: a later scan must see them
            bool converged = false;
            for (int rnd = 0; rnd < MAX_ROUNDS; ++rnd)
            {
                if (rnd > 0)
                {
                    r = getJson("/manifest");
                    if (r.error.isNotEmpty()) return fail(res, r.error, r.detail);
                    remote = r.data;
                }
                juce::StringArray unreadable;
                const auto local = build(root, TapeDeck::excludes(), true, &unreadable);
                if (!unreadable.isEmpty()) return fail(res, "unreadable", unreadable[0]);
                // a file we just wrote that the scan can't see would plan as "deleted here" and be
                // deleted on the PC: stop instead (nothing committed, the old base stays)
                for (auto& w : writtenHere)
                    if (local.find(w) == local.end()) return fail(res, "local_write_lost", w);
                const auto remoteFiles = shasFromVar(remote["files"]);
                auto pl = plan(working, shas(local), remoteFiles, rnd == 0 ? mode : MODE_NORMAL);
                if (pl.actions.empty())
                {
                    working = pl.base;
                    converged = true;
                    break;
                }
                auto next = pl.base;
                const auto acts = ordered(pl.actions);
                curTotal = (int) acts.size();
                curDone = 0;
                for (auto& a : acts)
                {
                    if (onProgress) onProgress(curDone, curTotal, a.path, 0, 0);
                    const auto out = doAction(a, peerName, remoteFiles, res);
                    if (out.error.isNotEmpty()) return fail(res, out.error, out.detail);
                    if (out.keepOld)
                    {
                        auto it = working.find(a.path);
                        if (it != working.end()) next[a.path] = it->second;
                        else next.erase(a.path);
                    }
                    else if (out.sha.isEmpty()) next.erase(a.path);
                    else
                    {
                        next[a.path] = out.sha;
                        if (a.op == "download") writtenHere.addIfNotAlreadyThere(a.path);
                    }
                    ++curDone;
                }
                if (onProgress) onProgress(curDone, curTotal, {}, 0, 0);
                working = next;
            }
            if (!converged) return fail(res, "busy");
            auto c = postJson("/commit", obj({ { "base", shaMapToVar(working) }, { "library_id", remote["library_id"] } }));
            if (c.error.isNotEmpty()) return fail(res, c.error, c.detail);
            writeJsonAtomic(basePath, shaMapToVar(working));
            pairing->setLibraryId(root, remote["library_id"].toString());
            storeObjects(working);
            pairing->savePair(peerId, obj({ { "last_sync", dateTimeString() }, { "last_ip", hostIp }, { "port", hostPort } }));
            res.ok = true;
            res.message = "SYNCED: " + juce::String(res.up) + " up, " + juce::String(res.down) + " down";
            res.notice = TapeDeck::conflictNotice(res.conflicts);
            return res;
        }

        /** Conflicts first (their copies are written), index files (book.json) last, so a
            book.json merge sees everything else of the round. */
        static std::vector<Action> ordered(std::vector<Action> acts)
        {
            auto rank = [](const Action& a) { return (a.path.endsWith(".json") ? 2 : 0) + (a.op == "conflict" ? 0 : 1); };
            std::stable_sort(acts.begin(), acts.end(), [&](const Action& x, const Action& y)
            {
                const int rx = rank(x), ry = rank(y);
                return rx != ry ? rx < ry : x.path < y.path;
            });
            return acts;
        }

        Outcome doAction(const Action& a, const juce::String& peerName, const ShaMap& remoteFiles, SyncResult& res)
        {
            const auto& p = a.path;
            if (a.op == "record") return { {}, {}, a.local, false };
            if (a.op == "download")
            {
                if (localSha(p) != a.local) return keep();   // changed here meanwhile: next round decides
                auto d = download(p);
                if (d.error.isNotEmpty() || d.keepOld) return d;
                ++res.down;
                res.changed.add(p);
                return d;
            }
            if (a.op == "upload")
            {
                if (!fileAt(root, p).existsAsFile()) return keep();
                return upload(p, a.remote, res);
            }
            if (a.op == "delete_local")
            {
                if (localSha(p) != a.local) return keep();
                if (!moveToDeleted(root, p)) return { "error", "can't move " + p, {}, false };
                ++res.deleted;
                res.changed.add(p);
                return {};
            }
            if (a.op == "delete_remote")
            {
                juce::StringPairArray h;
                h.set("X-If-Sha256", ifSha(a.remote));
                auto r = request("DELETE", fileTarget(p), {}, h);
                if (r.error.isNotEmpty()) return fromResp(r);
                if (r.status == 409 || r.status == 404) return keep();
                if (r.status != 200) return fromStatus(r);
                ++res.deleted;
                return {};
            }
            if (a.op == "conflict") return conflict(a, peerName, remoteFiles, res);
            return { "error", "unknown action " + a.op, {}, false };
        }

        /** GET the file into "<name>.sync-tmp.<ext>", check its sha, rename it into place. */
        Outcome download(const juce::String& p)
        {
            const auto dest = fileAt(root, p);
            const juce::File tmp(scratchFor(dest));
            auto r = request("GET", fileTarget(p), {}, {}, true, tmp, p);
            if (r.error.isNotEmpty()) { tmp.deleteFile(); return fromResp(r); }
            if (r.status == 404) { tmp.deleteFile(); return keep(); }
            if (r.status != 200 || r.headers.get("x-sha256") != r.sha)
            {
                tmp.deleteFile();
                return r.status != 200 ? fromStatus(r) : Outcome{ "interrupted", {}, {}, false };
            }
            if (!replaceWith(tmp, dest)) { tmp.deleteFile(); return { "error", "can't write " + p, {}, false }; }
            if (afterDownloadForTest) afterDownloadForTest(dest);
            return { {}, {}, r.sha, false };
        }

        /** Streams a local file up (X-Sha256 = its hash now, X-If-Sha256 = what we saw there). */
        Outcome putFile(const juce::String& p, const juce::File& f, const juce::String& expectRemote, juce::String& shaOut)
        {
            shaOut = hashFile(f);
            if (shaOut.isEmpty()) return keep();
            juce::StringPairArray h;
            h.set("X-Sha256", shaOut);
            h.set("X-If-Sha256", ifSha(expectRemote));
            h.set("Content-Type", "application/octet-stream");
            Body b;
            b.file = f;
            b.fileSha = shaOut;
            auto r = request("PUT", fileTarget(p), b, h, true, {}, p);
            if (r.error.isNotEmpty()) return fromResp(r);
            if (r.status == 409) return keep();
            if (r.status == 400 && juce::JSON::parse(r.body.toString())["error"].toString() == "sha_mismatch")
                return keep();   // the file changed while it was sent: next round
            if (r.status != 200) return fromStatus(r);
            return {};
        }

        Outcome upload(const juce::String& p, const juce::String& expectRemote, SyncResult& res)
        {
            juce::String sha;
            auto u = putFile(p, fileAt(root, p), expectRemote, sha);
            if (u.error.isNotEmpty() || u.keepOld) return u;
            ++res.up;
            return { {}, {}, sha, false };
        }

        /** Both sides changed it: book.json merges; anything else keeps ours and saves theirs next
            to it as "<name> (conflict <PeerName> <yyyy-mm-dd>).<ext>" (streamed, never in memory). */
        Outcome conflict(const Action& a, const juce::String& peerName, const ShaMap& remoteFiles, SyncResult& res)
        {
            const auto& p = a.path;
            const auto local = fileAt(root, p);
            if (!local.existsAsFile() || localSha(p) != a.local) return keep();
            const auto copyRel = conflictName(p, peerName, remoteFiles);
            const auto copyFile = fileAt(root, copyRel);
            const juce::File tmp(scratchFor(copyFile));
            auto g = request("GET", fileTarget(p), {}, {}, true, tmp, p);
            if (g.error.isNotEmpty()) { tmp.deleteFile(); return fromResp(g); }
            if (g.status == 404) { tmp.deleteFile(); return keep(); }
            if (g.status != 200 || g.headers.get("x-sha256") != g.sha)
            {
                tmp.deleteFile();
                return g.status != 200 ? fromStatus(g) : Outcome{ "interrupted", {}, {}, false };
            }
            const auto remoteSha = g.sha;
            if (TapeDeck::isMergeable(p))
            {
                juce::MemoryBlock remoteBytes, localBytes, baseBytes;
                tmp.loadFileAsData(remoteBytes);
                tmp.deleteFile();
                local.loadFileAsData(localBytes);
                const auto obj = root.getChildFile(".sync/objects").getChildFile(a.base);
                if (a.base.isNotEmpty() && obj.existsAsFile()) obj.loadFileAsData(baseBytes);
                const auto m = TapeDeck::merge(p, baseBytes, localBytes, remoteBytes);
                if (m.ok)
                {
                    if (m.bytes != localBytes)
                    {
                        if (!writeBytesAtomic(local, m.bytes)) return { "error", "can't write " + p, {}, false };
                        res.changed.add(p);
                    }
                    const auto msha = Crypto::sha256Hex(m.bytes);
                    if (msha != remoteSha)
                    {
                        juce::String sent;
                        auto u = putFile(p, local, remoteSha, sent);
                        if (u.error.isNotEmpty() || u.keepOld) return u;
                        ++res.up;
                    }
                    ++res.merged;
                    return { {}, {}, msha, false };
                }
                if (!writeBytesAtomic(tmp, TapeDeck::conflictCopyBytes(p, remoteBytes))) return { "error", "can't write " + copyRel, {}, false };
            }
            if (!replaceWith(tmp, copyFile)) { tmp.deleteFile(); return { "error", "can't write " + copyRel, {}, false }; }
            res.changed.add(copyRel);
            for (auto& c : TapeDeck::registerConflictCopy(root, copyRel, p)) res.changed.add(c);
            juce::String sent;
            auto up = putFile(p, local, remoteSha, sent);
            if (up.error.isNotEmpty() || up.keepOld) return up;
            ++res.up;
            ++res.conflicts;
            res.conflictPaths.add(p);
            return { {}, {}, sent, false };
        }

        juce::String conflictName(const juce::String& p, const juce::String& peerName, const ShaMap& remoteFiles) const
        {
            const auto dir = p.containsChar('/') ? p.upToLastOccurrenceOf("/", false, false) : juce::String();
            const auto file = p.fromLastOccurrenceOf("/", false, false);
            const int dot = file.lastIndexOfChar('.');
            const auto ext = dot > 0 ? file.substring(dot + 1) : juce::String();
            const auto stem = dot > 0 ? file.substring(0, dot) : file;
            const auto label = stem + " (conflict " + safeLabel(peerName) + " " + dateString() + ")";
            for (int n = 1;; ++n)
            {
                const auto name = n == 1 ? label : label + " " + juce::String(n);
                auto rel = name + (ext.isNotEmpty() ? "." + ext : juce::String());
                if (dir.isNotEmpty()) rel = dir + "/" + rel;
                if (!fileAt(root, rel).exists() && remoteFiles.count(rel) == 0) return rel;
            }
        }

        /** Base content of mergeable files (book.json): .sync/objects/<sha256>, pruned to what some
            base still refers to. */
        void storeObjects(const ShaMap& base)
        {
            const auto dir = root.getChildFile(".sync/objects");
            dir.createDirectory();
            for (auto& [p, sha] : base)
            {
                if (!TapeDeck::isMergeable(p)) continue;
                const auto o = dir.getChildFile(sha);
                if (o.existsAsFile()) continue;
                const auto f = fileAt(root, p);
                if (!f.existsAsFile()) continue;
                juce::MemoryBlock m;
                f.loadFileAsData(m);
                if (Crypto::sha256Hex(m) == sha) writeBytesAtomic(o, m);
            }
            std::set<juce::String> keepShas;
            for (auto& f : root.getChildFile(".sync").findChildFiles(juce::File::findFiles, false, "base-*.json"))
                for (auto& [p, s] : shasFromVar(readJson(f))) keepShas.insert(s);
            for (auto& f : dir.findChildFiles(juce::File::findFiles, false, "*"))
                if (keepShas.count(f.getFileName()) == 0) f.deleteFile();
        }
    };
}
