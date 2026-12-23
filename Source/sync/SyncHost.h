#pragma once

#include <juce_core/juce_core.h>
#include <functional>
#include <map>
#include "SyncHttp.h"
#include "SyncManifest.h"
#include "SyncMerge.h"
#include "SyncPairing.h"

/**
 * The PC side of the suite sync (docs/SYNC.md sections 2-3), wire-compatible with TrainLog's
 * scripts/sync/sync_host.gd: a small HTTP/1.1 server on a juce::StreamingSocket listener thread,
 * connections served by a small thread pool, one request per connection (Connection: close).
 * Also answers UDP discovery broadcasts while it runs.
 *
 *   GET    /hello                  {app, device_id, device_name, library_id, pairing}   (no auth)
 *   POST   /pair/start, /pair/finish                      pairing handshake (only while open)
 *   GET    /manifest               {app, library_id, device_id, device_name, files: {path: {sha256, size, mtime}}}
 *   GET    /file?p=<path>          bytes (streamed from disk), X-Sha256
 *   PUT    /file?p=<path>          bytes (streamed to "<path>.sync-tmp"), X-Sha256 (required),
 *                                  X-If-Sha256 (optional: what the client expects here now, "-" = nothing; 409 otherwise)
 *   DELETE /file?p=<path>          X-If-Sha256 as above; the file goes to .backups/sync-deleted <date>/
 *   POST   /commit                 {base: {path: sha256}, library_id} -> .sync/base-<peer>.json
 *   POST   /backup                 copies the library to .backups/before-first-sync <time>/
 * Every request except /hello and /pair/* carries X-Sync-Device, X-Sync-Ts, X-Sync-Nonce and
 * X-Sync-Auth; responses to authenticated requests carry X-Sync-Auth. A signature is accepted once.
 *
 * Usage (UI wiring, later):
 *   Sync::Pairing pairing;                       // %APPDATA%/TapeDeck/sync_*.json
 *   Sync::Host host;  host.setup(libraryRoot, pairing);
 *   host.onSynced = [](auto peer, auto changed, auto name) { MessageManager::callAsync(reload books in changed) };
 *   host.start();                                // 47811 (else any free port); discovery on 47810
 *   host.openPairing() -> "123456"               // show it; onPairingCodeChanged fires on a new code
 *   host.stop();
 * All callbacks arrive on the host's worker threads: hop to the message thread yourself.
 */
namespace Sync
{
    class Host
    {
    public:
        static constexpr int DEFAULT_PORT = 47811;
        static constexpr juce::int64 JSON_BODY_MAX = (juce::int64) 64 << 20;
        static constexpr int IDLE_TIMEOUT_MS = 30000;
        static constexpr int DRAIN_MS = 3000;

        std::function<void(const juce::StringArray& paths)> onFilesChanged;   // after each PUT / DELETE
        std::function<void(const juce::String& peerId, const juce::StringArray& changed, const juce::String& peerName)> onSynced;
        std::function<void(const juce::String& peerId, const juce::String& name)> onPaired;
        std::function<void(const juce::String& code)> onPairingCodeChanged;
        std::function<void(const juce::String& method, const juce::String& target, int status)> onRequest;
        /** TapeDeck is recording or playing: every signed request gets 503 {"error":"busy"} (the
            phone says so in plain words; nothing is changed). Called on worker threads. */
        std::function<bool()> isBusy;
        /** Before a signed request is handled (worker thread; may block briefly), with the request
            target as sent ("/manifest", "/file?p=..."), e.g. to save the open song first so the phone
            sees (and never overwrites) unsaved edits, or to let go of an audio file about to be replaced. */
        std::function<void(const juce::String& method, const juce::String& target)> onRequestStarted;

        /** < 0 = don't answer broadcasts. */
        int discoveryPort = DISCOVERY_PORT;
        juce::String discoveryBind;

        Host() = default;
        ~Host() { stop(); }

        void setup(const juce::File& libraryRoot, Pairing& p)
        {
            root = libraryRoot;
            pairing = &p;
            pairing->onCodeChanged = [this](const juce::String& c) { if (onPairingCodeChanged) onPairingCodeChanged(c); };
            pairing->onPaired = [this](const juce::String& peer, const juce::String& name) { if (onPaired) onPaired(peer, name); };
        }

