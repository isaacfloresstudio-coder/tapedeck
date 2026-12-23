#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <atomic>
#include "SyncController.h"
#include "LibraryComponent.h"
#include "AllFilesAccess.h"
#include "sync/SyncSelfTest.h"

/**
 * --ui-sync-ui-selftest=<dir>: the sync screens' logic end to end, in this process: a PC
 * SyncController (host on 127.0.0.1, discovery on 127.0.0.1) and a phone SyncController (client)
 * with two temp libraries and temp pair files, driven through the same buttons a person taps
 * (found by component ID, clicked with triggerClick on the message thread):
 *   PC: PAIR A PHONE shows the code; phone: SYNC -> found PCs -> code (wrong, then right) ->
 *   first-sync choice (suggested one marked) -> progress -> SYNCED; keep-sync-on after pairing;
 *   SYNC disabled while the phone plays; the PC answers busy while it records (TRY AGAIN works);
 *   the PC's unsaved open song is saved first and kept as the conflict copy; CONFLICT markers
 *   and KEEP MINE / USE <PEER>'S VERSION on the library rows (both sides), resolved files go to
 *   .backups and the next sync carries the choice over; a take of the PC's open song is let go
 *   of before it's replaced and reopened after; CANCEL mid-transfer; FORGET stops the host.
 *   Android All files access (AllFilesAccess.h, faked): the ALL FILES ACCESS sheet's logic (when it
 *   shows, ALLOW / NOT NOW / CLOSE, a rescan when access arrives), the Settings line, and a phone
 *   sync that stops with the plain message + SETTINGS when a library file can't be changed.
 * Writes <dir>/ui_result.txt, PNGs of every screen to <dir>/shots, prints PASS/FAIL, quits.
 */
namespace SyncUiSelfTest
{
    using Sync::SelfTest::Report;

    /** Runs fn on the message thread and waits for it (the test runs on its own thread). */
    inline void onMsg(std::function<void()> fn)
    {
        auto done = std::make_shared<juce::WaitableEvent>();
        juce::MessageManager::callAsync([fn, done] { fn(); done->signal(); });
        done->wait(-1);
    }

    inline bool waitFor(std::function<bool()> cond, int timeoutMs = 15000)
    {
        const auto t0 = juce::Time::getMillisecondCounter();
        for (;;)
        {
            bool ok = false;
            onMsg([&] { ok = cond(); });
            if (ok) return true;
            if ((int) (juce::Time::getMillisecondCounter() - t0) > timeoutMs) return false;
            juce::Thread::sleep(40);
        }
    }

    /** The phone's sheet: what SyncController asked to show. */
    struct PageHost
    {
        juce::String title;
        std::unique_ptr<juce::Component> page;
        std::vector<std::unique_ptr<juce::Component>> retired;
        std::function<void()> onClose;
        int shown = 0;
        int width = Pixel::touchUi ? 760 : 560;

        juce::Component* find(const juce::String& id) const { return SyncUI::findById(page.get(), id); }
        juce::String text(const juce::String& id) const
        {
            if (auto* w = dynamic_cast<SyncUI::WrapText*>(find(id))) return w->text;
            if (auto* b = dynamic_cast<juce::Button*>(find(id))) return b->getButtonText();
            if (auto* e = dynamic_cast<juce::TextEditor*>(find(id))) return e->getText();
            return {};
        }
        bool click(const juce::String& id) const
        {
            if (auto* b = dynamic_cast<juce::Button*>(find(id))) { b->triggerClick(); return true; }
            return false;
        }
        void retire()
        {
            if (page != nullptr) retired.push_back(std::move(page));
            juce::MessageManager::callAsync([this] { retired.clear(); });
        }
    };

    inline void snapshot(juce::Component* c, const juce::File& png, int width, int height = -1)
    {
        if (c == nullptr) return;
        c->setSize(width, height > 0 ? height : juce::jmax(40, c->getHeight()));
        c->resized();
        if (height <= 0 && c->getHeight() < 40) c->setSize(width, 40);
        juce::Image image(juce::Image::ARGB, c->getWidth(), c->getHeight(), true);
        {
            juce::Graphics g(image);
            g.fillAll(Theme::woodDark);
            c->paintEntireComponent(g, true);
        }
        png.getParentDirectory().createDirectory();
        png.deleteFile();
        if (auto out = png.createOutputStream())
            juce::PNGImageFormat().writeImageToStream(image, *out);
    }

    inline juce::StringArray menuTexts(const juce::PopupMenu& menu)
    {
        juce::StringArray out;
        for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            out.add(it.getItem().text);
        return out;
    }

    inline juce::String fileText(const juce::File& f) { return f.loadFileAsString(); }

