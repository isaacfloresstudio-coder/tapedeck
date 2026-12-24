#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <map>
#include "SyncCrypto.h"
#include "SyncManifest.h"

/**
 * Identity, pairing and request signing for the suite sync (docs/SYNC.md section 2), a port of
 * TrainLog's scripts/sync/sync_pairing.gd with the same byte formats:
 *  - This install's device: {device_id, device_name} in `deviceFile` (default
 *    <app data>/TapeDeck/sync_device.json), never in the library.
 *  - The library's identity: <library>/.sync/library.json {library_id, device_id, device_name}.
 *  - Paired peers: `pairsFile` (<app data>/TapeDeck/sync_pairs.json) = {peer_device_id: {secret
 *    (hex), name, app, role ("host" = the PC, seen from the phone; "client" = the phone), library_id,
 *    last_ip, port, paired_at, last_sync}}.
 *  - Handshake:
 *      phone -> POST /pair/start  {app, device_id, device_name, phone_nonce, public_key (SPKI PEM)}
 *      PC    <- {app, device_id, device_name, library_id, pc_nonce}
 *      phone -> POST /pair/finish {device_id, proof = HMAC(code, phone_nonce|pc_nonce|sha256(public_key))}
 *      PC    <- {secret_enc = base64(RSA-PKCS1v1.5(public_key, 32-byte secret)),
 *                proof = HMAC(code, "pc"|pc_nonce|phone_nonce|sha256(public_key)), device_id, device_name, library_id}
 *    5 wrong codes and the PC makes a new code. Pairing closes after one success.
 *  - Every later request: X-Sync-Device, X-Sync-Ts, X-Sync-Nonce,
 *    X-Sync-Auth = HMAC(secret, method|target|body_sha256|ts|nonce); every response to it:
 *    X-Sync-Auth = HMAC(secret, "resp"|status|request_auth|body_sha256). HMAC keys: the code's
 *    UTF-8 bytes / the secret's 32 raw bytes; outputs lower-case hex.
 *  - Discovery: UDP "SUITE-SYNC?<app>" to port 47810; the host answers
 *    "SUITE-SYNC!<app>|<name>|<tcp port>|<library_id>" (Responder / probe below).
 * Thread-safe: the host calls it from its worker threads.
 */
namespace Sync
{
    /** Where this install's own sync files live (never synced): %APPDATA%\TapeDeck on Windows,
        ~/Library/Application Support/TapeDeck on macOS (beside TapeDeck.settings; JUCE's
        userApplicationDataDirectory is bare ~/Library there), the app's storage on Android. */
    inline juce::File appDataFolder()
    {
        const auto base = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        return base.getChildFile("Application Support").getChildFile("TapeDeck");
       #else
        return base.getChildFile("TapeDeck");
       #endif
    }

    constexpr int DISCOVERY_PORT = 47810;
    constexpr int CODE_ATTEMPTS = 5;
    constexpr int MAX_SKEW_S = 300;
    constexpr int RSA_BITS = 2048;

    inline juce::String hmacHexKey(const juce::MemoryBlock& key, const juce::String& msg) { return Crypto::hmacHex(key, msg); }

    inline juce::String proof(const juce::String& code, const juce::String& msg)
    {
        juce::MemoryBlock key(code.toRawUTF8(), code.getNumBytesAsUTF8());
        return Crypto::hmacHex(key, msg);
    }

    inline juce::String requestAuth(const juce::String& secretHex, const juce::String& method, const juce::String& target,
                                    const juce::String& bodySha, const juce::String& ts, const juce::String& nonce = {})
    {
        auto msg = method + "|" + target + "|" + bodySha + "|" + ts;
        if (nonce.isNotEmpty()) msg += "|" + nonce;
        return Crypto::hmacHex(Crypto::unhex(secretHex), msg);
    }

    inline juce::String responseAuth(const juce::String& secretHex, int status, const juce::String& reqAuth, const juce::String& bodySha)
    {
        return Crypto::hmacHex(Crypto::unhex(secretHex), "resp|" + juce::String(status) + "|" + reqAuth + "|" + bodySha);
    }

    inline bool tsOk(const juce::String& ts, juce::int64 now = -1)
    {
        if (ts.isEmpty() || !ts.containsOnly("-0123456789")) return false;
        if (now < 0) now = nowSeconds();
        return std::abs(ts.getLargeIntValue() - now) <= MAX_SKEW_S;
    }

