#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>
#include "sync/SyncHost.h"
#include "sync/SyncClient.h"
#include "sync/SyncConflicts.h"
#include "SyncUI.h"
#include "AllFilesAccess.h"

/**
 * Wi-Fi sync in the app (docs/SYNC.md sections 3.5 and 5) on top of the engine in sync/, with
 * the words and flow of TrainLog's scripts/app_sync.gd. Its role is fixed when it is made:
 *  - PC (host): SETTINGS > SYNC WITH PHONE (settingsSection) shows the pairing code with this PC's
 *    LAN addresses, the paired phones with FORGET and "Keep sync on while TapeDeck is open". The
 *    host listens while a phone is paired and that is on, or while pairing is open. It answers
 *    503 busy while TapeDeck records or plays; before each round (GET /manifest) the open song is
 *    saved; before a PUT/DELETE of a take of the open song, the song lets go of its audio (it is
 *    memory-mapped) and is opened again after the sync. After a sync the library is re-read and
 *    the open song reloads if it changed. If it still has unsaved edits when its file is
 *    replaced, the edits stay (saved over it) and the incoming version becomes a conflict copy.
 *  - Phone (client): SYNC in the library. Not paired yet: the pairing screen (PCs found on the
 *    Wi-Fi, or the PC's address typed in) and the code; the first sync asks which library to
 *    keep. Then one tap syncs, with progress (bytes for audio) and CANCEL, then a toast or a
 *    result sheet (conflicts, or the error in plain words with TRY AGAIN).
 * Never while recording or playing: SYNC is disabled then and the PC refuses with "busy".
 * The pair / device files live in the app data folder (Options::stateDir overrides it for tests)
 * and the keep-sync-on choice in TapeDeck.settings; none of these sync.
 * Every callback from the engine's threads hops to the message thread here.
 */
/** SyncController's network/state overrides (outside the class: Android's clang won't take a
    nested struct with default member initialisers as a default argument). */
struct SyncControllerOptions
{
    juce::File stateDir;                          // {} = <app data>/TapeDeck (sync_pairs.json, sync_device.json)
    juce::String deviceName;                      // {} = "PC" / "Phone"
    juce::String bind;                            // host address ("" = all; tests "127.0.0.1")
    int port = Sync::Host::DEFAULT_PORT;          // tests: 0 = any free port
    int discoveryPort = Sync::DISCOVERY_PORT;     // host: answers here (< 0 = never); client: asks here
    juce::String discoveryBind;
    juce::StringArray discoveryTargets { "255.255.255.255" };
};

class SyncController : public juce::ChangeBroadcaster, private juce::Timer
{
public:
    enum class Role { host, client };

    using Options = SyncControllerOptions;

    struct Hooks
    {
        std::function<bool()> transportBusy;                          // recording or playing (any thread)
        std::function<juce::File()> openSongFile;                     // song.dawproj of the open song ({} = none)
        std::function<bool()> openSongDirty;
        std::function<void()> saveOpenSong;
        std::function<void()> releaseOpenSong;                        // let go of its audio (memory-mapped)
        std::function<void(const juce::File& songFile)> reopenSong;   // open it again (also after release)
        std::function<void(const juce::StringArray& changedPaths)> applyIncoming; // re-read the library, reload the open song
        std::function<void(const juce::String& text, int ms)> flash;
        std::function<void(const juce::String& title, std::unique_ptr<juce::Component>, std::function<void()> onClose)> showPage;
        std::function<void()> closePage;
        std::function<bool()> getKeepOn;
        std::function<void(bool)> setKeepOn;
        std::function<void(const juce::String& bookFolder)> showBook; // result sheet: select that book in the library
        // Phone, Android storage (AllFilesAccess.h): a library file it may not change while All files
        // access is off ({} = none; checked before each sync), whether access is off now (a write
        // failure then says what to do), and the system page that turns it on (SETTINGS).
        std::function<juce::String()> storageProblem;
        std::function<bool()> allFilesMissing;
        std::function<void()> openAllFilesSettings;
    };

    struct Peer { juce::String id, name, lastSync, pairedAt; };

    SyncController(Role r, const juce::File& libraryRoot, Hooks h, Options o = {})
        : role(r), root(libraryRoot), hooks(std::move(h)), opts(std::move(o))
    {
        const auto dir = opts.stateDir;
        pairing = std::make_unique<Sync::Pairing>(dir != juce::File() ? dir.getChildFile("sync_pairs.json") : juce::File(),
                                                  dir != juce::File() ? dir.getChildFile("sync_device.json") : juce::File(),
                                                  opts.deviceName.isNotEmpty() ? opts.deviceName : juce::String(r == Role::client ? "Phone" : "PC"));
        if (role == Role::host)
        {
            host = std::make_unique<Sync::Host>();
            wireHost();
            updateHost();
        }
        else
        {
            client = std::make_unique<Sync::Client>();
            client->setup(root, *pairing);
            client->discoveryPort = opts.discoveryPort;
        }
        startTimer(1000);
    }

    ~SyncController() override
    {
        *alive = false;
        stopTimer();
        if (client) client->cancel();
        if (host) host->stop();
        pool.removeAllJobs(true, 30000);
    }

    Role getRole() const { return role; }
    bool isPhone() const { return role == Role::client; }
    Sync::Pairing& getPairing() { return *pairing; }
    Sync::Host* getHost() { return host.get(); }
    juce::File getRoot() const { return root; }
    juce::String deviceName() { return pairing->deviceName(); }

    /** The library moved (CHANGE... / SWITCH): sync follows it. */
    void setLibraryRoot(const juce::File& newRoot)
    {
        root = newRoot;
        if (client) { client->setup(root, *pairing); return; }
        const bool wasPairing = pairingOpen;
        host->stop();
        wireHost();
        pairingOpen = false;
        updateHost();
        if (wasPairing) openPairing();
    }