    inline int copiesIn(const juce::File& songFolder) { return Sync::Conflicts::countInSong(songFolder); }

    inline void run(const juce::File& dir)
    {
        Report rep;
        using namespace Sync::SelfTest;
        const auto base = dir.getChildFile("ui");
        base.deleteRecursively();
        const auto shots = dir.getChildFile("shots");
        const auto pcRoot = base.getChildFile("PC/TapeDeck Library"), phRoot = base.getChildFile("Phone/TapeDeck Library");
        pcRoot.createDirectory();
        phRoot.createDirectory();

        // the real pair file must never be touched
        const auto realPairs = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("TapeDeck/sync_pairs.json");
        const auto realPairsTime = realPairs.getLastModificationTime();
        const bool realPairsExisted = realPairs.existsAsFile();

        auto ep = makeBook(pcRoot, "Night EP", Library::Kind::ep, "book-ep", 2);
        writeSong(ep.songFolder(0), "pc v1");
        writeWav(ep.songAudio(0).getChildFile("take1.wav"), 200000, 1);
        auto single = makeBook(pcRoot, "First Light", Library::Kind::single, "book-single", 1);
        writeSong(single.songFolder(0), "pc single");
        auto idea = makeBook(phRoot, "Phone Ideas", Library::Kind::single, "book-phone", 1);
        writeSong(idea.songFolder(0), "phone idea");
        writeWav(idea.songAudio(0).getChildFile("take1.wav"), 50000, 2);

        std::unique_ptr<SyncController> pc, phone;
        std::unique_ptr<SyncSettingsSection> pcSection;
        std::unique_ptr<LibraryComponent> lib;
        PageHost host;
        juce::StringArray phFlashes, pcFlashes, pcApplied;
        std::atomic<bool> pcBusy { false }, phBusy { false };
        bool phAllFilesMissing = false, phScanStorage = true;
        int phAllFilesOpens = 0;
        juce::File pcOpen;
        bool pcDirty = false;
        int pcSaves = 0, pcReleases = 0, pcReopens = 0, pcApplyCount = 0;

        // ---------------------------------------------------------------- the PC
        onMsg([&]
        {
            SyncController::Hooks h;
            h.transportBusy = [&pcBusy] { return pcBusy.load(); };
            h.openSongFile = [&] { return pcOpen; };
            h.openSongDirty = [&] { return pcDirty; };
            h.saveOpenSong = [&]
            {
                if (pcOpen == juce::File()) return;
                writeSong(pcOpen.getParentDirectory(), "pc edits saved");
                pcDirty = false;
                ++pcSaves;
            };
            h.releaseOpenSong = [&] { ++pcReleases; };
            h.reopenSong = [&](const juce::File&) { ++pcReopens; };
            h.applyIncoming = [&](const juce::StringArray& paths) { pcApplied.addArray(paths); ++pcApplyCount; };
            h.flash = [&](const juce::String& t, int) { pcFlashes.add(t); };
            SyncController::Options o;
            o.stateDir = base.getChildFile("PC/state");
            o.deviceName = "Isaac's PC";
            o.bind = "127.0.0.1";
            o.port = 0;
            o.discoveryPort = 0;
            o.discoveryBind = "127.0.0.1";
            pc = std::make_unique<SyncController>(SyncController::Role::host, pcRoot, std::move(h), o);
            pcSection = std::make_unique<SyncSettingsSection>(*pc);
            pcSection->setSize(540, 100);
        });
        bool b = false;
        onMsg([&] { b = !pc->hostRunning() && SyncUI::findById(pcSection.get(), "SyncPairPhone") != nullptr && SyncUI::findById(pcSection.get(), "SyncNoPeers") != nullptr; });
        rep.check("PC unpaired: sync off, PAIR A PHONE, \"None yet.\"", b);
        onMsg([&] { snapshot(pcSection.get(), shots.getChildFile("pc_settings_unpaired.png"), 540); });
        onMsg([&] { if (auto* p = dynamic_cast<juce::Button*>(SyncUI::findById(pcSection.get(), "SyncPairPhone"))) p->triggerClick(); });
        rep.check("PAIR A PHONE opens pairing and starts the host", waitFor([&] { return pc->isPairingOpen() && pc->hostRunning(); }));
        juce::String code;
        onMsg([&] { code = pc->code(); });
        rep.check("the code shows as \"123 456\"", waitFor([&]
        {
            auto* t = dynamic_cast<SyncUI::WrapText*>(SyncUI::findById(pcSection.get(), "SyncCode"));
            return t != nullptr && t->text == code.substring(0, 3) + " " + code.substring(3);
        }), code);
        onMsg([&]
        {
            auto* t = dynamic_cast<SyncUI::WrapText*>(SyncUI::findById(pcSection.get(), "SyncCodeHelp"));
            b = t != nullptr && t->text.contains("It works once") && SyncUI::findById(pcSection.get(), "SyncFirewallNote") != nullptr;
            snapshot(pcSection.get(), shots.getChildFile("pc_settings_code.png"), 540);
        });
        rep.check("code help + firewall note", b);

        // ---------------------------------------------------------------- the phone
        onMsg([&]
        {
            SyncController::Hooks h;
            h.transportBusy = [&phBusy] { return phBusy.load(); };
            h.openSongFile = [] { return juce::File(); };
            h.flash = [&](const juce::String& t, int) { phFlashes.add(t); };
            h.showPage = [&](const juce::String& title, std::unique_ptr<juce::Component> c, std::function<void()> onClose)
            {
                host.retire();
                host.page = std::move(c);
                host.title = title;
                host.onClose = std::move(onClose);
                host.page->setSize(host.width, 100);
                host.page->resized();
                ++host.shown;
            };
            h.closePage = [&] { host.retire(); };
            h.applyIncoming = [&](const juce::StringArray&) { if (lib) lib->reload(); };
            h.showBook = [&](const juce::String& folder) { if (lib) lib->selectBookFolder(folder); };
            h.allFilesMissing = [&] { return phAllFilesMissing; };
            h.storageProblem = [&]() -> juce::String
            {
                if (!phAllFilesMissing || !phScanStorage) return {};
                const auto bad = AllFiles::firstUnwritable(phRoot);
                return bad == juce::File() ? juce::String() : bad.getRelativePathFrom(phRoot).replaceCharacter('\\', '/');
            };
            h.openAllFilesSettings = [&] { ++phAllFilesOpens; };
            SyncController::Options o;
            o.stateDir = base.getChildFile("Phone/state");
            o.deviceName = "Phone";
            o.discoveryPort = pc->getHost()->discoveryBoundPort();
            o.discoveryTargets = { "127.0.0.1" };
            phone = std::make_unique<SyncController>(SyncController::Role::client, phRoot, std::move(h), o);
            lib = std::make_unique<LibraryComponent>(phRoot, base.getChildFile("loose"));
            lib->setSize(1170, 540);
            auto* ph = phone.get();
            auto* l = lib.get();
            lib->onSync = [ph] { ph->syncTap(); };
            lib->syncEnabled = [ph] { return ph->canSync(); };
            lib->syncText = [ph] { return ph->footerText(); };
            lib->conflictWords = [ph](const Sync::Conflicts::Group& g) { return ph->conflictWords(g); };
            lib->onResolveConflict = [ph, l](const Library::Book& bk, int song, bool theirs) { ph->resolve(bk.songFolder(song), theirs); l->reload(bk.id); };
            lib->syncChanged();
        });
        onMsg([&] { b = lib->syncButtonShown() && lib->syncButtonEnabled() && lib->footerSyncText().isEmpty(); });
        rep.check("phone library: SYNC shown, footer empty before pairing", b);

        onMsg([&] { phone->syncTap(); });
        rep.check("SYNC (unpaired) opens the pairing screen", waitFor([&] { return host.find("SyncPairTitle") != nullptr; }));
        rep.check("the PC is found on the Wi-Fi (127.0.0.1)", waitFor([&] { return host.text("SyncHost0").contains("ISAAC'S PC"); }), host.text("SyncHost0"));
        onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_pair_list.png"), host.width); });
        onMsg([&] { host.click("SyncHost0"); });
        rep.check("tap the PC -> TYPE THE CODE", waitFor([&] { return host.find("SyncCodeTitle") != nullptr; }));
        onMsg([&] { if (auto* e = dynamic_cast<juce::TextEditor*>(host.find("SyncCodeEdit"))) e->setText(code == "000000" ? "111111" : "000000"); host.click("SyncCodeGo"); });
        rep.check("a wrong code says so, with tries left", waitFor([&] { return host.text("SyncCodeError").contains("isn't right") && host.text("SyncCodeError").contains("4 tries left"); }),
                  host.text("SyncCodeError"));
        onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_code_wrong.png"), host.width); });
        onMsg([&] { if (auto* e = dynamic_cast<juce::TextEditor*>(host.find("SyncCodeEdit"))) e->setText(code.substring(0, 3) + " " + code.substring(3)); host.click("SyncCodeGo"); });
        rep.check("the right code pairs and asks the first-sync question", waitFor([&] { return host.find("SyncFirstTitle") != nullptr; }, 30000), host.title);
        rep.check("PC: paired, pairing closed, keep-sync-on, host still on",
                  waitFor([&] { return !pc->isPairingOpen() && pc->peers().size() == 1 && pc->keepOn() && pc->hostRunning(); }));
        onMsg([&]
        {
            auto* combine = dynamic_cast<SyncUI::ChoiceCard*>(host.find("SyncModeCombine"));
            auto* take = dynamic_cast<SyncUI::ChoiceCard*>(host.find("SyncModeTakeRemote"));
            b = combine != nullptr && take != nullptr && combine->head.text.contains("(SUGGESTED)") && combine->chosen && !take->head.text.contains("SUGGESTED");
            snapshot(host.page.get(), shots.getChildFile("phone_first_sync.png"), host.width);
        });
        rep.check("three plain choices; COMBINE BOTH suggested (the phone has songs) and chosen", b);
        rep.check("PC settings list the phone with FORGET and KEEP SYNC ON",
                  waitFor([&] { return SyncUI::findById(pcSection.get(), "SyncPeer0") != nullptr && SyncUI::findById(pcSection.get(), "SyncForget0") != nullptr
                                       && SyncUI::findById(pcSection.get(), "SyncKeepOn") != nullptr; }));
        onMsg([&] { snapshot(pcSection.get(), shots.getChildFile("pc_settings_paired.png"), 540); });

        auto syncAndWait = [&](std::function<void()> start, int timeoutMs = 60000)
        {
            onMsg([&] { phone->lastResult = {}; start(); });
            return waitFor([&] { return !phone->isSyncing() && (phone->lastResult.ok || phone->lastResult.error.isNotEmpty()); }, timeoutMs);
        };
        Sync::SyncResult r;
        auto result = [&] { onMsg([&] { r = phone->lastResult; }); return r; };

        bool done = syncAndWait([&] { host.click("SyncFirstGo"); });
        result();
        rep.check("SYNC NOW (COMBINE BOTH): synced", done && r.ok && r.message.startsWith("SYNCED: "), r.message + " " + r.error);
        rep.check("both libraries hold both books, byte for byte", treeDiff(pcRoot, phRoot).isEmpty()
                  && phRoot.getChildFile("Night EP/book.json").existsAsFile() && pcRoot.getChildFile("Phone Ideas/book.json").existsAsFile(), treeDiff(pcRoot, phRoot));
        rep.check("phone: a SYNCED toast", waitFor([&] { return phFlashes.joinIntoString("|").contains("SYNCED: "); }), phFlashes.joinIntoString(" | "));
        rep.check("PC: the library is re-read after the sync", waitFor([&] { return pcApplyCount > 0 && pcApplied.contains("Phone Ideas/book.json"); }), pcApplied.joinIntoString(","));
        onMsg([&] { lib->reload(); lib->syncChanged(); b = phone->footerText() == "last synced just now" && pc->footerText() == "phone synced just now" && lib->footerSyncText() == "last synced just now"; });
        rep.check("footers: \"last synced just now\" / \"phone synced just now\"", b);
        onMsg([&] { snapshot(lib.get(), shots.getChildFile("phone_library_synced.png"), 1170, 540); });

        // ---------------------------------------------------------------- never while recording / playing
        phBusy = true;
        int shownBefore = 0;
        onMsg([&] { lib->syncChanged(); b = !lib->syncButtonEnabled(); shownBefore = host.shown; phone->syncTap(); });
        rep.check("phone playing: SYNC disabled, a tap only explains", b && phFlashes[phFlashes.size() - 1].contains("never syncs while it records or plays"));
        onMsg([&] { b = host.shown == shownBefore; });
        rep.check("phone playing: no sync started", b);
        phBusy = false;
        rep.check("playback stopped: SYNC enabled again", waitFor([&] { return lib->syncButtonEnabled(); }, 4000));

        pcBusy = true;
        writeSong(phRoot.getChildFile("Phone Ideas/Song 01"), "phone v2");
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("PC recording: \"busy\" in plain words, TRY AGAIN offered", done && r.error == "pc_busy" && host.text("SyncError").contains("recording or playing")
                  && host.find("SyncRetry") != nullptr, r.error + " / " + host.text("SyncError"));
        rep.check("PC recording: its library untouched", fileText(pcRoot.getChildFile("Phone Ideas/Song 01/song.dawproj")).contains("phone idea"));
        onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_result_busy.png"), host.width); });
        pcBusy = false;
        done = syncAndWait([&] { host.click("SyncRetry"); });
        result();
        rep.check("TRY AGAIN after the take: synced (1 up)", done && r.ok && r.up == 1 && fileText(pcRoot.getChildFile("Phone Ideas/Song 01/song.dawproj")).contains("phone v2"), r.message);

        // ---------------------------------------------------------------- the PC's open song has unsaved edits
        const auto pcSongDir = pcRoot.getChildFile("Night EP/Song 01"), phSongDir = phRoot.getChildFile("Night EP/Song 01");
        onMsg([&] { pcOpen = pcSongDir.getChildFile("song.dawproj"); pcDirty = true; pcApplied.clear(); });
        writeSong(phSongDir, "phone v3");
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("PC's unsaved song is saved before the phone looks", pcSaves >= 1, juce::String(pcSaves));
        rep.check("... so both edits meet as a conflict (1 file changed on both)", done && r.ok && r.conflicts == 1 && r.notice.startsWith("1 file changed on both"), r.message + " / " + r.notice);
        rep.check("... and nothing is lost: PC's edits are the copy on both sides", copiesIn(pcSongDir) == 1 && copiesIn(phSongDir) == 1
                  && fileText(Sync::Conflicts::scanSong(pcSongDir).front().copies.front().file).contains("pc edits saved")
                  && fileText(pcSongDir.getChildFile("song.dawproj")).contains("phone v3"));
        rep.check("PC: told the open song changed (it reloads)", waitFor([&] { return pcApplied.contains("Night EP/Song 01/song.dawproj"); }), pcApplied.joinIntoString(","));
        rep.check("result sheet: notice, what to do, SHOW the song", host.text("SyncNotice").startsWith("1 file changed on both") && host.text("SyncConflict0") == "SHOW NIGHT EP  -  SONG 01",
                  host.text("SyncConflict0"));
        onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_result_conflict.png"), host.width); });
        onMsg([&] { host.click("SyncConflict0"); });
        rep.check("SHOW selects the book in the library", waitFor([&] { return lib->selectedBookTitle() == "Night EP"; }));
        onMsg([&]
        {
            b = lib->conflictMarkersShown() == 1;
            const auto items = menuTexts(lib->buildSongRowMenu(0));
            rep.check("song row menu: KEEP MINE / USE ISAAC'S PC'S VERSION", items.contains("KEEP MINE") && items.contains("USE ISAAC'S PC'S VERSION"), items.joinIntoString(" | "));
            const auto pcWords = pc->conflictWords(Sync::Conflicts::scanSong(pcSongDir).front());
            rep.check("PC's words for the same copy: KEEP PHONE'S VERSION / USE THIS PC'S VERSION",
                      pcWords.keep == "KEEP PHONE'S VERSION" && pcWords.use == "USE THIS PC'S VERSION", pcWords.keep + " / " + pcWords.use);
            snapshot(lib.get(), shots.getChildFile("phone_library_conflict.png"), 1170, 540);
        });
        rep.check("CONFLICT marker on the song row", b);

        onMsg([&] { lib->testPickConflictChoice(0, false); });
        rep.check("KEEP MINE: the copy goes to .backups, the marker goes away",
                  copiesIn(phSongDir) == 0 && phRoot.getChildFile(".backups").findChildFiles(juce::File::findFiles, true, "song (conflict *).dawproj").size() == 1
                  && [&] { bool m = false; onMsg([&] { m = lib->conflictMarkersShown() == 0; }); return m; }());
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("next sync takes KEEP MINE to the PC (its copy goes to sync-deleted)", done && r.ok && copiesIn(pcSongDir) == 0
                  && fileText(pcSongDir.getChildFile("song.dawproj")).contains("phone v3") && treeDiff(pcRoot, phRoot).isEmpty(), r.message + " " + treeDiff(pcRoot, phRoot));

        // ---------------------------------------------------------------- settled on the PC instead: USE THIS PC'S VERSION
        writeSong(pcSongDir, "pc v5");
        writeSong(phSongDir, "phone v5");
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("a second conflict", done && r.ok && r.conflicts == 1 && copiesIn(pcSongDir) == 1, r.message);
        const int relBefore = pcReleases, reoBefore = pcReopens;
        juce::String err;
        onMsg([&] { err = pc->resolve(pcSongDir, true); });
        rep.check("PC: USE THIS PC'S VERSION (the open song is let go of and reopened)", err.isEmpty() && pcReleases == relBefore + 1 && pcReopens == reoBefore + 1
                  && fileText(pcSongDir.getChildFile("song.dawproj")).contains("pc v5") && copiesIn(pcSongDir) == 0, err);
        rep.check("... the phone's version is in the PC's .backups", [&]
        {
            for (auto& f : pcRoot.getChildFile(".backups").findChildFiles(juce::File::findFiles, true, "song.dawproj"))
                if (f.getFullPathName().contains("conflict-resolved") && fileText(f).contains("phone v5")) return true;
            return false;
        }());
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("next sync brings the PC's choice to the phone", done && r.ok && fileText(phSongDir.getChildFile("song.dawproj")).contains("pc v5")
                  && copiesIn(phSongDir) == 0 && treeDiff(pcRoot, phRoot).isEmpty(), r.message + " " + treeDiff(pcRoot, phRoot));

        // ---------------------------------------------------------------- a take of the PC's open song is replaced
        const int rel2 = pcReleases, reo2 = pcReopens;
        writeWav(phSongDir.getChildFile("audio/take1.wav"), 210000, 7);
        done = syncAndWait([&] { phone->syncTap(); });
        result();
        rep.check("a replaced take of the PC's open song: let go of first, reopened after", done && r.ok && pcReleases == rel2 + 1
                  && waitFor([&] { return pcReopens == reo2 + 1; }), r.message + " rel " + juce::String(pcReleases - rel2) + " reo " + juce::String(pcReopens - reo2));
        onMsg([&] { pcOpen = juce::File(); });

        // ---------------------------------------------------------------- progress with bytes, then CANCEL
        const juce::int64 big = 160LL * 1024 * 1024;
        writeWav(pcRoot.getChildFile("First Light/Song 01/audio/big.wav"), big, 9);
        onMsg([&] { phone->lastResult = {}; phone->syncTap(); });
        const bool sawBytes = waitFor([&] { return host.text("SyncProgressDetail").contains(" MB of "); }, 30000);
        rep.check("progress shows the take's bytes (\"big.wav 12 MB of 160 MB\")", sawBytes, host.text("SyncProgressDetail"));
        onMsg([&]
        {
            rep.check("progress: SYNCING WITH ISAAC'S PC, a line, a bar, CANCEL", host.text("SyncProgressTitle") == "SYNCING WITH ISAAC'S PC" && host.text("SyncProgressLine").startsWith("Copying ")
                      && host.find("SyncProgressBar") != nullptr && host.find("SyncCancel") != nullptr, host.text("SyncProgressLine"));
            snapshot(host.page.get(), shots.getChildFile("phone_progress.png"), host.width);
            host.click("SyncCancel");
        });
        done = waitFor([&] { return !phone->isSyncing() && phone->lastResult.error.isNotEmpty(); }, 30000);
        result();
        rep.check("CANCEL stops it: SYNC CANCELLED, nothing lost, TRY AGAIN", done && r.error == "cancelled" && host.text("SyncResultTitle") == "SYNC CANCELLED"
                  && host.find("SyncRetry") != nullptr && phRoot.findChildFiles(juce::File::findFiles, true, "*.sync-tmp").isEmpty(), r.error + " / " + host.text("SyncResultTitle"));
        onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_result_cancelled.png"), host.width); });
        done = syncAndWait([&] { host.click("SyncRetry"); }, 120000);
        result();
        rep.check("TRY AGAIN finishes: the 160 MB take arrives byte for byte", done && r.ok && Sync::hashFile(phRoot.getChildFile("First Light/Song 01/audio/big.wav"))
                  == Sync::hashFile(pcRoot.getChildFile("First Light/Song 01/audio/big.wav")), r.message + " " + r.error);

        // ---------------------------------------------------------------- Android All files access (faked)
        {
            // The sync: an older file this phone may not change (read-only here) stops it before it starts.
            const auto older = phRoot.getChildFile("Phone Ideas/book.json");
            const auto olderText = fileText(older);
            older.setReadOnly(true);
            rep.check("fixture: a library file the app can't change", !older.hasWriteAccess() && AllFiles::firstUnwritable(phRoot) == older);
            phAllFilesMissing = false;
            done = syncAndWait([&] { phone->syncTap(); });
            result();
            rep.check("All files access on: the same library syncs as before", done && r.ok, r.message + " " + r.error);
            phAllFilesMissing = true;
            int shownNow = 0;
            onMsg([&] { phone->lastResult = {}; shownNow = host.shown; phone->syncTap(); r = phone->lastResult; });
            rep.check("All files access off + an unwritable file: the sync stops before it starts", !phone->isSyncing() && r.error == "storage_access"
                      && r.notes.contains("Phone Ideas/book.json") && host.shown == shownNow + 1, r.error + " / " + r.notes.joinIntoString(","));
            rep.check("... with the plain message", host.text("SyncError") == AllFiles::syncText, host.text("SyncError"));
            rep.check("... and SETTINGS (gold) + OK, no TRY AGAIN", host.find("SyncAllFilesSettings") != nullptr && host.find("SyncResultOk") != nullptr && host.find("SyncRetry") == nullptr);
            onMsg([&] { snapshot(host.page.get(), shots.getChildFile("phone_result_all_files.png"), host.width); host.click("SyncAllFilesSettings"); });
            rep.check("SETTINGS opens the All files access page", waitFor([&] { return phAllFilesOpens == 1; }, 3000), juce::String(phAllFilesOpens));
            rep.check("... nothing was synced or changed", fileText(older) == olderText && treeDiff(pcRoot, phRoot).isEmpty(), treeDiff(pcRoot, phRoot));
            older.setReadOnly(false);
            done = syncAndWait([&] { phone->syncTap(); });
            result();
            rep.check("every file writable again: All files access off doesn't block the sync", done && r.ok, r.message + " " + r.error);

            // A write that fails mid-sync (Android hides unowned files, so the scan can't see them).
            auto fake = [](const juce::String& error, const juce::String& message) { Sync::SyncResult x; x.error = error; x.message = message; return x; };
            const auto cantWrite = SyncController::withStorageHint(fake("error", Sync::Client::messageFor("error", "can't write New Single/book.json")), true);
            rep.check("\"can't write New Single/book.json\" with access off -> the plain message", cantWrite.error == "storage_access" && cantWrite.message == AllFiles::syncText
                      && cantWrite.notes.joinIntoString(" ").contains("New Single/book.json"), cantWrite.message);
            const auto lost = SyncController::withStorageHint(fake("local_write_lost", Sync::Client::messageFor("local_write_lost", "A/book.json")), true);
            rep.check("local_write_lost with access off -> the plain message, \"Nothing was deleted.\"", lost.error == "storage_access" && lost.message == AllFiles::syncText + " Nothing was deleted.", lost.message);
            rep.check("access on: errors unchanged", SyncController::withStorageHint(fake("error", "The sync failed: can't write x"), false).error == "error"
                      && SyncController::withStorageHint(fake("pc_busy", Sync::Client::messageFor("pc_busy")), true).error == "pc_busy");

            // The ALL FILES ACCESS sheet (Prompt), with the platform faked.
            PageHost sheet;
            bool applies = true, granted = false, notNow = false;
            int opens = 0, rescans = 0, saves = 0;
            juce::StringArray flashes;
            std::unique_ptr<AllFiles::Prompt> prompt;
            auto makePrompt = [&]
            {
                AllFiles::Prompt::Hooks ph;
                ph.applies = [&] { return applies; };
                ph.granted = [&] { return granted; };
                ph.getNotNow = [&] { return notNow; };
                ph.setNotNow = [&] { notNow = true; ++saves; };
                ph.openSettings = [&] { ++opens; };
                ph.showSheet = [&](std::unique_ptr<juce::Component> c)
                {
                    sheet.retire();
                    sheet.page = std::move(c);
                    sheet.title = "All files access";
                    sheet.page->setSize(sheet.width, 100);
                    sheet.page->resized();
                    ++sheet.shown;
                };
                ph.closeSheet = [&](juce::Component* pg) { if (sheet.page.get() == pg) sheet.retire(); };
                ph.busy = [] { return false; };
                ph.rescan = [&] { ++rescans; };
                ph.flash = [&](const juce::String& t) { flashes.add(t); };
                prompt = std::make_unique<AllFiles::Prompt>(std::move(ph));
            };
            onMsg([&] { makePrompt(); prompt->check(); });
            onMsg([&] { b = sheet.shown == 1 && prompt->isShowing() && sheet.find("AllFilesAllow") != nullptr && sheet.find("AllFilesNotNow") != nullptr; });
            rep.check("start, access off: the sheet with ALLOW and NOT NOW", b);
            onMsg([&]
            {
                const auto why = sheet.text("AllFilesWhy");
                b = why.contains("Documents/TapeDeck Library") && why.contains("sync it with your PC") && why.contains("before TapeDeck was reinstalled")
                    && sheet.text("AllFilesAllow") == "ALLOW" && sheet.text("AllFilesNotNow") == "NOT NOW";
                if (auto* allow = dynamic_cast<juce::TextButton*>(sheet.find("AllFilesAllow")))
                    b = b && allow->findColour(juce::TextButton::buttonColourId) == Theme::goldLight && allow->getHeight() >= (Pixel::touchUi ? 44 : 28);
                snapshot(sheet.page.get(), shots.getChildFile("phone_all_files_sheet.png"), sheet.width);
            });
            rep.check("the sheet's words (why, Documents/TapeDeck Library, PC sync, reinstall), ALLOW gold, finger-sized", b, sheet.text("AllFilesWhy"));
            onMsg([&] { sheet.click("AllFilesAllow"); });
            rep.check("ALLOW opens the system page; the sheet waits", waitFor([&] { return opens == 1; }, 3000) && prompt->isShowing());
            onMsg([&] { prompt->check(); b = sheet.shown == 1 && prompt->isShowing() && rescans == 0; });
            rep.check("back without turning it on: the same sheet, not a second one", b);
            onMsg([&] { granted = true; prompt->check(); b = !prompt->isShowing() && sheet.page == nullptr && rescans == 1 && flashes.size() == 1; });
            rep.check("back with it on: the sheet closes, the library is read again, a toast", b, flashes.joinIntoString("|"));
            onMsg([&] { prompt->check(); prompt->check(); b = rescans == 1 && sheet.shown == 1; });
            rep.check("later resumes with it on: no more rescans or sheets", b);
            onMsg([&] { makePrompt(); granted = true; prompt->check(); b = sheet.shown == 1 && rescans == 1; });
            rep.check("start with it already on: no sheet, no rescan", b);

            onMsg([&] { makePrompt(); granted = false; prompt->check(); b = sheet.shown == 2; sheet.click("AllFilesNotNow"); });
            rep.check("NOT NOW: remembered and closed", b && waitFor([&] { return notNow && saves == 1 && !prompt->isShowing() && sheet.page == nullptr; }, 3000));
            onMsg([&] { prompt->check(); makePrompt(); prompt->check(); b = sheet.shown == 2; });
            rep.check("after NOT NOW: not asked on resume or the next start", b);

            onMsg([&] { notNow = false; makePrompt(); prompt->check(); b = sheet.shown == 3; prompt->closed(); sheet.retire(); prompt->check(); b = b && sheet.shown == 3 && saves == 1; });
            rep.check("CLOSE / back: not again in this run, and not remembered", b);
            onMsg([&] { makePrompt(); prompt->check(); b = sheet.shown == 4; sheet.retire(); });
            rep.check("... so the next start asks again", b);
            onMsg([&] { applies = false; makePrompt(); prompt->check(); b = sheet.shown == 4; });
            rep.check("desktop (doesn't apply): never asked", b);
            onMsg([&] { prompt.reset(); sheet.page.reset(); sheet.retired.clear(); });

            // Settings > LIBRARY: the line and ALLOW (a SettingsPanel needs an engine: hook-level check)
            AllFiles::fakeState() = 1;
            rep.check("fake flag: applies, off", AllFiles::applies() && !AllFiles::granted());
            AllFiles::fakeState() = 0;
            rep.check("no flag on the desktop: doesn't apply", !AllFiles::applies() && AllFiles::granted());
        }

        // ---------------------------------------------------------------- forget
        onMsg([&] { pc->setKeepOn(false); b = !pc->hostRunning(); pc->setKeepOn(true); b = b && pc->hostRunning(); });
        rep.check("KEEP SYNC ON off stops the host; on starts it", b);
        onMsg([&] { const auto ps = pc->peers(); if (!ps.empty()) pc->forget(ps.front().id); b = pc->peers().empty() && !pc->hostRunning(); });
        rep.check("PC: FORGET unpairs and the host stops", b);
        rep.check("PC settings: \"None yet.\" again", waitFor([&] { return SyncUI::findById(pcSection.get(), "SyncNoPeers") != nullptr; }));
        onMsg([&] { const auto ps = phone->peers(); if (!ps.empty()) phone->forget(ps.front().id); phone->syncTap(); });
        rep.check("phone: FORGET, then SYNC asks to pair again", waitFor([&] { return host.find("SyncPairTitle") != nullptr; }));
        rep.check("pair files only in the test folders (the real one untouched)", base.getChildFile("PC/state/sync_pairs.json").existsAsFile()
                  && base.getChildFile("Phone/state/sync_pairs.json").existsAsFile()
                  && realPairs.existsAsFile() == realPairsExisted && (!realPairsExisted || realPairs.getLastModificationTime() == realPairsTime));

        onMsg([&] { pcSection.reset(); lib.reset(); host.page.reset(); host.retired.clear(); phone.reset(); pc.reset(); });
        const auto summary = "PASS " + juce::String(rep.pass) + " FAIL " + juce::String(rep.fail);
        dir.getChildFile("ui_result.txt").replaceWithText(rep.lines.joinIntoString("\n") + "\n" + summary + "\n");
        std::fprintf(stdout, "SYNC_UI_SELFTEST %s\n", summary.toRawUTF8());
        std::fflush(stdout);
    }

    struct Runner : juce::Thread
    {
        juce::File dir;
        explicit Runner(juce::File d) : juce::Thread("sync ui selftest"), dir(std::move(d)) {}
        void run() override
        {
            SyncUiSelfTest::run(dir);
            juce::MessageManager::callAsync([] { juce::JUCEApplication::quit(); });
        }
    };

    inline void start(const juce::File& dir, juce::LookAndFeel*)
    {
        dir.createDirectory();
        static std::unique_ptr<Runner> runner;
        runner = std::make_unique<Runner>(dir);
        runner->startThread();
    }
}
