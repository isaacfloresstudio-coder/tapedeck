#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <cstdio>
#include <functional>
#include <memory>
#include "SyncUI.h"

/**
 * Android "All files access" (MANAGE_EXTERNAL_STORAGE), asked for once like TrainLog / InkWell.
 *
 * The phone library lives in public Documents/TapeDeck Library. Under scoped storage TapeDeck can
 * only change the files there that MediaStore records as its own; after an uninstall/reinstall
 * every older file has no owner, so songs made before can't be saved and a sync can't update
 * them. With All files access, every file in Documents is TapeDeck's to change.
 *
 *  - AllFiles::applies() / granted() / openSettings(): the platform part. The Android JNI side
 *    (Environment.isExternalStorageManager, the system settings page) is in MainComponent.cpp,
 *    which has JUCE's JNI helpers; here it's only declared. Desktop never asks, except in test
 *    runs with --ui-fake-no-all-files (fakeState: 1 missing, 2 granted).
 *  - AllFiles::Prompt: when to show the ALL FILES ACCESS sheet (start and every resume while it's
 *    off, unless NOT NOW was chosen in this install or the sheet was closed in this run), closing
 *    it when access arrives and rescanning the library then.
 *  - AllFiles::firstUnwritable(root): a library file this app can't change (sync pre-check).
 */
namespace AllFiles
{
    inline const juce::String syncText = "TapeDeck can't change some older files on this phone. Turn on All files access in Settings, then sync again.";
    inline const juce::String settingKey = "allFilesNotNow";

    /** Test runs only: 0 = off (desktop: never asks), 1 = access missing, 2 = granted. */
    inline int& fakeState() { static int s = 0; return s; }
    /** Test runs: how often the system settings page would have opened. */
    inline int& fakeOpens() { static int n = 0; return n; }

   #if JUCE_ANDROID
    bool androidGranted();          // MainComponent.cpp
    void androidOpenSettings();     // MainComponent.cpp
   #endif

    /** Whether this device asks at all (Android; desktop only with the test flag). */
    inline bool applies()
    {
       #if JUCE_ANDROID
        return true;
       #else
        return fakeState() != 0;
       #endif
    }

    inline bool granted()
    {
       #if JUCE_ANDROID
        if (fakeState() != 0) return fakeState() == 2;
        return androidGranted();
       #else
        return fakeState() != 1;
       #endif
    }

    /** Opens Android's "All files access" page for TapeDeck (we check again on resume). */
    inline void openSettings()
    {
       #if JUCE_ANDROID
        if (fakeState() == 0) { androidOpenSettings(); return; }
       #endif
        ++fakeOpens();
        std::fprintf(stdout, "ALL_FILES_SETTINGS_OPENED %d\n", fakeOpens());
        std::fflush(stdout);
    }

    /** The first file under the library (dot folders skipped: .backups never syncs) that this app
        may not change, or {} when every one is writable. */
    inline juce::File firstUnwritable(const juce::File& root)
    {
        if (!root.isDirectory()) return {};
        for (const auto& entry : juce::RangedDirectoryIterator(root, true, "*", juce::File::findFiles))
        {
            const auto& f = entry.getFile();
            const auto rel = f.getRelativePathFrom(root).replaceCharacter('\\', '/');
            if (rel.startsWithChar('.') || rel.contains("/.")) continue;
            if (!f.hasWriteAccess()) return f;
        }
        return {};
    }

    /** The sheet's content: two plain sentences, NOT NOW and ALLOW (gold). */
    inline std::unique_ptr<SyncUI::SyncPage> makePage(std::function<void()> onAllow, std::function<void()> onNotNow)
    {
        auto page = std::make_unique<SyncUI::SyncPage>();
        auto* p = page.get();
        p->body("TapeDeck keeps your library in Documents/TapeDeck Library so you can find it and sync it with your PC. "
                "Turn on All files access so it can open and save every song there, including ones made before TapeDeck was reinstalled.",
                "AllFilesWhy");
        auto* later = p->button("NOT NOW", "AllFilesNotNow", std::move(onNotNow));
        auto* allow = p->button("ALLOW", "AllFilesAllow", std::move(onAllow), true);
        p->gap(6);
        p->row({ later, allow }, { 140, 160 });
        return page;
    }

    /** When to show the ALL FILES ACCESS sheet, and what to do when access arrives. */
    class Prompt
    {
    public:
        struct Hooks
        {
            std::function<bool()> applies, granted;
            std::function<bool()> getNotNow;                               // chosen in this install
            std::function<void()> setNotNow;
            std::function<void()> openSettings;
            std::function<void(std::unique_ptr<juce::Component>)> showSheet; // title ALL FILES ACCESS
            std::function<void(juce::Component* page)> closeSheet;          // only if it's still showing that page
            std::function<bool()> busy;                                    // recording / another sheet up: ask later
            std::function<void()> rescan;                                  // access arrived: read the library again
            std::function<void(const juce::String&)> flash;
        };

        explicit Prompt(Hooks h) : hooks(std::move(h)) {}

        /** At start and on every resume. */
        void check()
        {
            if (!hooks.applies || !hooks.applies()) return;
            const bool g = hooks.granted && hooks.granted();
            const bool arrived = known && !lastGranted && g;
            known = true;
            lastGranted = g;
            if (g)
            {
                closeOurs();
                if (arrived)
                {
                    ++rescans;
                    if (hooks.rescan) hooks.rescan();
                    if (hooks.flash) hooks.flash("All files access is on: TapeDeck can open every song in its library.");
                }
                return;
            }
            if (isShowing() || dismissedThisRun || (hooks.getNotNow && hooks.getNotNow())) return;
            if (hooks.busy && hooks.busy()) return;
            auto content = makePage([this] { allow(); }, [this] { notNow(); });
            page = content.get();
            ++shown;
            if (hooks.showSheet) hooks.showSheet(std::move(content));
        }

        void allow() { if (hooks.openSettings) hooks.openSettings(); }   // the sheet stays until we're back

        void notNow()
        {
            if (hooks.setNotNow) hooks.setNotNow();
            dismissedThisRun = true;
            closeOurs();
        }

        /** The sheet's CLOSE / the back gesture: not again in this run (asked again next start). */
        void closed()
        {
            dismissedThisRun = true;
            page = nullptr;
        }

        bool isShowing() const { return page != nullptr; }
        bool declined() const { return dismissedThisRun || (hooks.getNotNow && hooks.getNotNow()); }
        juce::Component* currentPage() const { return page.getComponent(); }

        int shown = 0, rescans = 0;   // (tests)

    private:
        void closeOurs()
        {
            if (auto* pg = page.getComponent())
            {
                page = nullptr;
                if (hooks.closeSheet) hooks.closeSheet(pg);
            }
        }

        Hooks hooks;
        juce::Component::SafePointer<juce::Component> page;
        bool known = false, lastGranted = false, dismissedThisRun = false;
    };
}
