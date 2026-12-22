#pragma once

#include <juce_core/juce_core.h>
#include <vector>

/**
 * The project library: releases ("books") on a shelf, each holding songs.
 *
 * On disk (same layout on phone and PC):
 *   <root>/<Book title>/book.json
 *   <root>/<Book title>/Song 01/song.dawproj   (absent until the song is first saved)
 *   <root>/<Book title>/Song 01/audio/*.wav     (that song's recordings)
 *
 * Song folders are named by number, never by title, so renaming never moves audio.
 *
 * A .tdbook is a zip of book.json plus the songs it carries, with ONLY the audio those songs
 * use. Audio that lived outside a song folder (imports, older projects) is copied into the
 * song's audio/ and the packed project's paths are rewritten, so a pack is always
 * self-contained. Importing a pack whose book id is already on the shelf UPDATES it: the
 * pack's songs replace the same songs (matched by id), songs not in the pack are kept, and
 * the old book is backed up to <root>/.backups first.
 */
namespace Library
{
    enum class Kind { single, ep, lp };

    inline juce::String kindName(Kind k) { return k == Kind::single ? "single" : k == Kind::ep ? "ep" : "lp"; }
    inline juce::String kindLabel(Kind k) { return k == Kind::single ? "SINGLE" : k == Kind::ep ? "EP" : "LP"; }
    inline Kind kindFromName(const juce::String& s) { return s == "single" ? Kind::single : s == "lp" ? Kind::lp : Kind::ep; }
    inline int defaultSongCount(Kind k) { return k == Kind::single ? 1 : k == Kind::ep ? 4 : 10; }
    inline juce::Range<int> songCountRange(Kind k) { return k == Kind::single ? juce::Range<int>(1, 1) : k == Kind::ep ? juce::Range<int>(2, 6) : juce::Range<int>(7, 20); }

    struct Song
    {
        juce::String id, title, folder; // folder is relative to the book folder
        // The song's own feel; 0 = same as the book. Kept in sync with song.dawproj on save.
        double tempo = 0.0;
        int beatsPerMeasure = 0, beatUnit = 0;
    };

    struct Book
    {
        juce::String id, title;
        Kind kind = Kind::ep;
        int colour = 0; // Theme::trackColour index
        double tempo = 120.0;
        int beatsPerMeasure = 4, beatUnit = 4;
        juce::Time created, modified;
        std::vector<Song> songs;
        juce::File folder;

        juce::File songFolder(int index) const { return folder.getChildFile(songs[(size_t) index].folder); }
        juce::File songProject(int index) const { return songFolder(index).getChildFile("song.dawproj"); }
        juce::File songAudio(int index) const { return songFolder(index).getChildFile("audio"); }
        bool songHasContent(int index) const { return songProject(index).existsAsFile(); }

        double songTempo(int i) const { const auto& s = songs[(size_t) i]; return s.tempo > 0.0 ? s.tempo : tempo; }
        int songBeats(int i) const { const auto& s = songs[(size_t) i]; return s.beatsPerMeasure > 0 ? s.beatsPerMeasure : beatsPerMeasure; }
        int songUnit(int i) const { const auto& s = songs[(size_t) i]; return s.beatUnit > 0 ? s.beatUnit : beatUnit; }
        bool songFeelDiffers(int i) const
        {
            return std::abs(songTempo(i) - tempo) > 0.05 || songBeats(i) != beatsPerMeasure || songUnit(i) != beatUnit;
        }
        /** Has audio been recorded? (Tempo changes after that don't stretch it.) */
        bool songHasRecordings(int i) const
        {
            return songAudio(i).getNumberOfChildFiles(juce::File::findFiles, "*.wav;*.flac") > 0;
        }
    };

