#pragma once

#include <juce_core/juce_core.h>
#include <map>
#include "SyncCrypto.h"

/**
 * Walks a library folder and lists every synced file: {rel_path: {sha256, size, mtime}}
 * (docs/SYNC.md sections 1 and 3; port of TrainLog's scripts/sync/sync_manifest.gd).
 * Paths are relative with "/" separators. Hashes are streamed (1 MB chunks, audio is never read
 * whole) and cached by size+mtime in <root>/.sync/hashcache.json; a file modified in the last
 * RACY_SECONDS is always re-hashed (mtimes have 1-second resolution).
 * Also the file helpers shared by host and client: atomic writes via "<path>.sync-tmp",
 * sync-deleted backups, before-first-sync library copies.
 * TapeDeck has no "sync view" files (TrainLog's state.json), so a file's manifest sha256 is the
 * sha256 of its bytes.
 */
namespace Sync
{
    struct Entry
    {
        juce::String sha256;
        juce::int64 size = 0, mtime = 0;
    };

    using Manifest = std::map<juce::String, Entry>;
    using ShaMap = std::map<juce::String, juce::String>;   // {path: sha256}

    namespace ManifestDetail
    {
        inline juce::StringArray baseExclude()
        {
            return { ".backups/", ".sync/", ".history/", ".pocketlog-inbox/",
                     "*.tmp", "*.bak", "*.sync-tmp", "*.sync-bak", "*.sync-tmp.*", "*.sync-bak.*", "desktop.ini", ".DS_Store", "Thumbs.db" };
        }

        /** Godot String.match: "*" and "?" wildcards, case-sensitive. */
        inline bool globMatch(const juce::String& text, const juce::String& pattern)
        {
            return text.matchesWildcard(pattern, false);
        }

        inline bool excludedName(const juce::String& name, const juce::String& rel, bool isDir, const juce::StringArray& all)
        {
            for (const auto& p : all)
            {
                if (p.endsWith("/"))
                {
                    const auto d = p.dropLastCharacters(1);
                    if (isDir && (name == d || globMatch(rel, d)))
                        return true;
                }
                else if (!isDir)
                {
                    if (p.containsChar('/'))
                    {
                        if (globMatch(rel, p)) return true;
                    }
                    else if (globMatch(name, p))
                        return true;
                }
            }
            return false;
        }

        inline juce::StringArray allExcludes(const juce::StringArray& extra)
        {
            auto a = baseExclude();
            a.addArray(extra);
            return a;
        }

        inline void walk(const juce::File& root, const juce::String& relDir, const juce::StringArray& all, juce::StringArray& out)
        {
            const auto dir = relDir.isEmpty() ? root : root.getChildFile(relDir);
            auto files = dir.findChildFiles(juce::File::findFiles, false, "*", juce::File::FollowSymlinks::no);
            auto dirs = dir.findChildFiles(juce::File::findDirectories, false, "*", juce::File::FollowSymlinks::no);
            juce::StringArray fn, dn;
            for (auto& f : files) if (!f.isSymbolicLink()) fn.add(f.getFileName());
            for (auto& d : dirs) if (!d.isSymbolicLink()) dn.add(d.getFileName());
            fn.sort(false);
            dn.sort(false);
            for (auto& f : fn)
            {
                const auto rel = relDir.isEmpty() ? f : relDir + "/" + f;
                if (!excludedName(f, rel, false, all)) out.add(rel);
            }
            for (auto& d : dn)
            {
                const auto rel = relDir.isEmpty() ? d : relDir + "/" + d;
                if (!excludedName(d, rel, true, all)) walk(root, rel, all, out);
            }
        }
    }

    constexpr int RACY_SECONDS = 2;
    inline const char* CACHE_FILE = ".sync/hashcache.json";

    inline juce::int64 nowSeconds() { return juce::Time::currentTimeMillis() / 1000; }
    inline juce::int64 mtimeOf(const juce::File& f) { return f.getLastModificationTime().toMilliseconds() / 1000; }

    /** <root>/<rel> for a "/"-separated relative path. */
    inline juce::File fileAt(const juce::File& root, const juce::String& rel) { return root.getChildFile(rel); }

    /** "a//b" -> ["a", "", "b"] (empty parts kept, unlike StringArray::fromTokens). */
    inline juce::StringArray splitPath(const juce::String& rel)
    {
        juce::StringArray out;
        int start = 0;
        for (;;)
        {
            const int i = rel.indexOfChar(start, '/');
            if (i < 0) { out.add(rel.substring(start)); return out; }
            out.add(rel.substring(start, i));
            start = i + 1;
        }
    }

    /** True if a relative path is excluded from sync. */
    inline bool isExcluded(const juce::String& rel, const juce::StringArray& excludes = {})
    {
        const auto all = ManifestDetail::allExcludes(excludes);
        const auto parts = splitPath(rel);
        juce::String sofar;
        for (int i = 0; i < parts.size(); ++i)
        {
            sofar = i == 0 ? parts[i] : sofar + "/" + parts[i];
            if (ManifestDetail::excludedName(parts[i], sofar, i < parts.size() - 1, all))
                return true;
        }
        return false;
    }

