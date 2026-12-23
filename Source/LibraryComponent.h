#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Library.h"
#include "PixelUI.h"
#include "Theme.h"
#include "sync/SyncConflicts.h"
#include <functional>

/**
 * The start screen: the library as a bookshelf. Thin books are singles, medium EPs, thick LPs,
 * each in a track colour with its title on the spine. Tapping a book opens it on the right
 * (below, in portrait): its songs, OPEN, EDIT, + SONG, DELETE. The dashed + slot after the
 * last book opens a one-screen quick setup (SINGLE / EP / LP, title, songs, tempo, meter, colour);
 * IMPORT and SEND (the selected book) sit together in the top bar.
 * Loose projects from before the library show as a grey book.
 *
 * Keys: Enter / double-click a book opens its first song, 1-9 opens that song, Left/Right pick
 * the previous/next book, F2 edits (title, colour), Delete deletes (asks first). Right-click a book for its
 * menu.
 *
 * Owns no audio: opening, sending and importing are callbacks to MainComponent.
 */
class LibraryComponent : public juce::Component, private juce::Timer
{
public:
    std::function<void(const Library::Book&, int songIndex)> onOpenSong;
    std::function<void(const juce::File& looseProject)> onOpenLoose;
    std::function<void(const Library::Book&, int songIndex)> onSend; // songIndex < 0 = whole book
    std::function<void()> onImport, onSettings, onAbout, onBackToSong;
    // Where the library lives: show it in the file manager / pick another folder (desktop).
    std::function<void()> onOpenFolder, onChangeFolder;
    /** Before a book's files change on disk (delete / remove song): release any open audio. */
    std::function<void(const Library::Book&)> onBookChanging;
    // A song's tempo / time signature is about to change / has changed (from its tag).
    std::function<void(const Library::Book&, int songIndex)> onSongFeelChanging, onSongFeelChanged;
    std::function<void(juce::Component&)> placeDialog;
    // Wi-Fi sync (SyncController): the phone's SYNC button, the footer's "phone synced 2 min ago",
    // and conflict copies on song rows (CONFLICT marker; KEEP MINE / USE <PEER>'S VERSION).
    std::function<void()> onSync;                 // set = SYNC shows in the top bar (phones)
    std::function<bool()> syncEnabled;            // false while recording / playing / syncing
    std::function<juce::String()> syncText;
    std::function<Sync::Conflicts::Words(const Sync::Conflicts::Group&)> conflictWords;
    std::function<void(const Library::Book&, int songIndex, bool useTheirs)> onResolveConflict;

    /** Call after setting onSync / syncText (shows SYNC, starts the footer's refresh). */
    void syncChanged()
    {
        syncButton.setVisible((bool) onSync);
        syncButton.setEnabled(!syncEnabled || syncEnabled());
        shownSyncText = syncText ? syncText() : juce::String();
        if (!isTimerRunning()) startTimer(1000);
        resized();
        repaint();
    }

    /** Selects the book in <root>/<folderName> (the sync result's SHOW buttons). */
    void selectBookFolder(const juce::String& folderName)
    {
        for (int i = 0; i < (int) books.size(); ++i)
            if (books[(size_t) i].folder.getFileName() == folderName)
                select(i);
    }