    inline bool constEq(const juce::String& a, const juce::String& b)
    {
        if (a.length() != b.length() || a.isEmpty()) return false;
        int diff = 0;
        for (int i = 0; i < a.length(); ++i) diff |= (int) (a[i] ^ b[i]);
        return diff == 0;
    }

    /** A peer name that is safe inside a file name ("PC", "Isaac's laptop"). */
    inline juce::String safeLabel(const juce::String& name)
    {
        juce::String out;
        for (auto ch : name.trim())
            out += (juce::String("<>:\"/\\|?*()").containsChar(ch) || ch < 32) ? juce::String("-") : juce::String::charToString(ch);
        out = out.trim().substring(0, 32);
        return out.isNotEmpty() ? out : juce::String("peer");
    }

    inline juce::String newCode()
    {
        const auto b = Crypto::randomBytes(4);
        auto* p = static_cast<const uint8_t*>(b.getData());
        const uint32_t v = ((uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]) % 1000000u;
        return juce::String((int) v).paddedLeft('0', 6);
    }

    inline juce::String newUuid()
    {
        auto b = Crypto::randomBytes(16);
        auto* p = static_cast<uint8_t*>(b.getData());
        p[6] = (uint8_t) ((p[6] & 0x0f) | 0x40);
        p[8] = (uint8_t) ((p[8] & 0x3f) | 0x80);
        const auto h = Crypto::hex(p, 16);
        return h.substring(0, 8) + "-" + h.substring(8, 12) + "-" + h.substring(12, 16) + "-" + h.substring(16, 20) + "-" + h.substring(20, 32);
    }

    inline juce::String dateTimeString() { return juce::Time::getCurrentTime().formatted("%Y-%m-%dT%H:%M:%S"); }

    /** A status + JSON reply (host side of the handshake). */
    struct Reply
    {
        int status = 200;
        juce::var body;
    };