    // ---------------------------------------------------------------- pairs and prefs
    /** The other side's pairs: phones on a PC, the PC on a phone (oldest pairing first). */
    std::vector<Peer> peers()
    {
        std::vector<Peer> out;
        const auto want = role == Role::host ? "client" : "host";
        const auto all = pairing->pairs();
        if (auto* o = all.getDynamicObject())
            for (auto& p : o->getProperties())
                if (p.value["role"].toString() == want && p.value.getProperty("app", Sync::TapeDeck::APP).toString() == Sync::TapeDeck::APP)
                    out.push_back({ p.name.toString(), p.value.getProperty("name", "?").toString(), p.value["last_sync"].toString(), p.value["paired_at"].toString() });
        std::sort(out.begin(), out.end(), [](const Peer& a, const Peer& b) { return a.pairedAt < b.pairedAt; });
        return out;
    }

    juce::String peerName()
    {
        const auto ps = peers();
        return ps.empty() ? juce::String(role == Role::client ? "PC" : "your phone") : ps.front().name;
    }

    void forget(const juce::String& peerId)
    {
        pairing->forget(peerId);
        updateHost();
        changed();
        flash("Forgotten. Pair again any time.", 3000);
    }

    bool keepOn() const { return hooks.getKeepOn ? hooks.getKeepOn() : keepOnLocal; }
    void setKeepOn(bool on)
    {
        if (hooks.setKeepOn) hooks.setKeepOn(on); else keepOnLocal = on;
        updateHost();
        changed();
    }

    /** "phone synced 2 min ago" (PC) / "last synced 2 min ago" (phone); "" when nothing is paired. */
    juce::String footerText()
    {
        const auto ps = peers();
        if (ps.empty()) return {};
        juce::String newest;
        for (auto& p : ps) if (p.lastSync > newest) newest = p.lastSync;
        if (role == Role::host) return newest.isNotEmpty() ? "phone synced " + ago(newest) : juce::String("phone paired, not synced yet");
        return newest.isNotEmpty() ? "last synced " + ago(newest) : juce::String("paired, not synced yet");
    }

    /** "just now" / "2 min ago" / "3 h ago" / "yesterday" / "3 Dec" for a local yyyy-mm-ddThh:mm:ss. */
    static juce::String ago(const juce::String& iso, juce::Time now = juce::Time::getCurrentTime())
    {
        if (iso.length() < 19) return {};
        const juce::Time t(iso.substring(0, 4).getIntValue(), iso.substring(5, 7).getIntValue() - 1, iso.substring(8, 10).getIntValue(),
                           iso.substring(11, 13).getIntValue(), iso.substring(14, 16).getIntValue(), iso.substring(17, 19).getIntValue(), 0, true);
        const auto s = (now - t).inSeconds();
        if (s < 60) return "just now";
        if (s < 3600) return juce::String((int) (s / 60)) + " min ago";
        if (s < 86400 && t.formatted("%Y-%m-%d") == now.formatted("%Y-%m-%d")) return juce::String((int) (s / 3600)) + " h ago";
        if (t.formatted("%Y-%m-%d") == (now - juce::RelativeTime::days(1)).formatted("%Y-%m-%d")) return "yesterday";
        return t.formatted("%d %b").trimCharactersAtStart("0");
    }

    // ---------------------------------------------------------------- PC: the host
    bool isPairingOpen() const { return pairingOpen; }
    juce::String code() { return pairing->currentCode(); }
    juce::String hostError() const { return hostErr; }
    bool hostRunning() const { return host != nullptr && host->isRunning(); }

    /** Listens while pairing is open, or while a phone is paired and "keep sync on" is on. */
    void updateHost()
    {
        if (host == nullptr) return;
        const bool want = pairingOpen || (keepOn() && !peers().empty());
        if (want && !host->isRunning())
        {
            host->discoveryPort = opts.discoveryPort;
            host->discoveryBind = opts.discoveryBind;
            hostErr = host->start(opts.port, opts.bind) ? juce::String()
                                                       : "Couldn't start sync on this PC. Is another TapeDeck open?";
        }
        else if (!want && host->isRunning())
            host->stop();
        if (!want) hostErr = {};
    }

    juce::String openPairing()
    {
        pairingOpen = true;
        updateHost();
        if (!host->isRunning())
        {
            pairingOpen = false;
            changed();
            return {};
        }
        const auto c = host->openPairing();
        changed();
        return c;
    }

    void closePairing()
    {
        if (!pairingOpen) return;
        pairingOpen = false;
        if (host) host->closePairing();
        updateHost();
        changed();
    }

    /** This PC's addresses on the local network (to type on the phone), home Wi-Fi (192.168.*) first. */
    static juce::StringArray localAddresses()
    {
        juce::StringArray home, other;
        for (auto& a : juce::IPAddress::getAllAddresses(false))
        {
            const auto s = a.toString();
            const auto parts = juce::StringArray::fromTokens(s, ".", "");
            if (parts.size() != 4 || s.startsWith("127.") || s.startsWith("169.254.")) continue;
            const int b = parts[1].getIntValue();
            if (s.startsWith("192.168.")) home.addIfNotAlreadyThere(s);
            else if (s.startsWith("10.") || (s.startsWith("172.") && b >= 16 && b <= 31)) other.addIfNotAlreadyThere(s);
        }
        home.addArray(other);
        return home;
    }

    /** The PC's port when it isn't the default (the phone then needs "address:port"). */
    juce::String addressSuffix() const
    {
        return host != nullptr && host->isRunning() && host->port() != Sync::Host::DEFAULT_PORT ? ":" + juce::String(host->port()) : juce::String();
    }

    // ---------------------------------------------------------------- phone: SYNC
    bool isSyncing() const { return syncing; }
    bool canSync() const { return !syncing && !(hooks.transportBusy && hooks.transportBusy()); }

    /** The library's SYNC: pair first if there's no PC yet, else sync with it. */
    void syncTap()
    {
        if (role != Role::client || syncing) return;
        if (hooks.transportBusy && hooks.transportBusy())
        {
            flash("Stop the recording or playback first: TapeDeck never syncs while it records or plays.", 4000);
            return;
        }
        if (peers().empty()) { pairPage(); return; }
        runSync({});
    }