        /** Listens on `port` (falls back to any free port when taken). bindAddress "" = all interfaces. */
        bool start(int port = DEFAULT_PORT, const juce::String& bindAddress = {})
        {
            stop();
            listener = std::make_unique<juce::StreamingSocket>();
            if (!listener->createListener(port, bindAddress))
            {
                listener = std::make_unique<juce::StreamingSocket>();
                if (port == 0 || !listener->createListener(0, bindAddress)) { listener.reset(); return false; }
            }
            boundPort = listener->getBoundPort();
            const auto info = pairing->libraryInfo(root);
            if (discoveryPort >= 0)
            {
                responder = std::make_unique<Responder>();
                if (!responder->start(TapeDeck::APP, info["device_name"].toString(), boundPort, info["library_id"].toString(),
                                      discoveryPort, discoveryBind))
                    responder.reset();   // discovery port busy: the phone can still use the last known address
            }
            acceptThread = std::make_unique<AcceptThread>(*this);
            acceptThread->startThread();
            return true;
        }

        void stop()
        {
            if (acceptThread) acceptThread->signalThreadShouldExit();
            if (listener) listener->close();
            if (acceptThread) acceptThread->stopThread(3000);
            acceptThread.reset();
            pool.removeAllJobs(true, 10000);
            listener.reset();
            responder.reset();
            if (pairing != nullptr && pairing->isPairingOpen()) pairing->closePairing();
        }

        bool isRunning() const { return listener != nullptr; }
        int port() const { return boundPort; }
        int discoveryBoundPort() const { return responder ? responder->boundPort() : -1; }
        bool discoveryRunning() const { return responder != nullptr; }
        juce::String openPairing() { return pairing->openPairing(); }
        void closePairing() { pairing->closePairing(); }

    private:
        juce::File root;
        Pairing* pairing = nullptr;
        std::unique_ptr<juce::StreamingSocket> listener;
        std::unique_ptr<Responder> responder;
        int boundPort = 0;
        juce::ThreadPool pool { 4 };
        juce::CriticalSection opLock;     // file operations (manifest + hash cache, replace, delete, commit, backup)
        juce::CriticalSection stateLock;  // replay guard + changed paths
        std::map<juce::String, juce::uint32> seenAuth;
        std::map<juce::String, juce::StringArray> changedByPeer;

        struct AcceptThread : juce::Thread
        {
            Host& host;
            explicit AcceptThread(Host& h) : juce::Thread("TapeDeck sync host"), host(h) {}
            void run() override
            {
                while (!threadShouldExit())
                {
                    auto* l = host.listener.get();
                    if (l == nullptr) break;
                    if (l->waitUntilReady(true, 200) != 1) continue;
                    std::unique_ptr<juce::StreamingSocket> s(l->waitForNextConnection());
                    if (s == nullptr || threadShouldExit()) continue;
                    auto* raw = s.release();
                    host.pool.addJob([&h = host, raw] { std::unique_ptr<juce::StreamingSocket> c(raw); h.serve(*c); });
                }
            }
        };
        std::unique_ptr<AcceptThread> acceptThread;

        struct Request
        {
            juce::String method, target, path, ip;
            std::map<juce::String, juce::String> query;
            Http::Head head;
            juce::MemoryBlock body;
            juce::File tmp;          // PUT body on disk
            juce::String peerId, secret, auth;
            bool committed = false;  // a /commit succeeded: onSynced fires after the reply is sent
            juce::StringArray committedChanged;
            juce::String committedName;
        };

        struct Response
        {
            int status = 200;
            juce::StringPairArray headers;
            juce::MemoryBlock body;
            juce::File file;         // streamed instead of body when set
            juce::int64 fileLen = 0;
            juce::String fileSha;
        };

        static bool isAuthRoute(const juce::String& r)
        {
            return r == "GET /manifest" || r == "GET /file" || r == "PUT /file" || r == "DELETE /file" || r == "POST /commit" || r == "POST /backup";
        }
        static bool isOpenRoute(const juce::String& r) { return r == "GET /hello" || r == "POST /pair/start" || r == "POST /pair/finish"; }

        static bool safeId(const juce::String& id) { return id.length() <= 64 && id.containsOnly("0123456789abcdefABCDEF-"); }