    /** Test hook: conflict copies counted on the selected book's song rows. */
    int conflictMarkersShown() const
    {
        int n = 0;
        for (auto* r : panel.songRows) n += r->conflicts > 0 ? 1 : 0;
        return n;
    }
    juce::String selectedBookTitle() const { return selected >= 0 && selected < (int) books.size() ? books[(size_t) selected].title : juce::String(); }
    bool syncButtonShown() const { return syncButton.isVisible(); }
    bool syncButtonEnabled() const { return syncButton.isEnabled(); }
    juce::Rectangle<int> syncButtonBounds() const { return syncButton.getBounds(); }
    juce::String footerSyncText() const { return shownSyncText; }
    LibraryComponent(juce::File libraryRoot, juce::File looseProjectsFolder)
        : root(std::move(libraryRoot)), looseFolder(std::move(looseProjectsFolder))
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);

        auto setup = [this](juce::TextButton& b, const juce::String& text, std::function<void()> action, bool gold = false)
        {
            b.setButtonText(text);
            b.onClick = std::move(action);
            if (gold)
            {
                b.setColour(juce::TextButton::buttonColourId, Theme::goldLight);
                b.setColour(juce::TextButton::textColourOffId, Theme::ink);
            }
            addAndMakeVisible(b);
        };
        setup(importButton, "IMPORT", [this] { if (onImport) onImport(); });
        importButton.setTooltip("Bring in a .tdbook (a book sent from your phone or another PC)");
        setup(sendButton, "SEND", [this] { sendSelected(-1); });
        sendButton.setTooltip("Send the selected book as one .tdbook file (to your phone or another PC)");
        setup(settingsButton, "SETTINGS", [this] { if (onSettings) onSettings(); });
        setup(aboutButton, "?", [this] { if (onAbout) onAbout(); });
        aboutButton.setTooltip("About TapeDeck / licences");
        setup(syncButton, "SYNC", [this] { if (onSync) onSync(); });
        syncButton.setTooltip("Sync this library with TapeDeck on your PC, over Wi-Fi");
        syncButton.setVisible(false);
        setup(backButton, "< BACK TO SONG", [this] { if (onBackToSong) onBackToSong(); });
        backButton.setVisible(false);
        setup(openFolderButton, "OPEN FOLDER", [this] { if (onOpenFolder) onOpenFolder(); });
        setup(changeFolderButton, "CHANGE...", [this] { if (onChangeFolder) onChangeFolder(); });
       #if JUCE_ANDROID || JUCE_IOS
        // Phones: the folder is fixed (Documents); the Files app shows it. SEND moves books.
        openFolderButton.setVisible(false);
        changeFolderButton.setVisible(false);
       #endif

        shelf.owner = this;
        viewport.setViewedComponent(&shelf, false);
        viewport.setScrollBarsShown(true, false);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::nonHover);
        addAndMakeVisible(viewport);

        panel.owner = this;
        addAndMakeVisible(panel);

        reload();
    }

    ~LibraryComponent() override { viewport.setViewedComponent(nullptr, false); }

    void setCanGoBack(bool canGoBack, const juce::String& songTitle = {})
    {
        backButton.setVisible(canGoBack);
        backButton.setButtonText("< BACK TO " + (songTitle.isNotEmpty() ? songTitle.toUpperCase() : juce::String("SONG")));
        resized();
    }

    /** Re-reads the shelf (after imports, saves). Keeps the selection by book id. */
    void reload(const juce::String& selectId = {})
    {
        const auto keep = selectId.isNotEmpty() ? selectId : (selected >= 0 && selected < (int) books.size() ? books[(size_t) selected].id : juce::String());
        root.createDirectory();
        books = Library::loadAll(root);
        looseFiles = looseFolder.findChildFiles(juce::File::findFiles, false, "*.dawproj");
        std::sort(looseFiles.begin(), looseFiles.end(), [](const juce::File& a, const juce::File& b) { return a.getLastModificationTime() > b.getLastModificationTime(); });
        selected = books.empty() ? (looseFiles.isEmpty() ? -1 : looseIndex()) : 0;
        for (int i = 0; i < (int) books.size(); ++i)
            if (books[(size_t) i].id == keep)
                selected = i;
        shelf.layoutBooks();
        panel.refresh();
        repaint();
    }

    void startNewBook(Library::Kind kind) { showNewBook(kind); }
    /** File > New Book (Ctrl+N): the kind picked last time, like the + slot. */
    void startNewBook() { showNewBook(lastNewKind); }
    /** Test hook (--ui-edit-book): the selected book's EDIT BOOK panel. */
    void testEditBook(const juce::String& newTitle = {})
    {
        editSelected();
        if (newBook != nullptr && newTitle.isNotEmpty())
        {
            newBook->title.setText(newTitle, false);
            newBook->colour = 4;
            newBook->create.triggerClick();
        }
    }

    /** Test hook (--ui-new-book): the + slot's panel, optionally switching its KIND chip and
        pressing CREATE, so headless runs cover the same path as the clicks. */
    void testNewBook(Library::Kind switchTo, bool create)
    {
        showNewBook(lastNewKind);
        if (newBook != nullptr)
            newBook->setKind(switchTo);
        if (create)
            createFromPanel();
    }

    juce::File getRoot() const { return root; }
    void setRoot(const juce::File& newRoot)
    {
        root = newRoot;
        selected = -1;
        reload();
        resized();
    }

    /** The library folder as the user would find it (phones: in the Files app). */
    juce::String locationText() const
    {
        auto path = root.getFullPathName();
       #if JUCE_ANDROID
        for (auto prefix : {"/storage/emulated/0/", "/sdcard/"})
            if (path.startsWith(prefix))
                return "PHONE STORAGE > " + path.fromFirstOccurrenceOf(prefix, false, false).replace("/", " > ");
       #endif
        return path;
    }

    /** Android back: closes the quick-setup panel. False = nothing to close here. */
    bool handleBack()
    {
        if (newBook != nullptr)
        {
            closeNewBook();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::menuBar);
        auto bar = getLocalBounds().removeFromTop(barH);
        g.setColour(Theme::wood);
        g.fillRect(bar);
        g.setColour(Theme::ink);
        g.fillRect(bar.removeFromBottom(Pixel::line));
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(16.0f));
        g.drawText("LIBRARY", titleBounds, juce::Justification::centredLeft, false);
        g.setColour(Theme::goldPale);
        g.setFont(Pixel::uiFont(11.0f, false));
        const int songs = [this] { int n = 0; for (auto& b : books) n += (int) b.songs.size(); return n; }();
        g.drawText(juce::String((int) books.size()) + (books.size() == 1 ? " RELEASE  -  " : " RELEASES  -  ") + juce::String(songs) + (songs == 1 ? " SONG" : " SONGS"),
                   titleBounds.translated(0, 18), juce::Justification::centredLeft, false);

        // Footer: where everything is saved.
        auto foot = footerBounds;
        g.setColour(Theme::wood);
        g.fillRect(foot);
        g.setColour(Theme::ink);
        g.fillRect(foot.removeFromTop(Pixel::line));
        foot = foot.reduced(12, 0).withRight(openFolderButton.isVisible() ? openFolderButton.getX() - 10 : foot.getRight() - 12);
        if (shownSyncText.isNotEmpty())
        {
            // "phone synced 2 min ago" / "last synced ...": right end of the footer
            const auto f = Pixel::uiFont(11.0f, false);
            const int w = juce::jmin(foot.getWidth() / 2, juce::GlyphArrangement::getStringWidthInt(f, shownSyncText) + 20);
            g.setColour(Theme::goldPale);
            g.setFont(f);
            g.drawText(shownSyncText, foot.removeFromRight(w), juce::Justification::centredRight, true);
        }
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(8.0f));
        const int labelW = juce::GlyphArrangement::getStringWidthInt(Pixel::displayFont(8.0f), "SAVED IN") + 12;
        g.drawText("SAVED IN", foot.removeFromLeft(labelW), juce::Justification::centredLeft, false);
        g.setColour(Theme::textOnWood);
        g.setFont(Pixel::uiFont(11.0f, false));
        // Long paths: keep the end (the folder names matter more than the drive).
        auto text = locationText();
        const auto font = Pixel::uiFont(11.0f, false);
        while (text.length() > 8 && juce::GlyphArrangement::getStringWidthInt(font, text) > foot.getWidth())
            text = "..." + text.substring(4);
        g.drawText(text, foot, juce::Justification::centredLeft, false);
    }

    void resized() override
    {
        // Narrow (phone upright): title on its own row, buttons on a second row.
        const bool twoRows = getWidth() < 700;
        barH = twoRows ? barHeight + 52 : barHeight;
        auto area = getLocalBounds();
        auto bar = area.removeFromTop(barH).reduced(10, 8);
        const bool narrow = getWidth() < 900;
        auto titleRow = twoRows ? bar.removeFromTop(44) : juce::Rectangle<int>();
        auto right = bar;
        auto place = [&right](juce::Component& c, int w) { c.setBounds(right.removeFromRight(w)); right.removeFromRight(6); };
        if (twoRows)
        {
            // Equal buttons across the second row (new books: the + slot on the shelf).
            std::vector<juce::Component*> row { &importButton, &sendButton };
            if (syncButton.isVisible()) row.push_back(&syncButton);
            row.push_back(&settingsButton);
            const int gap = 6, n = (int) row.size(), w = (bar.getWidth() - (n - 1) * gap) / n;
            for (auto* b : row)
            {
                b->setBounds(bar.removeFromLeft(w));
                bar.removeFromLeft(gap);
            }
            aboutButton.setBounds(titleRow.removeFromRight(44).reduced(0, 2));
            titleRow.removeFromRight(8);
            if (backButton.isVisible())
            {
                backButton.setBounds(titleRow.removeFromRight(juce::jmin(220, titleRow.getWidth() / 2)).reduced(0, 2));
                titleRow.removeFromRight(8);
            }
            titleBounds = titleRow.withTrimmedLeft(4).withHeight(22);
        }
        else
        {
        place(aboutButton, 44);
        place(settingsButton, narrow ? 92 : 104);
        if (syncButton.isVisible())
            place(syncButton, narrow ? 76 : 88);   // phones: >= 44 px tall (the bar row)
        right.removeFromRight(8);
        place(sendButton, narrow ? 68 : 80);
        place(importButton, narrow ? 80 : 96);
        if (backButton.isVisible())
        {
            const int w = juce::jmin(220, juce::jmax(140, right.getWidth() - 150));
            backButton.setBounds(bar.getX(), bar.getY(), w, bar.getHeight());
            titleBounds = {backButton.getRight() + 12, bar.getY() - 2, juce::jmax(0, right.getRight() - backButton.getRight() - 12), 22};
        }
        else
            titleBounds = {bar.getX() + 4, bar.getY() - 2, right.getWidth(), 22};
        }

        footerBounds = area.removeFromBottom(footerHeight);
        {
            auto f = footerBounds.reduced(10, 6);
            changeFolderButton.setBounds(f.removeFromRight(104));
            f.removeFromRight(6);
            openFolderButton.setBounds(f.removeFromRight(128));
        }
        area.reduce(10, 10);
        if (getWidth() >= getHeight())
        {
            panel.setBounds(area.removeFromRight(juce::jlimit(340, 470, area.getWidth() * 2 / 5)));
            area.removeFromRight(10);
        }
        else
        {
            panel.setBounds(area.removeFromBottom(area.getHeight() * 11 / 20));
            area.removeFromBottom(10);
        }
        viewport.setBounds(area);
        shelf.layoutBooks();
        if (newBook != nullptr)
            layoutNewBook();
    }