    /** Pairing, step 1: the PCs found on this Wi-Fi, or the PC's address typed in. `preset`
        (screenshots) shows those PCs instead of searching. */
    void pairPage(const std::vector<Sync::FoundHost>* preset = nullptr)
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        p->heading("SYNC WITH YOUR PC", "SyncPairTitle");
        p->body("On the PC, open TapeDeck, then SETTINGS > SYNC WITH PHONE > PAIR A PHONE. Keep both on the same Wi-Fi, "
                "tap your PC below and type the code it shows.");
        auto* status = p->note("Looking for TapeDeck on this Wi-Fi...", "SyncPairStatus");
        auto* list = new SyncUI::SyncPage();
        list->setComponentID("SyncHostList");
        list->padding = 0;
        list->top = 0;
        list->paintBackground = false;
        p->nested(list, 4);
        auto* again = p->button("SEARCH AGAIN", "SyncSearch", nullptr);
        p->row({ again }, { 200 }, 0, false, 18);
        p->label("Or type the PC's address");
        auto* addr = p->own(new juce::TextEditor());
        addr->setComponentID("SyncAddress");
        addr->setTextToShowWhenEmpty("e.g. 192.168.1.20", Theme::inkMuted);
        addr->setFont(Pixel::uiFont(Pixel::touchUi ? 16.0f : 14.0f, false));
        addr->setKeyboardType(juce::TextInputTarget::urlKeyboard);
        addr->setIndents(8, Pixel::touchUi ? 12 : 6);
        auto* next = p->button("NEXT", "SyncAddressGo", nullptr);
        p->row({ addr, next }, { 0, 110 });
        p->note("The PC shows its address under the code.");
        juce::Component::SafePointer<SyncUI::SyncPage> sp(p), spList(list);
        juce::Component::SafePointer<SyncUI::WrapText> spStatus(status);
        juce::Component::SafePointer<juce::TextButton> spAgain(again);
        auto manual = [this, addr, status]
        {
            const auto t = addr->getText().trim();
            if (t.isEmpty()) { status->setText("Type the address the PC shows, e.g. 192.168.1.20."); return; }
            const auto ip = t.upToFirstOccurrenceOf(":", false, false).trim();
            const int port = t.containsChar(':') ? t.fromFirstOccurrenceOf(":", false, false).getIntValue() : Sync::Host::DEFAULT_PORT;
            codePage({ ip, ip, {}, port });
        };
        next->onClick = manual;
        addr->onReturnKey = manual;
        auto fill = [this, spList, spStatus, spAgain, sp](const std::vector<Sync::FoundHost>& hosts)
        {
            if (spList == nullptr) return;
            if (spAgain) spAgain->setEnabled(true);
            spList->clear();
            if (spStatus)
                spStatus->setText(hosts.empty() ? "No PC found yet. Is TapeDeck open on it, with PAIR A PHONE showing a code? Same Wi-Fi?"
                                                : "Found " + juce::String((int) hosts.size()) + ":");
            for (size_t i = 0; i < hosts.size(); ++i)
            {
                const auto h = hosts[i];
                auto* b = spList->button(h.name.toUpperCase() + "   -   " + h.ip, "SyncHost" + juce::String((int) i), [this, h] { codePage(h); }, i == 0);
                spList->row({ b }, { 0 });
            }
            spList->resized();
            if (sp) sp->resized();
        };
        auto search = [this, spStatus, spAgain, fill]
        {
            if (spStatus) spStatus->setText("Looking for TapeDeck on this Wi-Fi...");
            if (spAgain) spAgain->setEnabled(false);
            runOnWorker([this, fill]
            {
                auto hosts = client->discover(1500, opts.discoveryTargets);
                onMessage([hosts, fill] { fill(hosts); });
            });
        };
        again->onClick = search;
        show("Sync", std::move(page), [this] { closePage(); });
        if (preset != nullptr) fill(*preset);
        else search();
    }

    /** Pairing, step 2: the 6-digit code shown on the PC. */
    void codePage(const Sync::FoundHost& h)
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        p->heading("TYPE THE CODE", "SyncCodeTitle");
        p->body("The 6-digit code on " + (h.name.isNotEmpty() && h.name != h.ip ? h.name : juce::String("your PC")) + ", in SETTINGS > SYNC WITH PHONE.");
        auto* code = p->own(new juce::TextEditor());
        code->setComponentID("SyncCodeEdit");
        code->setInputRestrictions(7, "0123456789 ");
        code->setJustification(juce::Justification::centred);
        code->setTextToShowWhenEmpty("123456", Theme::inkMuted);
        Pixel::numberField(*code, Pixel::displayFont(24.0f), juce::TextInputTarget::numericKeyboard);
        p->row({ code }, { 260 }, 56);
        auto* err = p->text({}, Pixel::uiFont(Pixel::touchUi ? 14.0f : 13.0f), Theme::recPale, "SyncCodeError");
        codeErr = err;
        auto* back = p->button("BACK", "SyncCodeBack", [this] { pairPage(); });
        auto* go = p->button("PAIR", "SyncCodeGo", nullptr, true);
        p->row({ back, go }, { 120, 140 });
        juce::Component::SafePointer<juce::TextButton> spGo(go);
        juce::Component::SafePointer<SyncUI::WrapText> spErr(err);
        juce::Component::SafePointer<SyncUI::SyncPage> spPage(p);
        auto submit = [this, code, spGo, spErr, spPage, h]
        {
            const auto c = code->getText().removeCharacters(" ").trim();
            if (c.length() != 6 || !c.containsOnly("0123456789")) { spErr->setText("The code has 6 digits."); spPage->resized(); return; }
            spGo->setEnabled(false);
            spErr->setText("Pairing...");
            runOnWorker([this, c, h, spGo, spErr, spPage]
            {
                const auto r = client->pair(h.ip, h.port, c);
                onMessage([this, r, spGo, spErr, spPage]
                {
                    if (spGo == nullptr) return;
                    spGo->setEnabled(true);
                    if (!r.ok)
                    {
                        auto t = r.error == "unreachable" ? Sync::Client::messageFor("unreachable") : r.message;
                        if (r.attemptsLeft > 0) t << " " << r.attemptsLeft << (r.attemptsLeft == 1 ? " try left." : " tries left.");
                        if (r.newCode) t << " The PC made a new code.";
                        spErr->setText(t);
                        if (spPage) spPage->resized();
                        return;
                    }
                    closePage();
                    flash(r.message, 2500);
                    changed();
                    runSync({});
                });
            });
        };
        go->onClick = submit;
        code->onReturnKey = submit;
        show("Sync", std::move(page), [this] { closePage(); });
        if (!Pixel::touchUi) code->grabKeyboardFocus();
    }

    /** The first sync with a PC: which library to keep (asked once per pair). */
    void firstSyncPage(const juce::String& defaultMode)
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        const auto pc = peerName();
        p->heading("FIRST SYNC WITH " + pc.toUpperCase(), "SyncFirstTitle");
        p->body("Choose once how the two libraries start out. After this, SYNC copies only what changed, both ways.");
        struct Option { juce::String mode, id, head, sub; };
        const std::vector<Option> options {
            { Sync::MODE_TAKE_REMOTE, "SyncModeTakeRemote", "USE THE PC'S LIBRARY ON THIS PHONE",
              "This phone gets everything from the PC. What's on the phone now is copied to .backups in its library first." },
            { Sync::MODE_GIVE_LOCAL, "SyncModeGiveLocal", "USE THIS PHONE'S LIBRARY ON THE PC",
              "The PC gets everything from this phone. What's on the PC now is copied to .backups in its library first." },
            { Sync::MODE_COMBINE, "SyncModeCombine", "COMBINE BOTH",
              "Keeps everything from both. Books are joined song by song; a song changed on both is kept twice for you to compare. Both libraries are backed up first." } };
        auto chosen = std::make_shared<juce::String>(defaultMode.isNotEmpty() ? defaultMode : Sync::MODE_TAKE_REMOTE);
        auto cards = std::make_shared<std::vector<std::pair<juce::String, SyncUI::ChoiceCard*>>>();
        auto paint = [chosen, cards] { for (auto& [m, c] : *cards) { c->chosen = m == *chosen; c->repaint(); } };
        for (auto& o : options)
        {
            auto* c = new SyncUI::ChoiceCard(o.head + (o.mode == defaultMode ? "   (SUGGESTED)" : ""), o.sub);
            c->setComponentID(o.id);
            const auto mode = o.mode;
            c->onClick = [chosen, mode, paint] { *chosen = mode; paint(); };
            cards->push_back({ o.mode, c });
            p->card(c);
        }
        paint();
        auto* cancel = p->button("CANCEL", "SyncFirstCancel", [this] { closePage(); });
        auto* go = p->button("SYNC NOW", "SyncFirstGo", [this, chosen] { closePage(); runSync(*chosen); }, true);
        p->gap(6);
        p->row({ cancel, go }, { 120, 160 });
        show("Sync", std::move(page), [this] { closePage(); });
    }

    /** One sync with the paired PC: progress (bytes for audio) with CANCEL, then the result. */
    void runSync(const juce::String& firstMode)
    {
        if (syncing || client == nullptr) return;
        if (hooks.transportBusy && hooks.transportBusy())
        {
            flash("Stop the recording or playback first: TapeDeck never syncs while it records or plays.", 4000);
            return;
        }
        syncing = true;
        cancelRequested = false;
        if (role == Role::client && hooks.storageProblem)
            if (const auto bad = hooks.storageProblem(); bad.isNotEmpty())
            {
                // Without All files access the files made before a reinstall can't be changed:
                // say so before the sync starts instead of failing halfway.
                syncing = false;
                Sync::SyncResult r;
                r.error = "storage_access";
                r.message = AllFiles::syncText;
                r.notes.add(bad);
                lastResult = r;
                changed();
                resultPage(r);
                return;
            }
        if (hooks.openSongDirty && hooks.openSongDirty() && hooks.saveOpenSong) hooks.saveOpenSong();
        {
            const juce::ScopedLock sl(progressLock);
            progress = {};
        }
        progressPage();
        startTimer(100);
        changed();
        client->onProgress = [this](int done, int total, const juce::String& path, juce::int64 bytes, juce::int64 bytesTotal)
        {
            const juce::ScopedLock sl(progressLock);
            progress = { done, total, path, bytes, bytesTotal, true };
        };
        runOnWorker([this, firstMode]
        {
            auto r = client->syncPaired({}, firstMode, opts.discoveryTargets);
            onMessage([this, r]() mutable { syncFinished(r); });
        });
    }

    void cancelSync()
    {
        if (!syncing) return;
        cancelRequested = true;
        client->cancel();
        if (progressLine) progressLine->setText("Stopping...");
    }

    /** A failed sync that is the phone's storage permission (a file it can't write / see / read
        while All files access is off) says what to do instead. */
    static Sync::SyncResult withStorageHint(Sync::SyncResult r, bool allFilesMissing)
    {
        if (r.ok || !allFilesMissing) return r;
        const bool guard = r.error == "local_write_lost" || r.error == "unreadable";
        if (!guard && !(r.error == "error" && r.message.contains("can't write"))) return r;
        r.notes.add(r.error + ": " + r.message);
        r.error = "storage_access";
        r.message = AllFiles::syncText + (guard ? " Nothing was deleted." : "");
        return r;
    }

    /** Test hook: the last result shown. */
    Sync::SyncResult lastResult;

    /** Screenshots (--ui-sync-page=...): the phone screens with made-up content, no network. */
    void showPageForShot(const juce::String& which)
    {
        if (which == "pair")
        {
            const std::vector<Sync::FoundHost> hosts { { "192.168.0.4", "Isaac's PC", "lib", Sync::Host::DEFAULT_PORT },
                                                       { "192.168.0.23", "Studio laptop", "lib2", Sync::Host::DEFAULT_PORT } };
            pairPage(&hosts);
        }
        else if (which == "code" || which == "codewrong")
        {
            codePage({ "192.168.0.4", "Isaac's PC", "lib", Sync::Host::DEFAULT_PORT });
            if (which == "codewrong" && codeErr != nullptr)
            {
                codeErr->setText(Sync::Client::messageFor("wrong_code") + " 4 tries left.");
                if (auto* pg = codeErr->getParentComponent()) pg->resized();
            }
        }
        else if (which == "first") firstSyncPage(Sync::MODE_COMBINE);
        else if (which == "progress")
        {
            progressPage();
            {
                const juce::ScopedLock sl(progressLock);
                progress = { 3, 12, "Night EP/Song 01/audio/take3.wav", (juce::int64) (18.4 * 1048576), (juce::int64) (52.0 * 1048576), true };
            }
            syncing = true;
            updateProgressUi();
            syncing = false;
        }
        else if (which == "result")
        {
            Sync::SyncResult r;
            r.ok = true; r.up = 3; r.down = 5; r.conflicts = 1;
            r.message = "SYNCED: 3 up, 5 down";
            r.notice = Sync::TapeDeck::conflictNotice(1);
            r.conflictPaths.add("Night EP/Song 01/song.dawproj");
            resultPage(r);
        }
        else if (which == "error" || which == "busy")
        {
            Sync::SyncResult r;
            r.error = which == "busy" ? "pc_busy" : "unreachable";
            r.message = Sync::Client::messageFor(r.error);
            resultPage(r);
        }
    }

    // ---------------------------------------------------------------- conflicts (library rows)
    /** The menu words for a song's newest conflict group. */
    Sync::Conflicts::Words conflictWords(const Sync::Conflicts::Group& g)
    {
        return Sync::Conflicts::wordsFor(g, pairing->deviceName(), isPhone(), peers().size() == 1 ? peers().front().name : juce::String());
    }

    /** KEEP MINE (useTheirs false) / USE <PEER>'S VERSION for the newest conflict in a song folder.
        The open song is saved and let go of first if it's this one, and opened again after. */
    juce::String resolve(const juce::File& songFolder, bool useTheirs)
    {
        const auto groups = Sync::Conflicts::scanSong(songFolder);
        if (groups.empty()) return "Nothing to settle here.";
        const auto open = hooks.openSongFile ? hooks.openSongFile() : juce::File();
        const bool isOpen = open != juce::File() && open.isAChildOf(songFolder);
        if (isOpen)
        {
            if (hooks.openSongDirty && hooks.openSongDirty() && hooks.saveOpenSong) hooks.saveOpenSong();
            if (hooks.releaseOpenSong) hooks.releaseOpenSong();
        }
        const auto& g = groups.front();
        const auto words = conflictWords(g);
        const auto err = useTheirs ? Sync::Conflicts::useTheirs(root, g) : Sync::Conflicts::keepMine(root, g);
        if (isOpen && hooks.reopenSong) hooks.reopenSong(open);
        if (err.isNotEmpty()) flash(err, 5000);
        else flash(juce::String(useTheirs ? "Switched to the other version; yours is in .backups."
                                          : "Kept this version; the other one is in .backups.")
                   + " The next sync takes this to the other side.", 5000);
        juce::ignoreUnused(words);
        changed();
        return err;
    }