        static Response json(int status, const juce::var& v)
        {
            Response r;
            r.status = status;
            r.headers.set("Content-Type", "application/json");
            const auto t = juce::JSON::toString(v, true);
            r.body.append(t.toRawUTF8(), t.getNumBytesAsUTF8());
            return r;
        }

        static Response error(int status, const juce::String& why) { return json(status, obj({ { "error", why } })); }

        void serve(juce::StreamingSocket& s)
        {
            Request rq;
            rq.ip = s.getHostName();
            juce::String headText;
            juce::MemoryBlock rest;
            bool tooLarge = false;
            if (!Http::readHead(s, headText, rest, IDLE_TIMEOUT_MS, tooLarge))
            {
                if (tooLarge) send(s, rq, error(431, "head_too_large"));
                return;
            }
            rq.head = Http::parseHead(headText);
            auto first = juce::StringArray::fromTokens(rq.head.first, " ", "");
            if (first.size() < 3) { send(s, rq, error(400, "bad_request")); return; }
            rq.method = first[0].toUpperCase();
            rq.target = first[1];
            const int q = rq.target.indexOfChar('?');
            rq.path = q < 0 ? rq.target : rq.target.substring(0, q);
            if (q >= 0)
                for (auto& kv : juce::StringArray::fromTokens(rq.target.substring(q + 1), "&", ""))
                {
                    const int e = kv.indexOfChar('=');
                    if (e < 0) rq.query[Http::uriDecode(kv)] = {};
                    else rq.query[Http::uriDecode(kv.substring(0, e))] = Http::uriDecode(kv.substring(e + 1));
                }
            const auto route = rq.method + " " + rq.path;
            if (rq.head.has("transfer-encoding")) { send(s, rq, error(411, "length_required")); return; }
            const auto length = rq.head.get("content-length", "0").getLargeIntValue();
            if (!isAuthRoute(route) && !isOpenRoute(route)) { send(s, rq, error(404, "not_found")); return; }
            if (isAuthRoute(route))
            {
                const auto why = precheck(rq);
                if (why.isNotEmpty()) { send(s, rq, error(401, why)); return; }
            }
            if (route.endsWith(" /file") && !isSafeRel(rq.query["p"], TapeDeck::excludes()))
            {
                send(s, rq, error(400, "bad_path"));
                return;
            }
            // ---- body
            Crypto::Sha256 ctx;
            juce::int64 received = 0;
            std::unique_ptr<juce::FileOutputStream> out;
            if (route == "PUT /file")
            {
                const auto target = fileAt(root, rq.query["p"]);
                target.getParentDirectory().createDirectory();
                rq.tmp = juce::File(target.getFullPathName() + ".sync-tmp");
                rq.tmp.deleteFile();
                out = std::make_unique<juce::FileOutputStream>(rq.tmp);
                if (!out->openedOk()) { out.reset(); rq.tmp = juce::File(); send(s, rq, error(500, "cant_write")); return; }
            }
            else if (length > JSON_BODY_MAX) { send(s, rq, error(413, "too_large")); return; }
            auto feed = [&](const void* d, size_t n) -> bool
            {
                ctx.update(d, n);
                received += (juce::int64) n;
                if (out) return out->write(d, n);
                rq.body.append(d, n);
                return true;
            };
            bool ok = true;
            if (rest.getSize() > 0)
                ok = feed(rest.getData(), (size_t) std::min<juce::int64>((juce::int64) rest.getSize(), length));
            juce::HeapBlock<char> buf((size_t) Http::CHUNK);
            while (ok && received < length)
            {
                const int n = Http::readSome(s, buf.get(), (int) std::min<juce::int64>(Http::CHUNK, length - received), IDLE_TIMEOUT_MS);
                if (n <= 0) { ok = false; break; }
                ok = feed(buf.get(), (size_t) n);
            }
            if (out) { out->flush(); ok = ok && out->getStatus().wasOk(); out.reset(); }
            if (!ok)
            {
                if (rq.tmp != juce::File()) rq.tmp.deleteFile();
                return;   // dropped mid-body: the client sees "interrupted"
            }
            const auto bodySha = Crypto::hex(ctx.finish());
            auto resp = handle(rq, route, bodySha);
            if (rq.tmp != juce::File()) rq.tmp.deleteFile();
            send(s, rq, resp);
        }

