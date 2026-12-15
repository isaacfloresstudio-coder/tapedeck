#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "Library.h"
#include "PixelUI.h"

/**
 * InkWell link (PocketLog suite): finds the lyric page for a TapeDeck song in the InkWell library
 * (Documents/InkWell, plain Markdown) - the page whose front matter says "tapedeck: <song id>",
 * else a page with the same title as the song.
 */
namespace InkWellLink
{
    inline juce::File root()
    {
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("InkWell");
    }

    struct PageInfo
    {
        juce::File file;
        juce::String title, linkedSong;
    };

    /** Front matter + "# Title" of a page (reads only the top of the file). */
    inline PageInfo readHead(const juce::File& f)
    {
        PageInfo info{f, f.getFileNameWithoutExtension(), {}};
        juce::StringArray lines;
        lines.addLines(f.loadFileAsString().substring(0, 4000));
        int i = 0;
        if (lines.size() > 0 && lines[0].trim() == "---")
        {
            for (i = 1; i < lines.size() && lines[i].trim() != "---"; ++i)
                if (lines[i].startsWith("tapedeck:"))
                    info.linkedSong = lines[i].fromFirstOccurrenceOf(":", false, false).trim();
            ++i;
        }
        if (i < lines.size() && lines[i].startsWith("# "))
            info.title = lines[i].substring(2).trim();
        return info;
    }

    /** Every page in the InkWell library (skips .history / .trash / .backups). */
    inline juce::Array<juce::File> allPages(const juce::File& inkRoot)
    {
        juce::Array<juce::File> out;
        for (const auto& book : inkRoot.findChildFiles(juce::File::findDirectories, false))
        {
            if (book.getFileName().startsWithChar('.'))
                continue;
            for (const auto& f : book.findChildFiles(juce::File::findFiles, false, "*.md"))
                out.add(f);
        }
        return out;
    }

    /** The linked page for a song: explicit link first, then a page titled like the song. */
    inline juce::File findPage(const juce::File& inkRoot, const juce::String& songId, const juce::String& songTitle)
    {
        juce::File byTitle;
        for (const auto& f : allPages(inkRoot))
        {
            const auto info = readHead(f);
            if (songId.isNotEmpty() && info.linkedSong == songId)
                return f;
            if (byTitle == juce::File() && songTitle.isNotEmpty() && info.linkedSong.isEmpty()
                && info.title.equalsIgnoreCase(songTitle.trim()))
                byTitle = f;
        }
        return byTitle;
    }

    struct Body
    {
        juce::String title;
        juce::StringArray lines;   // without front matter / title line
    };

    inline Body readBody(const juce::File& f)
    {
        Body b;
        juce::StringArray lines;
        lines.addLines(f.loadFileAsString());
        int i = 0;
        if (lines.size() > 0 && lines[0].trim() == "---")
        {
            for (i = 1; i < lines.size() && lines[i].trim() != "---"; ++i) {}
            ++i;
        }
        b.title = f.getFileNameWithoutExtension();
        if (i < lines.size() && lines[i].startsWith("# "))
            b.title = lines[i++].substring(2).trim();
        for (; i < lines.size(); ++i)
            b.lines.add(lines[i]);
        while (b.lines.size() > 0 && b.lines[b.lines.size() - 1].trim().isEmpty())
            b.lines.remove(b.lines.size() - 1);
        return b;
    }

    /** "[Chorus 2]" -> "chorus" (same rule as InkWell's repeats). */
    inline juce::String sectionKey(const juce::String& tagLine)
    {
        auto t = tagLine.trim().trimCharactersAtStart("[").upToFirstOccurrenceOf("]", false, false).trim().toLowerCase();
        auto parts = juce::StringArray::fromTokens(t, " ", "");
        while (parts.size() > 1 && (parts[parts.size() - 1].containsOnly("0123456789") || parts[parts.size() - 1].startsWith("x")))
            parts.remove(parts.size() - 1);
        return parts.joinIntoString(" ");
    }
}

/**
 * Read-only lyric sheet beside the tracks (View > Lyrics from InkWell). Follows the open song,
 * reloads within a second when the page is saved in InkWell, and writes out repeated choruses.
 */
class LyricsSheet : public juce::Component, private juce::Timer
{
public:
    /** songFile: the open song's song.dawproj ({} = loose session). */
    LyricsSheet(std::function<juce::File()> currentSongFile, juce::File tapeDeckLibraryRoot, juce::File inkRoot = InkWellLink::root())
        : songFile(std::move(currentSongFile)), libraryRoot(std::move(tapeDeckLibraryRoot)), inkWellRoot(std::move(inkRoot))
    {
        text.setMultiLine(true, true);
        text.setReadOnly(true);
        text.setScrollbarsShown(true);
        text.setCaretVisible(false);
        text.setPopupMenuEnabled(true);
        text.setColour(juce::TextEditor::backgroundColourId, Theme::paperLight);
        text.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        text.setColour(juce::TextEditor::highlightColourId, Theme::goldLight);
        text.setBorder({ 4, 10, 4, 6 });
        addAndMakeVisible(text);
        refresh(true);
        startTimer(1000);
    }

    /** What the sheet is showing (tests). */
    juce::File getPage() const { return page; }
    juce::String getShownText() const { return text.getText(); }
    juce::String getSongTitle() const { return songTitle; }