private:
    Role role;
    juce::File root;
    Hooks hooks;
    Options opts;
    std::unique_ptr<Sync::Pairing> pairing;
    std::unique_ptr<Sync::Host> host;
    std::unique_ptr<Sync::Client> client;
    juce::ThreadPool pool { 1 };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
    bool keepOnLocal = true;
    bool pairingOpen = false;
    juce::String hostErr;
    bool syncing = false;
    std::atomic<bool> cancelRequested { false };

    // PC: paths the phone wrote since the last reload; a song let go of mid-sync
    juce::CriticalSection pendingLock;
    juce::StringArray pendingChanged;
    juce::File songToReopen;
    juce::uint32 lastFileChangeMs = 0;
    bool lastBusy = false;

    struct Progress { int done = 0, total = 0; juce::String path; juce::int64 bytes = 0, bytesTotal = 0; bool started = false; };
    juce::CriticalSection progressLock;
    Progress progress;
    juce::Component::SafePointer<SyncUI::WrapText> progressLine, progressDetail, codeErr;
    juce::Component::SafePointer<SyncUI::ProgressBar> progressBar;

    void changed() { sendChangeMessage(); }
    void flash(const juce::String& t, int ms) { if (hooks.flash) hooks.flash(t, ms); }
    void show(const juce::String& title, std::unique_ptr<juce::Component> c, std::function<void()> onClose)
    {
        if (hooks.showPage) hooks.showPage(title, std::move(c), std::move(onClose));
    }
    void closePage() { if (hooks.closePage) hooks.closePage(); }

    void runOnWorker(std::function<void()> job) { pool.addJob(std::move(job)); }

    /** Runs on the message thread later, unless this controller is gone by then. */
    void onMessage(std::function<void()> fn)
    {
        std::weak_ptr<std::atomic<bool>> w = alive;
        juce::MessageManager::callAsync([w, fn = std::move(fn)]
        {
            if (auto a = w.lock(); a && a->load()) fn();
        });
    }

    /** From an engine thread: run on the message thread and wait (at most timeoutMs). */
    void onMessageAndWait(std::function<void()> fn, int timeoutMs = 5000)
    {
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) { fn(); return; }
        auto done = std::make_shared<juce::WaitableEvent>();
        std::weak_ptr<std::atomic<bool>> w = alive;
        juce::MessageManager::callAsync([w, fn = std::move(fn), done]
        {
            if (auto a = w.lock(); a && a->load()) fn();
            done->signal();
        });
        done->wait(timeoutMs);
    }

    void timerCallback() override
    {
        // the footer's "2 min ago", SYNC's enabled state, the PC's "busy" line
        const bool busy = hooks.transportBusy && hooks.transportBusy();
        if (busy != lastBusy) { lastBusy = busy; changed(); }
        // PC: a sync cut off midway still reloads what landed (2 s after the last file)
        if (role == Role::host)
        {
            bool due = false;
            { const juce::ScopedLock sl(pendingLock); due = (!pendingChanged.isEmpty() || songToReopen != juce::File()) && juce::Time::getMillisecondCounter() - lastFileChangeMs > 2000; }
            if (due) applyHostChanges({});
        }
        if (syncing) updateProgressUi();
    }

    // ---------------------------------------------------------------- PC internals
    void wireHost()
    {
        host->setup(root, *pairing);
        host->isBusy = [this] { return hooks.transportBusy && hooks.transportBusy(); };
        host->onRequestStarted = [this](const juce::String& method, const juce::String& target) { requestStarted(method, target); };
        host->onFilesChanged = [this](const juce::StringArray& paths)
        {
            const juce::ScopedLock sl(pendingLock);
            pendingChanged.addArray(paths);
            pendingChanged.removeDuplicates(false);
            lastFileChangeMs = juce::Time::getMillisecondCounter();
        };
        host->onSynced = [this](const juce::String&, const juce::StringArray& changedPaths, const juce::String& name)
        {
            onMessage([this, changedPaths, name] { applyHostChanges(changedPaths, name, true); });
        };
        host->onPaired = [this](const juce::String&, const juce::String& name)
        {
            onMessage([this, name]
            {
                pairingOpen = false;
                if (!keepOn()) setKeepOn(true);   // on after pairing
                updateHost();
                changed();
                flash("Paired with " + name + ". Tap SYNC on the phone any time TapeDeck is open here.", 6000);
            });
        };
        host->onPairingCodeChanged = [this](const juce::String&) { onMessage([this] { changed(); }); };
    }

    juce::String openSongRel()
    {
        const auto f = hooks.openSongFile ? hooks.openSongFile() : juce::File();
        return f != juce::File() && f.isAChildOf(root) ? f.getRelativePathFrom(root).replaceCharacter('\\', '/') : juce::String();
    }

    /** Worker thread, before a signed request: save the open song before each round; let go of
        its audio before one of its files is replaced or deleted (Windows can't touch mapped files). */
    void requestStarted(const juce::String& method, const juce::String& target)
    {
        if (target.startsWith("/manifest"))
        {
            onMessageAndWait([this] { if (hooks.openSongDirty && hooks.openSongDirty() && hooks.saveOpenSong) hooks.saveOpenSong(); });
            return;
        }
        if ((method == "PUT" || method == "DELETE") && target.startsWith("/file?p="))
        {
            const auto rel = Sync::Http::uriDecode(target.fromFirstOccurrenceOf("?p=", false, false).upToFirstOccurrenceOf("&", false, false));
            onMessageAndWait([this, rel]
            {
                const auto songRel = openSongRel();
                if (songRel.isEmpty()) return;
                const auto songDir = songRel.upToLastOccurrenceOf("/", true, false);   // "Book/Song 01/"
                if (!rel.startsWith(songDir) || rel == songRel) return;                // (song.dawproj itself isn't mapped)
                if (!Sync::fileAt(root, rel).existsAsFile()) return;                   // a new take: nothing to let go of
                const auto f = hooks.openSongFile();
                if (hooks.openSongDirty && hooks.openSongDirty() && hooks.saveOpenSong) hooks.saveOpenSong();
                if (hooks.releaseOpenSong) hooks.releaseOpenSong();
                const juce::ScopedLock sl(pendingLock);
                songToReopen = f;
            });
        }
    }

    /** After a sync (or 2 s after the last file of a cut-off one): re-read, reload, tell. */
    void applyHostChanges(const juce::StringArray& fromCommit, const juce::String& peer = {}, bool committed = false)
    {
        juce::StringArray changedPaths;
        juce::File reopen;
        {
            const juce::ScopedLock sl(pendingLock);
            changedPaths = pendingChanged;
            pendingChanged.clear();
            reopen = songToReopen;
            songToReopen = juce::File();
        }
        changedPaths.addArray(fromCommit);
        changedPaths.removeDuplicates(false);
        // 3.5: the open song still has unsaved edits and a new version of it landed: the edits stay
        // (saved over it), the incoming one is kept beside it as a conflict copy.
        const auto rel = openSongRel();
        int keptEdits = 0;
        if (rel.isNotEmpty() && changedPaths.contains(rel) && hooks.openSongDirty && hooks.openSongDirty())
        {
            const auto incoming = Sync::fileAt(root, rel);
            const auto copy = incoming.getSiblingFile(incoming.getFileNameWithoutExtension() + " (conflict " + Sync::safeLabel(peer.isNotEmpty() ? peer : peerName())
                                                      + " " + Sync::dateString() + ")" + incoming.getFileExtension()).getNonexistentSibling(false);
            if (incoming.copyFileTo(copy))
            {
                changedPaths.add(copy.getRelativePathFrom(root).replaceCharacter('\\', '/'));
                ++keptEdits;
            }
            if (hooks.saveOpenSong) hooks.saveOpenSong();
        }
        if (reopen != juce::File() && hooks.reopenSong) hooks.reopenSong(reopen);
        if (!changedPaths.isEmpty() && hooks.applyIncoming) hooks.applyIncoming(changedPaths);
        int copies = keptEdits;
        for (auto& p : changedPaths)
        {
            juce::String o, pe, d;
            if (Sync::Conflicts::parse(p.fromLastOccurrenceOf("/", false, false), o, pe, d)) ++copies;
        }
        copies = juce::jmin(copies, changedPaths.size());
        if (committed)
        {
            if (copies > 0) flash(Sync::TapeDeck::conflictNotice(copies) + " Look for CONFLICT on the song in the library.", 8000);
            else if (!changedPaths.isEmpty()) flash("Synced with " + (peer.isNotEmpty() ? peer : juce::String("your phone")) + ".", 3000);
        }
        changed();
    }

    // ---------------------------------------------------------------- phone internals
    void progressPage()
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        const auto pc = peerName();
        p->heading("SYNCING WITH " + pc.toUpperCase(), "SyncProgressTitle");
        progressLine = p->body("Looking for " + pc + " on this Wi-Fi...", "SyncProgressLine");
        progressDetail = p->note({}, "SyncProgressDetail");
        auto* bar = p->own(new SyncUI::ProgressBar());
        bar->setComponentID("SyncProgressBar");
        p->row({ bar }, { 0 }, 14, false, 16);
        progressBar = bar;
        auto* cancel = p->button("CANCEL", "SyncCancel", [this] { cancelSync(); });
        p->row({ cancel }, { 140 });
        p->note("Nothing is lost if you cancel: what was copied stays, and the next sync finishes the rest.");
        show("Sync", std::move(page), [this] { cancelSync(); });   // CLOSE / back = cancel
    }

    static juce::String mb(juce::int64 bytes)
    {
        const double m = (double) bytes / (1024.0 * 1024.0);
        return (m < 10.0 ? juce::String(m, 1) : juce::String(juce::roundToInt(m))) + " MB";
    }

    void updateProgressUi()
    {
        Progress pr;
        { const juce::ScopedLock sl(progressLock); pr = progress; }
        if (!pr.started || progressLine == nullptr || cancelRequested) return;
        if (pr.total <= 0) return;
        progressLine->setText(pr.done < pr.total ? "Copying " + juce::String(juce::jmin(pr.done + 1, pr.total)) + " of " + juce::String(pr.total) + "..." : juce::String("Finishing..."));
        const auto name = pr.path.fromLastOccurrenceOf("/", false, false);
        if (progressDetail)
            progressDetail->setText(pr.bytesTotal > 256 * 1024 && pr.done < pr.total ? name + "   " + mb(pr.bytes) + " of " + mb(pr.bytesTotal) : name);
        const double fileFrac = pr.bytesTotal > 0 ? (double) pr.bytes / (double) pr.bytesTotal : 0.0;
        if (progressBar) progressBar->setFraction(((double) pr.done + (pr.done < pr.total ? fileFrac : 0.0)) / (double) juce::jmax(1, pr.total));
    }

    void syncFinished(Sync::SyncResult r)
    {
        syncing = false;
        startTimer(1000);
        client->onProgress = nullptr;
        if (cancelRequested && !r.ok && r.error == "interrupted")
        {
            r.error = "cancelled";
            r.message = "Sync cancelled. Nothing is lost: what was copied stays, and the next sync finishes the rest.";
        }
        r = withStorageHint(r, hooks.allFilesMissing && hooks.allFilesMissing());
        lastResult = r;
        closePage();
        if (!r.changed.isEmpty() && hooks.applyIncoming) hooks.applyIncoming(r.changed);
        changed();
        if (r.error == "first_sync") firstSyncPage(r.defaultMode);
        else if (r.ok && r.notice.isEmpty()) flash(r.message, 3000);
        else resultPage(r);
    }

    /** A sync that needs reading: conflicts (with the songs to look at) or the error in plain words. */
    void resultPage(const Sync::SyncResult& r)
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        p->heading(r.ok ? r.message : (r.error == "cancelled" ? juce::String("SYNC CANCELLED") : juce::String("COULDN'T SYNC")), "SyncResultTitle");
        if (r.ok)
        {
            p->text(r.notice, Pixel::uiFont(Pixel::touchUi ? 14.0f : 13.0f), Theme::goldLight, "SyncNotice");
            p->body("The songs are marked CONFLICT in the library. Tap CONFLICT (or long-press the song) to choose: KEEP MINE or USE "
                    + peerName().toUpperCase() + "'S VERSION. The one you don't keep goes to .backups.");
            juce::StringArray songs;   // "Book/Song 01"
            for (auto& c : r.conflictPaths)
            {
                auto parts = juce::StringArray::fromTokens(c, "/", "");
                if (parts.size() >= 3) songs.addIfNotAlreadyThere(parts[0] + "/" + parts[1]);
            }
            for (int i = 0; i < songs.size(); ++i)
            {
                const auto book = songs[i].upToFirstOccurrenceOf("/", false, false);
                auto* b = p->button("SHOW " + songs[i].replace("/", "  -  ").toUpperCase(), "SyncConflict" + juce::String(i),
                                    [this, book] { closePage(); if (hooks.showBook) hooks.showBook(book); });
                p->row({ b }, { 0 });
            }
        }
        else
            p->body(r.message, "SyncError");
        std::vector<juce::Component*> foot;
        std::vector<int> widths;
        if (!r.ok && r.error == "storage_access")
        {
            foot.push_back(p->button("SETTINGS", "SyncAllFilesSettings", [this] { if (hooks.openAllFilesSettings) hooks.openAllFilesSettings(); }, true));
            widths.push_back(150);
            foot.push_back(p->button("OK", "SyncResultOk", [this] { closePage(); }));
            widths.push_back(110);
            p->gap(6);
            p->row(foot, widths);
            show("Sync", std::move(page), [this] { closePage(); });
            return;
        }
        if (!r.ok && !juce::StringArray({ "not_paired", "auth", "different_library" }).contains(r.error))
        {
            foot.push_back(p->button("TRY AGAIN", "SyncRetry", [this] { closePage(); runSync({}); }));
            widths.push_back(150);
        }
        else if (!r.ok && (r.error == "not_paired" || r.error == "auth"))
        {
            foot.push_back(p->button("PAIR AGAIN", "SyncPairAgain", [this] { pairPage(); }));
            widths.push_back(150);
        }
        foot.push_back(p->button("OK", "SyncResultOk", [this] { closePage(); }, true));
        widths.push_back(110);
        p->gap(6);
        p->row(foot, widths);
        show("Sync", std::move(page), [this] { closePage(); });
    }

    JUCE_DECLARE_NON_COPYABLE(SyncController)
};