    inline juce::var obj(std::initializer_list<std::pair<const char*, juce::var>> kv)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [k, v] : kv) o->setProperty(k, v);
        return juce::var(o);
    }

    /** Phone side, step 1 of pairing. */
    struct ClientBegin
    {
        juce::String phoneNonce, publicKey;
        Crypto::RsaPrivateKey key;
    };

    class Pairing
    {
    public:
        std::function<void(const juce::String& code)> onCodeChanged;
        std::function<void(const juce::String& peerId, const juce::String& name)> onPaired;

        /** Defaults: <user app data>/TapeDeck/sync_pairs.json and sync_device.json; name "PC" / "Phone". */
        explicit Pairing(juce::File pairs = {}, juce::File deviceFile = {}, juce::String defaultName = {})
            : pairsFile(pairs), devFile(deviceFile), defaultDeviceName(defaultName)
        {
            const auto dir = appDataFolder();
            if (pairsFile == juce::File()) pairsFile = dir.getChildFile("sync_pairs.json");
            if (devFile == juce::File()) devFile = dir.getChildFile("sync_device.json");
            if (defaultDeviceName.isEmpty())
               #if JUCE_ANDROID || JUCE_IOS
                defaultDeviceName = "Phone";
               #else
                defaultDeviceName = "PC";
               #endif
        }

        // ------------------------------------------------------------ identity
        /** This install's {device_id, device_name}; created on first use. */
        juce::var device()
        {
            const juce::ScopedLock sl(lock);
            auto d = readJson(devFile);
            if (d.isObject() && d["device_id"].toString().isNotEmpty()) return d;
            d = obj({ { "device_id", newUuid() }, { "device_name", defaultDeviceName } });
            writeJsonAtomic(devFile, d);
            return d;
        }

        juce::String deviceId() { return device()["device_id"].toString(); }
        juce::String deviceName() { return device()["device_name"].toString(); }

        void setDeviceName(const juce::String& name)
        {
            const juce::ScopedLock sl(lock);
            auto d = device();
            d.getDynamicObject()->setProperty("device_name", name);
            writeJsonAtomic(devFile, d);
        }

        /** <library>/.sync/library.json, created on first use (library_id = a new uuid). */
        juce::var libraryInfo(const juce::File& root)
        {
            const juce::ScopedLock sl(lock);
            const auto path = root.getChildFile(".sync/library.json");
            const auto dev = device();
            auto d = readJson(path);
            if (!d.isObject() || d["library_id"].toString().isEmpty())
                d = obj({ { "library_id", newUuid() } });
            if (d["device_id"].toString() != dev["device_id"].toString() || d["device_name"].toString() != dev["device_name"].toString())
            {
                d.getDynamicObject()->setProperty("device_id", dev["device_id"]);
                d.getDynamicObject()->setProperty("device_name", dev["device_name"]);
                writeJsonAtomic(path, d);
            }
            else if (!path.existsAsFile())
                writeJsonAtomic(path, d);
            return d;
        }

        void setLibraryId(const juce::File& root, const juce::String& libraryId)
        {
            const juce::ScopedLock sl(lock);
            auto d = libraryInfo(root);
            if (d["library_id"].toString() != libraryId)
            {
                d.getDynamicObject()->setProperty("library_id", libraryId);
                writeJsonAtomic(root.getChildFile(".sync/library.json"), d);
            }
        }

        // ------------------------------------------------------------ paired peers
        juce::var pairs()
        {
            const juce::ScopedLock sl(lock);
            auto d = readJson(pairsFile);
            return d.isObject() ? d : juce::var(new juce::DynamicObject());
        }

        juce::var getPair(const juce::String& peerId)
        {
            if (peerId.isEmpty()) return {};
            const auto p = Merge_getKey(pairs(), peerId);
            return p.isObject() ? p : juce::var();
        }

        void savePair(const juce::String& peerId, const juce::var& info)
        {
            const juce::ScopedLock sl(lock);
            auto all = pairs();
            auto cur = Merge_getKey(all, peerId);
            if (!cur.isObject()) cur = juce::var(new juce::DynamicObject());
            if (auto* o = info.getDynamicObject())
                for (auto& p : o->getProperties()) cur.getDynamicObject()->setProperty(p.name, p.value);
            all.getDynamicObject()->setProperty(peerId, cur);
            writeJsonAtomic(pairsFile, all);
        }

        void forget(const juce::String& peerId)
        {
            const juce::ScopedLock sl(lock);
            auto all = pairs();
            if (all.getDynamicObject()->hasProperty(peerId))
            {
                all.getDynamicObject()->removeProperty(peerId);
                writeJsonAtomic(pairsFile, all);
            }
        }

        // ------------------------------------------------------------ pairing code (host)
        juce::String openPairing()
        {
            juce::String c;
            {
                const juce::ScopedLock sl(lock);
                code = newCode();
                attemptsLeft = CODE_ATTEMPTS;
                pending.clear();
                c = code;
            }
            if (onCodeChanged) onCodeChanged(c);
            return c;
        }

        void closePairing()
        {
            const juce::ScopedLock sl(lock);
            code = {};
            attemptsLeft = 0;
            pending.clear();
        }

        bool isPairingOpen() { const juce::ScopedLock sl(lock); return code.isNotEmpty(); }
        juce::String currentCode() { const juce::ScopedLock sl(lock); return code; }
        /** Test hook: a known code. */
        void setCodeForTest(const juce::String& c) { const juce::ScopedLock sl(lock); code = c; attemptsLeft = CODE_ATTEMPTS; pending.clear(); }

        Reply hostPairStart(const juce::var& body, const juce::String& app, const juce::String& libraryId)
        {
            const juce::ScopedLock sl(lock);
            if (code.isEmpty()) return { 403, obj({ { "error", "pairing_closed" } }) };
            if (body["app"].toString() != app) return { 409, obj({ { "error", "wrong_app" }, { "app", app } }) };
            const auto peer = body["device_id"].toString();
            const auto pub = body["public_key"].toString();
            if (peer.isEmpty() || pub.isEmpty() || body["phone_nonce"].toString().length() < 16)
                return { 400, obj({ { "error", "bad_request" } }) };
            const auto pcNonce = Crypto::randomHex(16);
            pending[peer] = { body["phone_nonce"].toString(), pcNonce, pub, body.getProperty("device_name", "Phone").toString() };
            const auto me = device();
            return { 200, obj({ { "app", app }, { "device_id", me["device_id"] }, { "device_name", me["device_name"] },
                                { "library_id", libraryId }, { "pc_nonce", pcNonce } }) };
        }

        Reply hostPairFinish(const juce::var& body, const juce::String& app, const juce::String& libraryId, const juce::String& peerIp = {})
        {
            juce::String newCodeMade, pairedPeer, pairedName;
            Reply out;
            {
                const juce::ScopedLock sl(lock);
                if (code.isEmpty()) return { 403, obj({ { "error", "pairing_closed" } }) };
                const auto peer = body["device_id"].toString();
                auto it = pending.find(peer);
                if (it == pending.end()) return { 400, obj({ { "error", "no_start" } }) };
                const auto p = it->second;
                const auto expect = proof(code, p.phoneNonce + "|" + p.pcNonce + "|" + Crypto::sha256Text(p.publicKey));
                if (!constEq(expect, body["proof"].toString()))
                {
                    --attemptsLeft;
                    pending.erase(peer);
                    if (attemptsLeft <= 0)
                    {
                        code = newCode();   // 5 wrong codes: a new code
                        attemptsLeft = CODE_ATTEMPTS;
                        pending.clear();
                        newCodeMade = code;
                        out = { 403, obj({ { "error", "wrong_code" }, { "attempts_left", 0 }, { "new_code", true } }) };
                    }
                    else
                        out = { 403, obj({ { "error", "wrong_code" }, { "attempts_left", attemptsLeft } }) };
                }
                else
                {
                    Crypto::RsaPublicKey key;
                    if (!Crypto::publicKeyFromPem(p.publicKey, key)) return { 400, obj({ { "error", "bad_key" } }) };
                    const auto secret = Crypto::randomBytes(32);
                    const auto enc = Crypto::rsaEncrypt(key, secret.getData(), secret.getSize());
                    if (enc.isEmpty()) return { 500, obj({ { "error", "encrypt_failed" } }) };
                    savePair(peer, obj({ { "secret", Crypto::hex(secret.getData(), 32) }, { "name", p.name }, { "app", app }, { "role", "client" },
                                         { "last_ip", peerIp }, { "paired_at", dateTimeString() } }));
                    const auto reply = proof(code, "pc|" + p.pcNonce + "|" + p.phoneNonce + "|" + Crypto::sha256Text(p.publicKey));
                    const auto me = device();
                    code = {};
                    attemptsLeft = 0;
                    pending.clear();
                    pairedPeer = peer;
                    pairedName = p.name;
                    out = { 200, obj({ { "secret_enc", juce::Base64::toBase64(enc.getData(), enc.getSize()) }, { "proof", reply },
                                       { "device_id", me["device_id"] }, { "device_name", me["device_name"] }, { "library_id", libraryId } }) };
                }
            }
            if (newCodeMade.isNotEmpty() && onCodeChanged) onCodeChanged(newCodeMade);
            if (pairedPeer.isNotEmpty() && onPaired) onPaired(pairedPeer, pairedName);
            return out;
        }

        // ------------------------------------------------------------ phone side
        /** Generates the RSA-2048 key (well under a second in Release; run it off the message thread). */
        static ClientBegin clientBegin()
        {
            ClientBegin b;
            b.key = Crypto::generateRsa(RSA_BITS);
            b.publicKey = Crypto::publicKeyToPem(b.key.pub);
            b.phoneNonce = Crypto::randomHex(16);
            return b;
        }

        static juce::String clientProof(const juce::String& codeText, const ClientBegin& b, const juce::String& pcNonce)
        {
            return proof(codeText, b.phoneNonce + "|" + pcNonce + "|" + Crypto::sha256Text(b.publicKey));
        }

        static bool clientCheckReply(const juce::String& codeText, const ClientBegin& b, const juce::String& pcNonce, const juce::String& replyProof)
        {
            return constEq(proof(codeText, "pc|" + pcNonce + "|" + b.phoneNonce + "|" + Crypto::sha256Text(b.publicKey)), replyProof);
        }

        /** The 32-byte secret as hex, "" when it doesn't decrypt. */
        static juce::String clientSecret(const ClientBegin& b, const juce::String& secretEncB64)
        {
            juce::MemoryOutputStream raw;
            if (!juce::Base64::convertFromBase64(raw, secretEncB64)) return {};
            const auto dec = Crypto::rsaDecrypt(b.key, raw.getMemoryBlock());
            return dec.getSize() == 32 ? Crypto::hex(dec.getData(), 32) : juce::String();
        }

        juce::File pairsFile, devFile;

    private:
        struct Pending { juce::String phoneNonce, pcNonce, publicKey, name; };
        juce::String defaultDeviceName;
        juce::CriticalSection lock;
        juce::String code;
        int attemptsLeft = 0;
        std::map<juce::String, Pending> pending;

        static juce::var Merge_getKey(const juce::var& o, const juce::String& k)
        {
            if (auto* d = o.getDynamicObject())
                if (d->hasProperty(k)) return d->getProperty(k);
            return {};
        }
    };

    // ---------------------------------------------------------------- discovery

    /** PC side: answers "SUITE-SYNC?<app>" broadcasts on its own thread. */
    class Responder : private juce::Thread
    {
    public:
        Responder() : juce::Thread("TapeDeck sync discovery") {}
        ~Responder() override { stop(); }

        /** bindAddress "" = all interfaces. Returns false when the port is busy. */
        bool start(const juce::String& appName, const juce::String& hostName, int tcpPort, const juce::String& libraryId,
                   int port = DISCOVERY_PORT, const juce::String& bindAddress = {})
        {
            stop();
            app = appName; name = hostName; tcp = tcpPort; lib = libraryId;
            socket = std::make_unique<juce::DatagramSocket>(true);
            const bool ok = bindAddress.isEmpty() ? socket->bindToPort(port) : socket->bindToPort(port, bindAddress);
            if (!ok) { socket.reset(); return false; }
            startThread();
            return true;
        }

        void stop()
        {
            signalThreadShouldExit();
            if (socket) socket->shutdown();
            stopThread(2000);
            socket.reset();
        }

        int boundPort() const { return socket ? socket->getBoundPort() : -1; }
        void setLibraryId(const juce::String& id) { const juce::ScopedLock sl(lock); lib = id; }

    private:
        std::unique_ptr<juce::DatagramSocket> socket;
        juce::String app, name, lib;
        int tcp = 0;
        juce::CriticalSection lock;

        void run() override
        {
            char buf[512];
            while (!threadShouldExit() && socket)
            {
                if (socket->waitUntilReady(true, 200) != 1) continue;
                juce::String ip;
                int port = 0;
                const int n = socket->read(buf, (int) sizeof(buf) - 1, false, ip, port);
                if (n <= 0) continue;
                const auto pkt = juce::String::fromUTF8(buf, n);
                if (pkt == "SUITE-SYNC?" + app && ip.isNotEmpty())
                {
                    juce::String l;
                    { const juce::ScopedLock sl(lock); l = lib; }
                    const auto answer = "SUITE-SYNC!" + app + "|" + name.replace("|", "/") + "|" + juce::String(tcp) + "|" + l;
                    socket->write(ip, port, answer.toRawUTF8(), (int) answer.getNumBytesAsUTF8());
                }
            }
        }
    };

    struct FoundHost
    {
        juce::String ip, name, libraryId;
        int port = 0;
    };

    /** Phone side: sends "SUITE-SYNC?<app>" to `targets` and collects answers for timeoutMs. */
    inline std::vector<FoundHost> probe(const juce::String& app, int timeoutMs, const juce::StringArray& targets = { "255.255.255.255" },
                                        int port = DISCOVERY_PORT)
    {
        std::vector<FoundHost> hosts;
        juce::DatagramSocket s(true);
        if (!s.bindToPort(0)) return hosts;
        const auto q = "SUITE-SYNC?" + app;
        for (auto& t : targets) s.write(t, port, q.toRawUTF8(), (int) q.getNumBytesAsUTF8());
        const auto t0 = juce::Time::getMillisecondCounter();
        char buf[512];
        while ((int) (juce::Time::getMillisecondCounter() - t0) < timeoutMs)
        {
            if (s.waitUntilReady(true, 50) != 1) continue;
            juce::String ip;
            int p = 0;
            const int n = s.read(buf, (int) sizeof(buf) - 1, false, ip, p);
            if (n <= 0) continue;
            const auto pkt = juce::String::fromUTF8(buf, n);
            if (!pkt.startsWith("SUITE-SYNC!" + app + "|")) continue;
            auto f = juce::StringArray::fromTokens(pkt.substring(11), "|", "");
            if (f.size() < 4 || !f[2].containsOnly("0123456789") || f[2].isEmpty()) continue;
            bool dup = false;
            for (auto& h : hosts) dup = dup || (h.ip == ip && h.port == f[2].getIntValue());
            if (!dup) hosts.push_back({ ip, f[1], f[3], f[2].getIntValue() });
        }
        return hosts;
    }
}