private:
    static constexpr int barHeight = 60, footerHeight = 40;
    juce::Rectangle<int> footerBounds;
    juce::TextButton openFolderButton, changeFolderButton;
    int barH = barHeight;
    juce::File root, looseFolder;
    std::vector<Library::Book> books;
    juce::Array<juce::File> looseFiles;
    int selected = -1;
    juce::Rectangle<int> titleBounds;
    juce::TextButton importButton, sendButton, settingsButton, aboutButton, backButton, syncButton;
    juce::String shownSyncText;

    void timerCallback() override
    {
        // the footer's "2 min ago" ages; SYNC is off while recording / playing / syncing
        const bool enabled = !syncEnabled || syncEnabled();
        if (syncButton.isEnabled() != enabled) syncButton.setEnabled(enabled);
        const auto t = syncText ? syncText() : juce::String();
        if (t != shownSyncText) { shownSyncText = t; repaint(footerBounds); }
    }

    int looseIndex() const { return (int) books.size(); } // the grey "loose projects" book
    bool looseSelected() const { return selected == looseIndex() && !looseFiles.isEmpty(); }

    // ---------------------------------------------------------------- the shelf

    struct Shelf : public juce::Component, public juce::SettableTooltipClient
    {
        LibraryComponent* owner = nullptr;
        struct Spine { juce::Rectangle<int> r; int index; };
        std::vector<Spine> spines;
        std::vector<int> plankYs;
        juce::Rectangle<int> addSlot;   // the dashed "+" at the end: a new book
        bool addHover = false;
        static constexpr int rowHeight = 192, bookHeight = 160, plank = 12;

        static int spineWidth(Library::Kind k) { return k == Library::Kind::single ? 34 : k == Library::Kind::ep ? 54 : 82; }

        void layoutBooks()
        {
            if (owner == nullptr)
                return;
            const int width = juce::jmax(200, owner->viewport.getMaximumVisibleWidth());
            spines.clear();
            plankYs.clear();
            int x = 10, y = 10;
            auto placeSpine = [&](int w, int h, int index)
            {
                if (x + w > width - 10 && x > 10)
                {
                    plankYs.push_back(y + bookHeight);
                    x = 10;
                    y += rowHeight;
                }
                spines.push_back({{x, y + bookHeight - h, w, h}, index});
                x += w + 8;
            };
            for (int i = 0; i < (int) owner->books.size(); ++i)
            {
                const auto& b = owner->books[(size_t) i];
                // Small height variety (stable per book) so the shelf doesn't look like a bar chart.
                const int h = bookHeight - (int) (std::hash<std::string>{}(b.id.toStdString()) % 18);
                placeSpine(spineWidth(b.kind), h, i);
            }
            if (!owner->looseFiles.isEmpty())
                placeSpine(64, bookHeight - 10, owner->looseIndex());
            // The empty outline after the last book: click it for a new one (same as InkWell).
            if (x + addWidth > width - 10 && x > 10) { plankYs.push_back(y + bookHeight); x = 10; y += rowHeight; }
            addSlot = {x, y + 8, addWidth, bookHeight - 8};
            plankYs.push_back(y + bookHeight);
            // Empty shelves down to the bottom of the view, so it reads as a bookcase.
            const int viewH = owner->viewport.getMaximumVisibleHeight();
            for (int py = y + bookHeight + rowHeight; py + plank < viewH; py += rowHeight)
                plankYs.push_back(py);
            setSize(width, juce::jmax(y + rowHeight + 10, viewH));
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            for (int py : plankYs)
            {
                g.setColour(Theme::ink);
                g.fillRect(0, py, getWidth(), plank);
                g.setColour(Theme::wood);
                g.fillRect(2, py + 2, getWidth() - 4, plank - 4);
                g.setColour(Theme::bevelLight(Theme::wood));
                g.fillRect(2, py + 2, getWidth() - 4, 2);
            }
            if (!addSlot.isEmpty())
            {
                const auto a = addSlot;
                g.setColour(Theme::ink.withAlpha(addHover ? 0.25f : 0.12f));
                g.fillRect(a);
                g.setColour(addHover ? Theme::goldLight : Theme::goldPale.withAlpha(0.6f));
                for (int i = 0; i < a.getWidth(); i += 8)
                {
                    g.fillRect(a.getX() + i, a.getY(), juce::jmin(4, a.getWidth() - i), 2);
                    g.fillRect(a.getX() + i, a.getBottom() - 2, juce::jmin(4, a.getWidth() - i), 2);
                }
                for (int i = 0; i < a.getHeight(); i += 8)
                {
                    g.fillRect(a.getX(), a.getY() + i, 2, juce::jmin(4, a.getHeight() - i));
                    g.fillRect(a.getRight() - 2, a.getY() + i, 2, juce::jmin(4, a.getHeight() - i));
                }
                g.setFont(Pixel::displayFont(16.0f));
                g.drawText("+", a, juce::Justification::centred, false);
            }
            for (const auto& s : spines)
                paintSpine(g, s);
        }

        void paintSpine(juce::Graphics& g, const Spine& s)
        {
            const bool loose = s.index == owner->looseIndex();
            const auto& title = loose ? juce::String("OLDER") : owner->books[(size_t) s.index].title;
            const auto colour = loose ? Theme::slate.withSaturation(0.05f) : Theme::trackColour(owner->books[(size_t) s.index].colour);
            auto r = s.r;
            if (s.index == hovered && s.index != owner->selected)
                r = r.translated(0, -4); // lifts a little under the mouse
            if (s.index == owner->selected)
            {
                g.setColour(Theme::goldLight);
                g.fillRect(r.expanded(4).withBottom(r.getBottom()));
            }
            Pixel::frame(g, r, colour);
            // Gold bands near the top and bottom of the spine.
            g.setColour(Theme::goldLight.withAlpha(0.9f));
            g.fillRect(r.getX() + 2, r.getY() + 12, r.getWidth() - 4, 4);
            g.fillRect(r.getX() + 2, r.getBottom() - 16, r.getWidth() - 4, 4);
            // Title up the spine.
            juce::Graphics::ScopedSaveState state(g);
            const auto c = r.getCentre().toFloat();
            g.addTransform(juce::AffineTransform::rotation(-juce::MathConstants<float>::halfPi, c.x, c.y));
            const auto textArea = juce::Rectangle<float>((float) r.getHeight() - 44.0f, (float) r.getWidth() - 6.0f).withCentre(c);
            g.setColour(Theme::ink.withAlpha(0.45f));
            g.setFont(Pixel::displayFont(8.0f));
            g.drawText(title.toUpperCase(), textArea.translated(1.0f, 1.0f), juce::Justification::centred, true);
            g.setColour(Theme::textOnWood);
            g.drawText(title.toUpperCase(), textArea, juce::Justification::centred, true);
        }

        int spineAt(juce::Point<int> p) const
        {
            for (const auto& s : spines)
                if (s.r.expanded(4).contains(p))
                    return s.index;
            return -1;
        }

        void mouseUp(const juce::MouseEvent& e) override
        {
            if (e.mouseWasDraggedSinceMouseDown() && e.getDistanceFromDragStart() > 10)
                return; // that was a scroll
            const int index = spineAt(e.getPosition());
            owner->grabKeyboardFocus(); // so Enter / arrows work right after a click
            if (index < 0)
            {
                if (addSlot.expanded(4).contains(e.getPosition()) && !e.mods.isPopupMenu())
                    owner->showNewBook(owner->lastNewKind);
                return;
            }
            owner->select(index);
            if (e.mods.isPopupMenu() || Pixel::isLongPress(e))
                owner->bookMenu();
        }

        void mouseDoubleClick(const juce::MouseEvent& e) override
        {
            // Double-click a book = open it (its first song), like double-clicking a file.
            if (const int index = spineAt(e.getPosition()); index >= 0 && !e.mods.isPopupMenu())
            {
                owner->select(index);
                owner->openSelected();
            }
        }

        void mouseMove(const juce::MouseEvent& e) override
        {
            const int index = spineAt(e.getPosition());
            const bool overAdd = index < 0 && addSlot.expanded(4).contains(e.getPosition());
            setMouseCursor(index >= 0 || overAdd ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
            if (index != hovered || overAdd != addHover)
            {
                setTooltip(overAdd ? "New book: a single, an EP or an LP (Ctrl+N)" : juce::String());
                hovered = index;
                addHover = overAdd;
                repaint();
            }
        }

        void mouseExit(const juce::MouseEvent&) override
        {
            hovered = -1;
            addHover = false;
            repaint();
        }

        int hovered = -1;
        static constexpr int addWidth = 54;
    };

    // ---------------------------------------------------------------- the open book

    struct SongRow : public juce::Button
    {
        juce::String number, title, detail, feel;
        bool empty = false, feelDiffers = false, locked = false;
        int conflicts = 0;   // conflict copies in this song's folder (Wi-Fi sync)
        std::function<void()> onTap, onMenu, onFeel;
        juce::Rectangle<int> feelBounds, conflictBounds;
        SongRow() : juce::Button("song") {}

        static void drawLock(juce::Graphics& g, juce::Rectangle<int> r, juce::Colour c)
        {
            // 7x8 pixel padlock.
            const int u = 2;
            auto b = juce::Rectangle<int>(7 * u, 8 * u).withCentre(r.getCentre());
            g.setColour(c);
            g.fillRect(b.getX(), b.getY() + 3 * u, 7 * u, 5 * u);
            g.fillRect(b.getX() + u, b.getY(), 5 * u, u);
            g.fillRect(b.getX() + u, b.getY(), u, 3 * u);
            g.fillRect(b.getX() + 5 * u, b.getY(), u, 3 * u);
        }

        void resized() override
        {
            const auto font = Pixel::displayFont(8.0f);
            const int w = juce::GlyphArrangement::getStringWidthInt(font, feel) + 20 + (locked ? 22 : 0);
            // The tempo tag is tapped: 44 px tall on touch (rows are 56 there).
            feelBounds = getLocalBounds().reduced(10, 0).withTrimmedRight(Pixel::touchUi ? 84 : 96).removeFromRight(w)
                             .withSizeKeepingCentre(Pixel::touchUi ? juce::jmax(w, 64) : w, Pixel::touchUi ? 44 : 26);
            conflictBounds = {};
            if (conflicts > 0)
            {
                // a small red CONFLICT tag left of the tempo tag; tap it (touch: 44 px) for the choice
                const int cw = juce::GlyphArrangement::getStringWidthInt(font, "CONFLICT") + 16;
                conflictBounds = juce::Rectangle<int>(feelBounds.getX() - 8 - cw, 0, cw, getHeight())
                                     .withSizeKeepingCentre(cw, Pixel::touchUi ? 44 : 22);
            }
        }

        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds();
            Pixel::frame(g, r, down ? Theme::goldPale : over ? Theme::fieldFocus : Theme::paperLight, !down);
            r.reduce(10, 0);
            g.setColour(Theme::inkMuted);
            g.setFont(Pixel::displayFont(8.0f));
            g.drawText(number, r.removeFromLeft(30), juce::Justification::centredLeft, false);
            g.setFont(Pixel::uiFont(10.0f, false));
            g.setColour(Theme::inkMuted);
            g.drawText(detail, r.removeFromRight(Pixel::touchUi ? 84 : 96), juce::Justification::centredRight, false);
            if (feel.isNotEmpty())
            {
                // Tempo / time tag: gold when this song differs from the book. Tap to change.
                Pixel::box(g, feelBounds, feelDiffers ? Theme::gold : Theme::paper);
                auto tag = feelBounds.reduced(8, 0);
                if (locked)
                {
                    drawLock(g, tag.removeFromRight(16), Theme::ink);
                    tag.removeFromRight(4);
                }
                g.setColour(Theme::ink);
                g.setFont(Pixel::displayFont(8.0f));
                g.drawText(feel, tag, juce::Justification::centred, false);
                r.setRight(feelBounds.getX() - 8);
            }
            if (!conflictBounds.isEmpty())
            {
                Pixel::box(g, conflictBounds.withSizeKeepingCentre(conflictBounds.getWidth(), 22), Theme::rec);
                g.setColour(Theme::textOnWood);
                g.setFont(Pixel::displayFont(8.0f));
                g.drawText("CONFLICT", conflictBounds, juce::Justification::centred, false);
                r.setRight(conflictBounds.getX() - 8);
            }
            g.setColour(empty ? Theme::inkMuted : Theme::inkHeading);
            g.setFont(Pixel::uiFont(14.0f));
            g.drawText(title, r, juce::Justification::centredLeft, true);
        }
        void mouseUp(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() || Pixel::isLongPress(e)
                || (!conflictBounds.isEmpty() && conflictBounds.expanded(4).contains(e.getMouseDownPosition()) && e.mouseWasClicked()))
            {
                setState(juce::Button::buttonNormal);
                if (onMenu) onMenu();
                return;
            }
            if (feelBounds.expanded(4).contains(e.getMouseDownPosition()) && e.mouseWasClicked() && onFeel)
            {
                setState(juce::Button::buttonNormal);
                onFeel();
                return;
            }
            juce::Button::mouseUp(e);
        }
        void clicked() override { if (onTap) onTap(); }
    };

    struct Panel : public juce::Component
    {
        LibraryComponent* owner = nullptr;
        juce::Viewport list;
        juce::Component rows;
        juce::OwnedArray<SongRow> songRows;
        juce::TextButton open{"OPEN"}, addSong{"+ SONG"}, rename{"EDIT"}, remove{"DELETE"};
        juce::Rectangle<int> header;

        Panel()
        {
            list.setViewedComponent(&rows, false);
            list.setScrollBarsShown(true, false);
            list.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::nonHover);
            addAndMakeVisible(list);
            for (auto* b : {&open, &addSong, &rename, &remove})
                addAndMakeVisible(*b);
            open.setColour(juce::TextButton::buttonColourId, Theme::goldLight);
            open.setColour(juce::TextButton::textColourOffId, Theme::ink);
            open.setTooltip("Open the first song (Enter, or double-click the book)");
            rename.setTooltip("Edit the book's title and colour (F2)");
            addSong.setTooltip("Add a song to this book");
            remove.setTooltip("Delete this book - it goes to a backup first (Del)");
            remove.setColour(juce::TextButton::buttonColourId, Theme::rec.withMultipliedBrightness(0.8f));
            remove.setColour(juce::TextButton::textColourOffId, Theme::textOnWood);
            open.onClick = [this] { owner->openSelected(); };
            addSong.onClick = [this] { owner->addSongToSelected(); };
            rename.onClick = [this] { owner->editSelected(); };
            remove.onClick = [this] { owner->deleteSelected(); };
        }
        ~Panel() override { list.setViewedComponent(nullptr, false); }

        const Library::Book* book() const
        {
            return owner != nullptr && owner->selected >= 0 && owner->selected < (int) owner->books.size() ? &owner->books[(size_t) owner->selected] : nullptr;
        }

        void refresh()
        {
            songRows.clear();
            const auto* b = book();
            const bool loose = owner != nullptr && owner->looseSelected();
            if (b != nullptr)
                for (int i = 0; i < (int) b->songs.size(); ++i)
                {
                    auto* row = songRows.add(new SongRow());
                    row->number = juce::String(i + 1) + ".";
                    row->title = b->songs[(size_t) i].title;
                    row->empty = !b->songHasContent(i);
                    row->detail = row->empty ? juce::String("EMPTY") : b->songProject(i).getLastModificationTime().formatted("%d %b").toUpperCase();
                    row->feel = juce::String(juce::roundToInt(b->songTempo(i))) + "  " + juce::String(b->songBeats(i)) + "/" + juce::String(b->songUnit(i));
                    row->feelDiffers = b->songFeelDiffers(i);
                    row->locked = b->songHasRecordings(i);
                    row->conflicts = Sync::Conflicts::countInSong(b->songFolder(i));
                    row->onTap = [this, i] { owner->openSelectedSong(i); };
                    row->onMenu = [this, i] { owner->songMenu(i); };
                    row->onFeel = [this, i] { owner->editSongFeel(i); };
                    rows.addAndMakeVisible(row);
                }
            else if (loose)
                for (int i = 0; i < owner->looseFiles.size(); ++i)
                {
                    auto* row = songRows.add(new SongRow());
                    const auto f = owner->looseFiles[i];
                    row->number = juce::String(i + 1) + ".";
                    row->title = f.getFileNameWithoutExtension();
                    row->detail = f.getLastModificationTime().formatted("%d %b").toUpperCase();
                    row->onTap = [this, f] { if (owner->onOpenLoose) owner->onOpenLoose(f); };
                    row->onMenu = [this, i] { owner->looseMenu(i); };
                    rows.addAndMakeVisible(row);
                }
            const bool hasBook = b != nullptr;
            addSong.setVisible(hasBook && (int) b->songs.size() < Library::songCountRange(b->kind).getEnd());
            for (auto* btn : {&open, &rename, &remove})
                btn->setVisible(hasBook);
            owner->sendButton.setEnabled(hasBook);
            resized();
            repaint();
        }

        void paint(juce::Graphics& g) override
        {
            const auto* b = book();
            const bool loose = owner != nullptr && owner->looseSelected();
            const auto accent = b != nullptr ? Theme::trackColour(b->colour) : Theme::slate;
            Pixel::frame(g, getLocalBounds(), Theme::paper);
            g.setColour(accent);
            g.fillRect(getLocalBounds().reduced(Pixel::line).removeFromTop(6));
            if (b == nullptr && !loose)
            {
                g.setColour(Theme::inkMuted);
                g.setFont(Pixel::uiFont(13.0f, false));
                g.drawFittedText("Your releases live here.\n\nStart one with the dashed + on the shelf: a single (one song), an EP (2-6) or an LP (7-20). "
                                 "Each song opens in the deck; everything is saved inside its book, so a book can be "
                                 "sent between phone and PC in one file (SEND / IMPORT).",
                                 getLocalBounds().reduced(20), juce::Justification::centred, 10);
                return;
            }
            auto h = header;
            g.setColour(Theme::inkHeading);
            g.setFont(Pixel::displayFont(16.0f));
            g.drawText((loose ? juce::String("LOOSE PROJECTS") : b->title).toUpperCase(), h.removeFromTop(22), juce::Justification::centredLeft, true);
            h.removeFromTop(6);
            g.setColour(Theme::inkMuted);
            g.setFont(Pixel::uiFont(11.0f, false));
            if (loose)
                g.drawText("Saved before the library existed. They open as before.", h.removeFromTop(16), juce::Justification::centredLeft, true);
            else
            {
                const auto info = juce::String(juce::roundToInt(b->tempo)) + " BPM  -  " + juce::String(b->beatsPerMeasure) + "/" + juce::String(b->beatUnit)
                                  + "  -  EDITED " + b->modified.formatted("%d %b %Y").toUpperCase();
                g.drawText(info, h.removeFromTop(16), juce::Justification::centredLeft, true);
                const auto tag = Library::kindLabel(b->kind) + "  -  " + juce::String((int) b->songs.size()) + (b->songs.size() == 1 ? " SONG" : " SONGS");
                g.setFont(Pixel::displayFont(8.0f));
                const int tw = juce::GlyphArrangement::getStringWidthInt(Pixel::displayFont(8.0f), tag) + 12;
                juce::Rectangle<int> chip(header.getRight() - tw, header.getY() + 30, tw, 16);
                Pixel::box(g, chip, Theme::goldLight);
                g.setColour(Theme::ink);
                g.drawText(tag, chip, juce::Justification::centred, false);
            }
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(14).withTrimmedTop(6);
            header = area.removeFromTop(48);
            area.removeFromTop(8);
            auto buttons = area.removeFromBottom(44);
            area.removeFromBottom(8);
            // OPEN | EDIT | + SONG   ...   DELETE (set apart, so it isn't hit by accident).
            const int n = addSong.isVisible() ? 4 : 3;
            const int gap = 6, apart = 18;
            const int w = (buttons.getWidth() - (n - 2) * gap - apart) / n;
            for (auto* b : {&open, &rename, &addSong})
                if (b->isVisible())
                {
                    b->setBounds(buttons.removeFromLeft(w));
                    buttons.removeFromLeft(gap);
                }
            remove.setBounds(buttons.removeFromRight(w));
            list.setBounds(area);
            const int rowW = list.getMaximumVisibleWidth() - 4;
            int y = 0;
            const int rowH = Pixel::touchUi ? 56 : 44;
            for (auto* r : songRows)
            {
                r->setBounds(0, y, rowW, rowH);
                y += rowH + 4;
            }
            rows.setSize(rowW, juce::jmax(y, 1));
        }
    };

    // ---------------------------------------------------------------- quick setup

    struct NewBookPanel : public juce::Component
    {
        Library::Kind kind;
        juce::TextEditor title;
        juce::TextButton minus{"-"}, plus{"+"}, tempoTap{"TAP"}, cancel{"CANCEL"}, create{"CREATE"};
        juce::TextEditor tempo;
        juce::OwnedArray<juce::TextButton> meters, kinds;
        int songs = 4, colour = 0, meterIndex = 0;
        std::function<void()> onKindChanged;
        juce::Array<double> taps;
        std::function<void()> onCancel, onCreate, onSameAsBook;
        std::vector<juce::Rectangle<int>> chips;
        // Feel mode: just TEMPO + METER for one song (tap a song's tag).
        bool feelOnly = false, hasRecordings = false;
        // Edit mode (EDIT / F2 on a book): just TITLE + COLOUR. No delete here (that's on the card).
        bool editOnly = false;
        juce::String heading;
        juce::TextButton sameAsBook{"BOOK DEFAULT"};
        int otherBeats = 4, otherUnit = 4; // a meter that isn't one of the chips
        juce::Rectangle<int> songsValue;
        static constexpr int labelW = 96;

        explicit NewBookPanel(Library::Kind k, int defaultColour) : kind(k), songs(Library::defaultSongCount(k)), colour(defaultColour)
        {
            title.setText(k == Library::Kind::single ? "New Single" : k == Library::Kind::ep ? "New EP" : "New LP", false);
            title.setSelectAllWhenFocused(true);
            // Enter (or a tap elsewhere on the panel) puts the phone keyboard away.
            title.onReturnKey = [this] { unfocusAllComponents(); };
            title.setFont(Pixel::uiFont(16.0f));
            title.applyFontToAllText(Pixel::uiFont(16.0f)); // the starting name too, not just typed text
            tempo.setText("120", false);
            tempo.setInputRestrictions(5, "0123456789.");
            Pixel::numberField(tempo, Pixel::uiFont(16.0f));
            tempo.setJustification(juce::Justification::centred);
            tempo.onReturnKey = [this] { unfocusAllComponents(); };
            for (auto* c : {(juce::Component*) &title, (juce::Component*) &tempo, (juce::Component*) &tempoTap, (juce::Component*) &cancel, (juce::Component*) &create})
                addAndMakeVisible(c);
            // Always children: the KIND chips can switch a single to an EP/LP.
            addChildComponent(minus);
            addChildComponent(plus);
            minus.setVisible(kind != Library::Kind::single);
            plus.setVisible(kind != Library::Kind::single);
            const auto range = Library::songCountRange(kind);
            minus.onClick = [this, range] { songs = juce::jmax(range.getStart(), songs - 1); repaint(); };
            plus.onClick = [this, range] { songs = juce::jmin(range.getEnd(), songs + 1); repaint(); };
            tempoTap.onClick = [this]
            {
                const double now = juce::Time::getMillisecondCounterHiRes();
                if (!taps.isEmpty() && now - taps.getLast() > 2000.0)
                    taps.clear();
                taps.add(now);
                if (taps.size() >= 2)
                {
                    const double bpm = 60000.0 * (taps.size() - 1) / (taps.getLast() - taps.getFirst());
                    tempo.setText(juce::String(juce::jlimit(30.0, 300.0, bpm), 1), false);
                }
            };
            // KIND: SINGLE / EP / LP (the + slot opens one panel for all three).
            for (auto k : {Library::Kind::single, Library::Kind::ep, Library::Kind::lp})
            {
                auto* b = kinds.add(new juce::TextButton(Library::kindLabel(k)));
                b->onClick = [this, k] { setKind(k); };
                addAndMakeVisible(b);
            }
            updateKinds();
            for (auto m : {"4/4", "3/4", "6/8", "5/4"})
            {
                auto* b = meters.add(new juce::TextButton(m));
                b->setClickingTogglesState(false);
                const int index = meters.size() - 1;
                b->onClick = [this, index] { meterIndex = index; updateMeters(); };
                addAndMakeVisible(b);
            }
            updateMeters();
            create.setColour(juce::TextButton::buttonColourId, Theme::goldLight);
            create.setColour(juce::TextButton::textColourOffId, Theme::ink);
            cancel.onClick = [this] { if (onCancel) onCancel(); };
            create.onClick = [this] { if (onCreate) onCreate(); };
        }

        static juce::String defaultTitle(Library::Kind k)
        {
            return k == Library::Kind::single ? "New Single" : k == Library::Kind::ep ? "New EP" : "New LP";
        }

        void setKind(Library::Kind k)
        {
            if (k == kind)
                return;
            if (title.getText() == defaultTitle(kind))
            {
                title.setText(defaultTitle(k), false);
                title.applyFontToAllText(Pixel::uiFont(16.0f));
            }
            kind = k;
            songs = Library::defaultSongCount(k);
            minus.setVisible(k != Library::Kind::single);
            plus.setVisible(k != Library::Kind::single);
            const auto range = Library::songCountRange(kind);
            minus.onClick = [this, range] { songs = juce::jmax(range.getStart(), songs - 1); repaint(); };
            plus.onClick = [this, range] { songs = juce::jmin(range.getEnd(), songs + 1); repaint(); };
            updateKinds();
            if (onKindChanged) onKindChanged();
            resized();
            repaint();
        }

        void updateKinds()
        {
            const Library::Kind order[] = {Library::Kind::single, Library::Kind::ep, Library::Kind::lp};
            for (int i = 0; i < kinds.size(); ++i)
            {
                const bool on = order[i] == kind;
                kinds[i]->setColour(juce::TextButton::buttonColourId, on ? Theme::goldLight : Theme::wood);
                kinds[i]->setColour(juce::TextButton::textColourOffId, on ? Theme::ink : Theme::textOnWood);
            }
        }

        void makeFeelEditor(const juce::String& songTitle, double bpm, int beatsPerMeasure, int beatUnit, bool recorded, bool differs)
        {
            feelOnly = true;
            hasRecordings = recorded;
            heading = songTitle;
            for (auto* c : {(juce::Component*) &title, (juce::Component*) &minus, (juce::Component*) &plus})
                c->setVisible(false);
            for (auto* k : kinds)
                k->setVisible(false);
            tempo.setText(juce::String(bpm, std::abs(bpm - std::round(bpm)) < 0.05 ? 0 : 1), false);
            otherBeats = beatsPerMeasure;
            otherUnit = beatUnit;
            meterIndex = -1;
            const std::pair<int, int> known[] = {{4, 4}, {3, 4}, {6, 8}, {5, 4}};
            for (int i = 0; i < 4; ++i)
                if (known[i].first == beatsPerMeasure && known[i].second == beatUnit)
                    meterIndex = i;
            updateMeters();
            create.setButtonText(recorded ? "CHANGE ANYWAY" : "SET");
            sameAsBook.setVisible(differs);
            addChildComponent(sameAsBook);
            sameAsBook.onClick = [this] { if (onSameAsBook) onSameAsBook(); };
            resized();
        }

        void makeBookEditor(const juce::String& bookTitle, int bookColour)
        {
            editOnly = true;
            for (auto* c : {(juce::Component*) &minus, (juce::Component*) &plus, (juce::Component*) &tempo, (juce::Component*) &tempoTap})
                c->setVisible(false);
            for (auto* k : kinds)
                k->setVisible(false);
            for (auto* m : meters)
                m->setVisible(false);
            title.setText(bookTitle, false);
            title.applyFontToAllText(Pixel::uiFont(16.0f));
            colour = bookColour;
            create.setButtonText("SAVE");
            resized();
        }

        void updateMeters()
        {
            for (int i = 0; i < meters.size(); ++i)
            {
                meters[i]->setColour(juce::TextButton::buttonColourId, i == meterIndex ? Theme::goldLight : Theme::wood);
                meters[i]->setColour(juce::TextButton::textColourOffId, i == meterIndex ? Theme::ink : Theme::textOnWood);
            }
        }

        int beats() const { return meterIndex < 0 ? otherBeats : meterIndex == 1 ? 3 : meterIndex == 2 ? 6 : meterIndex == 3 ? 5 : 4; }
        int unit() const { return meterIndex < 0 ? otherUnit : meterIndex == 2 ? 8 : 4; }
        double bpm() const { return juce::jlimit(30.0, 300.0, tempo.getText().getDoubleValue() > 0 ? tempo.getText().getDoubleValue() : 120.0); }

        void paint(juce::Graphics& g) override
        {
            Pixel::frame(g, getLocalBounds(), Theme::paper);
            g.setColour(Theme::trackColour(colour));
            g.fillRect(getLocalBounds().reduced(Pixel::line).removeFromTop(6));
            auto r = getLocalBounds().reduced(18).withTrimmedTop(6);
            g.setColour(Theme::inkHeading);
            g.setFont(Pixel::displayFont(16.0f));
            g.drawText(feelOnly ? heading.toUpperCase() : juce::String(editOnly ? "EDIT BOOK" : "NEW BOOK"), r.removeFromTop(24), juce::Justification::centredLeft, true);
            if (feelOnly)
            {
                g.setFont(Pixel::uiFont(11.0f, false));
                g.setColour(hasRecordings ? Theme::recDark : Theme::inkMuted);
                g.drawFittedText(hasRecordings ? "Has recordings: they keep their speed and won't follow a new tempo."
                                               : "Just this song. The rest keep the book's tempo.",
                                 18, getHeight() - 18 - 44 - 40, getWidth() - 36, 34, juce::Justification::centredLeft, 2);
                g.setColour(Theme::inkHeading);
            }
            else if (editOnly)
            {
                g.setFont(Pixel::uiFont(11.0f, false));
                g.setColour(Theme::inkMuted);
                g.drawText("Song folders don't move when the title changes.",
                           18, getHeight() - 18 - 44 - 26, getWidth() - 36, 18, juce::Justification::centredLeft, true);
                g.setColour(Theme::inkHeading);
            }
            else if (kind != Library::Kind::single)
            {
                g.setFont(Pixel::uiFont(11.0f, false));
                g.setColour(Theme::inkMuted);
                g.drawText("Every song starts here - tap a song's tag later to change it.",
                           18, getHeight() - 18 - 44 - 26, getWidth() - 36, 18, juce::Justification::centredLeft, true);
                g.setColour(Theme::inkHeading);
            }
            g.setFont(Pixel::uiFont(13.0f));
            for (auto [label, y] : {std::pair<const char*, int>{feelOnly || editOnly ? "" : "KIND", kinds[0]->getY()}, {feelOnly ? "" : "TITLE", title.getY()}, {kind == Library::Kind::single || feelOnly || editOnly ? "" : "SONGS", minus.getY()},
                                     {editOnly ? "" : "TEMPO", tempo.getY()}, {editOnly ? "" : "METER", meters[0]->getY()}, {feelOnly ? "" : "COLOUR", chips.empty() ? 0 : chips[0].getY()}})
                if (*label != 0)
                    g.drawText(label, 18, y, labelW, Pixel::touchUi ? 48 : 40, juce::Justification::centredLeft, false);
            if (kind != Library::Kind::single && !feelOnly && !editOnly)
            {
                Pixel::box(g, songsValue, Theme::hud);
                g.setColour(Theme::goldLight);
                g.setFont(Pixel::displayFont(16.0f));
                g.drawText(juce::String(songs), songsValue, juce::Justification::centred, false);
            }
            for (int i = 0; i < (int) chips.size(); ++i)
            {
                if (i == colour)
                    Pixel::box(g, chips[(size_t) i].expanded(4), Theme::goldLight, Theme::ink);
                Pixel::frame(g, chips[(size_t) i], Theme::trackColour(i));
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(18).withTrimmedTop(6);
            r.removeFromTop(34);
            const int rowH = Pixel::touchUi ? 48 : 40, gap = 8; // touch: 48 px rows, 44 px colour swatches
            auto row = [&r, rowH, gap] { auto x = r.removeFromTop(rowH); r.removeFromTop(gap); return x.withTrimmedLeft(labelW); };
            if (editOnly)
                title.setBounds(row());
            else if (!feelOnly)
            {
                auto k = row();
                for (auto* b : kinds)
                {
                    b->setBounds(k.removeFromLeft(88));
                    k.removeFromLeft(6);
                }
                title.setBounds(row());
            }
            if (kind != Library::Kind::single && !feelOnly && !editOnly)
            {
                auto s = row();
                minus.setBounds(s.removeFromLeft(48));
                songsValue = s.removeFromLeft(64).reduced(6, 0);
                plus.setBounds(s.removeFromLeft(48));
            }
            if (!editOnly)
            {
                auto t = row();
                tempo.setBounds(t.removeFromLeft(96));
                t.removeFromLeft(8);
                tempoTap.setBounds(t.removeFromLeft(72));
            }
            if (!editOnly)
            {
                auto m = row();
                for (auto* b : meters)
                {
                    b->setBounds(m.removeFromLeft(64));
                    m.removeFromLeft(6);
                }
            }
            chips.clear();
            if (!feelOnly)
            {
                auto c = row();
                const int chip = Pixel::touchUi ? 44 : 32;
                for (int i = 0; i < 5; ++i)
                {
                    chips.push_back(c.removeFromLeft(chip + 4).withSizeKeepingCentre(chip, chip));
                    c.removeFromLeft(10);
                }
            }
            auto buttons = getLocalBounds().reduced(18).removeFromBottom(44);
            create.setBounds(buttons.removeFromRight(feelOnly && hasRecordings ? 172 : 140));
            buttons.removeFromRight(8);
            cancel.setBounds(buttons.removeFromRight(juce::jmin(120, buttons.getWidth())));
            if (sameAsBook.isVisible())
            {
                buttons.removeFromRight(8);
                sameAsBook.setBounds(buttons.removeFromRight(juce::jmin(150, buttons.getWidth())));
            }
        }

        void mouseDown(const juce::MouseEvent&) override { unfocusAllComponents(); }

        void mouseUp(const juce::MouseEvent& e) override
        {
            for (int i = 0; i < (int) chips.size(); ++i)
                if (chips[(size_t) i].expanded(6).contains(e.getPosition()))
                {
                    colour = i;
                    repaint();
                }
        }
    };

    struct Scrim : public juce::Component
    {
        std::function<void()> onTap;
        void paint(juce::Graphics& g) override { g.fillAll(Theme::ink.withAlpha(0.6f)); }
        void mouseUp(const juce::MouseEvent&) override { if (onTap) onTap(); }
    };

    Library::Kind lastNewKind = Library::Kind::single; // the + slot opens the kind picked last time
    Shelf shelf;
    juce::Viewport viewport;
    Panel panel;
    std::unique_ptr<NewBookPanel> newBook;
    Scrim scrim;

    /** The song's tempo / time signature. Tapped from its tag in the song list. */
    void editSongFeel(int index)
    {
        auto* b = selectedBook();
        if (b == nullptr || index >= (int) b->songs.size())
            return;
        newBook = std::make_unique<NewBookPanel>(b->kind, b->colour);
        newBook->makeFeelEditor(b->songs[(size_t) index].title, b->songTempo(index), b->songBeats(index), b->songUnit(index),
                                b->songHasRecordings(index), b->songFeelDiffers(index));
        const auto id = b->id;
        auto apply = [this, id, index](bool useBookDefault)
        {
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this), id, index, useBookDefault]
            {
                if (sp == nullptr || sp->newBook == nullptr) return;
                if (auto* bk = sp->selectedBook(); bk != nullptr && bk->id == id && index < (int) bk->songs.size())
                {
                    const double bpm = useBookDefault ? bk->tempo : sp->newBook->bpm();
                    const int beats = useBookDefault ? bk->beatsPerMeasure : sp->newBook->beats();
                    const int unit = useBookDefault ? bk->beatUnit : sp->newBook->unit();
                    // The open song must take it too (and save first, so the file is current).
                    if (sp->onSongFeelChanging) sp->onSongFeelChanging(*bk, index);
                    Library::setSongFeel(*bk, index, bpm, beats, unit);
                    if (sp->onSongFeelChanged) sp->onSongFeelChanged(*bk, index);
                }
                sp->closeNewBook();
                sp->reload(id);
            });
        };
        newBook->onCancel = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this)] { if (sp) sp->closeNewBook(); }); };
        newBook->onCreate = [apply] { apply(false); };
        newBook->onSameAsBook = [apply] { apply(true); };
        scrim.onTap = [this] { closeNewBook(); };
        addAndMakeVisible(scrim);
        addAndMakeVisible(*newBook);
        layoutNewBook();
        newBook->toFront(false);
    }

    void showNewBook(Library::Kind kind)
    {
        newBook = std::make_unique<NewBookPanel>(kind, (int) books.size() % 5);
        newBook->onKindChanged = [this] { if (newBook != nullptr) { lastNewKind = newBook->kind; layoutNewBook(); } };
        newBook->onCancel = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this)] { if (sp) sp->closeNewBook(); }); };
        newBook->onCreate = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this)] { if (sp) sp->createFromPanel(); }); };
        scrim.onTap = [this] { closeNewBook(); };
        addAndMakeVisible(scrim);
        addAndMakeVisible(*newBook);
        layoutNewBook();
        newBook->toFront(false);
    }

    void layoutNewBook()
    {
        scrim.setBounds(getLocalBounds());
        const int rows = newBook->feelOnly || newBook->editOnly ? 2 : newBook->kind == Library::Kind::single ? 5 : 6;
        const int h = (newBook->feelOnly ? 270 : newBook->editOnly ? 262 : newBook->kind == Library::Kind::single ? 408 : 458)
                      + (Pixel::touchUi ? rows * 8 : 0); // touch rows are 8 px taller
        auto r = juce::Rectangle<int>(juce::jmin(600, getWidth() - 20), juce::jmin(h, getHeight() - 16));
        // Touch keyboards cover the bottom half: keep the panel at the top.
        newBook->setBounds(r.withPosition((getWidth() - r.getWidth()) / 2, Pixel::touchUi ? 8 : (getHeight() - r.getHeight()) / 2));
    }

    void closeNewBook()
    {
        newBook.reset();
        removeChildComponent(&scrim);
    }

    void createFromPanel()
    {
        if (newBook == nullptr)
            return;
        auto book = Library::create(root, newBook->title.getText(), newBook->kind, newBook->songs, newBook->colour,
                                    newBook->bpm(), newBook->beats(), newBook->unit());
        closeNewBook();
        reload(book.id);
        // A single goes straight into the deck; an EP/LP shows its song list first.
        if (book.kind == Library::Kind::single && onOpenSong)
            onOpenSong(book, 0);
    }

    // ---------------------------------------------------------------- book actions

    Library::Book* selectedBook() { return selected >= 0 && selected < (int) books.size() ? &books[(size_t) selected] : nullptr; }

    void select(int index)
    {
        if (index == selected)
            return;
        selected = index;
        panel.refresh();
        shelf.repaint();
        // Keep the picked book in view when stepping with the arrow keys.
        for (const auto& s : shelf.spines)
            if (s.index == index)
            {
                const int h = viewport.getMaximumVisibleHeight();
                int y = viewport.getViewPositionY();
                if (s.r.getY() - 10 < y)
                    y = s.r.getY() - 10;
                else if (s.r.getBottom() + 10 > y + h)
                    y = s.r.getBottom() + 10 - h;
                viewport.setViewPosition(0, juce::jmax(0, y));
            }
    }

    /** Enter / double-click / OPEN: the selected book's first song (or the newest older project). */
    void openSelected()
    {
        if (auto* b = selectedBook(); b != nullptr && !b->songs.empty())
            openSelectedSong(0);
        else if (looseSelected() && onOpenLoose)
            onOpenLoose(looseFiles[0]);
    }

    /** Right-click / long-press a book on the shelf. */
    void bookMenu()
    {
        auto* b = selectedBook();
        if (b == nullptr)
            return;
        juce::PopupMenu menu;
        menu.addItem(1, "Open first song");
        menu.addItem(2, "Add song", (int) b->songs.size() < Library::songCountRange(b->kind).getEnd());
        menu.addItem(3, "Edit book...   (F2)");
        menu.addItem(4, "Send...");
        menu.addSeparator();
        menu.addItem(5, "Delete...");
        menu.showMenuAsync(juce::PopupMenu::Options(), [sp = juce::Component::SafePointer<LibraryComponent>(this)](int result)
        {
            if (sp == nullptr) return;
            if (result == 1) sp->openSelected();
            if (result == 2) sp->addSongToSelected();
            if (result == 3) sp->editSelected();
            if (result == 4) sp->sendSelected(-1);
            if (result == 5) sp->deleteSelected();
        });
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (newBook != nullptr)
            return false;
        const int count = (int) books.size() + (looseFiles.isEmpty() ? 0 : 1);
        if (key == juce::KeyPress::returnKey)
        {
            openSelected();
            return true;
        }
        if ((key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey || key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) && count > 0)
        {
            const bool next = key == juce::KeyPress::rightKey || key == juce::KeyPress::downKey;
            select(juce::jlimit(0, count - 1, selected < 0 ? 0 : selected + (next ? 1 : -1)));
            return true;
        }
        const auto c = key.getTextCharacter();
        if (c >= '1' && c <= '9' && !key.getModifiers().isAnyModifierKeyDown())
        {
            if (auto* b = selectedBook(); b != nullptr && (int) (c - '1') < (int) b->songs.size())
                openSelectedSong((int) (c - '1'));
            return true;
        }
        if (key == juce::KeyPress::F2Key)
        {
            editSelected();
            return true;
        }
        if (key == juce::KeyPress::deleteKey)
        {
            deleteSelected();
            return true;
        }
        return false;
    }

    void openSelectedSong(int index)
    {
        if (auto* b = selectedBook(); b != nullptr && onOpenSong)
            onOpenSong(*b, index);
    }

    void addSongToSelected()
    {
        if (auto* b = selectedBook())
        {
            Library::addSong(*b);
            b->modified = juce::Time::getCurrentTime();
            Library::saveBook(*b);
            panel.refresh();
            repaint();
        }
    }

    void sendSelected(int songIndex)
    {
        if (auto* b = selectedBook(); b != nullptr && onSend)
            onSend(*b, songIndex);
    }

    void askText(const juce::String& heading, const juce::String& current, std::function<void(juce::String)> done)
    {
        auto* alert = new juce::AlertWindow(heading, {}, juce::MessageBoxIconType::NoIcon);
        alert->addTextEditor("name", current);
        alert->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        if (placeDialog)
            placeDialog(*alert);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([alert, done](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(alert);
            const auto text = owned->getTextEditorContents("name").trim();
            if (result == 1 && text.isNotEmpty())
                done(text);
        }));
    }

    void confirm(const juce::String& heading, const juce::String& message, const juce::String& yes, std::function<void()> done)
    {
        auto* alert = new juce::AlertWindow(heading, message, juce::MessageBoxIconType::NoIcon);
        alert->addButton(yes, 1);
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        alert->enterModalState(true, juce::ModalCallbackFunction::create([alert, done](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(alert);
            if (result == 1)
                done();
        }));
    }

    /** EDIT / F2: the EDIT BOOK panel (title + colour). Delete stays on the card / Del key / menu. */
    void editSelected()
    {
        auto* b = selectedBook();
        if (b == nullptr)
            return;
        const auto id = b->id;
        newBook = std::make_unique<NewBookPanel>(b->kind, b->colour);
        newBook->makeBookEditor(b->title, b->colour);
        newBook->onCancel = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this)] { if (sp) sp->closeNewBook(); }); };
        newBook->onCreate = [this, id]
        {
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<LibraryComponent>(this), id]
            {
                if (sp == nullptr || sp->newBook == nullptr) return;
                const auto text = sp->newBook->title.getText().trim();
                const int colour = sp->newBook->colour;
                for (auto& book : sp->books)
                    if (book.id == id && (text.isNotEmpty() || colour != book.colour))
                    {
                        if (text.isNotEmpty())
                            book.title = text;
                        book.colour = colour;
                        book.modified = juce::Time::getCurrentTime();
                        Library::saveBook(book);
                    }
                sp->closeNewBook();
                sp->reload(id);
            });
        };
        scrim.onTap = [this] { closeNewBook(); };
        addAndMakeVisible(scrim);
        addAndMakeVisible(*newBook);
        layoutNewBook();
        newBook->toFront(false);
        newBook->title.grabKeyboardFocus();
    }

    void deleteSelected()
    {
        auto* b = selectedBook();
        if (b == nullptr)
            return;
        const auto book = *b;
        confirm("Delete \"" + book.title + "\"?",
                "Its songs and recordings are moved to a backup (.backups in the library folder), not erased.", "Delete",
                [sp = juce::Component::SafePointer<LibraryComponent>(this), book]
                {
                    if (sp == nullptr) return;
                    if (sp->onBookChanging) sp->onBookChanging(book);
                    if (Library::backup(book, sp->root) != juce::File())
                        book.folder.deleteRecursively();
                    sp->reload();
                });
    }

    /** Older (pre-library) projects: open, or delete (Recycle Bin / Trash where there is one). */
    void looseMenu(int index)
    {
        if (!juce::isPositiveAndBelow(index, looseFiles.size()))
            return;
        const auto file = looseFiles[index];
        juce::PopupMenu menu;
        menu.addItem(1, "Open");
        menu.addItem(2, "Delete project");
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(panel.songRows[index]),
                           [sp = juce::Component::SafePointer<LibraryComponent>(this), file](int result)
        {
            if (sp == nullptr) return;
            if (result == 1 && sp->onOpenLoose) sp->onOpenLoose(file);
            if (result == 2)
                sp->confirm("Delete \"" + file.getFileNameWithoutExtension() + "\"?",
                            "The project file goes to the Recycle Bin (on a phone: .backups in the library folder).",
                            "Delete", [sp, file]
                {
                    if (sp == nullptr) return;
                    if (!file.moveToTrash())
                    {
                        auto dest = sp->root.getChildFile(".backups").getChildFile("older");
                        dest.createDirectory();
                        file.moveFileTo(dest.getNonexistentChildFile(file.getFileNameWithoutExtension(), ".dawproj", false));
                    }
                    sp->reload();
                });
        });
    }