/**
 * SETTINGS > SYNC WITH PHONE (PC) / SYNC WITH PC (phone). Rebuilt in place on every change; sizes
 * its own height (SettingsPanel lays it out). Closing Settings ends a pairing that's showing a code.
 */
class SyncSettingsSection : public juce::Component, private juce::ChangeListener
{
public:
    explicit SyncSettingsSection(SyncController& c) : sync(c)
    {
        setComponentID("SyncSection");
        sync.addChangeListener(this);
        page.paintBackground = false;
        page.padding = 16;
        page.top = 0;
        addAndMakeVisible(page);
        rebuild();
    }
    ~SyncSettingsSection() override
    {
        sync.removeChangeListener(this);
        if (!sync.isPhone()) sync.closePairing();   // the code only lasts while Settings is open
    }

    int heightFor(int w) const { return 6 + 22 + 8 + page.heightFor(w); }
    void resized() override
    {
        page.setBounds(0, 36, getWidth(), page.heightFor(getWidth()));
        const int want = heightFor(getWidth());
        if (getHeight() != want) setSize(getWidth(), want);
    }
    void paint(juce::Graphics& g) override
    {
        // the SettingsPanel header style: gold pixel title over an ink rule
        auto r = juce::Rectangle<int>(16, 6, getWidth() - 32, 22);
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(8.0f));
        g.drawText(sync.isPhone() ? "SYNC WITH PC" : "SYNC WITH PHONE", r.withTrimmedBottom(6), juce::Justification::bottomLeft, false);
        g.setColour(Theme::ink);
        g.fillRect(r.getX(), r.getBottom() - Pixel::line, r.getWidth(), Pixel::line);
        g.setColour(Theme::bevelLight(Theme::woodDark));
        g.fillRect(r.getX(), r.getBottom(), r.getWidth(), Pixel::line / 2);
    }

    void rebuild()
    {
        page.clear();
        if (sync.isPhone()) fillPhone(); else fillPc();
        page.resized();
        resized();
        if (auto* p = getParentComponent()) p->resized();
        repaint();
    }