    /** A relative path safe to write under a library root: no "..", no absolute path, no
        backslashes or drive letters, not excluded. */
    inline bool isSafeRel(const juce::String& rel, const juce::StringArray& excludes = {})
    {
        if (rel.isEmpty() || rel.startsWith("/") || rel.containsChar('\\') || rel.containsChar(':') || rel.length() > 1024)
            return false;
        for (auto& p : splitPath(rel))
            if (p.isEmpty() || p == "." || p == "..")
                return false;
        return !isExcluded(rel, excludes);
    }

    inline juce::String hashFile(const juce::File& f) { return Crypto::sha256File(f); }

    inline juce::var manifestToVar(const Manifest& m)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [p, e] : m)
        {
            auto* x = new juce::DynamicObject();
            x->setProperty("sha256", e.sha256);
            x->setProperty("size", e.size);
            x->setProperty("mtime", e.mtime);
            o->setProperty(p, juce::var(x));
        }
        return juce::var(o);
    }

    /** {path: {sha256,...}} or {path: sha256} -> {path: sha256}. */
    inline ShaMap shasFromVar(const juce::var& v)
    {
        ShaMap out;
        if (auto* o = v.getDynamicObject())
            for (auto& p : o->getProperties())
                out[p.name.toString()] = p.value.isObject() ? p.value["sha256"].toString() : p.value.toString();
        return out;
    }

    inline ShaMap shas(const Manifest& m)
    {
        ShaMap out;
        for (auto& [p, e] : m) out[p] = e.sha256;
        return out;
    }

    inline juce::var shaMapToVar(const ShaMap& m)
    {
        auto* o = new juce::DynamicObject();
        for (auto& [p, s] : m) o->setProperty(p, s);
        return juce::var(o);
    }

    // ---------------------------------------------------------------- atomic writes

    /** A sibling scratch name that KEEPS the extension: "book.json" -> "book.sync-tmp.json".
        Android's scoped storage indexes a file by its MIME type (from the extension); renaming
        "x.json.sync-tmp" (octet-stream) to "x.json" leaves the index on the old name, so an app
        without All files access can't see the file it just wrote. Same extension = same type. */
    inline juce::File scratchFor(const juce::File& f, const juce::String& tag = "sync-tmp")
    {
        const auto ext = f.getFileExtension();   // ".json", "" for none
        return f.getSiblingFile(f.getFileNameWithoutExtension() + "." + tag + ext);
    }

    /** Old ("x.json.sync-tmp") and new ("x.sync-tmp.json") scratch names. */
    inline bool isScratchName(const juce::String& name)
    {
        return name.endsWith(".sync-tmp") || name.endsWith(".sync-bak")
            || name.contains(".sync-tmp.") || name.contains(".sync-bak.");
    }

    /** Renames tmp over path (ReplaceFile / rename), falling back to a swap through "<name>.sync-bak.<ext>". */
    inline bool replaceWith(const juce::File& tmp, const juce::File& path)
    {
        path.getParentDirectory().createDirectory();
        if (!path.existsAsFile())
            return tmp.moveFileTo(path);
        if (tmp.replaceFileIn(path))
            return true;
        const juce::File bakFile(scratchFor(path, "sync-bak"));
        bakFile.deleteFile();
        if (!path.moveFileTo(bakFile)) return false;
        if (!tmp.moveFileTo(path)) { bakFile.moveFileTo(path); return false; }
        bakFile.deleteFile();
        return true;
    }

    inline bool writeBytesAtomic(const juce::File& path, const void* data, size_t n)
    {
        path.getParentDirectory().createDirectory();
        const juce::File tmp(scratchFor(path));
        tmp.deleteFile();
        {
            juce::FileOutputStream out(tmp);
            if (!out.openedOk()) return false;
            if (n > 0 && !out.write(data, n)) return false;
            out.flush();
            if (out.getStatus().failed()) return false;
        }
        return replaceWith(tmp, path);
    }

    inline bool writeBytesAtomic(const juce::File& path, const juce::MemoryBlock& m) { return writeBytesAtomic(path, m.getData(), m.getSize()); }
    inline bool writeTextAtomic(const juce::File& path, const juce::String& s) { return writeBytesAtomic(path, s.toRawUTF8(), s.getNumBytesAsUTF8()); }
    inline bool writeJsonAtomic(const juce::File& path, const juce::var& v) { return writeTextAtomic(path, juce::JSON::toString(v)); }

    inline juce::var readJson(const juce::File& f)
    {
        if (!f.existsAsFile()) return {};
        return juce::JSON::parse(f.loadFileAsString());
    }

    // ---------------------------------------------------------------- the manifest

    /** Builds the manifest of `root`. `excludes` = the app's SYNC_EXCLUDE (added to the base list). */
    /** unreadable (optional) gets every file that exists but couldn't be hashed: a caller must treat
        those as errors, never as deleted. */
    inline Manifest build(const juce::File& root, const juce::StringArray& excludes = {}, bool useCache = true,
                          juce::StringArray* unreadable = nullptr)
    {
        juce::StringArray files;
        ManifestDetail::walk(root, {}, ManifestDetail::allExcludes(excludes), files);
        const auto cachePath = root.getChildFile(CACHE_FILE);
        juce::var cache;
        if (useCache) cache = readJson(cachePath);
        Manifest out;
        const auto now = nowSeconds();
        bool cacheChanged = false;
        for (auto& rel : files)
        {
            const auto f = fileAt(root, rel);
            if (!f.existsAsFile()) continue;   // vanished while walking
            const auto mtime = mtimeOf(f);
            const auto size = f.getSize();
            juce::String sha;
            const auto hit = cache[juce::Identifier(rel)];
            if (hit.isObject() && (juce::int64) hit.getProperty("size", -1) == size && (juce::int64) hit.getProperty("mtime", -1) == mtime
                && std::abs(now - mtime) > RACY_SECONDS)
                sha = hit["sha256"].toString();
            if (sha.isEmpty())
            {
                sha = hashFile(f);
                if (sha.isEmpty()) { if (unreadable) unreadable->add(rel); continue; }
                if (!(hit.isObject() && hit["sha256"].toString() == sha && (juce::int64) hit.getProperty("size", -1) == size
                      && (juce::int64) hit.getProperty("mtime", -1) == mtime))
                    cacheChanged = true;
            }
            out[rel] = { sha, size, mtime };
        }
        if (useCache)
        {
            if (auto* o = cache.getDynamicObject())
                if (o->getProperties().size() != (int) out.size())
                    cacheChanged = true;
            if (!cache.isObject() && !out.empty()) cacheChanged = true;
            if (cacheChanged)
                writeJsonAtomic(cachePath, manifestToVar(out));
        }
        return out;
    }

    // ---------------------------------------------------------------- deletes and backups

    inline juce::String dateString() { return juce::Time::getCurrentTime().formatted("%Y-%m-%d"); }
    /** "2026-12-22 104512" (Godot get_datetime_string_from_system with ":" removed, "T" -> " "). */
    inline juce::String stampString() { return juce::Time::getCurrentTime().formatted("%Y-%m-%d %H%M%S"); }

    inline void removeEmptyParents(const juce::File& root, const juce::String& rel)
    {
        const auto parts = splitPath(rel);
        for (int n = parts.size() - 1; n > 0; --n)
        {
            juce::StringArray sub;
            for (int i = 0; i < n; ++i) sub.add(parts[i]);
            const auto dir = root.getChildFile(sub.joinIntoString("/"));
            if (!dir.isDirectory()) continue;
            if (dir.getNumberOfChildFiles(juce::File::findFilesAndDirectories) > 0) return;
            dir.deleteFile();
        }
    }

    /** Moves a library file to <root>/.backups/sync-deleted <yyyy-mm-dd>/<rel> (never erased). */
    inline bool moveToDeleted(const juce::File& root, const juce::String& rel)
    {
        const auto src = fileAt(root, rel);
        if (!src.existsAsFile()) return true;
        auto dest = root.getChildFile(".backups").getChildFile("sync-deleted " + dateString()).getChildFile(rel);
        if (dest.exists())
        {
            const auto ext = dest.getFileExtension();
            const auto stem = dest.getParentDirectory().getChildFile(dest.getFileNameWithoutExtension()).getFullPathName();
            const auto stamp = juce::Time::getCurrentTime().formatted("%H%M%S");
            dest = juce::File(stem + " " + stamp + ext);
            for (int n = 2; dest.exists(); ++n)
                dest = juce::File(stem + " " + stamp + "-" + juce::String(n) + ext);
        }
        dest.getParentDirectory().createDirectory();
        bool ok = src.moveFileTo(dest);
        if (!ok) ok = src.copyFileTo(dest) && src.deleteFile();
        if (ok) removeEmptyParents(root, rel);
        return ok;
    }

    namespace ManifestDetail
    {
        inline void copyTree(const juce::File& from, const juce::File& to, bool top)
        {
            to.createDirectory();
            for (auto& f : from.findChildFiles(juce::File::findFiles, false, "*", juce::File::FollowSymlinks::no))
                if (!isScratchName(f.getFileName()))
                    f.copyFileTo(to.getChildFile(f.getFileName()));
            for (auto& d : from.findChildFiles(juce::File::findDirectories, false, "*", juce::File::FollowSymlinks::no))
            {
                if (top && (d.getFileName() == ".backups" || d.getFileName() == ".sync")) continue;
                copyTree(d, to.getChildFile(d.getFileName()), false);
            }
        }
    }

    /** Copies a whole library to <root>/.backups/<name>/ (everything except .backups and .sync). */
    inline juce::File backupLibrary(const juce::File& root, const juce::String& name)
    {
        const auto dest = root.getChildFile(".backups").getChildFile(name);
        ManifestDetail::copyTree(root, dest, true);
        return dest;
    }
}