public:
    /** A song row's right-click / long-press menu (also read by the sync UI self-test). */
    juce::PopupMenu buildSongRowMenu(int index)
    {
        juce::PopupMenu menu;
        auto* b = selectedBook();
        if (b == nullptr || !juce::isPositiveAndBelow(index, (int) b->songs.size()))
            return menu;
        // Wi-Fi sync kept two versions of this song: choose one (the other goes to .backups).
        const auto conflictGroups = Sync::Conflicts::scanSong(b->songFolder(index));
        if (!conflictGroups.empty() && conflictWords && onResolveConflict)
        {
            const auto words = conflictWords(conflictGroups.front());
            menu.addSectionHeader("CHANGED ON BOTH (" + conflictGroups.front().date + ")");
            menu.addItem(20, words.keep);
            menu.addItem(21, words.use);
            menu.addSeparator();
        }
        menu.addItem(1, "Open");
        menu.addItem(2, "Rename song");
        menu.addItem(5, "Tempo / time signature...");
        menu.addItem(3, "Send this song", b->songHasContent(index));
        menu.addItem(4, "Remove song", b->songs.size() > 1);
        return menu;
    }
    /** Test hook: what picking KEEP MINE (20) / USE <PEER>'S VERSION (21) on a song row does. */
    void testPickConflictChoice(int index, bool useTheirs)
    {
        if (auto* b = selectedBook(); b != nullptr && onResolveConflict && juce::isPositiveAndBelow(index, (int) b->songs.size()))
            onResolveConflict(*b, index, useTheirs);
    }