        juce::String precheck(Request& rq)
        {
            const auto peer = rq.head.get("x-sync-device");
            if (peer.isEmpty() || !safeId(peer) || !pairing->getPair(peer).isObject()) return "not_paired";
            if (!tsOk(rq.head.get("x-sync-ts"))) return "clock";
            if (rq.head.get("x-sync-auth").isEmpty()) return "no_auth";
            rq.peerId = peer;
            return {};
        }

        Response handle(Request& rq, const juce::String& route, const juce::String& bodySha)
        {
            if (isAuthRoute(route))
            {
                const auto pair = pairing->getPair(rq.peerId);
                const auto claimed = rq.head.get("x-sync-auth");
                const auto expect = requestAuth(pair["secret"].toString(), rq.method, rq.target, bodySha, rq.head.get("x-sync-ts"), rq.head.get("x-sync-nonce"));
                const juce::ScopedLock sl(stateLock);
                const auto now = juce::Time::getMillisecondCounter();
                for (auto it = seenAuth.begin(); it != seenAuth.end();)
                    it = (juce::int32) (it->second - now) < 0 ? seenAuth.erase(it) : std::next(it);
                if (!constEq(expect, claimed)) return error(401, "bad_auth");
                if (seenAuth.count(claimed) > 0) return error(401, "replay");
                seenAuth[claimed] = now + (juce::uint32) ((MAX_SKEW_S * 2 + 10) * 1000);
                rq.secret = pair["secret"].toString();
                rq.auth = claimed;
            }
            if (isAuthRoute(route))
            {
                if (isBusy && isBusy()) return error(503, "busy");
                if (onRequestStarted) onRequestStarted(rq.method, rq.target);
            }
            const auto info = pairing->libraryInfo(root);
            if (route == "GET /hello")
                return json(200, obj({ { "app", TapeDeck::APP }, { "device_id", info["device_id"] }, { "device_name", info["device_name"] },
                                       { "library_id", info["library_id"] }, { "pairing", pairing->isPairingOpen() } }));
            if (route == "POST /pair/start" || route == "POST /pair/finish")
            {
                const auto body = juce::JSON::parse(rq.body.toString());
                if (!body.isObject()) return error(400, "bad_json");
                const auto r = route == "POST /pair/start" ? pairing->hostPairStart(body, TapeDeck::APP, info["library_id"].toString())
                                                           : pairing->hostPairFinish(body, TapeDeck::APP, info["library_id"].toString(), rq.ip);
                return json(r.status, r.body);
            }
            if (route == "GET /manifest")
            {
                Manifest files;
                { const juce::ScopedLock sl(opLock); files = build(root, TapeDeck::excludes()); }
                return json(200, obj({ { "app", TapeDeck::APP }, { "library_id", info["library_id"] }, { "device_id", info["device_id"] },
                                       { "device_name", info["device_name"] }, { "files", manifestToVar(files) } }));
            }
            if (route == "GET /file") return getFile(rq);
            if (route == "PUT /file") return putFile(rq, bodySha);
            if (route == "DELETE /file") return deleteFile(rq);
            if (route == "POST /commit") return commit(rq);
            if (route == "POST /backup")
            {
                const juce::ScopedLock sl(opLock);
                const auto name = "before-first-sync " + stampString();
                backupLibrary(root, name);
                return json(200, obj({ { "path", ".backups/" + name } }));
            }
            return error(404, "not_found");
        }

        juce::String currentSha(const juce::String& rel) const
        {
            const auto f = fileAt(root, rel);
            return f.existsAsFile() ? hashFile(f) : juce::String();
        }

        bool ifOk(const Request& rq, const juce::String& rel) const
        {
            if (!rq.head.has("x-if-sha256")) return true;
            const auto want = rq.head.get("x-if-sha256");
            return currentSha(rel) == (want == "-" ? juce::String() : want);
        }

        Response getFile(const Request& rq)
        {
            const auto rel = rq.query.at("p");
            const auto f = fileAt(root, rel);
            if (!f.existsAsFile()) return error(404, "no_file");
            Response r;
            r.headers.set("Content-Type", "application/octet-stream");
            r.fileSha = hashFile(f);
            r.fileLen = f.getSize();
            r.headers.set("X-Sha256", r.fileSha);
            r.file = f;
            return r;
        }