    void paint(juce::Graphics& g) override
    {
        Pixel::frame(g, getLocalBounds(), Theme::paperLight);
        auto head = getLocalBounds().reduced(Pixel::line).removeFromTop(headerHeight);
        g.setColour(Theme::wood);
        g.fillRect(head);
        g.setColour(Theme::ink);
        g.fillRect(head.removeFromBottom(Pixel::line));
        g.setFont(Pixel::displayFont(8.0f));
        g.setColour(Theme::goldLight);
        g.drawText("LYRICS", head.reduced(10, 0).removeFromTop(26), juce::Justification::centredLeft, false);
        g.setFont(Pixel::uiFont(13.0f, false));
        g.setColour(Theme::textOnWood);
        g.drawText(subtitle, head.reduced(10, 0).removeFromBottom(22), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        text.setBounds(getLocalBounds().reduced(Pixel::line + 2).withTrimmedTop(headerHeight));
    }

private:
    static constexpr int headerHeight = 50;

    void timerCallback() override { refresh(false); }

    /** Re-resolve the page when the song changes (or every 5 s while unlinked); reload on save. */
    void refresh(bool force)
    {
        const auto song = songFile ? songFile() : juce::File();
        const bool songChanged = song != lastSongFile;
        if (songChanged || force || (page == juce::File() && ++idleTicks >= 5))
        {
            idleTicks = 0;
            lastSongFile = song;
            resolveSong(song);
            const auto found = InkWellLink::findPage(inkWellRoot, songId, songTitle);
            if (found != page || force || songChanged)
            {
                page = found;
                lastModified = {};
            }
        }
        if (page != juce::File() && !page.existsAsFile())
            page = InkWellLink::findPage(inkWellRoot, songId, songTitle);
        const auto mod = page.existsAsFile() ? page.getLastModificationTime() : juce::Time();
        if (force || songChanged || mod != lastModified || page == juce::File())
        {
            lastModified = mod;
            show();
        }
    }

    void resolveSong(const juce::File& song)
    {
        songId = {};
        songTitle = {};
        if (song == juce::File())
            return;
        for (const auto& book : Library::loadAll(libraryRoot))
            for (int i = 0; i < (int) book.songs.size(); ++i)
                if (book.songProject(i) == song)
                {
                    songId = book.songs[(size_t) i].id;
                    songTitle = book.songs[(size_t) i].title;
                    return;
                }
    }

    void show()
    {
        auto* vp = viewport();
        const int scroll = vp != nullptr ? vp->getViewPositionY() : 0;
        text.clear();
        const auto body = juce::Font(Pixel::uiFont(17.0f, false));
        const auto tag = Pixel::uiFont(15.0f, true);
        auto put = [this](const juce::String& s, juce::Colour c, const juce::Font& f)
        {
            text.setFont(f);
            text.setColour(juce::TextEditor::textColourId, c);
            text.insertTextAtCaret(s);
        };
        if (page == juce::File())
        {
            subtitle = songTitle.isNotEmpty() ? "no page for \"" + songTitle + "\"" : "no song open";
            put(songTitle.isNotEmpty()
                    ? "No InkWell page is linked to this song yet.\n\nIn InkWell, open the lyrics and click TAPEDECK to link them to \""
                          + songTitle + "\" - or give the page the same title as the song."
                    : "Open a song from the Library to see its lyrics here.\n\n(Lyrics come from InkWell pages linked to TapeDeck songs.)",
                Theme::inkMuted, body);
            repaint();
            return;
        }
        const auto b = InkWellLink::readBody(page);
        subtitle = b.title;
        // Repeats: a tag with nothing under it repeats the last section of the same name.
        std::map<juce::String, juce::StringArray> lastBody;
        for (int i = 0; i < b.lines.size(); ++i)
        {
            const auto line = b.lines[i];
            if (!line.trim().startsWithChar('['))
            {
                put(line + "\n", Theme::inkText, body);
                continue;
            }
            put(line.trim() + "\n", juce::Colour(0xff8c3b5e), tag);
            juce::StringArray sectionLines;
            for (int j = i + 1; j < b.lines.size() && !b.lines[j].trim().startsWithChar('['); ++j)
                if (b.lines[j].trim().isNotEmpty())
                    sectionLines.add(b.lines[j].trim());
            const auto key = InkWellLink::sectionKey(line);
            if (sectionLines.isEmpty() && !key.startsWith("verse") && lastBody.count(key) > 0)
                for (const auto& l : lastBody[key])
                    put(l + "\n", Theme::inkMuted, body);
            else if (!sectionLines.isEmpty())
                lastBody[key] = sectionLines;
        }
        if (vp != nullptr)
            vp->setViewPosition(0, scroll);   // a reload after a save in InkWell keeps your place
        repaint();
    }

    /** TextEditor's internal viewport (JUCE 8 has no accessor). */
    juce::Viewport* viewport()
    {
        for (auto* c : text.getChildren())
            if (auto* v = dynamic_cast<juce::Viewport*>(c))
                return v;
        return nullptr;
    }

    std::function<juce::File()> songFile;
    juce::File libraryRoot, inkWellRoot, page, lastSongFile;
    juce::String songId, songTitle, subtitle;
    juce::Time lastModified;
    int idleTicks = 0;
    juce::TextEditor text;
};
