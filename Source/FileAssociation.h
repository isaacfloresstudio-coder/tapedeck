#pragma once

#include <juce_core/juce_core.h>

#if JUCE_WINDOWS
extern "C" __declspec(dllimport) void __stdcall SHChangeNotify(long eventId, unsigned int flags, const void* item1, const void* item2);
#endif

/**
 * "Open .tdbook files with TapeDeck" (Windows, Settings > LIBRARY). Per user and opt-in: it writes
 * only under HKEY_CURRENT_USER\Software\Classes, so no installer or admin rights are needed, and
 * nothing is written until the user ticks the box.
 *
 *   .tdbook                         (default) = TapeDeck.Book
 *   TapeDeck.Book                   (default) = TapeDeck book
 *   TapeDeck.Book\DefaultIcon       (default) = "<exe>",0
 *   TapeDeck.Book\shell\open\command (default) = "<exe>" "%1"
 *
 * Double-clicking a .tdbook then starts TapeDeck with the path (or hands it to the running
 * TapeDeck: single instance, see Main.cpp), which imports it.
 *
 * Every function takes the classes root so tests can use a scratch key
 * (--ui-assoc-test=<root>) instead of the real one.
 */
namespace FileAssociation
{
    inline const juce::String defaultRoot = "HKEY_CURRENT_USER\\Software\\Classes\\";
    inline const juce::String progId = "TapeDeck.Book";
    inline const juce::String extension = ".tdbook";

    inline juce::String commandFor(const juce::File& exe) { return "\"" + exe.getFullPathName() + "\" \"%1\""; }
    inline juce::String iconFor(const juce::File& exe)    { return "\"" + exe.getFullPathName() + "\",0"; }

   #if JUCE_WINDOWS
    constexpr bool supported = true;

    inline juce::String withSlash(juce::String root) { return root.endsWithChar('\\') ? root : root + "\\"; }

    /** True when .tdbook opens this exe. */
    inline bool isRegistered(const juce::File& exe, const juce::String& rootIn = defaultRoot)
    {
        const auto root = withSlash(rootIn);
        return juce::WindowsRegistry::getValue(root + extension + "\\") == progId
            && juce::WindowsRegistry::getValue(root + progId + "\\shell\\open\\command\\") == commandFor(exe);
    }

    inline bool registerFor(const juce::File& exe, const juce::String& rootIn = defaultRoot)
    {
        const auto root = withSlash(rootIn);
        bool ok = juce::WindowsRegistry::setValue(root + extension + "\\", progId);
        ok = juce::WindowsRegistry::setValue(root + progId + "\\", "TapeDeck book") && ok;
        ok = juce::WindowsRegistry::setValue(root + progId + "\\DefaultIcon\\", iconFor(exe)) && ok;
        ok = juce::WindowsRegistry::setValue(root + progId + "\\shell\\open\\command\\", commandFor(exe)) && ok;
        if (rootIn == defaultRoot)
            SHChangeNotify(0x08000000L /* SHCNE_ASSOCCHANGED */, 0 /* SHCNF_IDLIST */, nullptr, nullptr);
        return ok;
    }

    /** Removes the association, but only if .tdbook still points at TapeDeck (never someone else's). */
    inline bool unregister(const juce::String& rootIn = defaultRoot)
    {
        const auto root = withSlash(rootIn);
        if (juce::WindowsRegistry::getValue(root + extension + "\\") != progId)
            return true;
        bool ok = juce::WindowsRegistry::deleteKey(root + progId);
        ok = juce::WindowsRegistry::deleteKey(root + extension) && ok;
        if (rootIn == defaultRoot)
            SHChangeNotify(0x08000000L, 0, nullptr, nullptr);
        return ok;
    }
   #else
    // Android: intent filters in the manifest. macOS: CFBundleDocumentTypes in Info.plist
    // (DOCUMENT_EXTENSIONS in CMakeLists.txt), so Finder opens .tdbook files with TapeDeck on its
    // own and JUCE hands the path to anotherInstanceStarted. Either way there's no setting to show.
    constexpr bool supported = false;
    inline bool isRegistered(const juce::File&, const juce::String& = defaultRoot) { return false; }
    inline bool registerFor(const juce::File&, const juce::String& = defaultRoot) { return false; }
    inline bool unregister(const juce::String& = defaultRoot) { return false; }
   #endif
}