        Response putFile(Request& rq, const juce::String& bodySha)
        {
            const auto rel = rq.query["p"];
            if (rq.head.get("x-sha256") != bodySha) return error(400, "sha_mismatch");
            const juce::ScopedLock sl(opLock);
            if (!ifOk(rq, rel)) return json(409, obj({ { "error", "changed" }, { "current", currentSha(rel) } }));
            if (!replaceWith(rq.tmp, fileAt(root, rel))) return error(500, "cant_replace");
            rq.tmp = juce::File();
            noteChanged(rq.peerId, rel);
            return json(200, obj({ { "sha256", currentSha(rel) } }));
        }

        Response deleteFile(Request& rq)
        {
            const auto rel = rq.query["p"];
            const juce::ScopedLock sl(opLock);
            if (!ifOk(rq, rel)) return json(409, obj({ { "error", "changed" }, { "current", currentSha(rel) } }));
            if (!moveToDeleted(root, rel)) return error(500, "cant_delete");
            noteChanged(rq.peerId, rel);
            return json(200, juce::var(new juce::DynamicObject()));
        }

        void noteChanged(const juce::String& peer, const juce::String& rel)
        {
            { const juce::ScopedLock sl(stateLock); changedByPeer[peer].addIfNotAlreadyThere(rel); }
            if (onFilesChanged) onFilesChanged(juce::StringArray(rel));
        }

        Response commit(Request& rq)
        {
            const auto body = juce::JSON::parse(rq.body.toString());
            if (!body.isObject() || !body["base"].isObject()) return error(400, "bad_json");
            {
                const juce::ScopedLock sl(opLock);
                // stored sorted, like JSON.stringify(base, "\t", true)
                if (!writeJsonAtomic(root.getChildFile(".sync/base-" + rq.peerId + ".json"), shaMapToVar(shasFromVar(body["base"]))))
                    return error(500, "cant_write");
                if (body["library_id"].toString().isNotEmpty())
                {
                    pairing->setLibraryId(root, body["library_id"].toString());
                    if (responder) responder->setLibraryId(body["library_id"].toString());
                }
            }
            pairing->savePair(rq.peerId, obj({ { "last_sync", dateTimeString() }, { "last_ip", rq.ip } }));
            juce::StringArray changed;
            {
                const juce::ScopedLock sl(stateLock);
                changed = changedByPeer[rq.peerId];
                changedByPeer.erase(rq.peerId);
            }
            changed.sort(false);
            rq.committed = true;
            rq.committedChanged = changed;
            rq.committedName = pairing->getPair(rq.peerId)["name"].toString();
            return json(200, obj({ { "ok", true } }));
        }

        void send(juce::StreamingSocket& s, const Request& rq, const Response& r)
        {
            const auto length = r.file != juce::File() ? r.fileLen : (juce::int64) r.body.getSize();
            const auto sha = r.file != juce::File() ? r.fileSha : Crypto::sha256Hex(r.body);
            juce::String head = "HTTP/1.1 " + juce::String(r.status) + " " + Http::statusText(r.status) + "\r\nContent-Length: "
                              + juce::String(length) + "\r\nConnection: close\r\n";
            for (auto& k : r.headers.getAllKeys()) head += k + ": " + r.headers[k] + "\r\n";
            if (rq.secret.isNotEmpty()) head += "X-Sync-Auth: " + responseAuth(rq.secret, r.status, rq.auth, sha) + "\r\n";
            head += "\r\n";
            if (onRequest) onRequest(rq.method, rq.target, r.status);
            bool ok = Http::writeAll(s, head, IDLE_TIMEOUT_MS);
            if (ok && r.file != juce::File())
            {
                juce::FileInputStream in(r.file);
                juce::HeapBlock<char> buf((size_t) Http::CHUNK);
                juce::int64 sent = 0;
                while (ok && in.openedOk() && sent < length)
                {
                    const int n = in.read(buf.get(), (int) std::min<juce::int64>(Http::CHUNK, length - sent));
                    if (n <= 0) break;
                    ok = Http::writeAll(s, buf.get(), (size_t) n, IDLE_TIMEOUT_MS);
                    sent += n;
                }
            }
            else if (ok && r.body.getSize() > 0)
                ok = Http::writeAll(s, r.body.getData(), r.body.getSize(), IDLE_TIMEOUT_MS);
            if (ok) Http::drain(s, DRAIN_MS);
            s.close();
            if (rq.committed && onSynced) onSynced(rq.peerId, rq.committedChanged, rq.committedName);
        }
    };
}
