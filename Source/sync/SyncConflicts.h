#pragma once

#include <juce_core/juce_core.h>
#include <map>
#include <vector>
#include "SyncManifest.h"
#include "SyncPairing.h"

/**
 * Conflict copies in the library, as the user sees and settles them (docs/SYNC.md section 4).
 *
 * A file changed on both sides is kept twice: ours under its name, theirs next to it as
 * "<name> (conflict <Peer> <yyyy-mm-dd>[ n]).<ext>" - for TapeDeck "Song 01/song (conflict PC
 * 2026-12-22).dawproj" and "Song 01/audio/take1 (conflict PC 2026-12-22).wav". One song's copies
 * from one sync (same peer label + date) form a group, settled together:
 *   keepMine  - every copy of the group goes to .backups/conflict-resolved <time>/ (never deleted);
 *   useTheirs - every original the group shadows goes to that backup, then each copy is renamed
 *               over its original (so a .dawproj and the takes it names stay consistent).
 * Afterwards the next sync carries the result to the other side (moved files = deletes there,
 * renamed ones = uploads). Pure file work, no UI: the library rows and the self-test use it.
 */
namespace Sync::Conflicts
{
    struct Copy
    {
        juce::File file;          // the conflict copy
        juce::File original;      // the file it stands beside ("song.dawproj", "audio/take1.wav")
        juce::String peer, date;  // as written in the name (peer is file-name safe)
    };

    struct Group
    {
        juce::String peer, date;
        std::vector<Copy> copies;
        juce::String key() const { return peer + "|" + date; }
    };

    /** "<stem> (conflict <peer> <date>[ n])<.ext>" -> its parts; false if the name isn't one. */
    inline bool parse(const juce::String& fileName, juce::String& originalName, juce::String& peer, juce::String& date)
    {
        const int dot = fileName.lastIndexOfChar('.');
        const auto ext = dot > 0 ? fileName.substring(dot) : juce::String();
        auto stem = dot > 0 ? fileName.substring(0, dot) : fileName;
        if (!stem.endsWithChar(')')) return false;
        const int open = stem.lastIndexOf(" (conflict ");
        if (open <= 0) return false;
        auto inner = stem.substring(open + 11, stem.length() - 1);    // "<peer> <date>[ n]"
        auto words = juce::StringArray::fromTokens(inner, " ", "");
        if (words.size() >= 3 && words[words.size() - 1].containsOnly("0123456789") && words[words.size() - 1].length() < 4)
            words.remove(words.size() - 1);                            // " 2", " 3": a later copy of the same day
        if (words.size() < 2) return false;
        const auto d = words[words.size() - 1];
        if (d.length() != 10 || d[4] != '-' || d[7] != '-' || !d.removeCharacters("-").containsOnly("0123456789")) return false;
        words.remove(words.size() - 1);
        peer = words.joinIntoString(" ");
        date = d;
        originalName = stem.substring(0, open) + ext;
        return peer.isNotEmpty();
    }

    /** One song folder's conflict copies (the song file and its audio/), grouped by sync. */
    inline std::vector<Group> scanSong(const juce::File& songFolder)
    {
        std::map<juce::String, Group> groups;
        auto look = [&](const juce::File& dir)
        {
            if (!dir.isDirectory()) return;
            for (auto& f : dir.findChildFiles(juce::File::findFiles, false, "*"))
            {
                juce::String orig, peer, date;
                if (f.getFileName().endsWith(".sync-tmp") || !parse(f.getFileName(), orig, peer, date)) continue;
                auto& g = groups[peer + "|" + date];
                g.peer = peer;
                g.date = date;
                g.copies.push_back({ f, dir.getChildFile(orig), peer, date });
            }
        };
        look(songFolder);
        look(songFolder.getChildFile("audio"));
        std::vector<Group> out;
        for (auto& [k, g] : groups)
        {
            std::sort(g.copies.begin(), g.copies.end(), [](const Copy& a, const Copy& b) { return a.file.getFullPathName() < b.file.getFullPathName(); });
            out.push_back(g);
        }
        // newest first (dates sort as text)
        std::stable_sort(out.begin(), out.end(), [](const Group& a, const Group& b) { return a.date > b.date; });
        return out;
    }

    inline int countInSong(const juce::File& songFolder)
    {
        int n = 0;
        for (auto& g : scanSong(songFolder)) n += (int) g.copies.size();
        return n;
    }

    /** The menu words for one group, from the point of view of this device. The copy holds the
        named side's version; when that's this device (the PC keeps the copy the phone wrote with
        the PC's name), the file in place is the other side's. */
    struct Words { juce::String keep, use, explain; };
    inline Words wordsFor(const Group& g, const juce::String& myName, bool iAmPhone, const juce::String& otherName)
    {
        Words w;
        const bool copyIsMine = g.peer == safeLabel(myName);
        if (copyIsMine)
        {
            const auto other = otherName.isNotEmpty() ? otherName.toUpperCase() + "'S" : juce::String(iAmPhone ? "THE PC'S" : "THE PHONE'S");
            w.keep = "KEEP " + other + " VERSION";
            w.use = juce::String(iAmPhone ? "USE THIS PHONE'S VERSION" : "USE THIS PC'S VERSION");
        }
        else
        {
            w.keep = "KEEP MINE";
            w.use = "USE " + g.peer.toUpperCase() + "'S VERSION";
        }
        w.explain = "Changed on both sides (" + g.date + "). Both versions are kept until you choose; the one you don't keep goes to .backups.";
        return w;
    }

    /** "<library>/.backups/conflict-resolved <time>/<relative path>" for a file in the library. */
    inline juce::File backupPathFor(const juce::File& libraryRoot, const juce::File& f, const juce::String& stamp)
    {
        return libraryRoot.getChildFile(".backups/conflict-resolved " + stamp).getChildFile(f.getRelativePathFrom(libraryRoot).replaceCharacter('\\', '/'));
    }

    inline bool moveToBackup(const juce::File& libraryRoot, const juce::File& f, const juce::String& stamp)
    {
        if (!f.existsAsFile()) return true;
        auto dest = backupPathFor(libraryRoot, f, stamp);
        dest.getParentDirectory().createDirectory();
        if (dest.exists()) dest = dest.getNonexistentSibling(false);
        if (f.moveFileTo(dest)) return true;
        // (another drive or a locked file: copy, then delete)
        return f.copyFileTo(dest) && f.deleteFile();
    }

    /** KEEP MINE: the copies go to the backup. Returns "" or what went wrong. */
    inline juce::String keepMine(const juce::File& libraryRoot, const Group& g)
    {
        const auto stamp = stampString();
        for (auto& c : g.copies)
            if (!moveToBackup(libraryRoot, c.file, stamp))
                return "Couldn't move " + c.file.getFileName() + " to .backups.";
        return {};
    }

    /** USE THEIRS: each original goes to the backup, then the copy takes its name. */
    inline juce::String useTheirs(const juce::File& libraryRoot, const Group& g)
    {
        const auto stamp = stampString();
        for (auto& c : g.copies)
        {
            if (!c.file.existsAsFile()) continue;
            if (!moveToBackup(libraryRoot, c.original, stamp))
                return "Couldn't move " + c.original.getFileName() + " to .backups.";
            if (!c.file.moveFileTo(c.original))
                return "Couldn't rename " + c.file.getFileName() + ".";
        }
        return {};
    }
}