    inline juce::var toVar(const Book& b)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("format", 1);
        o->setProperty("id", b.id);
        o->setProperty("title", b.title);
        o->setProperty("kind", kindName(b.kind));
        o->setProperty("colour", b.colour);
        o->setProperty("tempo", b.tempo);
        o->setProperty("beatsPerMeasure", b.beatsPerMeasure);
        o->setProperty("beatUnit", b.beatUnit);
        o->setProperty("created", b.created.toISO8601(true));
        o->setProperty("modified", b.modified.toISO8601(true));
        juce::Array<juce::var> songs;
        for (const auto& s : b.songs)
        {
            auto* so = new juce::DynamicObject();
            so->setProperty("id", s.id);
            so->setProperty("title", s.title);
            so->setProperty("folder", s.folder);
            if (s.tempo > 0.0) so->setProperty("tempo", s.tempo);
            if (s.beatsPerMeasure > 0) so->setProperty("beatsPerMeasure", s.beatsPerMeasure);
            if (s.beatUnit > 0) so->setProperty("beatUnit", s.beatUnit);
            songs.add(juce::var(so));
        }
        o->setProperty("songs", songs);
        return juce::var(o);
    }

    inline bool fromVar(const juce::var& v, Book& b)
    {
        if (!v.isObject() || v["id"].toString().isEmpty())
            return false;
        b.id = v["id"].toString();
        b.title = v.getProperty("title", "Untitled").toString();
        b.kind = kindFromName(v.getProperty("kind", "ep").toString());
        b.colour = (int) v.getProperty("colour", 0);
        b.tempo = juce::jlimit(20.0, 300.0, (double) v.getProperty("tempo", 120.0));
        b.beatsPerMeasure = juce::jlimit(1, 16, (int) v.getProperty("beatsPerMeasure", 4));
        b.beatUnit = juce::jlimit(1, 16, (int) v.getProperty("beatUnit", 4));
        b.created = juce::Time::fromISO8601(v.getProperty("created", "").toString());
        b.modified = juce::Time::fromISO8601(v.getProperty("modified", "").toString());
        b.songs.clear();
        if (auto* songs = v["songs"].getArray())
            for (const auto& s : *songs)
            {
                const auto folder = s.getProperty("folder", "").toString();
                // Song folders are plain names inside the book: never paths.
                if (folder.isEmpty() || folder.containsAnyOf("/\\:") || folder.startsWith("."))
                    continue;
                Song song{s.getProperty("id", juce::Uuid().toDashedString()).toString(),
                          s.getProperty("title", "Song").toString(), folder};
                song.tempo = juce::jlimit(0.0, 400.0, (double) s.getProperty("tempo", 0.0));
                song.beatsPerMeasure = juce::jlimit(0, 32, (int) s.getProperty("beatsPerMeasure", 0));
                song.beatUnit = juce::jlimit(0, 32, (int) s.getProperty("beatUnit", 0));
                b.songs.push_back(song);
            }
        return true;
    }

    inline bool saveBook(Book& b)
    {
        b.folder.createDirectory();
        return b.folder.getChildFile("book.json").replaceWithText(juce::JSON::toString(toVar(b)));
    }

    inline bool loadBook(const juce::File& folder, Book& b)
    {
        if (!fromVar(juce::JSON::parse(folder.getChildFile("book.json")), b))
            return false;
        b.folder = folder;
        return true;
    }

    /** All books in the library, most recently changed first. */
    inline std::vector<Book> loadAll(const juce::File& root)
    {
        std::vector<Book> books;
        for (const auto& dir : root.findChildFiles(juce::File::findDirectories, false))
        {
            if (dir.getFileName().startsWith("."))
                continue;
            Book b;
            if (loadBook(dir, b))
                books.push_back(std::move(b));
        }
        std::sort(books.begin(), books.end(), [](const Book& a, const Book& c) { return a.modified > c.modified; });
        return books;
    }

    inline juce::File uniqueFolder(const juce::File& root, const juce::String& title)
    {
        auto base = juce::File::createLegalFileName(title.trim()).trim();
        if (base.isEmpty() || base.startsWith("."))
            base = "Untitled";
        auto folder = root.getChildFile(base);
        for (int n = 2; folder.exists(); ++n)
            folder = root.getChildFile(base + " (" + juce::String(n) + ")");
        return folder;
    }

    inline juce::String songFolderName(int number) { return "Song " + juce::String(number).paddedLeft('0', 2); }

    inline Song addSong(Book& b, const juce::String& title = {})
    {
        int number = 1;
        for (bool clash = true; clash; ++number)
        {
            clash = false;
            for (const auto& s : b.songs)
                clash = clash || s.folder == songFolderName(number);
            if (!clash)
                break;
        }
        Song s{juce::Uuid().toDashedString(), title.isNotEmpty() ? title : "Song " + juce::String(b.songs.size() + 1), songFolderName(number)};
        b.songs.push_back(s);
        b.folder.getChildFile(s.folder).getChildFile("audio").createDirectory();
        return s;
    }

    /** Sets a song's tempo / time signature (in book.json, and in song.dawproj if it exists). */
    inline void setSongFeel(Book& b, int index, double tempo, int beats, int unit)
    {
        auto& s = b.songs[(size_t) index];
        const bool same = std::abs(tempo - b.tempo) < 0.05 && beats == b.beatsPerMeasure && unit == b.beatUnit;
        s.tempo = same ? 0.0 : tempo;
        s.beatsPerMeasure = same ? 0 : beats;
        s.beatUnit = same ? 0 : unit;
        const auto project = b.songProject(index);
        auto state = juce::JSON::parse(project);
        if (state.isObject())
            if (auto* mt = state["musicalTime"].getDynamicObject())
            {
                mt->setProperty("tempoBpm", tempo);
                mt->setProperty("beatsPerMeasure", beats);
                mt->setProperty("beatUnit", unit);
                project.replaceWithText(juce::JSON::toString(state));
            }
        b.modified = juce::Time::getCurrentTime();
        saveBook(b);
    }

    inline Book create(const juce::File& root, const juce::String& title, Kind kind, int songCount, int colour,
                       double tempo, int beatsPerMeasure, int beatUnit)
    {
        Book b;
        b.id = juce::Uuid().toDashedString();
        b.title = title.trim().isNotEmpty() ? title.trim() : juce::String("Untitled");
        b.kind = kind;
        b.colour = colour;
        b.tempo = tempo;
        b.beatsPerMeasure = beatsPerMeasure;
        b.beatUnit = beatUnit;
        b.created = b.modified = juce::Time::getCurrentTime();
        b.folder = uniqueFolder(root, b.title);
        b.folder.createDirectory();
        const auto range = songCountRange(kind);
        const int count = juce::jlimit(range.getStart(), range.getEnd(), songCount);
        for (int i = 0; i < count; ++i)
            addSong(b, kind == Kind::single ? b.title : juce::String());
        saveBook(b);
        return b;
    }

    // --------------------------------------------------------------- packing

    inline juce::InputStream* textStream(const juce::String& text)
    {
        return new juce::MemoryInputStream(juce::MemoryBlock(text.toRawUTF8(), text.getNumBytesAsUTF8()), true);
    }

    /** Writes a .tdbook. songIndex < 0 = every song. Returns an error message, or {} on success. */
    inline juce::String pack(const Book& b, const juce::File& dest, int songIndex = -1)
    {
        Book packed = b;
        packed.songs.clear();
        juce::ZipFile::Builder zip;
        juce::StringArray added;

        for (int i = 0; i < (int) b.songs.size(); ++i)
        {
            if (songIndex >= 0 && i != songIndex)
                continue;
            const auto& song = b.songs[(size_t) i];
            packed.songs.push_back(song);
            const auto songDir = b.songFolder(i);
            const auto project = songDir.getChildFile("song.dawproj");
            if (!project.existsAsFile())
                continue; // empty song: just its entry in book.json

            auto state = juce::JSON::parse(project);
            if (!state.isObject())
                return "Song \"" + song.title + "\" can't be read";

            if (auto* sources = state.getProperty("sources", {}).getArray())
                for (auto& src : *sources)
                {
                    const auto stored = src.toString();
                    const auto audio = juce::File::isAbsolutePath(stored) ? juce::File(stored) : songDir.getChildFile(stored);
                    juce::String relative;
                    if (audio.isAChildOf(songDir))
                        relative = audio.getRelativePathFrom(songDir).replaceCharacter('\\', '/');
                    else
                    {
                        // Outside the song folder: carry it inside the pack (and rewrite the path).
                        relative = "audio/" + audio.getFileName();
                        src = relative;
                    }
                    const auto entryName = song.folder + "/" + relative;
                    if (audio.existsAsFile() && !added.contains(entryName))
                    {
                        zip.addFile(audio, 0, entryName); // WAV barely compresses; store for speed
                        added.add(entryName);
                    }
                }

            zip.addEntry(textStream(juce::JSON::toString(state)), 9, song.folder + "/song.dawproj", project.getLastModificationTime());
        }

        const auto json = juce::JSON::toString(toVar(packed));
        zip.addEntry(textStream(json), 9, "book.json", juce::Time::getCurrentTime());

        dest.deleteFile();
        dest.getParentDirectory().createDirectory();
        juce::FileOutputStream out(dest);
        if (!out.openedOk())
            return "Can't write " + dest.getFullPathName();
        if (!zip.writeToStream(out, nullptr))
            return "Couldn't pack the book";
        out.flush();
        return {};
    }

    /** What's inside a .tdbook, and how it relates to the shelf - for the import prompt. */
    struct PackInfo
    {
        bool valid = false;
        juce::String error;
        Book book;                // from the pack (folder unset)
        juce::File existingFolder; // same book id already on the shelf
        int newerHere = 0;        // songs whose copy on the shelf is newer than the pack's
        juce::StringArray newerSongIds, newerSongTitles; // which ones (for the per-song choice)
    };

    inline PackInfo inspect(const juce::File& packFile, const juce::File& root)
    {
        PackInfo info;
        juce::ZipFile zip(packFile);
        const auto* entry = zip.getEntry("book.json");
        std::unique_ptr<juce::InputStream> in(entry != nullptr ? zip.createStreamForEntry(*entry) : nullptr);
        if (in == nullptr || !fromVar(juce::JSON::parse(in->readEntireStreamAsString()), info.book))
        {
            info.error = "Not a TapeDeck book (.tdbook) file";
            return info;
        }
        for (int i = 0; i < zip.getNumEntries(); ++i)
        {
            const auto name = zip.getEntry(i)->filename;
            if (name.contains("..") || juce::File::isAbsolutePath(name) || name.startsWithChar('/') || name.startsWithChar('\\'))
            {
                info.error = "The file contains unsafe paths";
                return info;
            }
        }
        info.valid = true;
        for (const auto& b : loadAll(root))
            if (b.id == info.book.id)
            {
                info.existingFolder = b.folder;
                for (const auto& s : info.book.songs)
                    for (int i = 0; i < (int) b.songs.size(); ++i)
                        if (b.songs[(size_t) i].id == s.id && b.songHasContent(i))
                            if (const auto* e = zip.getEntry(s.folder + "/song.dawproj"))
                                if (b.songProject(i).getLastModificationTime() > e->fileTime + juce::RelativeTime::seconds(2))
                                {
                                    ++info.newerHere;
                                    info.newerSongIds.add(s.id);
                                    info.newerSongTitles.add(b.songs[(size_t) i].title);
                                }
                break;
            }
        return info;
    }

    /** Backups kept per book in <root>/.backups (older ones are removed when a new one is made). */
    constexpr int backupsKeptPerBook = 5;

    /** Removes all but the newest `keep` backups of one book ("<Title> YYYY-MM-DD HHMMSS.tdbook").
        Returns how many were removed. */
    inline int pruneBackups(const juce::File& backupDir, const juce::String& bookTitle, int keep = backupsKeptPerBook)
    {
        const auto prefix = juce::File::createLegalFileName(bookTitle) + " ";
        juce::Array<juce::File> mine;
        for (const auto& f : backupDir.findChildFiles(juce::File::findFiles, false, "*.tdbook"))
        {
            const auto name = f.getFileNameWithoutExtension();
            // The date stamp has a fixed shape: only this book's files, not "<Title> 2 ...".
            if (name.startsWith(prefix) && name.length() == prefix.length() + 17
                && name.substring(prefix.length()).containsOnly("0123456789- "))
                mine.add(f);
        }
        std::sort(mine.begin(), mine.end(), [](const juce::File& a, const juce::File& c) { return a.getFileName() > c.getFileName(); }); // newest first
        int removed = 0;
        for (int i = keep; i < mine.size(); ++i)
            if (mine[i].deleteFile())
                ++removed;
        return removed;
    }

    /** Zips a book folder as a backup into <root>/.backups (keeps the last 5 per book). */
    inline juce::File backup(const Book& b, const juce::File& root)
    {
        auto dir = root.getChildFile(".backups");
        dir.createDirectory();
        auto when = juce::Time::getCurrentTime();
        auto file = dir.getChildFile(juce::File::createLegalFileName(b.title) + " " + when.formatted("%Y-%m-%d %H%M%S") + ".tdbook");
        while (file.exists()) // two backups in the same second: don't overwrite the first (same name shape)
        {
            when += juce::RelativeTime::seconds(1);
            file = dir.getChildFile(juce::File::createLegalFileName(b.title) + " " + when.formatted("%Y-%m-%d %H%M%S") + ".tdbook");
        }
        if (pack(b, file).isNotEmpty())
            return {};
        pruneBackups(dir, b.title);
        return file;
    }

    /** Puts a pack on the shelf: a new book, or an update of the same book. Error message or {}.
        keepSongIds: songs already on the shelf that stay as they are (the user chose "keep mine"
        for them, e.g. because the copy here is newer); the pack's copy of those is skipped. */
    inline juce::String importPack(const juce::File& packFile, const juce::File& root, juce::File* bookFolderOut = nullptr,
                                   const juce::StringArray& keepSongIds = {})
    {
        auto info = inspect(packFile, root);
        if (!info.valid)
            return info.error;

        auto staging = root.getChildFile(".import-" + juce::Uuid().toDashedString().substring(0, 8));
        staging.deleteRecursively();
        juce::ZipFile zip(packFile);
        if (auto r = zip.uncompressTo(staging, true); r.failed())
        {
            staging.deleteRecursively();
            return "Couldn't unpack: " + r.getErrorMessage();
        }

        Book incoming = info.book;
        incoming.folder = staging;
        juce::File target;

        if (!info.existingFolder.isDirectory())
        {
            // New book: the staging folder becomes it.
            target = uniqueFolder(root, incoming.title);
            if (!staging.moveFileTo(target))
            {
                staging.deleteRecursively();
                return "Couldn't add the book to the library";
            }
            incoming.folder = target;
            for (int i = 0; i < (int) incoming.songs.size(); ++i)
                incoming.songAudio(i).createDirectory();
            saveBook(incoming);
        }
        else
        {
            Book existing;
            loadBook(info.existingFolder, existing);
            if (backup(existing, root) == juce::File())
            {
                staging.deleteRecursively();
                return "Couldn't back up the existing book - nothing was changed";
            }
            // Merge: the pack's songs replace the same songs; songs only here are kept.
            for (int i = 0; i < (int) incoming.songs.size(); ++i)
            {
                const auto& s = incoming.songs[(size_t) i];
                auto match = std::find_if(existing.songs.begin(), existing.songs.end(), [&](const Song& e) { return e.id == s.id; });
                if (match != existing.songs.end() && keepSongIds.contains(s.id))
                    continue; // keep the copy here
                Song placed = s;
                if (match == existing.songs.end())
                {
                    // New song: give it a free folder name here.
                    placed = addSong(existing, s.title);
                    placed.id = s.id;
                    existing.songs.back() = placed;
                }
                else
                {
                    match->title = s.title;
                    placed = *match;
                }
                const auto dest = existing.folder.getChildFile(placed.folder);
                const auto src = staging.getChildFile(s.folder);
                if (src.isDirectory())
                {
                    dest.deleteRecursively();
                    if (!src.moveFileTo(dest))
                        src.copyDirectoryTo(dest);
                }
                dest.getChildFile("audio").createDirectory();
            }
            existing.title = incoming.title;
            existing.kind = incoming.kind;
            existing.colour = incoming.colour;
            existing.tempo = incoming.tempo;
            existing.beatsPerMeasure = incoming.beatsPerMeasure;
            existing.beatUnit = incoming.beatUnit;
            existing.modified = juce::Time::getCurrentTime();
            saveBook(existing);
            staging.deleteRecursively();
            target = existing.folder;
        }
        if (bookFolderOut != nullptr)
            *bookFolderOut = target;
        return {};
    }

    // --------------------------------------------------------------- self-test

    /** --ui-library-selftest=<dir>: create, pack (with outside audio), import, update-merge. */
    inline juce::String selfTest(const juce::File& dir)
    {
        dir.deleteRecursively();
        const auto phone = dir.getChildFile("phone"), pc = dir.getChildFile("pc"), outside = dir.getChildFile("outside");
        phone.createDirectory(); pc.createDirectory(); outside.createDirectory();

        auto fakeWav = [](const juce::File& f, int bytes)
        {
            f.getParentDirectory().createDirectory();
            juce::MemoryBlock m((size_t) bytes, true);
            f.replaceWithData(m.getData(), m.getSize());
        };
        auto writeSong = [](const Book& b, int i, const juce::StringArray& sources)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty("version", 2);
            juce::Array<juce::var> arr;
            for (auto& s : sources) arr.add(s);
            o->setProperty("sources", arr);
            b.songProject(i).replaceWithText(juce::JSON::toString(juce::var(o)));
        };

        auto ep = create(phone, "Desert EP", Kind::ep, 3, 1, 104.0, 4, 4);
        if (ep.songs.size() != 3 || !ep.songAudio(2).isDirectory())
            return "FAIL create";
        fakeWav(ep.songAudio(0).getChildFile("take1.wav"), 1000);
        fakeWav(ep.songAudio(0).getChildFile("unused.wav"), 5000);
        fakeWav(outside.getChildFile("imported.wav"), 700);
        writeSong(ep, 0, {"audio/take1.wav", outside.getChildFile("imported.wav").getFullPathName()});

        const auto packFile = dir.getChildFile("Desert EP.tdbook");
        if (auto e = pack(ep, packFile); e.isNotEmpty())
            return "FAIL pack: " + e;
        {
            juce::ZipFile z(packFile);
            if (z.getEntry("Song 01/audio/unused.wav") != nullptr) return "FAIL pack carried unused audio";
            if (z.getEntry("Song 01/audio/imported.wav") == nullptr) return "FAIL pack missing outside audio";
            if (z.getEntry("Song 01/audio/take1.wav") == nullptr) return "FAIL pack missing take";
        }

        juce::File placed;
        if (auto e = importPack(packFile, pc, &placed); e.isNotEmpty())
            return "FAIL import: " + e;
        Book onPc;
        if (!loadBook(placed, onPc) || onPc.id != ep.id || onPc.songs.size() != 3)
            return "FAIL imported book";
        auto pcState = juce::JSON::parse(onPc.songProject(0));
        if (pcState["sources"][1].toString() != "audio/imported.wav" || !onPc.songAudio(0).getChildFile("imported.wav").existsAsFile())
            return "FAIL outside audio not rewritten";
        if (!onPc.songAudio(1).isDirectory())
            return "FAIL empty song folders";

        // Phone records song 2 and sends just that song; the PC's song 1 edits must survive.
        onPc.songProject(0).replaceWithText(onPc.songProject(0).loadFileAsString() + " ");
        const auto pcSong1 = onPc.songProject(0).loadFileAsString();
        fakeWav(ep.songAudio(1).getChildFile("verse.wav"), 900);
        writeSong(ep, 1, {"audio/verse.wav"});
        ep.songs[1].title = "Mirage";
        const auto songPack = dir.getChildFile("song2.tdbook");
        if (auto e = pack(ep, songPack, 1); e.isNotEmpty())
            return "FAIL song pack: " + e;
        auto info = inspect(songPack, pc);
        if (!info.valid || info.existingFolder != placed)
            return "FAIL inspect should find the book";
        if (auto e = importPack(songPack, pc); e.isNotEmpty())
            return "FAIL update: " + e;
        Book merged;
        loadBook(placed, merged);
        if (merged.songs.size() != 3 || merged.songs[1].title != "Mirage" || !merged.songAudio(1).getChildFile("verse.wav").existsAsFile())
            return "FAIL merge song 2";
        if (merged.songProject(0).loadFileAsString() != pcSong1)
            return "FAIL merge clobbered song 1";
        if (pc.getChildFile(".backups").findChildFiles(juce::File::findFiles, false, "*.tdbook").isEmpty())
            return "FAIL no backup";
        if (loadAll(pc).size() != 1)
            return "FAIL duplicate book";

        // Keep mine: a song chosen to stay is not replaced by the pack's copy.
        onPc.songProject(0).replaceWithText("{\"version\":2,\"sources\":[],\"mine\":1}");
        Book pcBook;
        loadBook(placed, pcBook);
        if (auto e = importPack(packFile, pc, nullptr, {pcBook.songs[0].id}); e.isNotEmpty())
            return "FAIL keep-mine import: " + e;
        if (!onPc.songProject(0).loadFileAsString().contains("\"mine\""))
            return "FAIL keep-mine replaced the song";

        // Backups: only the newest 5 per book are kept; another book's are left alone.
        {
            const auto backups = pc.getChildFile(".backups");
            for (int i = 0; i < 8; ++i)
                backups.getChildFile("Desert EP 2020-01-0" + juce::String(i + 1) + " 120000.tdbook").replaceWithText("x");
            backups.getChildFile("Desert EP 2 2020-01-01 120000.tdbook").replaceWithText("x");
            backup(pcBook, pc);
            int mine = 0;
            for (const auto& f : backups.findChildFiles(juce::File::findFiles, false, "Desert EP 20*.tdbook"))
                mine += f.getFileName().startsWith("Desert EP 2") && !f.getFileName().startsWith("Desert EP 2 ") ? 1 : 0;
            if (mine != backupsKeptPerBook)
                return "FAIL backups kept " + juce::String(mine);
            if (!backups.getChildFile("Desert EP 2 2020-01-01 120000.tdbook").existsAsFile())
                return "FAIL pruned another book's backup";
            if (backups.getChildFile("Desert EP 2020-01-01 120000.tdbook").existsAsFile())
                return "FAIL oldest backup not pruned";
        }

        // Junk is refused.
        dir.getChildFile("junk.tdbook").replaceWithText("hello");
        if (importPack(dir.getChildFile("junk.tdbook"), pc).isEmpty())
            return "FAIL junk accepted";

        dir.deleteRecursively();
        return "PASS";
    }
}
