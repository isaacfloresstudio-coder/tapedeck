#pragma once

#include <juce_gui_extra/juce_gui_extra.h>
#include "AudioEngine.h"
#include "TrackComponent.h"
#include "TimelineComponent.h"
#include "MixerChannelComponent.h"
#include "Project.h"
#include "SyncedViewport.h"
#include "PixelUI.h"
#include "TouchMenuSheet.h"
#include "MobileSheet.h"
#include "LibraryComponent.h"
#include "TrackPage.h"
#include "SplashComponent.h"
#include "UpdateCheck.h"
#include "AboutPanel.h"
#include "SettingsPanel.h"
#include "FileAssociation.h"
#include "LyricsSheet.h"
#include "SyncController.h"
#include "AllFilesAccess.h"
#include <vector>

/**
 * Main window, laid out to the approved 8-bit mockup (docs/mockup):
 *   menu bar (24) / deck: logo, transport, tape-counter LCD, tempo/time/click/count-in,
 *   master meter (96) / track headers + timeline (fills) / drawer bar: MIXER toggle and
 *   EXPORT MIXDOWN (32) / HUD status bar with keycap prompts (24).
 * EQ, compressor and reverb live in the per-track FX popover and the mixer drawer (Tab),
 * not on the main screen.
 */
class MainComponent : public juce::Component, private juce::Timer, private juce::MenuBarModel,
                      private juce::FocusChangeListener
{
public:
    explicit MainComponent(bool offlineTest = false);
    juce::String mixSelfTest(const juce::File& folder);
    ~MainComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;
    bool handleKey(const juce::KeyPress& key);
    void globalFocusChanged(juce::Component* focused) override;
    juce::File transportLog; // --ui-transport-log

    // juce::MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
    void menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

    /**
     * Dev/screenshot hook driven by command-line flags (see Main.cpp): --ui-mixer, --ui-fx,
     * --ui-arm, --ui-import=<wav> (imports onto tracks 1-3 at bars 1, 3 and 5), --ui-play.
     */
    void applyUiFlags(const juce::StringArray& args);

    /** Android back gesture: closes the top-most overlay. False = nothing to close. */
    bool handleBackButton();

    /** Mobile: the app went to the background (home, app switch, call) - Android may kill it
        without running destructors, so write the autosave now. */
    void appWentToBackground();
    void appCameBack(); // phones: re-check for a plugged-in USB interface
    void inputsChanged(const juce::String& switchedTo); // device/channels changed: re-pick track inputs

    // ---- Library (start screen) ----
    void showLibrary();
    /** Imports a .tdbook (asks before updating a book that's already on the shelf). */
    void importPackFile(const juce::File& packFile);

    /** Single instance (Main.cpp): TapeDeck was started again, e.g. by double-clicking a .tdbook.
        A .tdbook on that command line is imported here; otherwise this window comes to the front. */
    void openedFromAnotherInstance(const juce::String& commandLine);

private:
    void addTrackClicked();
    void playClicked();
    void pauseClicked();
    void stopClicked();
    void returnToStartClicked();
    void nudgeMarker(int direction, bool byMeasure);
    void recordClicked();
    void clickToggled();
    void saveClicked();
    void loadClicked();
    void exportClicked();
    // File > Export to Another DAW > Ableton (.als) / stems (Logic, Pro Tools...) / .dawproject.
    enum OtherDaw { ableton = 0, dawProject = 1, stems = 2 };
    void otherDawExportClicked(int kind);
    void exportOtherDawTo(int kind, const juce::File& parentFolder, bool inBackground);
    void renderExport(const juce::File& file, double start, double end, bool shareWhenDone);
    void loadProjectFile(const juce::File& file);
    juce::ScopedMessageBox shareBox; // mobile export share sheet
    void exportRange(double startSeconds, double endSeconds);
    void newProjectClicked();
    void settingsClicked();

    void applyMusicalTimeSettings();
    void refreshMusicalTimeEditors();
    void tapTempoClicked();
    void rebuildTrackList();
    void setStatus(const juce::String& message);
    void timerCallback() override;
    void copyRangeFromTrack(int trackIndex, double fromSeconds, double toSeconds, const juce::String& rangeDescription);
    void pasteOntoTrack(int targetTrackIndex);
    void loopFillOntoTrack(int targetTrackIndex, bool varyTakes = false);
    // Ctrl+C / Ctrl+V / Del on the timeline selection (also in Edit and the clip/lane menus).
    void copySelection();
    void pasteSelection();
    void deleteSelection(bool wholeClip = false);
    void importFilesOntoTrack(const juce::StringArray& filePaths, int targetTrackIndex, double atSeconds);
    void deleteTrackClicked(int trackIndex);
    void showFxForTrack(int trackIndex, juce::Component& anchor);
    void setMixerOpen(bool shouldBeOpen);
    void pushUndoSnapshot();
    void undo();
    void redo();

    void paintDeck(juce::Graphics& g);
    void paintStatusBar(juce::Graphics& g);
    juce::String deviceSummary() const;

    AudioEngine engine;
    juce::File recordingsFolder;
    juce::File abletonExportFolder; // last folder chosen for Ableton exports (this run)
    juce::File projectsFolder;

    // Settings + autosave (see loadSettings / autosaveTick). uiTestMode (any --ui-* flag) keeps
    // test runs from touching the user's settings or autosave.
    juce::ApplicationProperties appProperties;
    juce::File autosaveFile;
    juce::String persistedState, autosavedState; // project JSON at last save/load and last autosave
    int autosaveTicks = 0;
    bool uiTestMode = false;
    juce::String currentStateJson();
    void markPersisted();
    void loadSettings();
    void saveSettings();
    void autosaveTick(bool force);
    void offerRecovery();
    juce::String projectName{"Untitled"};

    // True whenever the in-memory project has changes not yet reflected in a saved file - set on
    // any undo-tracked edit (see pushUndoSnapshot()) or a project rename, cleared on save/load/new.
    // Doesn't catch pure mixer-knob-only edits, same known limitation as undo/redo not covering
    // those (see the undoStack doc comment below).
    bool projectDirty = false;

    juce::MenuBarComponent menuBarComponent{this};
    juce::Label projectNameLabel;

    // Deck: transport (pixel-glyph buttons: '#' = glyph colour, 'k' = ink, 'w' = highlight).
    PixelIconButton rtzButton{"Return to start", {"#   # ", "#  ## ", "# ### ", "######", "# ### ", "#  ## ", "#   # "}, Theme::textOnWood};
    PixelIconButton playButton{"Play", {"#      ", "###    ", "#####  ", "#######", "#####  ", "###    ", "#      "}, Theme::textOnWood};
    PixelIconButton stopButton{"Stop", {"######", "######", "######", "######", "######", "######"}, Theme::textOnWood};
    PixelIconButton recordButton{"Record", {"  kkkk  ", " k####k ", "k#ww###k", "k#ww###k", "k######k", "k######k", " k####k ", "  kkkk  "}, Theme::recHot};

    // The cassette logo (desktop): click it for the library. Below 1200 px wide the TAPE DECK
    // wordmark beside it is dropped so the LCD keeps its room.
    struct LogoButton : public juce::Button
    {
        LogoButton() : juce::Button("Library") { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            // Same 32x20 drawing as the mockup / app icon, at 2x; lit when hovered, pressed in when down.
            const int s2 = 2, ly = down ? 2 : 0;
            auto px = [&](int x, int y, int w, int h, juce::Colour c) { g.setColour(c); g.fillRect(x * s2, ly + y * s2, w * s2, h * s2); };
            px(0, 0, 32, 20, Theme::ink);
            px(1, 1, 30, 18, over ? Theme::goldLight : Theme::gold);
            px(1, 1, 30, 2, Theme::goldLight);
            px(4, 5, 24, 8, Theme::ink);
            px(5, 6, 22, 6, Theme::hud);
            px(7, 7, 4, 4, Theme::paperLight);  px(8, 8, 2, 2, Theme::ink);
            px(21, 7, 4, 4, Theme::paperLight); px(22, 8, 2, 2, Theme::ink);
            px(12, 8, 8, 2, Theme::inkMuted);
            px(8, 15, 16, 4, Theme::wood);
            px(9, 16, 2, 2, Theme::ink);        px(21, 16, 2, 2, Theme::ink);
        }
    };
    LogoButton logoButton;
    bool showWordmark = true;

    // The open song's title (menu bar right end; touch: above the transport). For a library song
    // it's a drop-down of the book's songs (current one ticked); a loose session shows the
    // editable projectNameLabel instead.
    struct SongTitleButton : public juce::Button
    {
        juce::String text;
        bool leftAligned = false;
        SongTitleButton() : juce::Button("Songs") { setMouseCursor(juce::MouseCursor::PointingHandCursor); }
        static juce::Font font() { return Pixel::uiFont(Pixel::touchUi ? 13.0f : 11.0f); }
        int idealWidth() const { return juce::GlyphArrangement::getStringWidthInt(font(), text) + 22; }
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds();
            const int w = juce::jmin(r.getWidth(), idealWidth());
            auto t = leftAligned ? r.removeFromLeft(w) : r.removeFromRight(w);
            const auto c = over || down ? Theme::goldLight : Theme::textOnWood;
            auto arrow = t.removeFromRight(14);
            g.setColour(c);
            g.setFont(font());
            g.drawText(text, t, juce::Justification::centredLeft, true);
            // 7x4 pixel down-arrow
            const int ax = arrow.getX() + 4, ay = arrow.getCentreY() - 2;
            for (int i = 0; i < 4; ++i)
                g.fillRect(ax + i, ay + i, 7 - 2 * i, 1);
        }
    };
    SongTitleButton songTitleButton;
    void updateTitleDisplay();
    bool loadCurrentBook(Library::Book& book) const;  // the open song's book (false = loose session)
    int currentSongIndex(const Library::Book& book) const;
    void showSongMenu();
    void switchSong(int delta);                      // Ctrl+PgUp / Ctrl+PgDn
    void openSongOfCurrentBook(int index);
    juce::PopupMenu buildSongMenu(const Library::Book& book, int current) const;

    // Touch: tempo, time signature, length, click and count-in fold into one FEEL button that
    // opens a sheet with finger-sized controls (the small deck fields stay as the model, hidden).
    struct FeelButton : public juce::Button
    {
        std::function<juce::StringArray()> getLines; // {value, detail}
        FeelButton() : juce::Button("Feel") {}
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            auto r = getLocalBounds();
            Pixel::frame(g, r, down ? Theme::woodSelected : over ? Theme::bevelLight(Theme::wood) : Theme::wood, !down);
            auto in = r.reduced(10, 7).translated(0, down ? 2 : 0);
            const auto lines = getLines ? getLines() : juce::StringArray();
            g.setColour(Theme::goldPale);
            g.setFont(Pixel::uiFont(10.0f));
            g.drawText("FEEL", in.removeFromTop(14), juce::Justification::centredLeft, false);
            g.setColour(Theme::goldLight);
            g.setFont(Pixel::displayFont(16.0f));
            g.drawFittedText(lines[0], in.removeFromTop(30), juce::Justification::centredLeft, 1, 0.5f);
            g.setColour(Theme::textOnWood);
            g.setFont(Pixel::uiFont(10.0f));
            g.drawFittedText(lines[1], in, juce::Justification::centredLeft, 1, 0.7f);
        }
    };
    FeelButton feelButton;
    void showFeelSheet();

    juce::Label tempoLabel{"", "TEMPO"};
    juce::TextEditor tempoEditor;
    juce::TextButton tapTempoButton{"Tap"};
    juce::Label timeSigLabel{"", "TIME"};
    juce::TextEditor timeSigEditor; // single "4/4"-style field
    juce::Label lengthLabel{"", "LEN"};
    juce::TextEditor lengthEditor;
    juce::Label clickLabel{"", "CLICK"};
    juce::TextButton clickButton{"Off"};
    juce::Label countInLabel{"", "COUNT-IN"};
    juce::ComboBox countInCombo;
    juce::TextButton monitorButton{"Monitor: off"};
    void setMonitoring(bool shouldMonitor);

    // Drawer bar
    juce::TextButton mixerButton{"Mixer"};
    juce::TextButton exportButton{"Export mixdown..."};

    // Touch (phones/tablets): MENU / UNDO / REDO take the logo's place; MENU opens a sheet.
    PixelIconButton menuButton{"Menu", {"########", "        ", "########", "        ", "########"}, Theme::textOnWood};
    PixelIconButton undoButton{"Undo", {"  #     ", " ##     ", "####### ", " ##    #", "  #    #", "       #", "  ######"}, Theme::textOnWood};
    PixelIconButton redoButton{"Redo", {"     #  ", "     ## ", " #######", "#    ## ", "#    #  ", "#       ", "######  "}, Theme::textOnWood};
    std::unique_ptr<TouchMenuSheet> menuSheet;
    void toggleTouchMenu();

    // Touch: full-screen page used instead of DialogWindows (Settings).
    std::unique_ptr<MobileSheet> mobileSheet;

    // Phones held upright: the selected track's page instead of the deck.
    std::unique_ptr<TrackPage> trackPage;
    int pageTrackIndex = 0;
    void updateTrackPage(bool rebuild = false);

    juce::File libraryRoot;
    std::unique_ptr<LibraryComponent> library;
    std::unique_ptr<SplashComponent> splash; // loading screen, over everything at launch
    std::unique_ptr<UpdateNotice> updateNotice; // "a newer TapeDeck is available" card
    void checkForUpdates(bool quiet);
    void showUpdateNotice(const juce::String& latest, const juce::String& url);
    bool updateChecksOn();
    void configureAbout(AboutPanel& panel);
    void configureSettings(SettingsPanel::Hooks& hooks);
    // .tdbook association (Windows, Settings > LIBRARY). Tests: --ui-assoc-root=<scratch key>
    // --ui-assoc=on|off; in any other test run the registry is never touched.
    juce::String assocTestRoot;
    bool testAssociationOn = false;
    bool associationOn();
    void setAssociationOn(bool on);
    // Android: All files access (AllFilesAccess.h), asked once at start and on resume; NOT NOW is
    // kept in settings (allFilesNotNow). Tests: --ui-fake-no-all-files (desktop pretends it's off),
    // --ui-all-files-allow (tap ALLOW), --ui-all-files-grant-on-open (the page "turns it on").
    std::unique_ptr<AllFiles::Prompt> allFilesPrompt;
    bool allFilesNotNowTest = false, allFilesGrantOnOpen = false;
    void setupAllFilesPrompt();
    void checkAllFilesAccess(int triesLeft);
    bool allFilesBusy() const;
    void openAllFilesSettings();
    // Android: a .tdbook opened / shared from another app (VIEW / SEND intent).
    void checkIncomingFile();
    juce::String lastIncomingUri;
    void importFromUrl(const juce::URL& url);
    std::unique_ptr<juce::XmlElement> savedDeviceState; // from settings; opened by openAudioDevice
    void openAudioDevice();
    // Library location (shown in the library footer; desktop can move it).
    void changeLibraryFolder();
    void moveLibraryTo(const juce::File& target);
    void useLibraryFolder(const juce::File& folder);
    juce::File currentSongFile;   // song.dawproj of the open library song ({} = loose session)
    juce::String currentSongTitle;
    void hideLibrary();
    void openLibrarySong(const Library::Book& book, int songIndex);
    void openLooseProject(const juce::File& file);
    void sendBook(const Library::Book& book, int songIndex);
    juce::File exportsFolderOverride; // --ui-exports-root (tests never write the real Exports folder)
    juce::File exportsFolder() const;
    static juce::File importStartFolder(); // Downloads when it exists (Quick Share, browsers, mail), else Documents
    void importPackClicked();
    /** keepPolicy (tests): 0 = ask, 1 = keep newer songs here, 2 = take every song from the file. */
    void importPackFileWith(const juce::File& packFile, int keepPolicy);
    void releaseBookIfOpen(const juce::File& bookFolder);
    void saveCurrentSong();
    // Tempo / time changes on a song with recordings ask once ("they won't stretch").
    bool tempoUnlocked = false;
    bool sessionHasRecordings() const;
    bool sessionIsDirty() { return currentStateJson() != persistedState; }
    /** Leaving the current session: songs save themselves; a dirty loose session asks. */
    void leaveSessionThen(std::function<void()> next);
    juce::uint32 lastBackPressMs = 0;
    int recoveryAttempts = 0;
    void showMobileSheet(const juce::String& title, std::unique_ptr<juce::Component> content);
    void closeMobileSheet();
    // Sheets closed from inside one of their own buttons are deleted a moment later, not mid-click.
    std::vector<std::unique_ptr<MobileSheet>> retiredSheets;
    void retireMobileSheet();

    // ---- Wi-Fi sync (SyncController.h): PC = host (Settings > SYNC WITH PHONE), phone = SYNC.
    std::unique_ptr<SyncController> sync;
    SyncController::Options syncOptions;   // --ui-sync-* overrides (tests keep to 127.0.0.1)
    bool syncStateOverridden = false;
    bool syncKeepOnTest = true;            // test runs: the keep-sync-on choice, never saved
    bool syncFakeBusy = false;             // --ui-sync-busy (screenshots of the "busy" states)
    std::unique_ptr<SyncUI::Toast> toast;
    int syncTestPort = 0;                  // --ui-sync-port / --ui-sync-code / --ui-sync-log (integration runs)
    juce::String syncTestCode;
    juce::File syncLogFile;
    int syncReloadCount = 0;
    void startSync();
    void configureLibrarySync();
    void syncApplied(const juce::StringArray& changedPaths);
    void reopenSongFile(const juce::File& songFile);
    void flash(const juce::String& text, int ms = 3000);
    void aboutClicked();
    /** Touch: lift a text-entry AlertWindow into the top of the screen, clear of the keyboard. */
    void placeAboveKeyboard(juce::Component& dialog);

    // Recording options (drawer bar): loop + take mode with record/rest bar steppers.
    juce::TextButton loopButton{"Loop: off"};
    juce::TextButton takesButton{"Takes: off"};
    juce::TextButton recMinusButton{"-"}, recPlusButton{"+"}, restMinusButton{"-"}, restPlusButton{"+"};
    juce::Rectangle<int> recValueBounds, restValueBounds, recLabelBounds, restLabelBounds;
    void setLoopEnabled(bool shouldLoop);
    void setTakeMode(bool enabled, int recBars, int restBars);
    void refreshRecordingOptions();

    // Track list header strip (inside the scrolling header column)
    juce::TextButton zoomInButton{"+"};
    juce::TextButton zoomOutButton{"-"};
    juce::TextButton addTrackButton{"+ Add track"};

    // Meter display state (UI thread).
    std::vector<MeterBallistics> trackMeterBallistics;
    MeterBallistics masterMeterBallistics[2];
    double lastMeterUpdateMs = 0.0;
    void updateMeters();

    juce::String statusText{"Ready"};
    juce::uint32 statusSetAtMs = 0; // fresh messages show over the ARMED summary for a few seconds
    int statusRefreshCounter = 0;

    bool pasteSnapToMeasure = true; // toggled from the timeline's right-click menu

    bool hasClipboard = false;
    juce::Array<Clip> clipboardClips; // startTime relative to the copied range's start
    int clipboardTrackIndex = -1;     // where it was copied from (Edit > Paste targets it)
    void pasteClipboardAt(Track& target, double atSeconds);
    void splitAtPlayhead();
    double clipboardLength = 0.0;
    double clipboardOriginalEndSeconds = 0.0;

    // Export range (measures), remembered between exports.
    int exportStartMeasure = 1;
    int exportBits = 24, exportTail = 0;
    int exportEndMeasure = 60;

    // Tap-tempo: each click records a timestamp; the BPM is derived from the average interval
    // between recent taps. A gap longer than maxTapGapMs is treated as starting a new sequence
    // rather than a slow beat, so an idle moment doesn't corrupt the running average.
    juce::Array<double> tapTimestamps;
    static constexpr double maxTapGapMs = 2000.0;
    static constexpr int maxTapHistory = 8;

    // Layout regions cached in resized() for paint().
    juce::Rectangle<int> deckBounds, logoBounds, lcdBounds, masterMeterBounds, drawerBarBounds, statusBounds;

    std::unique_ptr<juce::FileChooser> chooser;
    juce::ThreadPool exportThreadPool{1};

    // Undo/redo: snapshots of the whole project state (see Project::captureState), pushed before
    // discrete edits (add/delete track, clip move/trim/paste/loop-fill, starting a recording).
    // Continuous mixer knob drags are deliberately not covered - see README.
    std::vector<juce::var> undoStack;
    std::vector<juce::var> redoStack;
    static constexpr int maxUndoDepth = 50;

    struct HeaderHolderComponent : public juce::Component
    {
        void paint(juce::Graphics& g) override { g.fillAll(Theme::woodDark); }
    };

    // "TRACKS  ZOOM - +" strip beside the timeline ruler; pinned to the top like the ruler.
    struct TracksStripComponent : public juce::Component
    {
        TracksStripComponent() { setViewportIgnoreDragFlag(true); }
        void paint(juce::Graphics& g) override
        {
            g.setColour(Theme::menuBar);
            g.fillRect(0, 0, getWidth(), TimelineComponent::rulerHeight);
            g.setColour(Theme::ink);
            g.fillRect(0, TimelineComponent::rulerHeight - Pixel::line, getWidth(), Pixel::line);
            g.setColour(Theme::goldLight);
            g.setFont(Pixel::displayFont(8.0f));
            g.drawText("TRACKS", 10, 0, 100, TimelineComponent::rulerHeight - Pixel::line, juce::Justification::centredLeft, false);
            if (!Pixel::touchUi) // touch: ZOOM - / + are in the drawer bar
            {
                g.setColour(Theme::goldPale);
                g.setFont(Pixel::uiFont(9.0f));
                g.drawText("ZOOM", getWidth() - 106, 0, 40, TimelineComponent::rulerHeight - Pixel::line, juce::Justification::centredRight, false);
            }
        }
    };

    HeaderHolderComponent headerHolder;
    TracksStripComponent tracksStrip;
    void pinStrips(int viewY); // ruler + TRACKS strip stay at the top while tracks scroll
    juce::OwnedArray<TrackComponent> trackComponents;
    SyncedViewport headerViewport;
    bool syncingScroll = false;

    SyncedViewport timelineViewport;
    TimelineComponent timeline{engine};

    // Mixer drawer: slides up over the bottom of the track area (Tab / MIXER button).
    struct MixerDrawer : public juce::Component
    {
        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::woodDark);
            g.setColour(Theme::ink);
            g.fillRect(0, 0, getWidth(), Pixel::line);
        }
    };

    MixerDrawer mixerDrawer;
    juce::Component mixerHolder;
    juce::OwnedArray<MixerChannelComponent> mixerComponents;
    juce::Viewport mixerViewport;
    MixerChannelComponent masterMixerComponent{engine.getMasterChannel(), "Master", Theme::gold, true};
    bool mixerOpen = false;
    std::unique_ptr<LyricsSheet> lyricsSheet; // View > Lyrics from InkWell (desktop)
    void setLyricsOpen(bool open);
    juce::File lyricsRootOverride; // --ui-inkwell-root=<dir> (tests)

    std::unique_ptr<juce::Component> fxPopover; // FxPanel overlay
    int fxTrackIndex = -1;
    void closeFx();
    juce::TooltipWindow tooltipWindow{this, 600};

    int trackCounter = 0;

    static constexpr int menuBarHeight = Pixel::touchUi ? 0 : 24; // touch: MENU button + sheet instead
    static constexpr int deckHeight = 96;
    static constexpr int drawerBarHeight = Pixel::touchUi ? 52 : 32; // touch: 44 px buttons
    static constexpr int statusBarHeight = 24;
    static constexpr int headerWidth = 288;
    static constexpr int mixerDrawerHeight = MixerChannelComponent::preferredHeight + 22;
    static constexpr int defaultTrackCount = 4;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