private:

    void songMenu(int index)
    {
        auto* b = selectedBook();
        if (b == nullptr)
            return;
        auto menu = buildSongRowMenu(index);
        const auto id = b->id;
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(panel.songRows[index]),
                           [sp = juce::Component::SafePointer<LibraryComponent>(this), id, index](int result)
        {
            if (sp == nullptr || result == 0) return;
            auto* book = sp->selectedBook();
            if (book == nullptr || book->id != id || index >= (int) book->songs.size()) return;
            if (result == 1) sp->openSelectedSong(index);
            if ((result == 20 || result == 21) && sp->onResolveConflict) sp->onResolveConflict(*book, index, result == 21);
            if (result == 5) sp->editSongFeel(index);
            if (result == 3) sp->sendSelected(index);
            if (result == 2)
                sp->askText("Rename song", book->songs[(size_t) index].title, [sp, id, index](juce::String text)
                {
                    if (sp == nullptr) return;
                    if (auto* bk = sp->selectedBook(); bk != nullptr && bk->id == id && index < (int) bk->songs.size())
                    {
                        bk->songs[(size_t) index].title = text;
                        bk->modified = juce::Time::getCurrentTime();
                        Library::saveBook(*bk);
                    }
                    sp->reload(id);
                });
            if (result == 4)
            {
                const auto title = book->songs[(size_t) index].title;
                sp->confirm("Remove \"" + title + "\"?", "The book is backed up first (.backups in the library folder).", "Remove", [sp, id, index]
                {
                    if (sp == nullptr) return;
                    auto* bk = sp->selectedBook();
                    if (bk == nullptr || bk->id != id || index >= (int) bk->songs.size()) return;
                    if (sp->onBookChanging) sp->onBookChanging(*bk);
                    if (Library::backup(*bk, sp->root) == juce::File()) return;
                    bk->songFolder(index).deleteRecursively();
                    bk->songs.erase(bk->songs.begin() + index);
                    bk->modified = juce::Time::getCurrentTime();
                    Library::saveBook(*bk);
                    sp->reload(id);
                });
            }
        });
    }
};