private:
    SyncController& sync;
    SyncUI::SyncPage page;

    void changeListenerCallback(juce::ChangeBroadcaster*) override { rebuild(); }

    void fillPc()
    {
        page.body("Keep this library the same as TapeDeck on your phone, over your own Wi-Fi - no cloud, no account. "
                  "This PC shows up on the phone as \"" + sync.deviceName() + "\".");
        if (sync.isPairingOpen())
        {
            auto* panel = new SyncUI::PaperPanel();
            panel->setComponentID("SyncCodePanel");
            panel->text("PAIRING CODE", Pixel::displayFont(8.0f), Theme::inkMuted, {}, 6);
            const auto c = sync.code();
            panel->text(c.substring(0, 3) + " " + c.substring(3), Pixel::displayFont(24.0f), Theme::ink, "SyncCode", 10);
            const auto ips = SyncController::localAddresses();
            juce::StringArray shown;
            for (auto& ip : ips) shown.add(ip + sync.addressSuffix());
            panel->text("On the phone: tap SYNC in the library, pick " + sync.deviceName() + ", and type this code."
                        + (shown.isEmpty() ? juce::String() : " If the phone doesn't list it, type this PC's address: " + shown.joinIntoString(", ") + ".")
                        + " It works once, and stops when you close Settings.",
                        Pixel::uiFont(Pixel::touchUi ? 14.0f : 12.0f, false), Theme::inkText, "SyncCodeHelp");
            auto* stop = panel->button("STOP PAIRING", "SyncPairCancel", [this] { sync.closePairing(); });
            panel->row({ stop }, { 150 }, 0, true, 4);
            page.nested(panel, 12);
        }
        else
        {
            auto* pair = page.button("PAIR A PHONE", "SyncPairPhone", [this] { sync.openPairing(); }, true);
            pair->setTooltip("Shows a 6-digit code to type on the phone");
            page.row({ pair }, { 170 });
        }
        page.label("Paired phones");
        const auto ps = sync.peers();
        if (ps.empty()) page.note("None yet.", "SyncNoPeers");
        for (size_t i = 0; i < ps.size(); ++i) peerRow(ps[i], (int) i);
        if (!ps.empty())
        {
            auto* t = page.own(new SyncUI::WrapText("KEEP SYNC ON WHILE TAPEDECK IS OPEN", Pixel::uiFont(Pixel::touchUi ? 12.0f : 10.0f), Theme::goldPale));
            t->justification = juce::Justification::centredLeft;
            auto* toggle = page.button(sync.keepOn() ? "ON" : "OFF", "SyncKeepOn", nullptr);
            toggle->setClickingTogglesState(false);
            toggle->setToggleState(sync.keepOn(), juce::dontSendNotification);
            toggle->setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
            toggle->setColour(juce::TextButton::textColourOnId, Theme::ink);
            toggle->onClick = [this] { sync.setKeepOn(!sync.keepOn()); };
            page.row({ t, toggle }, { 0, 90 }, 0, false, 4);
            page.note("On: the phone can sync whenever TapeDeck is open on this PC. Off: only while you're pairing.");
        }
        const bool busy = sync.hostRunning() && sync.getHost() != nullptr && sync.getHost()->isBusy && sync.getHost()->isBusy();
        page.text(sync.hostError().isNotEmpty() ? sync.hostError()
                  : !sync.hostRunning() ? juce::String("Sync is off.")
                  : busy ? juce::String("Sync waits while TapeDeck records or plays: the phone is asked to try again after.")
                         : juce::String("Sync is on: waiting for your phone on this Wi-Fi."),
                  Pixel::uiFont(Pixel::touchUi ? 13.0f : 11.0f, false), sync.hostError().isNotEmpty() ? Theme::recPale : Theme::textOnWood.withAlpha(0.75f), "SyncHostStatus", 8);
       #if JUCE_MAC
        page.note("The first time, macOS may ask to let TapeDeck find devices on your local network or accept incoming connections: allow it, or the phone can't find this Mac.", "SyncFirewallNote");
       #else
        page.note("The first time, Windows may ask to allow TapeDeck on private networks: allow it, or the phone can't find this PC.", "SyncFirewallNote");
       #endif
    }

    void fillPhone()
    {
        const auto ps = sync.peers();
        if (ps.empty())
        {
            page.body("Not paired yet. Tap SYNC in the library to pair this phone with TapeDeck on your PC.", "SyncNotPaired");
            return;
        }
        for (size_t i = 0; i < ps.size(); ++i) peerRow(ps[i], (int) i);
        auto* now = page.button("SYNC NOW", "SyncNow", [this] { sync.syncTap(); }, true);
        now->setEnabled(sync.canSync());
        page.row({ now }, { 160 });
    }

    void peerRow(const SyncController::Peer& p, int i)
    {
        auto* l = page.own(new SyncUI::WrapText(p.name + "   -   " + (p.lastSync.isNotEmpty() ? "synced " + SyncController::ago(p.lastSync) : juce::String("not synced yet")),
                                                Pixel::uiFont(Pixel::touchUi ? 14.0f : 13.0f), Theme::textOnWood));
        l->setComponentID("SyncPeer" + juce::String(i));
        l->justification = juce::Justification::centredLeft;
        auto* f = page.button("FORGET", "SyncForget" + juce::String(i), [this, id = p.id] { sync.forget(id); });
        f->setTooltip("Unpair: " + p.name + " can't sync with this " + (sync.isPhone() ? "phone" : "PC") + " until you pair again (nothing is deleted)");
        page.row({ l, f }, { 0, 110 });
    }
};
