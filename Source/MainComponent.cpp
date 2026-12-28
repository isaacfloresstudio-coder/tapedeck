#if JUCE_ANDROID
 // getEnv / getCurrentActivity / LocalRef, for the incoming .tdbook intent (checkIncomingFile).
 // Must come before the first JUCE header.
 #define JUCE_CORE_INCLUDE_JNI_HELPERS 1
#endif
#include "MainComponent.h"
#include "AboutPanel.h"
#include "AbletonExport.h"
#include "DawExport.h"
#include "BleedRemoval.h"
#include "sync/SyncSelfTest.h"
#include "SyncUiSelfTest.h"
#include "Theme.h"
#include "SettingsPanel.h"
#include "ConsoleLookAndFeel.h"
#include "FxPanel.h"
#include <cmath>

MainComponent::MainComponent(bool offlineTest)
{
    uiTestMode = offlineTest;
    juce::LookAndFeel::setDefaultLookAndFeel(&ConsoleLookAndFeel::getInstance());

    auto documents = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    recordingsFolder = documents.getChildFile("TapeDeck Recordings");
    projectsFolder = documents.getChildFile("TapeDeck Projects"); // older, pre-library projects (made on demand)
    libraryRoot = documents.getChildFile("TapeDeck Library");

    juce::PropertiesFile::Options options;
    options.applicationName = "TapeDeck";
    options.filenameSuffix = ".settings";
    options.folderName = "TapeDeck";
    options.osxLibrarySubFolder = "Application Support";
    appProperties.setStorageParameters(options);
    autosaveFile = options.getDefaultFile().getSiblingFile("Autosave").getChildFile("autosave.dawproj");

    if (Pixel::touchUi)
    {
        for (auto* b : {&menuButton, &undoButton, &redoButton})
        {
            b->setStackedLabel(true);
            addAndMakeVisible(*b);
        }
        menuButton.setLabelText("MENU");
        undoButton.setLabelText("UNDO");
        redoButton.setLabelText("REDO");
        menuButton.setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
        menuButton.onClick = [this] { toggleTouchMenu(); };
        undoButton.onClick = [this] { undo(); };
        redoButton.onClick = [this] { redo(); };
    }
    else
    {
        addAndMakeVisible(menuBarComponent);
    }

    // Project name lives in the menu bar's right end; click to rename.
    projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
    projectNameLabel.setJustificationType(juce::Justification::centredRight);
    projectNameLabel.setFont(Pixel::uiFont(11.0f));
    projectNameLabel.setColour(juce::Label::textColourId, Theme::textOnWood);
    projectNameLabel.setEditable(true, false, false);
    projectNameLabel.setTooltip("Click to rename the project");
    projectNameLabel.onTextChange = [this]
    {
        auto newName = projectNameLabel.getText().trim();
        if (newName.isEmpty())
        {
            projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
            return;
        }

        if (newName != projectName)
        {
            projectName = newName;
            projectDirty = true;
        }
        projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
        repaint();
    };
    addAndMakeVisible(projectNameLabel);
    songTitleButton.setTooltip("Switch song (Ctrl+PgUp / Ctrl+PgDn)");
    songTitleButton.leftAligned = Pixel::touchUi;
    songTitleButton.onClick = [this] { showSongMenu(); };
    addChildComponent(songTitleButton);

    if (!Pixel::touchUi)
    {
        logoButton.setTooltip("Library (Ctrl+L)");
        logoButton.onClick = [this] { showLibrary(); };
        addAndMakeVisible(logoButton);
    }

    // Transport
    rtzButton.setTooltip("Marker to bar 1 (Enter / Home)");
    rtzButton.onClick = [this] { returnToStartClicked(); };
    addAndMakeVisible(rtzButton);

    playButton.setTooltip("Play from the marker / stop back at the marker (Space)");
    playButton.onClick = [this]
    {
        if (engine.isRecording() || engine.isPlaying())
            pauseClicked();
        else
            playClicked();
    };
    addAndMakeVisible(playButton);

    stopButton.setTooltip("Stop and return to the marker (Esc)");
    stopButton.onClick = [this] { stopClicked(); };
    addAndMakeVisible(stopButton);

    recordButton.setTooltip("Record armed tracks (R)");
    recordButton.setLabelText("REC");
    recordButton.setColour(juce::TextButton::buttonColourId, Theme::recDark);
    recordButton.setColour(juce::TextButton::buttonOnColourId, Theme::rec);
    recordButton.onClick = [this] { recordClicked(); };
    addAndMakeVisible(recordButton);

    // Musical-time fields
    auto& mt = engine.getMusicalTime();

    auto setupCaption = [this](juce::Label& label)
    {
        label.setJustificationType(juce::Justification::centredLeft);
        label.setFont(Pixel::uiFont(9.0f));
        label.setColour(juce::Label::textColourId, Theme::goldPale);
        label.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(label);
    };

    auto setupField = [this](juce::TextEditor& editor, const juce::String& allowed, int maxChars,
                             juce::TextInputTarget::VirtualKeyboardType keypad)
    {
        editor.setJustification(juce::Justification::centred);
        Pixel::numberField(editor, Pixel::displayFont(8.0f), keypad);
        editor.setInputRestrictions(maxChars, allowed);
        editor.onReturnKey = [this] { applyMusicalTimeSettings(); };
        editor.onFocusLost = [this] { applyMusicalTimeSettings(); };
        addAndMakeVisible(editor);
    };

    setupCaption(tempoLabel);
    setupField(tempoEditor, "0123456789.", 6, juce::TextInputTarget::decimalKeyboard);
    tempoEditor.setText(juce::String(mt.tempoBpm, 1), juce::dontSendNotification);
    tempoEditor.setTooltip("Tempo (BPM)");

    tapTempoButton.setTooltip("Tap in time to set the tempo");
    tapTempoButton.onClick = [this] { tapTempoClicked(); };
    addAndMakeVisible(tapTempoButton);

    setupCaption(timeSigLabel);
    setupField(timeSigEditor, "0123456789/", 6, juce::TextInputTarget::phoneNumberKeyboard); // digits + "/"
    timeSigEditor.setText(juce::String(mt.beatsPerMeasure) + "/" + juce::String(mt.beatUnit), juce::dontSendNotification);
    timeSigEditor.setTooltip("Time signature, e.g. 4/4");

    setupCaption(lengthLabel);
    setupField(lengthEditor, "0123456789", 5, juce::TextInputTarget::numericKeyboard);
    lengthEditor.setText(juce::String(mt.songLengthMeasures), juce::dontSendNotification);
    lengthEditor.setTooltip("Song length (bars)");

    setupCaption(clickLabel);
    clickButton.setClickingTogglesState(true);
    clickButton.setTooltip("Metronome click (C)");
    clickButton.onClick = [this] { clickToggled(); };
    addAndMakeVisible(clickButton);

    setupCaption(countInLabel);
    countInCombo.addItem("OFF", 1);
    countInCombo.addItem("1 BAR", 2);
    countInCombo.addItem("2 BARS", 3);
    countInCombo.setSelectedId(1, juce::dontSendNotification);
    countInCombo.setTooltip("Count-in before recording starts");
    addAndMakeVisible(countInCombo);

    monitorButton.setClickingTogglesState(true);
    monitorButton.setColour(juce::TextButton::buttonOnColourId, Theme::meterOk);
    monitorButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
    monitorButton.setTooltip("Hear armed tracks' inputs through the mixer (I) - use headphones");
    monitorButton.onClick = [this] { setMonitoring(monitorButton.getToggleState()); };
    addAndMakeVisible(monitorButton);

    if (Pixel::touchUi)
    {
        // One FEEL button (opens a sheet) instead of the small tempo / time / length / click /
        // count-in fields, which stay as the model but aren't shown.
        for (auto* c : std::initializer_list<juce::Component*>{&tempoLabel, &tempoEditor, &tapTempoButton, &timeSigLabel, &timeSigEditor,
                                                               &lengthLabel, &lengthEditor, &clickLabel, &clickButton, &countInLabel, &countInCombo})
            c->setVisible(false);
        feelButton.getLines = [this]
        {
            const auto& m = engine.getMusicalTime();
            const auto bpm = juce::String(m.tempoBpm, std::abs(m.tempoBpm - std::round(m.tempoBpm)) < 0.05 ? 0 : 1);
            const int countIn = countInCombo.getSelectedId() - 1;
            return juce::StringArray{bpm + " " + juce::String(m.beatsPerMeasure) + "/" + juce::String(m.beatUnit),
                                     juce::String("CLICK ") + (clickButton.getToggleState() ? "ON" : "OFF") + "  -  "
                                         + (countIn == 0 ? juce::String("NO COUNT-IN") : "COUNT-IN " + juce::String(countIn))};
        };
        feelButton.onClick = [this] { showFeelSheet(); };
        addAndMakeVisible(feelButton);
    }

    // Drawer bar
    mixerButton.setClickingTogglesState(true);
    mixerButton.setTooltip("Show the mixer (Tab)");
    mixerButton.onClick = [this] { setMixerOpen(mixerButton.getToggleState()); };
    addAndMakeVisible(mixerButton);

    loopButton.setClickingTogglesState(true);
    loopButton.setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
    loopButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
    loopButton.setTooltip("Loop playback over the range dragged on the ruler (L)");
    loopButton.onClick = [this] { setLoopEnabled(loopButton.getToggleState()); };
    addAndMakeVisible(loopButton);

    takesButton.setClickingTogglesState(true);
    takesButton.setColour(juce::TextButton::buttonOnColourId, Theme::recHot);
    takesButton.setColour(juce::TextButton::textColourOnId, Theme::paperLight);
    takesButton.setTooltip("Take mode (T): Record loops - record N bars, rest M bars, repeat until Stop. "
                           "Every pass becomes a take you can switch on the clip.");
    takesButton.onClick = [this] { setTakeMode(takesButton.getToggleState(), engine.getTakeRecBars(), engine.getTakeRestBars()); };
    addAndMakeVisible(takesButton);

    recMinusButton.onClick = [this] { setTakeMode(engine.isTakeModeEnabled(), engine.getTakeRecBars() - 1, engine.getTakeRestBars()); };
    recPlusButton.onClick = [this] { setTakeMode(engine.isTakeModeEnabled(), engine.getTakeRecBars() + 1, engine.getTakeRestBars()); };
    restMinusButton.onClick = [this] { setTakeMode(engine.isTakeModeEnabled(), engine.getTakeRecBars(), engine.getTakeRestBars() - 1); };
    restPlusButton.onClick = [this] { setTakeMode(engine.isTakeModeEnabled(), engine.getTakeRecBars(), engine.getTakeRestBars() + 1); };
    recMinusButton.setTooltip("Fewer bars per take");
    recPlusButton.setTooltip("More bars per take");
    restMinusButton.setTooltip("Fewer rest bars between takes");
    restPlusButton.setTooltip("More rest bars between takes");
    for (auto* b : {&recMinusButton, &recPlusButton, &restMinusButton, &restPlusButton})
        addChildComponent(*b); // shown only while TAKES is on (refreshRecordingOptions)
    refreshRecordingOptions();

    exportButton.setTooltip("Render a WAV mixdown (Ctrl+E)");
    exportButton.onClick = [this] { exportClicked(); };
    addAndMakeVisible(exportButton);

    // Track header column
    zoomOutButton.setTooltip("Zoom out (Ctrl+-)");
    zoomOutButton.onClick = [this] { timeline.zoomOut(); };
    headerHolder.addAndMakeVisible(tracksStrip);
    zoomInButton.setTooltip("Zoom in (Ctrl+=)");
    zoomInButton.onClick = [this] { timeline.zoomIn(); };
    // Touch: the TRACKS strip is only 28 px tall, so ZOOM - / + sit in the drawer bar (44 px).
    for (auto* b : {&zoomOutButton, &zoomInButton})
        if (Pixel::touchUi)
            addAndMakeVisible(*b);
        else
            tracksStrip.addAndMakeVisible(*b);
    if (Pixel::touchUi)
    {
        zoomOutButton.setButtonText("ZOOM -");
        zoomInButton.setButtonText("ZOOM +");
    }
    addTrackButton.onClick = [this] { addTrackClicked(); };
    headerHolder.addAndMakeVisible(addTrackButton);

    headerViewport.setViewedComponent(&headerHolder, false);
    headerViewport.setScrollBarsShown(false, false, true, false);
    // Swipe the header column to scroll tracks (sliders/inputs opt out, see TrackComponent):
    // phones with any drag; desktop with a finger or pen (a Windows tablet), not the mouse.
    headerViewport.setScrollOnDragMode(Pixel::touchUi ? juce::Viewport::ScrollOnDragMode::all
                                                      : juce::Viewport::ScrollOnDragMode::nonHover);
    headerViewport.onVisibleAreaChanged = [this](const juce::Rectangle<int>& area)
    {
        pinStrips(area.getY());
        if (syncingScroll)
            return;
        syncingScroll = true;
        timelineViewport.setViewPosition(timelineViewport.getViewPositionX(), area.getY());
        syncingScroll = false;
    };
    addAndMakeVisible(headerViewport);

    timelineViewport.setViewedComponent(&timeline, false);
    timelineViewport.setScrollBarsShown(true, true);
    if (Pixel::touchUi)
        timelineViewport.setScrollBarThickness(16); // a finger can grab it
    timelineViewport.onVisibleAreaChanged = [this](const juce::Rectangle<int>& area)
    {
        pinStrips(area.getY());
        if (syncingScroll)
            return;
        syncingScroll = true;
        headerViewport.setViewPosition(0, area.getY());
        syncingScroll = false;
    };
    addAndMakeVisible(timelineViewport);

    timeline.onBeforeClipEdit = [this] { pushUndoSnapshot(); };
    timeline.onCopyRangeRequested = [this](int trackIndex, double fromSeconds, double toSeconds)
    {
        const auto& musicalTime = engine.getMusicalTime();
        copyRangeFromTrack(trackIndex, fromSeconds, toSeconds,
                           musicalTime.formatPosition(fromSeconds) + "-" + musicalTime.formatPosition(toSeconds));
    };
    timeline.onPasteRequested = [this](int trackIndex) { pasteOntoTrack(trackIndex); };
    timeline.onLoopFillRequested = [this](int trackIndex) { loopFillOntoTrack(trackIndex); };
    timeline.onLoopFillVaryRequested = [this](int trackIndex) { loopFillOntoTrack(trackIndex, true); };
    timeline.onCopySelection = [this] { copySelection(); };
    timeline.onPasteSelection = [this] { pasteSelection(); };
    timeline.onDeleteSelection = [this] { deleteSelection(); };
    timeline.onDeleteWholeClip = [this] { deleteSelection(true); };
    timeline.hasClipboardForContextMenu = [this] { return hasClipboard; };
    timeline.getPasteSnapToMeasure = [this] { return pasteSnapToMeasure; };
    timeline.setPasteSnapToMeasure = [this](bool snapToMeasure) { pasteSnapToMeasure = snapToMeasure; };
    timeline.onFilesDropped = [this](const juce::StringArray& filePaths, int trackIndex, double atSeconds)
    {
        importFilesOntoTrack(filePaths, trackIndex, atSeconds);
    };

    // Mixer drawer (hidden until opened)
    mixerViewport.setViewedComponent(&mixerHolder, false);
    mixerViewport.setScrollBarsShown(false, true);
    mixerDrawer.addAndMakeVisible(mixerViewport);
    masterMixerComponent.fxButton.onClick = [this] { showFxForTrack(-1, masterMixerComponent); };
    mixerDrawer.addAndMakeVisible(masterMixerComponent);
    addChildComponent(mixerDrawer);

    setSize(1280, 720);

    // Seed with a full set of tracks so there's something to record into right away.
    for (int i = 0; i < defaultTrackCount; ++i)
        engine.addTrack("Track " + juce::String(++trackCounter));
    rebuildTrackList();

    if (offlineTest) return;
    loadSettings();
    persistedState = currentStateJson();

    startTimerHz(30);

    setWantsKeyboardFocus(true);
    grabKeyboardFocus();
    juce::Desktop::getInstance().addFocusChangeListener(this);

    // Offer to recover a session that crashed or was closed unsaved (after any --ui-* flags have
    // been applied, so test runs can opt out).
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Timer::callAfterDelay(Pixel::touchUi ? 1500 : 600, [safeThis]
    {
        if (safeThis != nullptr)
            safeThis->offerRecovery();
    });

    // Android: ask once for All files access (after the loading screen and any recovery prompt).
    setupAllFilesPrompt();
    juce::Timer::callAfterDelay(1800, [safeThis] { if (safeThis != nullptr) safeThis->checkAllFilesAccess(20); });
}

MainComponent::~MainComponent()
{
    sync.reset(); // the sync host's threads ask the engine whether it's busy: stop them first
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    closeFx();

    // Block until any in-flight export finishes (or the timeout elapses) before member
    // destruction begins, since the export job accesses `engine` from a background thread.
    exportThreadPool.removeAllJobs(true, 10000);

    engine.stopRecording();
    engine.stopPlayback();

    if (!uiTestMode)
    {
        // Unsaved work is kept as the autosave (offered back on next launch); otherwise clear it.
        if (currentStateJson() != persistedState)
            autosaveTick(true);
        else
            autosaveFile.deleteFile();
        saveSettings();
    }
}

juce::String MainComponent::currentStateJson()
{
    return juce::JSON::toString(Project::captureState(engine, trackCounter, projectName), true);
}

void MainComponent::markPersisted()
{
    projectDirty = false;
    persistedState = autosavedState = currentStateJson();
    if (!uiTestMode)
        autosaveFile.deleteFile();
}

void MainComponent::autosaveTick(bool force)
{
    if (uiTestMode || engine.isRecording())
        return;
    if (!force && ++autosaveTicks < 30 * 30) // every 30 s (30 Hz timer)
        return;
    autosaveTicks = 0;

    const auto state = currentStateJson();
    if (state == persistedState || state == autosavedState)
        return;

    autosaveFile.getParentDirectory().createDirectory();
    if (Project::save(engine, trackCounter, projectName, autosaveFile))
        autosavedState = state;
    if (auto* s = appProperties.getUserSettings())
    {
        s->setValue("autosaveSong", currentSongFile.getFullPathName());
        s->setValue("autosaveSongTitle", currentSongTitle);
    }
    saveSettings();
}

void MainComponent::offerRecovery()
{
    if (uiTestMode || !autosaveFile.existsAsFile())
        return;

    // Android: an AlertWindow raised before the full-screen activity window is up is never shown
    // (the autosave was kept but the prompt was lost), so mobile waits 1.5 s and until we're on
    // screen. (The peer never reports focus on Android, so don't wait for that.)
    if (Pixel::touchUi && (!isShowing() || getPeer() == nullptr) && recoveryAttempts++ < 40)
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::Timer::callAfterDelay(250, [safeThis] { if (safeThis != nullptr) safeThis->offerRecovery(); });
        return;
    }

    const auto when = autosaveFile.getLastModificationTime().formatted("%d %b %H:%M");
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::AlertWindow::showOkCancelBox(juce::MessageBoxIconType::NoIcon, "Recover unsaved work?",
        "TapeDeck closed with unsaved changes (autosaved " + when + ").\nRecover them?", "Recover", "Discard", this,
        juce::ModalCallbackFunction::create([safeThis](int result)
        {
            if (safeThis == nullptr)
                return;
            if (result == 1)
            {
                const auto saved = safeThis->autosaveFile;
                safeThis->loadProjectFile(saved);
                // Back into the library song it belonged to (saves go there again).
                if (auto* s = safeThis->appProperties.getUserSettings())
                {
                    const juce::File song(s->getValue("autosaveSong"));
                    if (song != juce::File() && song.getParentDirectory().isDirectory())
                    {
                        safeThis->currentSongFile = song;
                        safeThis->currentSongTitle = s->getValue("autosaveSongTitle", safeThis->projectName);
                        safeThis->recordingsFolder = song.getSiblingFile("audio");
                        safeThis->projectName = safeThis->currentSongTitle;
                        safeThis->projectNameLabel.setText(safeThis->projectName.toUpperCase(), juce::dontSendNotification);
                    }
                }
                safeThis->hideLibrary(); // (updates the title)
                // Still unsaved: keep autosaving (and keep it on quit) until a real save.
                safeThis->persistedState = {};
                safeThis->autosavedState = {};
                safeThis->autosaveTick(true);
                safeThis->projectDirty = true;
                safeThis->setStatus("Recovered unsaved work - save it to keep it");
                safeThis->repaint();
            }
            else
            {
                safeThis->autosaveFile.deleteFile();
            }
        }));
}

void MainComponent::loadSettings()
{
    auto* s = appProperties.getUserSettings();
    if (s == nullptr)
        return;

   #if !(JUCE_ANDROID || JUCE_IOS)
    savedDeviceState = s->getXmlValue("audioDevice"); // opened once, after the window is up
    // A library folder picked with CHANGE... in the library footer.
    if (const auto folder = s->getValue("libraryFolder"); folder.isNotEmpty() && juce::File::isAbsolutePath(folder))
        libraryRoot = juce::File(folder);
   #endif
    engine.setRecordingOffsetMs(s->getDoubleValue("recordingOffsetMs", 0.0));
    setTakeMode(s->getBoolValue("takeMode", false), s->getIntValue("takeRecBars", 2), s->getIntValue("takeRestBars", 1));
    countInCombo.setSelectedId(juce::jlimit(1, countInCombo.getNumItems(), s->getIntValue("countIn", 1)), juce::dontSendNotification);
   #if !(JUCE_ANDROID || JUCE_IOS)
    if (s->getBoolValue("lyricsOpen", false))
        juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->setLyricsOpen(true); });
   #endif
    engine.setClickLevel((float) s->getDoubleValue("clickLevel", 0.6));
    clickButton.setToggleState(s->getBoolValue("click", false), juce::dontSendNotification);
    clickToggled();
}

void MainComponent::saveSettings()
{
    auto* s = appProperties.getUserSettings();
    if (s == nullptr || uiTestMode)
        return;

    if (auto xml = engine.isDeviceOpen() ? engine.getDeviceManager().createStateXml() : nullptr)
        s->setValue("audioDevice", xml.get());
    s->setValue("recordingOffsetMs", engine.getRecordingOffsetMs());
    s->setValue("takeMode", engine.isTakeModeEnabled());
    s->setValue("takeRecBars", engine.getTakeRecBars());
    s->setValue("takeRestBars", engine.getTakeRestBars());
    s->setValue("countIn", countInCombo.getSelectedId());
    s->setValue("click", clickButton.getToggleState());
    s->setValue("clickLevel", engine.getClickLevel());
    s->setValue("libraryFolder", libraryRoot.getFullPathName());
    s->saveIfNeeded();
}

void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(Theme::woodDark);
    paintDeck(g);

    // Drawer bar
    Pixel::frame(g, drawerBarBounds.withTrimmedTop(-Pixel::line), Theme::wood);

    // Take-mode steppers: "REC BARS [-] 2 [+]  REST [-] 1 [+]" - the value boxes are little LCDs.
    // Only while TAKES is on; otherwise the bar stays quiet.
    if (engine.isTakeModeEnabled())
    {
        const bool on = true;
        g.setFont(Pixel::uiFont(9.0f));
        g.setColour(on ? Theme::goldPale : Theme::goldPale.withAlpha(0.5f));
        g.drawText("REC BARS", recLabelBounds, juce::Justification::centredRight, false);
        g.drawText("REST", restLabelBounds, juce::Justification::centredRight, false);
        for (auto [box, value] : {std::pair{recValueBounds, engine.getTakeRecBars()}, std::pair{restValueBounds, engine.getTakeRestBars()}})
        {
            Pixel::box(g, box, Theme::hud);
            g.setColour(on ? Theme::goldLight : Theme::hudLabel);
            g.setFont(Pixel::displayFont(8.0f));
            g.drawText(juce::String(value), box, juce::Justification::centred, false);
        }
    }

    paintStatusBar(g);

    // Unsaved-changes marker next to the project name in the menu bar.
    if (projectDirty && songTitleButton.isVisible())
        Pixel::box(g, {Pixel::touchUi ? songTitleButton.getX() + songTitleButton.idealWidth() + 4 : songTitleButton.getRight() + 4,
                        songTitleButton.getBounds().getCentreY() - 4, 8, 8}, Theme::goldLight);
    else if (projectDirty)
        Pixel::box(g, {Pixel::touchUi ? projectNameLabel.getX() + juce::GlyphArrangement::getStringWidthInt(projectNameLabel.getFont(), projectNameLabel.getText()) + 8
                                       : projectNameLabel.getRight() + 4,
                        projectNameLabel.getBounds().getCentreY() - 4, 8, 8}, Theme::goldLight);
}

void MainComponent::paintDeck(juce::Graphics& g)
{
    // Deck panel
    g.setColour(Theme::wood);
    g.fillRect(deckBounds);
    g.setColour(Theme::bevelLight(Theme::wood));
    g.fillRect(deckBounds.getX(), deckBounds.getY(), deckBounds.getWidth(), Pixel::line);
    g.setColour(Theme::bevelDark(Theme::wood));
    g.fillRect(deckBounds.getX(), deckBounds.getBottom() - 6, deckBounds.getWidth(), 4);
    g.setColour(Theme::ink);
    g.fillRect(deckBounds.getX(), deckBounds.getBottom() - Pixel::line, deckBounds.getWidth(), Pixel::line);

    // Cassette logo: logoButton (a child, clickable: the library). The wordmark beside it is
    // dropped on narrow windows. Touch: MENU / UNDO / REDO buttons sit there instead.
    if (!Pixel::touchUi && showWordmark)
    {
        g.setColour(Theme::ink);
        g.setFont(Pixel::displayFont(16.0f));
        const int wx = deckBounds.getX() + 92, wy = deckBounds.getY() + 22;
        g.drawText("TAPE", wx + 2, wy + 2, 120, 18, juce::Justification::centredLeft, false);
        g.drawText("DECK", wx + 2, wy + 28, 120, 18, juce::Justification::centredLeft, false);
        g.setColour(Theme::goldLight);
        g.drawText("TAPE", wx, wy, 120, 18, juce::Justification::centredLeft, false);
        g.drawText("DECK", wx, wy + 26, 120, 18, juce::Justification::centredLeft, false);
    }

    g.setColour(Theme::goldPale);
    g.setFont(Pixel::uiFont(9.0f));
    if (!Pixel::touchUi) // touch: the project name sits on this line
        g.drawText("TRANSPORT", rtzButton.getX(), deckBounds.getY() + 6, 120, 12, juce::Justification::centredLeft, false);
    g.drawText("MASTER", masterMeterBounds.getX(), deckBounds.getY() + 6, 80, 12, juce::Justification::centredLeft, false);

    // Tape-counter LCD: bar.beat.tick, clock time, REC tag, song length.
    Pixel::box(g, lcdBounds, Theme::hud);
    g.setColour(Theme::selectedBorder);
    g.drawRect(lcdBounds.reduced(Pixel::line), Pixel::line);

    const auto& mt = engine.getMusicalTime();
    const double seconds = engine.getPlayheadSeconds();
    const auto pos = mt.secondsToPosition(seconds);
    const auto counter = juce::String(pos.measure).paddedLeft('0', 3) + "." + juce::String(pos.beat) + "." + juce::String(pos.tick);
    const double absSeconds = std::abs(seconds);
    const auto clock = juce::String(seconds < 0.0 ? "-" : "") + juce::String((int) (absSeconds / 60.0)).paddedLeft('0', 2) + ":"
                       + juce::String(std::fmod(absSeconds, 60.0), 3).paddedLeft('0', 6);

    auto inner = lcdBounds.reduced(14, 8);
    g.setColour(Theme::hudLabel);
    g.setFont(Pixel::uiFont(9.0f));
    g.drawText("BAR . BEAT . TICK", inner.getX(), inner.getY(), 100, 12, juce::Justification::centredLeft, false);
    if (lcdBounds.getWidth() >= 270) // narrow LCD: LEN is still in the LEN box next to it
        g.drawText("LEN " + juce::String(mt.songLengthMeasures) + " BARS", inner.getRight() - 120, inner.getBottom() - 12, 120, 12,
                   juce::Justification::centredRight, false);

    g.setFont(Pixel::displayFont(24.0f));
    g.setColour(juce::Colour(0xff10121c));
    g.drawText(counter, inner.getX() + 2, inner.getY() + 18, 260, 26, juce::Justification::centredLeft, false);
    g.setColour(Theme::goldLight);
    g.drawText(counter, inner.getX(), inner.getY() + 16, 260, 26, juce::Justification::centredLeft, false);

    g.setFont(Pixel::displayFont(8.0f));
    g.setColour(Theme::goldPale);
    g.drawText(clock, inner.getX(), inner.getBottom() - 10, 120, 10, juce::Justification::centredLeft, false);

    // Top-right tag: take-mode state, REC (blinking), or LOOP.
    const auto takeStatus = engine.getTakeStatus();
    const bool blinkOn = (juce::Time::getMillisecondCounter() / 500) % 2 == 0;
    auto tag = juce::Rectangle<int>(inner.getRight() - 96, inner.getY() + 2, 96, 10);
    if (takeStatus.active)
    {
        if (takeStatus.recording)
        {
            g.setColour(Theme::recHot);
            g.drawText("TAKE " + juce::String(takeStatus.takeNumber) + " REC", tag.withTrimmedRight(14), juce::Justification::centredRight, false);
            if (blinkOn)
                Pixel::box(g, {tag.getRight() - 8, tag.getY(), 8, 8}, Theme::recHot, Theme::recHot, 1);
        }
        else
        {
            g.setColour(Theme::goldLight);
            g.drawText((takeStatus.takeNumber == 1 ? "COUNT-IN " : "REST ") + juce::String(takeStatus.beatsUntilNextTake),
                       tag, juce::Justification::centredRight, false);
        }
    }
    else if (engine.isRecording())
    {
        if (blinkOn)
        {
            g.setColour(Theme::recHot);
            g.drawText("REC", tag.withTrimmedRight(20), juce::Justification::centredRight, false);
            Pixel::box(g, {tag.getRight() - 8, tag.getY(), 8, 8}, Theme::recHot, Theme::recHot, 1);
        }
    }
    else if (engine.isLoopEnabled())
    {
        g.setColour(Theme::goldLight);
        g.drawText("LOOP", tag, juce::Justification::centredRight, false);
    }

    // Master meter: L / R bars.
    auto mm = masterMeterBounds;
    Pixel::meter(g, mm.removeFromTop(16), masterMeterBallistics[0].position, false);
    mm.removeFromTop(2);
    Pixel::meter(g, mm.removeFromTop(16), masterMeterBallistics[1].position, false);
    const float peakPos = juce::jmax(masterMeterBallistics[0].position, masterMeterBallistics[1].position);
    const float peakDb = MeterBallistics::minDb + peakPos * (MeterBallistics::maxDb - MeterBallistics::minDb);
    g.setColour(peakDb > -0.1f ? Theme::recHot : Theme::goldPale);
    g.setFont(Pixel::uiFont(9.0f));
    g.drawText(peakPos <= 0.0f ? "-INF DB" : juce::String(peakDb, 1) + " DB", masterMeterBounds.getX(), masterMeterBounds.getBottom() - 12,
               masterMeterBounds.getWidth(), 12, juce::Justification::centredRight, false);
    g.setColour(Theme::goldPale);
    g.setFont(Pixel::uiFont(9.0f));
    g.drawText("L / R", masterMeterBounds.getX(), masterMeterBounds.getBottom() - 12, 80, 12, juce::Justification::centredLeft, false);
}

juce::String MainComponent::deviceSummary() const
{
    auto* device = const_cast<AudioEngine&>(engine).getDeviceManager().getCurrentAudioDevice();
    if (device == nullptr)
        return "NO AUDIO DEVICE";

    const double sr = device->getCurrentSampleRate();
    const int block = device->getCurrentBufferSizeSamples();
    const double latencyMs = 1000.0 * engine.getRecordingLatencySeconds();
    return juce::String(sr / 1000.0, sr == std::floor(sr / 1000.0) * 1000.0 ? 0 : 1) + " KHZ  -  " + juce::String(block)
           + " SMP  -  LATENCY " + juce::String(latencyMs, 1) + " MS COMPENSATED  -  MONITOR: "
           + (engine.isMonitoring() ? "INPUT" : "OFF");
}

void MainComponent::paintStatusBar(juce::Graphics& g)
{
    g.setColour(Theme::ink);
    g.fillRect(statusBounds);
    g.setColour(Theme::hud);
    g.fillRect(statusBounds.withTrimmedTop(Pixel::line));

    auto area = statusBounds.withTrimmedTop(Pixel::line).reduced(10, 0);
    g.setFont(Pixel::uiFont(10.0f));

    // Armed tracks (red LED) or the last status message.
    juce::StringArray armed;
    for (int i = 0; i < engine.getNumTracks(); ++i)
        if (auto* t = engine.getTrack(i); t != nullptr && t->isArmed())
            armed.add(t->getName().toUpperCase() + (t->getInputChannel() < 0 ? " < NO INPUT" : t->isStereoInput() ? " < IN 1+2" : " < IN " + juce::String(t->getInputChannel() + 1)));

    auto left = area.removeFromLeft(juce::jmin(420, area.getWidth() / 2));
    const bool freshStatus = statusSetAtMs != 0 && juce::Time::getMillisecondCounter() - statusSetAtMs < 6000;
    if (!armed.isEmpty() && !freshStatus)
    {
        Pixel::box(g, {left.getX(), left.getCentreY() - 4, 8, 8}, Theme::rec);
        g.setColour(Theme::hudText);
        g.drawText("ARMED: " + armed.joinIntoString(", "), left.withTrimmedLeft(14), juce::Justification::centredLeft, true);
    }
    else
    {
        g.setColour(Theme::hudText);
        g.drawText(statusText.toUpperCase(), left, juce::Justification::centredLeft, true);
    }

    // Keycap prompts, right-aligned.
    struct Prompt { const char* key; const char* label; };
    const Prompt prompts[] = {{"SPACE", "PLAY"}, {"R", "REC"}, {"T", "TAKES"}, {"L", "LOOP"}, {"I", "MONITOR"}, {"TAB", "MIXER"}};
    int x = area.getRight();
    constexpr bool showKeyPrompts = !Pixel::touchUi; // no keyboard on a phone/tablet
    for (int i = showKeyPrompts ? (int) std::size(prompts) - 1 : -1; i >= 0; --i)
    {
        const auto& p = prompts[i];
        const int labelW = juce::GlyphArrangement::getStringWidthInt(Pixel::uiFont(10.0f), p.label) + 2;
        const int keyW = juce::jmax(20, juce::GlyphArrangement::getStringWidthInt(Pixel::uiFont(8.0f), p.key) + 10);
        x -= labelW;
        g.setColour(Theme::hudText);
        g.setFont(Pixel::uiFont(10.0f));
        g.drawText(p.label, x, area.getY(), labelW, area.getHeight(), juce::Justification::centredLeft, false);
        x -= keyW + 5;
        juce::Rectangle<int> cap(x, area.getCentreY() - 8, keyW, 16);
        Pixel::box(g, cap, Theme::paperLight);
        g.setColour(Theme::ink);
        g.setFont(Pixel::uiFont(8.0f));
        g.drawText(p.key, cap, juce::Justification::centred, false);
        x -= 14;
    }

    // Device info between the two.
    g.setColour(Theme::hudLabel);
    g.setFont(Pixel::uiFont(10.0f));
    g.drawText(deviceSummary(), area.getX(), area.getY(), x - area.getX() - 10, area.getHeight(), juce::Justification::centredRight, true);
}

void MainComponent::resized()
{
    if (splash != nullptr)
    {
        splash->setBounds(getLocalBounds());
        splash->toFront(false);
    }
    if (updateNotice != nullptr)
        updateNotice->setTopLeftPosition(getWidth() - updateNotice->getWidth() - 24, getHeight() - updateNotice->getHeight() - 48);
    auto area = getLocalBounds();
    if (mobileSheet != nullptr)
        mobileSheet->setBounds(getLocalBounds());
    if (library != nullptr)
        library->setBounds(getLocalBounds());
    updateTrackPage();

    auto menuRow = area.removeFromTop(menuBarHeight);
    menuBarComponent.setBounds(menuRow);
    if (!Pixel::touchUi)
    {
        projectNameLabel.setBounds(menuRow.getRight() - 300, 0, 280, menuBarHeight - Pixel::line);
        const int w = juce::jmin(420, songTitleButton.idealWidth() + 8);
        songTitleButton.setBounds(menuRow.getRight() - 20 - w, 0, w, menuBarHeight - Pixel::line);
    }

    // Deck
    deckBounds = area.removeFromTop(deckHeight);
    const int dx = deckBounds.getX(), dy = deckBounds.getY();
    logoBounds = {dx + 16, dy + 16, 64, 44};
    // Below 1200 px the wordmark goes (the transport moves left) so the LCD never runs under
    // TEMPO / TIME (it needs 196 px; with the wordmark that only fits from ~1172 px up).
    showWordmark = !Pixel::touchUi && deckBounds.getWidth() >= 1200;
    if (!Pixel::touchUi)
        logoButton.setBounds(logoBounds);

    if (Pixel::touchUi)
    {
        // Big finger targets where the logo + wordmark sit on desktop; the project name moves to
        // the transport caption line.
        // Narrow phones (S25: 1170 wide at 2x, less a camera cut-out) tighten this cluster so
        // the LCD keeps its minimum width instead of running under the tempo controls.
        const bool narrow = deckBounds.getWidth() < 1200;
        menuButton.setBounds(dx + 12, dy + 10, narrow ? 62 : 74, 76);
        undoButton.setBounds(menuButton.getRight() + 6, dy + 10, narrow ? 52 : 62, 76);
        redoButton.setBounds(undoButton.getRight() + 6, dy + 10, narrow ? 52 : 62, 76);
        projectNameLabel.setBounds(redoButton.getRight() + 10, dy + 3, 270, 18);
        projectNameLabel.setJustificationType(juce::Justification::centredLeft);
        songTitleButton.setBounds(redoButton.getRight() + 6, dy, juce::jmin(360, songTitleButton.idealWidth() + 8), 24);
        if (menuSheet != nullptr)
            menuSheet->setBounds(getLocalBounds());
    }

    {
        const bool narrow = Pixel::touchUi && deckBounds.getWidth() < 1200;
        int tx = Pixel::touchUi ? redoButton.getRight() + 10 : showWordmark ? dx + 232 : logoBounds.getRight() + 16;
        const int gap = narrow ? 4 : 6;
        rtzButton.setBounds(tx, dy + 24, narrow ? 46 : 52, 50);    tx = rtzButton.getRight() + gap;
        playButton.setBounds(tx, dy + 24, narrow ? 54 : 60, 50);   tx = playButton.getRight() + gap;
        stopButton.setBounds(tx, dy + 24, narrow ? 46 : 52, 50);   tx = stopButton.getRight() + gap;
        recordButton.setBounds(tx, dy + 24, narrow ? 76 : 88, 50);
    }

    // Right cluster is anchored to the right edge so wider windows just get more air in the middle.
    const int rx = deckBounds.getRight() - 440;
    // Touch: FEEL (one big button for tempo / time / length / click / count-in) + MONITOR.
    const int feelX = deckBounds.getRight() - 128 - 8 - 112 - 8 - 156;
    if (Pixel::touchUi)
    {
        feelButton.setBounds(feelX, dy + 10, 156, 76);
        monitorButton.setBounds(feelButton.getRight() + 8, dy + 10, 112, 76);
    }

    // The LCD gives up width on narrow windows (phones at 2x are 1200 wide) instead of running
    // under the tempo controls.
    const int lcdX = recordButton.getRight() + 20;
    lcdBounds = {lcdX, dy + 10, juce::jlimit(196, 300, (Pixel::touchUi ? feelX : rx) - 14 - lcdX), 76};
    tempoLabel.setBounds(rx, dy + 6, 60, 14);
    tempoEditor.setBounds(rx, dy + 22, 62, 28);
    tapTempoButton.setBounds(rx + 66, dy + 22, 44, 30);
    timeSigLabel.setBounds(rx, dy + 56, 40, 14);
    timeSigEditor.setBounds(rx + 36, dy + 54, 46, 26);
    lengthLabel.setBounds(rx + 86, dy + 56, 30, 14);
    lengthEditor.setBounds(rx + 112, dy + 54, 44, 26);

    clickLabel.setBounds(rx + 166, dy + 6, 60, 14);
    clickButton.setBounds(rx + 166, dy + 22, 62, 30);
    countInCombo.setBounds(rx + 232, dy + 22, 72, 28);
    countInLabel.setBounds(rx + 232, dy + 6, 72, 14);

    if (!Pixel::touchUi)
        monitorButton.setBounds(rx + 166, dy + 54, 138, 28);

    masterMeterBounds = {deckBounds.getRight() - 128, dy + 22, 116, 52};

    // Bottom bars
    statusBounds = area.removeFromBottom(statusBarHeight);
    drawerBarBounds = area.removeFromBottom(drawerBarHeight);
    mixerButton.setBounds(drawerBarBounds.getX() + 8, drawerBarBounds.getY() + 4, 110, drawerBarHeight - 8);
    {
        // Touch: taller bar and 44 px steppers (22 px is too small for a finger).
        const int bh = drawerBarHeight - 8, step = Pixel::touchUi ? 44 : 22;
        const int by = drawerBarBounds.getY() + 4;
        int x = mixerButton.getRight() + (Pixel::touchUi ? 14 : 24);
        loopButton.setBounds(x, by, 96, bh);           x += 96 + 8;
        takesButton.setBounds(x, by, 104, bh);         x += 104 + 10;
        recLabelBounds = {x, by, 58, bh};              x += 58 + 6;
        recMinusButton.setBounds(x, by, step, bh);     x += step + 2;
        recValueBounds = {x, by + 2, 30, bh - 4};      x += 30 + 2;
        recPlusButton.setBounds(x, by, step, bh);      x += step + 10;
        restLabelBounds = {x, by, 32, bh};             x += 32 + 6;
        restMinusButton.setBounds(x, by, step, bh);    x += step + 2;
        restValueBounds = {x, by + 2, 30, bh - 4};     x += 30 + 2;
        restPlusButton.setBounds(x, by, step, bh);
    }
    exportButton.setBounds(drawerBarBounds.getRight() - 178, drawerBarBounds.getY() + 4, 170, drawerBarHeight - 8);
    if (Pixel::touchUi)
    {
        zoomInButton.setBounds(exportButton.getX() - 12 - 88, drawerBarBounds.getY() + 4, 88, drawerBarHeight - 8);
        zoomOutButton.setBounds(zoomInButton.getX() - 6 - 88, drawerBarBounds.getY() + 4, 88, drawerBarHeight - 8);
    }

    // Lyric sheet (InkWell) on the right of the tracks.
    if (lyricsSheet != nullptr)
        lyricsSheet->setBounds(area.removeFromRight(juce::jlimit(260, 380, area.getWidth() / 4)));

    // Tracks: header column + timeline share one vertical scroll position.
    const auto trackArea = area;
    if (Pixel::touchUi)
    {
        // Phones: track rows hold three 44 px lines (name + input / ARM M S FX / volume), so a
        // row is at least 160 px: 2 rows on a landscape phone, more on tablets; the rest scroll
        // (finger-sized controls beat seeing every track).
        const int lanes = area.getHeight() - TimelineComponent::rulerHeight - 16; // 16: horizontal scrollbar
        const int visibleRows = juce::jmax(1, lanes / 160);
        TimelineComponent::rowHeight = juce::jmax(160, lanes / visibleRows);
    }
    auto headerArea = area.removeFromLeft(headerWidth);
    // The timeline's horizontal scrollbar takes the bottom strip: both columns show exactly the
    // height above it, so when every track fits there is nothing to scroll (no 1-scrollbar wobble).
    const int hBar = timelineViewport.getScrollBarThickness();
    const int visibleHeight = juce::jmax(0, trackArea.getHeight() - hBar);
    headerViewport.setBounds(headerArea.withHeight(visibleHeight));
    timelineViewport.setBounds(area);

    const int addTrackH = Pixel::touchUi ? 44 : 28;
    const int contentHeight = TimelineComponent::rulerHeight + trackComponents.size() * TimelineComponent::rowHeight + addTrackH + 20;
    timeline.setMinimumHeight(juce::jmax(visibleHeight, contentHeight));
    timeline.relayout();

    headerHolder.setSize(headerWidth, juce::jmax(visibleHeight, contentHeight));
    pinStrips(timelineViewport.getViewPositionY());
    if (!Pixel::touchUi) // (touch: in the drawer bar)
    {
        zoomOutButton.setBounds(headerWidth - 62, 3, 24, 20);
        zoomInButton.setBounds(headerWidth - 34, 3, 24, 20);
    }
    for (int i = 0; i < trackComponents.size(); ++i)
        trackComponents.getUnchecked(i)->setBounds(0, TimelineComponent::rulerHeight + i * TimelineComponent::rowHeight,
                                                   headerWidth, TimelineComponent::rowHeight);
    addTrackButton.setBounds(8, TimelineComponent::rulerHeight + trackComponents.size() * TimelineComponent::rowHeight + 8,
                             headerWidth - 16, addTrackH);

    // Mixer drawer overlays the bottom of the track area.
    const int drawerH = juce::jmin(mixerDrawerHeight, trackArea.getHeight());
    mixerDrawer.setBounds(trackArea.getX(), trackArea.getBottom() - drawerH, trackArea.getWidth(), drawerH);
    auto drawerInner = mixerDrawer.getLocalBounds().withTrimmedTop(Pixel::line).reduced(10, 8);
    masterMixerComponent.setBounds(drawerInner.removeFromRight(MixerChannelComponent::masterWidth)
                                       .withHeight(MixerChannelComponent::preferredHeight));
    drawerInner.removeFromRight(10);
    mixerViewport.setBounds(drawerInner);

    const int gap = 8;
    mixerHolder.setSize(juce::jmax(drawerInner.getWidth(), mixerComponents.size() * (MixerChannelComponent::preferredWidth + gap)),
                        MixerChannelComponent::preferredHeight);
    for (int i = 0; i < mixerComponents.size(); ++i)
        mixerComponents.getUnchecked(i)->setBounds(i * (MixerChannelComponent::preferredWidth + gap), 0,
                                                   MixerChannelComponent::preferredWidth, MixerChannelComponent::preferredHeight);
}

void MainComponent::pinStrips(int viewY)
{
    tracksStrip.setBounds(0, viewY, headerWidth, TimelineComponent::rulerHeight);
    tracksStrip.toFront(false);
    timeline.setRulerTop(viewY);
}

// Offline regression path. Never opens the audio device, real libraries or settings.
juce::String MainComponent::mixSelfTest(const juce::File& folder)
{
    if (!uiTestMode || folder.exists() || folder.createDirectory().failed()) return "Need a fresh test folder";
    auto* track = engine.getTrack(0);
    track->setArmed(true);
    track->setInputChannel(0);
    juce::AudioBuffer<float> input(1, 512), output(2, 512);
    for (int i = 0; i < 512; ++i)
        input.setSample(0, i, 0.25f * std::sin(i * juce::MathConstants<float>::twoPi / 32));
    auto pump = [&](int blocks)
    {
        for (int i = 0; i < blocks; ++i)
            engine.audioDeviceIOCallbackWithContext(input.getArrayOfReadPointers(), 1, output.getArrayOfWritePointers(), 2, 512, {});
    };
    auto space = [this] { handleKey(juce::KeyPress(juce::KeyPress::spaceKey)); };
    engine.startRecording(folder, 1);
    pump(3);
    space();
    if (engine.isRecording() || track->getNumClips()) return "Count-in stop failed";
    engine.startRecording(folder, 0);
    pump(150);
    if (track->capturePeak(0.75) < 0.24f) return "Live capture failed";
    space();
    if (engine.isRecording() || engine.isPlaying() || track->getNumClips() != 1) return "Space did not commit";
    if (timeline.getNumChildComponents() < 2) return "Timeline not rebuilt";
    const auto count = track->getNumClips();
    pump(4);
    space();
    pump(4);
    space();
    if (engine.isPlaying() || track->getNumClips() != count) return "Playback toggle failed";
    track->isolateRange(0, {0.125, 0.375});
    if (track->getNumClips() != 3 || std::abs(track->getClip(0).length - 0.25) > 1.e-6) return "Region failed";
    track->getClip(0).gainDb = 9;
    track->getClip(0).fadeInSeconds = 0.02;
    auto& m = track->getMixer();
    m.setAttack(32);
    m.setSpace(0.81f);
    m.setReverbMix(0.4f);
    m.setCompressionAmount(0.8f);
    m.setGainDb(12);
    timeline.rebuildClips();
    showFxForTrack(0, *trackComponents.getFirst());
    {
        auto image = createComponentSnapshot(getLocalBounds());
        auto stream = folder.getChildFile("fx.png").createOutputStream();
        if (!stream || !juce::PNGImageFormat().writeImageToStream(image, *stream)) return "Snapshot failed";
    }
    closeFx();
    const auto state = Project::captureState(engine, trackCounter, projectName);
    m.setSpace(-1);
    Project::restoreState(engine, trackCounter, projectName, state);
    rebuildTrackList();
    track = engine.getTrack(0);
    auto& restored = track->getMixer();
    if (restored.isLegacy() || restored.getAttack() != 32 || restored.getSpace() != 0.81f
        || track->getClip(0).gainDb != 9 || track->getClip(0).fadeInSeconds != 0.02) return "Round trip failed";
    for (const int bits : {16, 24})
    {
        const auto file = folder.getChildFile(juce::String(bits) + ".wav");
        if (!engine.exportToFile(file, 0, 1, bits, 2)) return "Render failed";
        juce::WavAudioFormat wav;
        auto checkStream = file.createInputStream();
        if (!checkStream) return "Missing render";
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(checkStream.release(), true));
        if (!reader || (int) reader->bitsPerSample != bits || reader->lengthInSamples != 132300) return "WAV format failed";
        juce::AudioBuffer<float> audio(2, 132300);
        if (!reader->read(&audio, 0, 132300, 0, true, true) || audio.getMagnitude(44100, 22050) < 0.00001f
            || audio.getMagnitude(0, 132300) > 0.967f) return "Tail or ceiling failed";
    }
    // A missing routing flag denotes an older project.
    auto master = state.getProperty("master", {});
    if (auto* obj = master.getDynamicObject()) obj->removeProperty("legacyFader");
    Project::restoreState(engine, trackCounter, projectName, state);
    rebuildTrackList();
    if (!engine.getMasterChannel().isLegacy()) return "Legacy routing failed";
    return "PASS";
}

void MainComponent::applyUiFlags(const juce::StringArray& args)
{
    bool anyUiFlag = false;
    for (auto& arg : args)
        if (arg.startsWith("--ui-"))
            uiTestMode = anyUiFlag = true;
    if (args.contains("--ui-real-session")) // test the real autosave/settings path
        uiTestMode = false;

    for (auto& arg : args)
    {
        // --ui-library-selftest=<dir>: library create/pack/import/merge, prints PASS/FAIL, quits.
        if (arg.startsWith("--ui-library-selftest="))
        {
            const auto result = Library::selfTest(juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()));
            std::fprintf(stdout, "LIBRARY_SELFTEST %s\n", result.toRawUTF8());
            std::fflush(stdout);
            juce::File(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("tapedeck_library_selftest.txt")).replaceWithText(result);
            juce::MessageManager::callAsync([] { juce::JUCEApplication::quit(); });
            return;
        }
        // --ui-sync-selftest=<dir>[|<vectors.json>]: the Wi-Fi sync engine (vectors, crypto, 127.0.0.1
        // host+client loopback with two temp libraries); writes <dir>/result.txt, prints PASS/FAIL, quits.
        if (arg.startsWith("--ui-sync-selftest="))
        {
            const auto result = Sync::SelfTest::run(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            std::fprintf(stdout, "SYNC_SELFTEST %s\n", result.toRawUTF8());
            std::fflush(stdout);
            juce::MessageManager::callAsync([] { juce::JUCEApplication::quit(); });
            return;
        }
        // --ui-sync-ui-selftest=<dir>: the sync screens' logic with a PC and a phone controller in
        // this process on 127.0.0.1 (pair, first-sync choice, busy, conflicts + markers, cancel);
        // writes <dir>/ui_result.txt and PNGs of the screens in <dir>/shots, prints PASS/FAIL, quits.
        if (arg.startsWith("--ui-sync-ui-selftest="))
        {
            SyncUiSelfTest::start(juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()), &getLookAndFeel());
            return;
        }
        // --ui-sync-state=<dir> (pair/device files; test runs default to a temp folder, never
        // %APPDATA%), --ui-sync-name=<device name>, --ui-sync-busy (pretend TapeDeck is playing).
        if (arg.startsWith("--ui-sync-state="))
        {
            syncOptions.stateDir = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            syncStateOverridden = true;
        }
        if (arg.startsWith("--ui-sync-name="))
            syncOptions.deviceName = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
        if (arg == "--ui-sync-busy")
            syncFakeBusy = true;
        // Integration runs against a real window: --ui-sync-port=<n> (fixed host port),
        // --ui-sync-code=<6 digits> (with --ui-sync-pairing), --ui-sync-dirty (the open song has
        // unsaved edits), --ui-sync-log=<txt> (a line after every sync: reloads, open song, dirty),
        // --ui-sync-quit-after=<s>.
        if (arg.startsWith("--ui-sync-port="))
            syncTestPort = arg.fromFirstOccurrenceOf("=", false, false).getIntValue();
        if (arg.startsWith("--ui-sync-code="))
            syncTestCode = arg.fromFirstOccurrenceOf("=", false, false);
        if (arg.startsWith("--ui-sync-log="))
            syncLogFile = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        if (arg.startsWith("--ui-sync-quit-after="))
            juce::Timer::callAfterDelay(juce::roundToInt(arg.fromFirstOccurrenceOf("=", false, false).getDoubleValue() * 1000.0), [] { juce::JUCEApplication::quit(); });
        // --ui-sync-host=... / --ui-sync-client=...: interop runs against TrainLog's GDScript engine
        // (tools/sync_interop_note.md). Both block until done, then quit.
        if (arg.startsWith("--ui-sync-host=") || arg.startsWith("--ui-sync-client="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            const auto result = arg.startsWith("--ui-sync-host=") ? Sync::SelfTest::runHost(v) : Sync::SelfTest::runClient(v);
            std::fprintf(stdout, "SYNC_TOOL %s\n", result.toRawUTF8());
            std::fflush(stdout);
            juce::MessageManager::callAsync([] { juce::JUCEApplication::quit(); });
            return;
        }
        // --ui-bleed-selftest=<dir>: BleedRemoval on synthetic files (a known leak, and none).
        if (arg.startsWith("--ui-bleed-selftest="))
        {
            const juce::File dir(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            dir.createDirectory();
            const double sr = 48000.0;
            const int n = (int) (sr * 12), delay = 2731;
            juce::Random rng(7);
            juce::AudioBuffer<float> ref(2, n), voice(1, n);
            for (int i = 0; i < n; ++i)
            {
                // reference: a click every 0.5 s + a panned "backing track"
                const int inBeat = i % 24000;
                const float click = inBeat < 600 ? 0.8f * std::sin((float) inBeat * 0.26f) * std::exp(-(float) inBeat / 150.0f) : 0.0f;
                const float backing = 0.2f * std::sin((float) i * 0.013f) * std::sin((float) i * 0.0007f);
                ref.setSample(0, i, click + backing);
                ref.setSample(1, i, click + 0.3f * backing);
                voice.setSample(0, i, 0.25f * std::sin((float) i * 0.031f + 3.0f * std::sin((float) i * 0.0003f)) * (0.5f + 0.5f * std::sin((float) i * 0.0001f))
                                          + 0.01f * (rng.nextFloat() - 0.5f));
            }
            auto write = [sr](const juce::File& f, const juce::AudioBuffer<float>& b, int bits)
            {
                f.deleteFile();
                juce::WavAudioFormat wav;
                std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(f.createOutputStream().release(), sr, (unsigned) b.getNumChannels(), bits, {}, 0));
                w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
            };
            juce::AudioBuffer<float> leaky(1, n);
            for (int i = 0; i < n; ++i)
                leaky.setSample(0, i, voice.getSample(0, i) + (i >= delay ? 0.31f * ref.getSample(0, i - delay) + 0.17f * ref.getSample(1, i - delay) : 0.0f));
            write(dir.getChildFile("ref.wav"), ref, 32);
            write(dir.getChildFile("leaky.wav"), leaky, 24);
            write(dir.getChildFile("clean.wav"), voice, 24);
            const auto a = BleedRemoval::process(dir.getChildFile("leaky.wav"), dir.getChildFile("ref.wav"));
            const auto b = BleedRemoval::process(dir.getChildFile("clean.wav"), dir.getChildFile("ref.wav"));
            dir.getChildFile("result.txt").replaceWithText("leaky: applied=" + juce::String((int) a.applied) + " delay=" + juce::String(a.delaySamples)
                + " reduction=" + juce::String(a.reductionDb, 1) + "\nclean: applied=" + juce::String((int) b.applied) + " delay=" + juce::String(b.delaySamples));
            juce::MessageManager::callAsync([] { juce::JUCEApplication::quit(); });
            return;
        }
        // All files access tests on the desktop (AllFilesAccess.h): pretend it's off, tap ALLOW on the
        // sheet, and have the "system page" turn it on (then the app resumes).
        if (arg == "--ui-fake-no-all-files")
        {
            AllFiles::fakeState() = 1;
            juce::Timer::callAfterDelay(300, [sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->checkAllFilesAccess(5); });
        }
        if (arg == "--ui-all-files-grant-on-open")
            allFilesGrantOnOpen = true;
        if (arg == "--ui-all-files-allow")
            juce::Timer::callAfterDelay(900, [sp = juce::Component::SafePointer<MainComponent>(this)]
            {
                if (sp == nullptr || sp->mobileSheet == nullptr) return;
                if (auto* b = dynamic_cast<juce::Button*>(SyncUI::findById(sp->mobileSheet->getContent(), "AllFilesAllow")))
                    b->triggerClick();
            });
        // --ui-library-root=<dir>: use another library folder (tests/screenshots).
        if (arg.startsWith("--ui-library-root="))
            libraryRoot = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        // --ui-add-tracks=<n>, --ui-scroll-tracks=<px>, --ui-snapshot=<png>: render the window to a
        // PNG after ~1.5 s (works with the screen locked), then quit.
        // --ui-inkwell-root=<dir> --ui-open-song=<book title>:<song n> --ui-lyrics [--ui-lyrics-dump=<txt>]:
        // lyric sheet tests (the dump writes the linked page + shown text after ~2.5 s, then quits).
        if (arg.startsWith("--ui-inkwell-root="))
            lyricsRootOverride = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        if (arg.startsWith("--ui-open-song="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            for (const auto& b : Library::loadAll(libraryRoot))
                if (b.title == v.upToLastOccurrenceOf(":", false, false))
                    openLibrarySong(b, v.fromLastOccurrenceOf(":", false, false).getIntValue() - 1);
        }
        // --ui-switch-song=<+1|-1>: Ctrl+PgDn / Ctrl+PgUp; --ui-song-menu-dump=<txt>: the title and
        // the song drop-down's items ("*" = ticked) - popup menus can't be snapshotted.
        if (arg.startsWith("--ui-switch-song="))
            switchSong(arg.fromFirstOccurrenceOf("=", false, false).getIntValue());
        if (arg.startsWith("--ui-song-menu-dump="))
        {
            const juce::File out(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            Library::Book book;
            juce::String text = "TITLE=" + (songTitleButton.isVisible() ? songTitleButton.text : "(label) " + projectNameLabel.getText()) + "\n";
            const auto menu = loadCurrentBook(book) ? buildSongMenu(book, currentSongIndex(book)) : juce::PopupMenu();
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                {
                    const auto& item = it.getItem();
                    text << (item.isSeparator ? juce::String("----") : (item.isTicked ? "* " : "  ") + item.text
                             + (item.shortcutKeyDescription.isNotEmpty() ? "   [" + item.shortcutKeyDescription + "]" : juce::String())
                             + (item.isEnabled ? "" : "   (disabled)")) << "\n";
                }
            out.replaceWithText(text);
        }
        if (arg == "--ui-lyrics")
            setLyricsOpen(true);
        if (arg == "--ui-feel" && Pixel::touchUi) // touch: the FEEL sheet
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->showFeelSheet(); });
        if (arg == "--ui-settings" && Pixel::touchUi) // touch: the Settings sheet (desktop: a real dialog, so not in tests)
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->settingsClicked(); });
        if (arg == "--ui-song-sheet" && Pixel::touchUi) // touch: the song sheet (desktop: a popup menu)
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->showSongMenu(); });
        // --ui-transport-log=<txt>: after every key press, append "marker playhead playing"
        // (real-input transport tests).
        if (arg.startsWith("--ui-transport-log="))
            transportLog = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        if (arg.startsWith("--ui-lyrics-dump="))
        {
            const juce::File out(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::Timer::callAfterDelay(2500, [sp = juce::Component::SafePointer<MainComponent>(this), out]
            {
                if (sp == nullptr) return;
                out.replaceWithText(sp->lyricsSheet == nullptr ? juce::String("NO SHEET")
                    : "PAGE=" + sp->lyricsSheet->getPage().getFullPathName() + "\nSONG=" + sp->lyricsSheet->getSongTitle()
                      + "\n---\n" + sp->lyricsSheet->getShownText());
                juce::JUCEApplication::quit();
            });
        }
        if (arg.startsWith("--ui-add-tracks="))
            for (int n = arg.fromFirstOccurrenceOf("=", false, false).getIntValue(); n > 0; --n)
                addTrackClicked();
        if (arg.startsWith("--ui-scroll-tracks="))
        {
            const int y = arg.fromFirstOccurrenceOf("=", false, false).getIntValue();
            juce::Timer::callAfterDelay(800, [sp = juce::Component::SafePointer<MainComponent>(this), y]
            {
                if (sp) sp->timelineViewport.setViewPosition(sp->timelineViewport.getViewPositionX(), y);
            });
        }
        // --ui-about-snapshot=<png>: render Help > About (licence + notices) to a PNG, then quit.
        if (arg.startsWith("--ui-about-snapshot="))
        {
            const juce::File png(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::Timer::callAfterDelay(800, [sp = juce::Component::SafePointer<MainComponent>(this), png]
            {
                if (sp == nullptr) return;
                AboutPanel panel;
                sp->configureAbout(panel);
                panel.setLookAndFeel(&sp->getLookAndFeel());
                juce::Image image(juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
                {
                    juce::Graphics g(image);
                    panel.paintEntireComponent(g, true);
                }
                png.deleteFile();
                if (auto out = png.createOutputStream())
                    juce::PNGImageFormat().writeImageToStream(image, *out);
                panel.setLookAndFeel(nullptr);
                juce::JUCEApplication::quit();
            });
        }
        // --ui-settings-snapshot=<png>[|<driver type>]: switch to that driver type (e.g. "ASIO";
        // test mode, so nothing is saved), render the Settings panel to a PNG, write the device in
        // use and its latency next to it, then quit.
        if (arg.startsWith("--ui-settings-snapshot="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            const juce::File png(v.upToFirstOccurrenceOf("|", false, false));
            auto type = v.contains("|") ? v.fromFirstOccurrenceOf("|", false, false) : juce::String();
            const bool advanced = type.endsWith("advanced");
            type = type.upToFirstOccurrenceOf("|", false, false);
            if (type == "advanced")
                type = {};
            juce::Timer::callAfterDelay(1500, [sp = juce::Component::SafePointer<MainComponent>(this), png, type, advanced]
            {
                if (sp == nullptr) return;
                auto& dm = sp->engine.getDeviceManager();
                if (type.isNotEmpty())
                    dm.setCurrentAudioDeviceType(type, true);
                juce::Timer::callAfterDelay(1500, [sp, png, advanced]
                {
                    if (sp == nullptr) return;
                    SettingsPanel::Hooks hooks;
                    sp->configureSettings(hooks);
                    SettingsPanel panel(sp->engine, hooks);
                    panel.setLookAndFeel(&sp->getLookAndFeel());
                    panel.setSize(Pixel::touchUi ? 760 : 540, 100); // the height follows the content
                    panel.setAdvancedOpen(advanced);
                    juce::Image image(juce::Image::ARGB, panel.getWidth(), panel.getHeight(), true);
                    {
                        juce::Graphics g(image);
                        g.fillAll(Theme::woodDark);
                        panel.paintEntireComponent(g, true);
                    }
                    png.deleteFile();
                    if (auto out = png.createOutputStream())
                        juce::PNGImageFormat().writeImageToStream(image, *out);
                    auto& dm2 = sp->engine.getDeviceManager();
                    auto* d = dm2.getCurrentAudioDevice();
                    png.withFileExtension("txt").replaceWithText("type=" + dm2.getCurrentAudioDeviceType()
                        + " device=" + (d ? d->getName() : juce::String("-"))
                        + " rate=" + (d ? juce::String(d->getCurrentSampleRate()) : juce::String())
                        + " buffer=" + (d ? juce::String(d->getCurrentBufferSizeSamples()) : juce::String())
                        + " roundtrip_ms=" + juce::String(sp->engine.getReportedRoundTripLatencySeconds() * 1000.0, 2));
                    panel.setLookAndFeel(nullptr);
                    juce::JUCEApplication::quit();
                });
            });
        }
        if (arg.startsWith("--ui-snapshot="))
        {
            const juce::File png(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::Timer::callAfterDelay(1500, [sp = juce::Component::SafePointer<MainComponent>(this), png]
            {
                if (sp == nullptr) return;
                const auto image = sp->createComponentSnapshot(sp->getLocalBounds(), true, 1.0f);
                png.deleteFile();
                if (auto out = png.createOutputStream())
                    juce::PNGImageFormat().writeImageToStream(image, *out);
                const auto vp = sp->timelineViewport.getViewPosition();
                png.withFileExtension("txt").replaceWithText("viewY=" + juce::String(vp.y) + " maxY="
                    + juce::String(sp->timeline.getHeight() - sp->timelineViewport.getViewHeight())
                    + " headerY=" + juce::String(sp->headerViewport.getViewPositionY()));
                juce::JUCEApplication::quit();
            });
        }
        // --ui-new-book=<single|ep|lp>[:create]: open the + slot's NEW BOOK panel, pick that KIND
        // (and press CREATE) - for snapshots / tests without clicking.
        if (arg.startsWith("--ui-new-book="))
        {
            const auto spec = arg.fromFirstOccurrenceOf("=", false, false);
            const auto kindText = spec.upToFirstOccurrenceOf(":", false, false);
            const auto kind = kindText == "lp" ? Library::Kind::lp : kindText == "ep" ? Library::Kind::ep : Library::Kind::single;
            const bool create = spec.endsWith(":create");
            juce::Timer::callAfterDelay(500, [sp = juce::Component::SafePointer<MainComponent>(this), kind, create]
            {
                if (sp == nullptr) return;
                sp->showLibrary();
                if (sp->library != nullptr)
                {
                    sp->library->testNewBook(kind, create);
                    if (create) std::cout << "NEW_BOOK_CREATED" << std::endl;
                }
            });
        }
        // --ui-edit-book[=<new title>]: the library with the selected (newest) book's EDIT BOOK
        // panel open (with a title: type it, pick colour 5 and press SAVE).
        if (arg.startsWith("--ui-edit-book"))
            juce::Timer::callAfterDelay(500, [sp = juce::Component::SafePointer<MainComponent>(this), t = arg.fromFirstOccurrenceOf("=", false, false)]
            {
                if (sp == nullptr) return;
                sp->showLibrary();
                if (sp->library != nullptr) sp->library->testEditBook(t);
            });
        // SEND / IMPORT tests: --ui-exports-root=<dir> (SEND writes there, no Explorer / share sheet),
        // --ui-send=<book title>[:<song n>], --ui-import-pack=<file>[|ask|keepnewer|takeall],
        // --ui-modal-snapshot=<png> (renders the open dialog after ~2 s, then quits).
        if (arg.startsWith("--ui-exports-root="))
            exportsFolderOverride = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        if (arg.startsWith("--ui-send="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            const auto title = v.containsChar(':') ? v.upToLastOccurrenceOf(":", false, false) : v;
            const int song = v.containsChar(':') ? v.fromLastOccurrenceOf(":", false, false).getIntValue() - 1 : -1;
            juce::Timer::callAfterDelay(300, [sp = juce::Component::SafePointer<MainComponent>(this), title, song]
            {
                if (sp == nullptr) return;
                for (const auto& b : Library::loadAll(sp->libraryRoot))
                    if (b.title == title)
                        sp->sendBook(b, song);
                std::cout << "STATUS " << sp->statusText << std::endl;
            });
        }
        if (arg.startsWith("--ui-import-pack="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            const juce::File pack(v.upToFirstOccurrenceOf("|", false, false));
            const auto mode = v.fromFirstOccurrenceOf("|", false, false);
            const int policy = mode == "keepnewer" ? 1 : mode == "takeall" ? 2 : 0;
            juce::Timer::callAfterDelay(400, [sp = juce::Component::SafePointer<MainComponent>(this), pack, policy]
            {
                if (sp != nullptr) sp->importPackFileWith(pack, policy);
            });
        }
        if (arg.startsWith("--ui-modal-snapshot="))
        {
            const juce::File png(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::Timer::callAfterDelay(2000, [png]
            {
                if (auto* modal = juce::Component::getCurrentlyModalComponent())
                {
                    const auto image = modal->createComponentSnapshot(modal->getLocalBounds(), true, 1.0f);
                    png.deleteFile();
                    if (auto out = png.createOutputStream())
                        juce::PNGImageFormat().writeImageToStream(image, *out);
                }
                else
                    png.withFileExtension("txt").replaceWithText("NO MODAL");
                juce::JUCEApplication::quit();
            });
        }
        // --ui-assoc-root=<HKCU\\Software\\scratch\\> --ui-assoc=on|off: the .tdbook association code on a
        // scratch key (the real HKCU\\Software\\Classes is only ever written from Settings, never in tests).
        if (arg.startsWith("--ui-assoc-root="))
        {
            const auto root = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            if (root.startsWithIgnoreCase("HKEY_CURRENT_USER\\Software\\") && !root.containsIgnoreCase("\\Classes"))
                assocTestRoot = root;
        }
        if (arg.startsWith("--ui-assoc="))
            setAssociationOn(arg.fromFirstOccurrenceOf("=", false, false) == "on");
        // --ui-menu-dump=<txt>: the File menu's items (menu-word checks).
        if (arg.startsWith("--ui-menu-dump="))
        {
            const juce::File out(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::Timer::callAfterDelay(400, [sp = juce::Component::SafePointer<MainComponent>(this), out]
            {
                if (sp == nullptr) return;
                juce::String text;
                const auto menu = sp->getMenuForIndex(0, "File");
                for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
                    text << (it.getItem().isSeparator ? juce::String("----") : it.getItem().text + (it.getItem().isEnabled ? "" : "   (disabled)")) << "\n";
                out.replaceWithText(text);
            });
        }
        // --ui-library-move=<dir>: what CHANGE... -> "Move them" does (tests).
        if (arg.startsWith("--ui-library-move="))
        {
            const juce::File target(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this), target] { if (sp) sp->moveLibraryTo(target); });
        }
    }

    // Wi-Fi sync: the PC's host (listens while a phone is paired and "keep sync on" is on) or the
    // phone's client. Test runs keep it to 127.0.0.1 and a temp state folder.
    startSync();
    for (auto& arg : args)
    {
        if (arg == "--ui-sync-pairing" && sync != nullptr && !sync->isPhone())
        {
            sync->openPairing();
            if (syncTestCode.length() == 6)
                sync->getPairing().setCodeForTest(syncTestCode);
        }
        if (arg == "--ui-sync-dirty" && currentSongFile != juce::File())
        {
            projectName = "Unsaved PC edit";
            projectDirty = true;
        }
        // --ui-sync-page=<pair|code|codewrong|first|progress|result|error|busy>: a phone sync screen
        // with made-up content (for --ui-snapshot in the touch preview build).
        if (arg.startsWith("--ui-sync-page=") && sync != nullptr)
        {
            const auto which = arg.fromFirstOccurrenceOf("=", false, false);
            juce::Timer::callAfterDelay(300, [sp = juce::Component::SafePointer<MainComponent>(this), which]
            {
                if (sp != nullptr && sp->sync != nullptr) sp->sync->showPageForShot(which);
            });
        }
        // --ui-sync-flash=<text>: the toast (snapshots).
        if (arg.startsWith("--ui-sync-flash="))
        {
            const auto text = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            juce::Timer::callAfterDelay(600, [sp = juce::Component::SafePointer<MainComponent>(this), text] { if (sp) sp->flash(text, 10000); });
        }
    }

    // The library is the start screen (test runs opt in with --ui-library).
    if (!anyUiFlag || args.contains("--ui-library"))
        showLibrary();

    // Loading screen (test runs opt in with --ui-splash[=<hold ms>]).
    juce::String splashArg;
    for (auto& arg : args)
        if (arg.startsWith("--ui-splash"))
            splashArg = arg;
    if (!anyUiFlag || splashArg.isNotEmpty())
    {
        splash = std::make_unique<SplashComponent>();
        if (splashArg.startsWith("--ui-splash="))
            splash->setHoldMs(splashArg.fromFirstOccurrenceOf("=", false, false).getDoubleValue());
        splash->onFinished = [sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->splash.reset(); };
        // The splash is on screen: now open the audio device (the slow part), then finish.
        splash->onShown = [sp = juce::Component::SafePointer<MainComponent>(this)]
        {
            if (sp == nullptr) return;
            sp->openAudioDevice();
            if (sp->splash) sp->splash->setReady();
        };
        splash->setBounds(getLocalBounds());
        addAndMakeVisible(*splash);
    }
    if (splash == nullptr)
        openAudioDevice();
    // --ui-audio-type=<driver type> (tests, not saved): e.g. "Windows Audio" when the saved
    // interface (ASIO) isn't plugged in, so recording tests still have a running device.
    for (auto& arg : args)
        if (arg.startsWith("--ui-audio-type="))
        {
            engine.getDeviceManager().setCurrentAudioDeviceType(arg.fromFirstOccurrenceOf("=", false, false).unquoted(), true);
            inputsChanged({});
        }

    // Opened with a .tdbook (double-click / "Open with"): import it.
    for (auto& arg : args)
        if (arg.unquoted().endsWithIgnoreCase(".tdbook") && juce::File::isAbsolutePath(arg.unquoted()))
        {
            const juce::File pack(arg.unquoted());
            juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this), pack] { if (sp) sp->importPackFile(pack); });
        }

    for (auto& arg : args)
    {
        if (arg.startsWith("--ui-load="))
        {
            loadProjectFile(juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()));
        }
        if (arg.startsWith("--ui-import="))
        {
            // Keep screenshot runs out of the user's real recordings folder.
            recordingsFolder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("TapeDeck UI test");
            recordingsFolder.createDirectory();
            const auto path = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            const auto& mt = engine.getMusicalTime();
            for (int t = 0; t < juce::jmin(3, engine.getNumTracks()); ++t)
                importFilesOntoTrack({path}, t, mt.positionToSeconds(1 + 2 * t, 1, 1));
        }
    }

    if (args.contains("--ui-arm") && engine.getNumTracks() > 0)
    {
        engine.getTrack(0)->setArmed(true);
        if (args.contains("--ui-stereo"))
            engine.getTrack(0)->setStereoInput(true);
        rebuildTrackList();
    }

    for (auto& arg : args)
        if (arg.startsWith("--ui-split="))
        {
            engine.setPlayheadSeconds(arg.fromFirstOccurrenceOf("=", false, false).getDoubleValue());
            splitAtPlayhead();
            engine.setPlayheadSeconds(0.0);
        }

    // Edit hooks, run in order: --ui-select=<track>:<clip> --ui-copy --ui-paste-at=<s>
    // --ui-fill-vary --ui-delete  (then --ui-save / --ui-export as usual)
    for (auto& arg : args)
    {
        if (arg.startsWith("--ui-select="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false);
            timeline.selectClip(v.upToFirstOccurrenceOf(":", false, false).getIntValue(), v.fromFirstOccurrenceOf(":", false, false).getIntValue());
        }
        else if (arg == "--ui-copy")
            copySelection();
        else if (arg.startsWith("--ui-paste-at="))
        {
            engine.setPlayheadSeconds(arg.fromFirstOccurrenceOf("=", false, false).getDoubleValue());
            pasteSelection();
        }
        else if (arg == "--ui-fill-vary")
            loopFillOntoTrack(timeline.getSelectedTrackRow(), true);
        else if (arg == "--ui-delete")
            deleteSelection();
    }

    if (args.contains("--ui-fxdemo") && engine.getNumTracks() > 1)
    {
        auto& m = engine.getTrack(0)->getMixer();
        m.setLowGainDb(6.0f); m.setMidGainDb(-3.5f); m.setHighGainDb(2.0f);
        m.setCompressionAmount(0.4f); m.setReverbMix(0.25f); m.setPan(0.5f);
        engine.getTrack(1)->getMixer().setPan(-1.0f);
    }

    if (args.contains("--ui-mixer"))
        setMixerOpen(true);

    if (args.contains("--ui-play"))
    {
        engine.setMarkerSeconds(engine.getMusicalTime().positionToSeconds(2, 3, 1));
        repaint();
    }

    if (args.contains("--ui-run"))
        playClicked();

    if (args.contains("--ui-monitor"))
        setMonitoring(true);

    // End-to-end take-mode test: --ui-takes=2:1 --ui-test-input=<wav> --ui-dump=<wav>
    // --ui-recordings=<dir> --ui-record --ui-stop-after=<seconds> --ui-save=<file.dawproj> --ui-quit
    int stopAfterMs = 0;
    juce::File saveTo, exportTo, abletonTo, dawProjectTo, stemsTo;
    double exportSeconds = 0.0;
    for (auto& arg : args)
    {
        if (arg.startsWith("--ui-takes="))
        {
            const auto v = arg.fromFirstOccurrenceOf("=", false, false);
            setTakeMode(true, v.upToFirstOccurrenceOf(":", false, false).getIntValue(), v.fromFirstOccurrenceOf(":", false, false).getIntValue());
        }
        else if (arg.startsWith("--ui-test-input="))
        {
            const juce::File f(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            if (std::unique_ptr<juce::AudioFormatReader> r(engine.getFormatManager().createReaderFor(f)); r != nullptr)
            {
                juce::AudioBuffer<float> b((int) r->numChannels, (int) r->lengthInSamples);
                r->read(&b, 0, b.getNumSamples(), 0, true, true);
                engine.setTestInput(b);
            }
        }
        else if (arg == "--ui-loopback")
            engine.setTestLoopback(true);
        else if (arg.startsWith("--ui-latency-offset="))
            engine.setRecordingOffsetMs(arg.fromFirstOccurrenceOf("=", false, false).getDoubleValue());
        else if (arg.startsWith("--ui-dump="))
            engine.startOutputDump(juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()));
        else if (arg.startsWith("--ui-stop-after="))
            stopAfterMs = (int) (arg.fromFirstOccurrenceOf("=", false, false).getDoubleValue() * 1000.0);
        else if (arg.startsWith("--ui-save="))
            saveTo = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
        else if (arg.startsWith("--ui-export="))
        {
            // --ui-export=<wav>:<seconds> - offline mixdown of [0, seconds) after any recording/save.
            const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
            exportTo = juce::File(v.upToLastOccurrenceOf(":", false, false));
            exportSeconds = v.fromLastOccurrenceOf(":", false, false).getDoubleValue();
        }
        else if (arg.startsWith("--ui-export-ableton="))
            abletonTo = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()); // parent folder
        else if (arg.startsWith("--ui-export-dawproject="))
            dawProjectTo = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()); // parent folder
        else if (arg.startsWith("--ui-export-stems="))
            stemsTo = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted()); // parent folder
        else if (arg.startsWith("--ui-recordings="))
        {
            recordingsFolder = juce::File(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            recordingsFolder.createDirectory();
        }
    }

    if (args.contains("--ui-click"))
    {
        clickButton.setToggleState(true, juce::dontSendNotification);
        clickToggled();
    }

    if (args.contains("--ui-loop"))
        setLoopEnabled(true);

    if (args.contains("--ui-run") && stopAfterMs > 0)
    {
        const bool quit = args.contains("--ui-quit");
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::Timer::callAfterDelay(stopAfterMs, [safeThis, quit]
        {
            if (safeThis == nullptr)
                return;
            safeThis->stopClicked();
            safeThis->engine.stopOutputDump();
            if (quit)
                juce::Timer::callAfterDelay(1000, [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
        });
    }

    if (args.contains("--ui-record"))
    {
        const bool quit = args.contains("--ui-quit");
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::Timer::callAfterDelay(500, [safeThis, stopAfterMs, saveTo, exportTo, exportSeconds, quit]
        {
            if (safeThis == nullptr)
                return;
            safeThis->recordClicked();
            if (stopAfterMs <= 0)
                return;
            juce::Timer::callAfterDelay(stopAfterMs, [safeThis, saveTo, exportTo, exportSeconds, quit]
            {
                if (safeThis == nullptr)
                    return;
                safeThis->stopClicked();
                safeThis->engine.stopOutputDump();
                if (saveTo != juce::File())
                    Project::save(safeThis->engine, safeThis->trackCounter, safeThis->projectName, saveTo);
                if (exportTo != juce::File())
                    safeThis->engine.exportToFile(exportTo, 0.0, exportSeconds);
                if (quit)
                    juce::Timer::callAfterDelay(1500, [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
            });
        });
    }

    if (!args.contains("--ui-record") && (exportTo != juce::File() || saveTo != juce::File() || abletonTo != juce::File()
                                         || dawProjectTo != juce::File() || stemsTo != juce::File()))
    {
        if (saveTo != juce::File())
            Project::save(engine, trackCounter, projectName, saveTo);
        if (exportTo != juce::File())
            engine.exportToFile(exportTo, 0.0, exportSeconds);
        if (abletonTo != juce::File())
            exportOtherDawTo(OtherDaw::ableton, abletonTo, false);
        if (dawProjectTo != juce::File())
            exportOtherDawTo(OtherDaw::dawProject, dawProjectTo, false);
        if (stemsTo != juce::File())
            exportOtherDawTo(OtherDaw::stems, stemsTo, false);
        if (args.contains("--ui-quit"))
            juce::Timer::callAfterDelay(300, [] { juce::JUCEApplication::getInstance()->systemRequestedQuit(); });
    }

    if (args.contains("--ui-fx") && !trackComponents.isEmpty())
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::Timer::callAfterDelay(300, [safeThis]
        {
            if (safeThis != nullptr && !safeThis->trackComponents.isEmpty())
                safeThis->showFxForTrack(0, *safeThis->trackComponents.getFirst());
        });
    }

    // Update check (opt-in, Help > About). Test hooks: --ui-update-notice=<version> shows the card;
    // --ui-update-check=<txt> runs the real check, writes the result and quits.
    for (auto& arg : args)
    {
        if (arg.startsWith("--ui-update-notice="))
            showUpdateNotice(arg.fromFirstOccurrenceOf("=", false, false), "https://github.com/" + UpdateCheck::repo + "/releases/latest");
        if (arg.startsWith("--ui-update-check="))
        {
            const juce::File out(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
            const auto current = juce::JUCEApplication::getInstance()->getApplicationVersion();
            UpdateCheck::run(current, [out, current](UpdateCheck::Result r)
            {
                out.replaceWithText("current=" + current + " latest=" + r.latest + " newer=" + juce::String((int) r.newer)
                                    + " url=" + r.url + " error=" + r.error);
                juce::JUCEApplication::quit();
            });
        }
    }
   #if JUCE_WINDOWS
    // .tdbook association: if it's on but points at an older copy of TapeDeck (moved / renamed exe),
    // point it here again. Never in test runs.
    if (!uiTestMode)
        if (auto* s = appProperties.getUserSettings(); s != nullptr && s->getBoolValue("tdbookAssociation", false))
            if (const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile); !FileAssociation::isRegistered(exe))
                FileAssociation::registerFor(exe);
   #endif
   #if JUCE_ANDROID
    // Started by opening / sharing a .tdbook in another app: import it once we're on screen.
    juce::Timer::callAfterDelay(1500, [sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp != nullptr) sp->checkIncomingFile(); });
   #endif
   #if ! JUCE_ANDROID
    if (!anyUiFlag && updateChecksOn())
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::Timer::callAfterDelay(4000, [safeThis] { if (safeThis != nullptr) safeThis->checkForUpdates(true); });
    }
   #endif
}

bool MainComponent::updateChecksOn()
{
    auto* s = appProperties.getUserSettings();
    return s != nullptr && s->getBoolValue(UpdateCheck::settingKey, false);
}

void MainComponent::configureAbout(AboutPanel& panel)
{
   #if ! JUCE_ANDROID
    // The update check moved to Settings > UPDATES; About keeps a link to it.
    panel.setSettingsLink([sp = juce::Component::SafePointer<MainComponent>(this), p = juce::Component::SafePointer<AboutPanel>(&panel)]
    {
        if (p != nullptr)
            if (auto* dw = p->findParentComponentOfClass<juce::DialogWindow>())
                dw->exitModalState(0);
        juce::MessageManager::callAsync([sp] { if (sp != nullptr) sp->settingsClicked(); });
    });
   #else
    juce::ignoreUnused(panel);
   #endif
}

void MainComponent::configureSettings(SettingsPanel::Hooks& h)
{
    juce::Component::SafePointer<MainComponent> sp(this);
    h.getMonitoring = [sp] { return sp != nullptr && sp->engine.isMonitoring(); };
    h.setMonitoring = [sp](bool on) { if (sp != nullptr) sp->setMonitoring(on); };
    h.getCountIn = [sp] { return sp != nullptr ? sp->countInCombo.getSelectedId() - 1 : 0; };
    h.setCountIn = [sp](int i)
    {
        if (sp == nullptr) return;
        sp->countInCombo.setSelectedId(i + 1, juce::dontSendNotification);
        sp->saveSettings(); // the default for next time too
    };
    h.getLibraryText = [sp]
    {
        if (sp == nullptr) return juce::String();
        return sp->library != nullptr ? sp->library->locationText() : sp->libraryRoot.getFullPathName();
    };
   #if !(JUCE_ANDROID || JUCE_IOS)
    h.changeLibrary = [sp] { if (sp != nullptr) sp->changeLibraryFolder(); };
    h.openLibraryFolder = [sp]
    {
        if (sp == nullptr) return;
        sp->libraryRoot.createDirectory();
        sp->libraryRoot.startAsProcess();
    };
    h.getUpdateChecks = [sp] { return sp != nullptr && sp->updateChecksOn(); };
    h.setUpdateChecks = [sp](bool on)
    {
        if (sp != nullptr && !sp->uiTestMode)
            if (auto* s = sp->appProperties.getUserSettings())
            {
                s->setValue(UpdateCheck::settingKey, on);
                s->saveIfNeeded();
            }
    };
    h.checkUpdatesNow = [sp] { if (sp != nullptr) sp->checkForUpdates(false); };
   #endif
    if (FileAssociation::supported)
    {
        h.getAssociation = [sp] { return sp != nullptr && sp->associationOn(); };
        h.setAssociation = [sp](bool on) { if (sp != nullptr) sp->setAssociationOn(on); };
    }
    if (AllFiles::applies())
    {
        h.getAllFilesAccess = [] { return AllFiles::granted(); };
        h.allowAllFiles = [sp] { if (sp != nullptr) sp->openAllFilesSettings(); };
    }
    h.makeSyncSection = [sp]() -> std::unique_ptr<juce::Component>
    {
        if (sp == nullptr || sp->sync == nullptr) return {};
        return std::make_unique<SyncSettingsSection>(*sp->sync);
    };
}

bool MainComponent::associationOn()
{
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    if (assocTestRoot.isNotEmpty())
        return FileAssociation::isRegistered(exe, assocTestRoot);
    if (uiTestMode)
        return testAssociationOn;
    auto* s = appProperties.getUserSettings();
    return s != nullptr && s->getBoolValue("tdbookAssociation", false) && FileAssociation::isRegistered(exe);
}

void MainComponent::setAssociationOn(bool on)
{
    const auto exe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    if (assocTestRoot.isNotEmpty()) // tests: a scratch key, never the real HKCU\Software\Classes
    {
        const bool ok = on ? FileAssociation::registerFor(exe, assocTestRoot) : FileAssociation::unregister(assocTestRoot);
        std::cout << "ASSOC " << (on ? "on" : "off") << " ok=" << (int) ok << " registered=" << (int) FileAssociation::isRegistered(exe, assocTestRoot) << std::endl;
        return;
    }
    if (uiTestMode) // any other test run: remember it for the page, leave the registry alone
    {
        testAssociationOn = on;
        std::cout << "ASSOC (test mode, registry untouched) " << (on ? "on" : "off") << std::endl;
        return;
    }
    const bool ok = on ? FileAssociation::registerFor(exe) : FileAssociation::unregister();
    if (auto* s = appProperties.getUserSettings())
    {
        s->setValue("tdbookAssociation", on);
        s->saveIfNeeded();
    }
    setStatus(!ok ? juce::String("Couldn't change the .tdbook setting")
                  : on ? "Double-clicking a .tdbook now opens it in TapeDeck" : ".tdbook files no longer open with TapeDeck");
}

void MainComponent::openedFromAnotherInstance(const juce::String& commandLine)
{
    juce::StringArray tokens;
    tokens.addTokens(commandLine, true);
    bool imported = false;
    for (auto& t : tokens)
    {
        const auto path = t.unquoted().trim();
        if (path.endsWithIgnoreCase(".tdbook") && juce::File::isAbsolutePath(path) && juce::File(path).existsAsFile())
        {
            importPackFile(juce::File(path));
            imported = true;
        }
    }
    if (uiTestMode)
        std::cout << "ANOTHER_INSTANCE imported=" << (int) imported << " cmd=" << commandLine << std::endl;
    else if (auto* window = dynamic_cast<juce::DocumentWindow*>(getTopLevelComponent()))
    {
        if (window->isMinimised())
            window->setMinimised(false);
        window->toFront(true);
    }
}

void MainComponent::importFromUrl(const juce::URL& url)
{
    // Mobile: the picker / other app may have rotated us - let the rotation settle before prompting.
    auto importLater = [sp = juce::Component::SafePointer<MainComponent>(this)](juce::File f)
    {
        juce::Timer::callAfterDelay(Pixel::touchUi ? 900 : 0, [sp, f] { if (sp != nullptr) sp->importPackFile(f); });
    };
    if (url.isLocalFile())
    {
        importLater(url.getLocalFile());
        return;
    }
    // Android hands back a content:// URI: copy it somewhere we can unzip it from.
    const auto temp = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("import.tdbook");
    temp.deleteFile();
    std::unique_ptr<juce::InputStream> in(url.createInputStream(juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)));
    {
        juce::FileOutputStream out(temp);
        if (in == nullptr || !out.openedOk() || out.writeFromInputStream(*in, -1) <= 0)
        {
            setStatus("Couldn't read that file");
            return;
        }
        out.flush();
    }
    importLater(temp);
}

#if JUCE_ANDROID
namespace
{
    /** The VIEW / SEND intent's file URI (empty if none), and consume the intent so a resume
        doesn't import it again. */
    juce::String takeIncomingUri()
    {
        auto* env = juce::getEnv();
        auto activity = juce::getCurrentActivity();
        if (env == nullptr || activity == nullptr)
            return {};
        juce::LocalRef<jclass> activityClass(env->GetObjectClass(activity.get()));
        const auto getIntent = env->GetMethodID(activityClass.get(), "getIntent", "()Landroid/content/Intent;");
        juce::LocalRef<jobject> intent(env->CallObjectMethod(activity.get(), getIntent));
        if (intent == nullptr)
            return {};
        juce::LocalRef<jclass> intentClass(env->GetObjectClass(intent.get()));
        const auto getAction = env->GetMethodID(intentClass.get(), "getAction", "()Ljava/lang/String;");
        const auto action = juce::juceString((jstring) juce::LocalRef<jobject>(env->CallObjectMethod(intent.get(), getAction)).get());
        juce::LocalRef<jobject> uri;
        if (action == "android.intent.action.VIEW")
            uri = juce::LocalRef<jobject>(env->CallObjectMethod(intent.get(), env->GetMethodID(intentClass.get(), "getData", "()Landroid/net/Uri;")));
        else if (action == "android.intent.action.SEND")
            uri = juce::LocalRef<jobject>(env->CallObjectMethod(intent.get(),
                      env->GetMethodID(intentClass.get(), "getParcelableExtra", "(Ljava/lang/String;)Landroid/os/Parcelable;"),
                      juce::javaString("android.intent.extra.STREAM").get()));
        if (env->ExceptionCheck())
            env->ExceptionClear();
        if (uri == nullptr)
            return {};
        juce::LocalRef<jclass> uriClass(env->GetObjectClass(uri.get()));
        const auto toString = env->GetMethodID(uriClass.get(), "toString", "()Ljava/lang/String;");
        const auto text = juce::juceString((jstring) juce::LocalRef<jobject>(env->CallObjectMethod(uri.get(), toString)).get());
        // Consume it: a plain Intent in its place.
        juce::LocalRef<jobject> empty(env->NewObject(intentClass.get(), env->GetMethodID(intentClass.get(), "<init>", "()V")));
        env->CallVoidMethod(activity.get(), env->GetMethodID(activityClass.get(), "setIntent", "(Landroid/content/Intent;)V"), empty.get());
        if (env->ExceptionCheck())
            env->ExceptionClear();
        return text;
    }
}
#endif

#if JUCE_ANDROID
// AllFilesAccess.h: Environment.isExternalStorageManager() (API 30+). Below 30 there is no such
// switch: API 29 needs nothing more, 26-28 the old WRITE_EXTERNAL_STORAGE grant.
bool AllFiles::androidGranted()
{
    auto* env = juce::getEnv();
    if (env == nullptr)
        return true;
    const int sdk = juce::getAndroidSDKVersion();
    if (sdk < 30)
        return sdk >= 29 || juce::RuntimePermissions::isGranted(juce::RuntimePermissions::writeExternalStorage);
    juce::LocalRef<jclass> environment(env->FindClass("android/os/Environment"));
    const auto method = environment != nullptr ? env->GetStaticMethodID(environment.get(), "isExternalStorageManager", "()Z") : nullptr;
    if (method == nullptr)
    {
        env->ExceptionClear();
        return true;
    }
    const bool on = env->CallStaticBooleanMethod(environment.get(), method) != JNI_FALSE;
    if (env->ExceptionCheck())
    {
        env->ExceptionClear();
        return true;
    }
    return on;
}

// Android's "All files access" page for this app (ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
// package:<us>), or the list of all apps (ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION) on phones
// without the first. We check again in resumed().
void AllFiles::androidOpenSettings()
{
    if (juce::getAndroidSDKVersion() < 30)
    {
        juce::RuntimePermissions::request(juce::RuntimePermissions::writeExternalStorage, [](bool) {});
        return;
    }
    auto* env = juce::getEnv();
    auto activity = juce::getCurrentActivity();
    if (env == nullptr || activity == nullptr)
        return;
    juce::LocalRef<jclass> activityClass(env->GetObjectClass(activity.get()));
    const auto getPackageName = env->GetMethodID(activityClass.get(), "getPackageName", "()Ljava/lang/String;");
    auto package = juce::juceString((jstring) juce::LocalRef<jobject>(env->CallObjectMethod(activity.get(), getPackageName)).get());
    if (env->ExceptionCheck())
        env->ExceptionClear();
    if (package.isEmpty())
        package = "com.isaac.tapedeck";
    juce::LocalRef<jclass> uriClass(env->FindClass("android/net/Uri"));
    juce::LocalRef<jclass> intentClass(env->FindClass("android/content/Intent"));
    if (uriClass == nullptr || intentClass == nullptr)
    {
        env->ExceptionClear();
        return;
    }
    const auto parse = env->GetStaticMethodID(uriClass.get(), "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
    juce::LocalRef<jobject> uri(env->CallStaticObjectMethod(uriClass.get(), parse, juce::javaString("package:" + package).get()));
    const auto startActivity = env->GetMethodID(activityClass.get(), "startActivity", "(Landroid/content/Intent;)V");
    juce::LocalRef<jobject> intent(env->NewObject(intentClass.get(), env->GetMethodID(intentClass.get(), "<init>", "(Ljava/lang/String;Landroid/net/Uri;)V"),
                                                  juce::javaString("android.settings.MANAGE_APP_ALL_FILES_ACCESS_PERMISSION").get(), uri.get()));
    env->CallVoidMethod(activity.get(), startActivity, intent.get());
    if (!env->ExceptionCheck())
        return;
    env->ExceptionClear(); // (ActivityNotFoundException)
    juce::LocalRef<jobject> all(env->NewObject(intentClass.get(), env->GetMethodID(intentClass.get(), "<init>", "(Ljava/lang/String;)V"),
                                               juce::javaString("android.settings.MANAGE_ALL_FILES_ACCESS_PERMISSION").get()));
    env->CallVoidMethod(activity.get(), startActivity, all.get());
    if (env->ExceptionCheck())
        env->ExceptionClear();
}
#endif

void MainComponent::openAllFilesSettings()
{
    AllFiles::openSettings();
    // Test runs: the "system page" turns it on, then the app comes back.
    if (allFilesGrantOnOpen && AllFiles::fakeState() == 1)
    {
        AllFiles::fakeState() = 2;
        juce::Timer::callAfterDelay(300, [sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp) sp->appCameBack(); });
    }
}

bool MainComponent::allFilesBusy() const
{
    return splash != nullptr || engine.isRecording() || mobileSheet != nullptr
        || juce::Component::getCurrentlyModalComponent() != nullptr;
}

void MainComponent::setupAllFilesPrompt()
{
    juce::Component::SafePointer<MainComponent> sp(this);
    AllFiles::Prompt::Hooks h;
    h.applies = [] { return AllFiles::applies(); };
    h.granted = [] { return AllFiles::granted(); };
    h.getNotNow = [sp]
    {
        if (sp == nullptr) return true;
        if (sp->uiTestMode) return sp->allFilesNotNowTest;
        auto* s = sp->appProperties.getUserSettings();
        return s != nullptr && s->getBoolValue(AllFiles::settingKey, false);
    };
    h.setNotNow = [sp]
    {
        if (sp == nullptr) return;
        if (sp->uiTestMode) { sp->allFilesNotNowTest = true; std::cout << "ALL_FILES_NOT_NOW" << std::endl; return; }
        if (auto* s = sp->appProperties.getUserSettings())
        {
            s->setValue(AllFiles::settingKey, true);
            s->saveIfNeeded();
        }
    };
    h.openSettings = [sp] { if (sp != nullptr) sp->openAllFilesSettings(); };
    h.showSheet = [sp](std::unique_ptr<juce::Component> content)
    {
        if (sp == nullptr) return;
        sp->showMobileSheet("All files access", std::move(content));
        sp->mobileSheet->onClose = [sp]
        {
            juce::MessageManager::callAsync([sp]
            {
                if (sp == nullptr) return;
                if (sp->allFilesPrompt != nullptr) sp->allFilesPrompt->closed();
                sp->closeMobileSheet();
            });
        };
        if (sp->uiTestMode) std::cout << "ALL_FILES_SHEET_SHOWN" << std::endl;
    };
    h.closeSheet = [sp](juce::Component* page)
    {
        if (sp != nullptr && sp->mobileSheet != nullptr && sp->mobileSheet->getContent() == page)
            sp->retireMobileSheet();
    };
    h.busy = [sp] { return sp == nullptr || sp->allFilesBusy(); };
    h.rescan = [sp]
    {
        if (sp == nullptr) return;
        if (sp->library != nullptr) sp->library->reload();
        if (sp->uiTestMode) std::cout << "ALL_FILES_RESCAN" << std::endl;
    };
    h.flash = [sp](const juce::String& t) { if (sp != nullptr) sp->flash(t, 4000); };
    allFilesPrompt = std::make_unique<AllFiles::Prompt>(std::move(h));
}

void MainComponent::checkAllFilesAccess(int triesLeft)
{
    if (allFilesPrompt == nullptr || !AllFiles::applies())
        return;
    allFilesPrompt->check();
    // Not now: the loading screen, a take, another sheet or a dialog is up. Ask a bit later.
    if (!allFilesPrompt->isShowing() && !allFilesPrompt->declined() && !AllFiles::granted() && allFilesBusy() && triesLeft > 0)
        juce::Timer::callAfterDelay(1000, [sp = juce::Component::SafePointer<MainComponent>(this), triesLeft]
        {
            if (sp != nullptr) sp->checkAllFilesAccess(triesLeft - 1);
        });
}

void MainComponent::checkIncomingFile()
{
   #if JUCE_ANDROID
    const auto uri = takeIncomingUri();
    if (uri.isEmpty() || uri == lastIncomingUri)
        return;
    lastIncomingUri = uri;
    importFromUrl(juce::URL(uri));
   #endif
}

void MainComponent::checkForUpdates(bool quiet)
{
    if (!quiet)
        setStatus("Checking for updates...");
    const auto current = juce::JUCEApplication::getInstance()->getApplicationVersion();
    juce::Component::SafePointer<MainComponent> safeThis(this);
    UpdateCheck::run(current, [safeThis, quiet, current](UpdateCheck::Result r)
    {
        if (safeThis == nullptr)
            return;
        if (r.newer)
            safeThis->showUpdateNotice(r.latest, r.url);
        else if (quiet)
            return;
        else if (r.error.isNotEmpty())
            safeThis->setStatus("Couldn't check for updates: " + r.error + ".");
        else
            safeThis->setStatus("TapeDeck " + current + " is the latest version.");
    });
}

void MainComponent::showUpdateNotice(const juce::String& latest, const juce::String& url)
{
    updateNotice = std::make_unique<UpdateNotice>(latest, juce::JUCEApplication::getInstance()->getApplicationVersion(), url);
    juce::Component::SafePointer<MainComponent> safeThis(this);
    updateNotice->onClose = [safeThis] { if (safeThis != nullptr) safeThis->updateNotice.reset(); };
    addAndMakeVisible(*updateNotice);
    updateNotice->toFront(false);
    resized();
}

void MainComponent::toggleTouchMenu()
{
    if (menuSheet != nullptr)
    {
        menuSheet.reset();
        menuButton.setToggleState(false, juce::dontSendNotification);
        menuButton.setGlyphColour(Theme::textOnWood);
        return;
    }

    closeFx();
    menuSheet = std::make_unique<TouchMenuSheet>();
    menuSheet->onDismiss = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp != nullptr && sp->menuSheet != nullptr) sp->toggleTouchMenu(); }); };
    menuSheet->onItem = [this](int id)
    {
        // Close first (the action may open a dialog), then run it on the next message.
        juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this), id]
        {
            if (sp == nullptr)
                return;
            if (sp->menuSheet != nullptr)
                sp->toggleTouchMenu();
            sp->menuItemSelected(id, 0);
        });
    };
    menuSheet->onSubMenu = [this](const juce::PopupMenu& subMenu)
    {
        juce::PopupMenu sub(subMenu); // showMenuAsync isn't const
        sub.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&menuButton), [sp = juce::Component::SafePointer<MainComponent>(this)](int id)
        {
            if (sp == nullptr || id == 0)
                return;
            if (sp->menuSheet != nullptr)
                sp->toggleTouchMenu();
            sp->menuItemSelected(id, 0);
        });
    };
    menuSheet->setBounds(getLocalBounds());
    auto sections = TouchMenuSheet::fromMenuBar(*this);
    for (auto& section : sections) // Undo/Redo have their own big buttons on touch
        section.items.erase(std::remove_if(section.items.begin(), section.items.end(),
                                           [](const auto& item) { return item->id == 20 || item->id == 21; }),
                            section.items.end());
    menuSheet->setSections(std::move(sections), deckBounds.getBottom());
    addAndMakeVisible(*menuSheet);
    menuSheet->toFront(false);
    menuButton.setToggleState(true, juce::dontSendNotification);
    menuButton.setGlyphColour(Theme::ink); // readable on the lit (gold) button
}

void MainComponent::setLoopEnabled(bool shouldLoop)
{
    if (shouldLoop)
    {
        // Loop the ruler selection; otherwise keep the previous loop range; otherwise 4 bars
        // from the bar the playhead is in.
        double start = engine.getLoopStartSeconds(), end = engine.getLoopEndSeconds();
        if (timeline.hasRangeSelection())
        {
            start = timeline.getRangeSelection().getStart();
            end = timeline.getRangeSelection().getEnd();
        }
        else if (end - start < 0.05)
        {
            const double bar = engine.getMusicalTime().secondsPerMeasure();
            start = std::floor(engine.getPlayheadSeconds() / bar + 1.0e-9) * bar;
            end = start + 4 * bar;
        }
        engine.setLoop(true, start, end);
        const auto& mt = engine.getMusicalTime();
        setStatus("Looping " + mt.formatPosition(start) + " to " + mt.formatPosition(end) + " - drag across the ruler to change it");
    }
    else
    {
        engine.setLoop(false, engine.getLoopStartSeconds(), engine.getLoopEndSeconds());
        setStatus("Loop off");
    }

    refreshRecordingOptions();
    timeline.repaint();
}

void MainComponent::setTakeMode(bool enabled, int recBars, int restBars)
{
    engine.setTakeMode(enabled, recBars, restBars);
    refreshRecordingOptions();
    if (enabled)
        setStatus("Take mode: record " + juce::String(engine.getTakeRecBars()) + " bars, rest "
                  + juce::String(engine.getTakeRestBars()) + " - press R, play until you're happy, then Stop");
    else
        setStatus("Take mode off");
}

void MainComponent::refreshRecordingOptions()
{
    const bool loopOn = engine.isLoopEnabled() && !engine.isTakeRecording();
    loopButton.setToggleState(loopOn, juce::dontSendNotification);
    loopButton.setButtonText(loopOn ? "Loop: on" : "Loop: off");

    const bool takesOn = engine.isTakeModeEnabled();
    takesButton.setToggleState(takesOn, juce::dontSendNotification);
    takesButton.setButtonText(takesOn ? "Takes: on" : "Takes: off");

    const bool idle = !engine.isRecording();
    takesButton.setEnabled(idle);
    for (auto* b : {&recMinusButton, &recPlusButton, &restMinusButton, &restPlusButton})
        b->setVisible(takesOn);
    recMinusButton.setEnabled(idle && engine.getTakeRecBars() > 1);
    recPlusButton.setEnabled(idle && engine.getTakeRecBars() < 64);
    restMinusButton.setEnabled(idle && engine.getTakeRestBars() > 0);
    restPlusButton.setEnabled(idle && engine.getTakeRestBars() < 16);
    repaint(drawerBarBounds);
}

void MainComponent::setMonitoring(bool shouldMonitor)
{
    engine.setMonitoring(shouldMonitor);
    monitorButton.setToggleState(shouldMonitor, juce::dontSendNotification);
    monitorButton.setButtonText(shouldMonitor ? "Monitor: input" : "Monitor: off");
    // Interfaces like the Vocaster already play the mic in their headphones with no delay; our
    // monitor adds a second, later copy - together they sound phasey / "warped".
    const bool hardwareMonitoring = engine.getInputChannelName(0).isNotEmpty();
    setStatus(!shouldMonitor ? juce::String("Monitoring off")
              : hardwareMonitoring ? "Your interface already plays the mic in its headphones - TapeDeck's monitor adds a delayed copy (sounds warped). Usually leave it off."
                                   : "Monitoring armed inputs - use headphones to avoid feedback");
}

void MainComponent::setMixerOpen(bool shouldBeOpen)
{
    mixerOpen = shouldBeOpen;
    mixerButton.setToggleState(mixerOpen, juce::dontSendNotification);
    mixerButton.setButtonText(mixerOpen ? "Hide mixer" : "Mixer");
    mixerDrawer.setVisible(mixerOpen);
    if (mixerOpen)
        mixerDrawer.toFront(false);
}

void MainComponent::closeFx()
{
    fxPopover.reset();
    fxTrackIndex = -1;
}

void MainComponent::showFxForTrack(int trackIndex, juce::Component& anchor)
{
    auto* track = trackIndex == -1 ? nullptr : engine.getTrack(trackIndex);
    const bool wasOpenForThisTrack = fxPopover != nullptr && fxTrackIndex == trackIndex;
    closeFx();
    if ((track == nullptr && trackIndex != -1) || wasOpenForThisTrack) // FX button toggles its own popover
        return;

    auto panel = std::make_unique<FxPanel>(track ? track->getMixer() : engine.getMasterChannel(), track ? track->getName() : juce::String("Master"));
    panel->onClose = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp != nullptr) sp->closeFx(); }); };

    // Anchor just right of the header column, level with the FX button, kept on screen.
    const auto a = getLocalArea(&anchor, anchor.getLocalBounds());
    auto bounds = panel->getBounds().withPosition(headerWidth + 8, a.getY() - 6);
    bounds = bounds.constrainedWithin(getLocalBounds().withTrimmedTop(menuBarHeight + deckHeight)
                                                      .withTrimmedBottom(drawerBarHeight + statusBarHeight));
    panel->setBounds(bounds);
    addAndMakeVisible(*panel);
    panel->toFront(false);
    fxPopover = std::move(panel);
    fxTrackIndex = trackIndex;
}

void MainComponent::addTrackClicked()
{
    pushUndoSnapshot();
    engine.addTrack("Track " + juce::String(++trackCounter));
    rebuildTrackList();
}

void MainComponent::deleteTrackClicked(int trackIndex)
{
    auto* track = engine.getTrack(trackIndex);
    if (track == nullptr)
        return;

    auto trackName = track->getName();

    // Undo now makes this genuinely safe to click, but it's still one-way for the file on disk
    // in the rare case a later action (e.g. re-recording that name again) reuses it - so it still
    // warrants a confirmation rather than becoming a silent instant action.
    auto* alert = new juce::AlertWindow("Delete Track", "Delete \"" + trackName + "\"? (Ctrl+Z will undo this.)",
                                         juce::MessageBoxIconType::WarningIcon);
    alert->addButton("Delete", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    placeAboveKeyboard(*alert);
    alert->enterModalState(true, juce::ModalCallbackFunction::create([this, alert, trackIndex](int result)
    {
        std::unique_ptr<juce::AlertWindow> ownedAlert(alert);

        if (result != 1)
            return;

        pushUndoSnapshot();
        engine.removeTrack(trackIndex);
        rebuildTrackList();
    }));
}

void MainComponent::playClicked()
{
    // Always starts from the marker (it stays put while the playhead runs ahead).
    if (!engine.isPlaying())
        engine.returnToMarker();
    engine.startPlayback();
}

void MainComponent::pauseClicked()
{
    if (engine.isRecording())
    {
        stopClicked();
        return;
    }
    // Halts playback and sends the playhead back to the marker, so Play repeats the same spot.
    engine.stopPlayback();
    engine.returnToMarker();
    repaint(lcdBounds);
}

void MainComponent::returnToStartClicked()
{
    // Enter / Home / the |< button: marker (and playhead) back to bar 1.
    engine.setMarkerSeconds(0.0);
    repaint(lcdBounds);
}

void MainComponent::nudgeMarker(int direction, bool byMeasure)
{
    // One beat (or bar with Ctrl) to the next grid line in that direction. While playing it
    // steps from where the playhead is and playback jumps there; otherwise from the marker.
    const auto& mt = engine.getMusicalTime();
    const double unit = byMeasure ? mt.secondsPerMeasure() : mt.secondsPerBeat();
    const double from = engine.isPlaying() ? engine.getPlayheadSeconds() : engine.getMarkerSeconds();
    const double grid = from / unit;
    const double target = direction > 0 ? (std::floor(grid + 1.0e-6) + 1.0) * unit
                                        : (std::ceil(grid - 1.0e-6) - 1.0) * unit;
    engine.setMarkerSeconds(juce::jmax(0.0, target));
    repaint(lcdBounds);
}

void MainComponent::stopClicked()
{
    const bool wasRecording = engine.isRecording();
    const bool wasTakeRecording = engine.isTakeRecording();

    const int takes = engine.stopRecording();
    engine.stopPlayback();
    engine.returnToMarker(); // Stop/Esc goes back to the marker too (Enter is "to bar 1")

    // stopRecording() merges each capture into its track's file and places the clip (or take
    // stack) - the timeline needs telling, or the new audio never becomes visible.
    if (wasRecording)
    {
        timeline.rebuildClips();
        refreshRecordingOptions();
        if (wasTakeRecording)
            setStatus(takes == 0 ? "No complete take recorded"
                      : takes == 1 ? "1 take recorded"
                      : juce::String(takes) + " takes recorded - " +
                     #if JUCE_ANDROID || JUCE_IOS
                        "tap the arrows on the clip to switch (long-press for more)");
                     #else
                        "click the arrows on the clip to switch (right-click for more)");
                     #endif

        if (const auto bleed = engine.takeBleedReport(); bleed.isNotEmpty())
            setStatus(bleed);
        // Clicks in the take? Say so, and why, instead of leaving it to be found later.
        const auto glitches = engine.takeRecordingGlitchReport();
        if (glitches.droppedBlocks > 0)
            setStatus("Storage too slow: " + juce::String(glitches.droppedBlocks) + " gaps in this recording - free up space or record fewer tracks");
        else if (glitches.deviceXruns > 0)
            setStatus("Audio dropped out " + juce::String(glitches.deviceXruns) + (glitches.deviceXruns == 1 ? " time" : " times")
                      + " while recording - raise the buffer size in Settings");
        juce::Logger::writeToLog("TapeDeck recording: xruns=" + juce::String(glitches.deviceXruns) + " storageGaps=" + juce::String(glitches.droppedBlocks)
                                 + " device=" + deviceSummary());
        juce::Logger::writeToLog("TapeDeck inputs: " + engine.takeChannelPeaksReport());
    }
}

void MainComponent::recordClicked()
{
    if (engine.isRecording())
        return;

    // Nothing armed: REC would run the clock and record nothing. On a phone the deck shows one
    // track at a time, so arm that one; on desktop say which button to press.
    bool anyArmed = false;
    for (int i = 0; i < engine.getNumTracks(); ++i)
        if (auto* t = engine.getTrack(i); t != nullptr && t->isArmed())
            anyArmed = true;
    if (! anyArmed)
    {
        if (Pixel::touchUi && engine.getNumTracks() > 0)
        {
            const int index = juce::jlimit(0, engine.getNumTracks() - 1, pageTrackIndex);
            engine.getTrack(index)->setArmed(true);
            rebuildTrackList();
            updateTrackPage(true);
            setStatus("Armed " + engine.getTrack(index)->getName().toUpperCase() + " for this take");
        }
        else
        {
            setStatus("Arm a track first: press ARM on the track you want to record");
            return;
        }
    }

    pushUndoSnapshot();
    engine.takeChannelPeaksReport(); // reset: the report after Stop covers just this recording
    engine.startRecording(recordingsFolder, countInCombo.getSelectedId() - 1);
    refreshRecordingOptions();
    timeline.repaint();
}

void MainComponent::clickToggled()
{
    engine.setClickEnabled(clickButton.getToggleState());
    clickButton.setButtonText(clickButton.getToggleState() ? "On" : "Off");
}

void MainComponent::pushUndoSnapshot()
{
    undoStack.push_back(Project::captureState(engine, trackCounter, projectName));
    if ((int) undoStack.size() > maxUndoDepth)
        undoStack.erase(undoStack.begin());

    redoStack.clear();
    projectDirty = true;
    repaint();
}

void MainComponent::undo()
{
    if (undoStack.empty())
    {
        setStatus("Nothing to undo");
        return;
    }

    redoStack.push_back(Project::captureState(engine, trackCounter, projectName));

    auto snapshot = undoStack.back();
    undoStack.pop_back();

    engine.stopRecording();
    engine.stopPlayback();
    Project::restoreState(engine, trackCounter, projectName, snapshot);

    rebuildTrackList();
    refreshMusicalTimeEditors();
    projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
    projectDirty = true;
    setStatus("Undid last change");
    repaint();
}

void MainComponent::redo()
{
    if (redoStack.empty())
    {
        setStatus("Nothing to redo");
        return;
    }

    undoStack.push_back(Project::captureState(engine, trackCounter, projectName));

    auto snapshot = redoStack.back();
    redoStack.pop_back();

    engine.stopRecording();
    engine.stopPlayback();
    Project::restoreState(engine, trackCounter, projectName, snapshot);

    rebuildTrackList();
    refreshMusicalTimeEditors();
    projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
    projectDirty = true;
    setStatus("Redid change");
    repaint();
}

bool MainComponent::keyPressed(const juce::KeyPress& key)
{
    const bool handled = handleKey(key);
    if (transportLog != juce::File())
        juce::Timer::callAfterDelay(150, [sp = juce::Component::SafePointer<MainComponent>(this), key]
        {
            if (sp != nullptr)
                sp->transportLog.appendText(key.getTextDescription() + " " + juce::String(sp->engine.getMarkerSeconds(), 4) + " "
                                            + juce::String(sp->engine.getPlayheadSeconds(), 4) + " "
                                            + juce::String((int) sp->engine.isPlaying()) + "\n");
        });
    return handled;
}

void MainComponent::globalFocusChanged(juce::Component* focused)
{
    // Clicking a button, fader, knob or drop-down gives it keyboard focus, and then it eats the
    // transport keys: Enter "clicks" the last button touched (e.g. toggles Solo) and arrows move
    // a fader. Hand focus straight back so Space/Enter/arrows always drive the transport.
    // Editable text fields (tempo, names) keep focus so they can be typed in.
    if (focused == nullptr || focused == this || !isParentOf(focused))
        return;
    if (auto* text = dynamic_cast<juce::TextEditor*>(focused); text != nullptr && !text->isReadOnly())
        return;
    if (dynamic_cast<juce::Button*>(focused) == nullptr && dynamic_cast<juce::Slider*>(focused) == nullptr
        && dynamic_cast<juce::ComboBox*>(focused) == nullptr && dynamic_cast<juce::TextEditor*>(focused) == nullptr)
        return;
    // On the library screen the library takes the keys instead (Enter opens, arrows pick a book).
    if (library != nullptr && library->isVisible() && library->isParentOf(focused))
    {
        juce::MessageManager::callAsync([lib = juce::Component::SafePointer<LibraryComponent>(library.get())]
        {
            if (lib != nullptr && lib->isShowing())
                lib->grabKeyboardFocus();
        });
        return;
    }
    juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (sp != nullptr && sp->isShowing())
            sp->grabKeyboardFocus();
    });
}

bool MainComponent::handleKey(const juce::KeyPress& key)
{
    if (key == juce::KeyPress('z', juce::ModifierKeys::commandModifier, 0))
    {
        undo();
        return true;
    }

    if (key == juce::KeyPress('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)
        || key == juce::KeyPress('y', juce::ModifierKeys::commandModifier, 0))
    {
        redo();
        return true;
    }

    if (key == juce::KeyPress::spaceKey)
    {
        if (engine.isRecording() || engine.isPlaying())
            pauseClicked();
        else
            playClicked();
        return true;
    }

    if (key == juce::KeyPress::escapeKey)
    {
        if (fxPopover != nullptr && !engine.isRecording())
            closeFx();
        else
            stopClicked();
        return true;
    }

    if (key == juce::KeyPress('l', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0))
    {
        setLyricsOpen(lyricsSheet == nullptr);
        return true;
    }

    if (key == juce::KeyPress::tabKey)
    {
        setMixerOpen(!mixerOpen);
        return true;
    }

    if (key == juce::KeyPress::homeKey || key == juce::KeyPress::returnKey)
    {
        returnToStartClicked();
        return true;
    }

    if (key == juce::KeyPress('s', juce::ModifierKeys::commandModifier, 0))
    {
        saveClicked();
        return true;
    }

    if (key == juce::KeyPress('c', juce::ModifierKeys::commandModifier, 0))
    {
        copySelection();
        return true;
    }

    if (key == juce::KeyPress('v', juce::ModifierKeys::commandModifier, 0))
    {
        pasteSelection();
        return true;
    }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
    {
        deleteSelection();
        return true;
    }

    if (key == juce::KeyPress('n', juce::ModifierKeys::commandModifier, 0))
    {
        showLibrary();
        if (library != nullptr)
            library->startNewBook(); // the kind picked last time, like the + slot
        return true;
    }

    if (key == juce::KeyPress('l', juce::ModifierKeys::commandModifier, 0))
    {
        showLibrary();
        return true;
    }

    if (key == juce::KeyPress(juce::KeyPress::pageUpKey, juce::ModifierKeys::commandModifier, 0)
        || key == juce::KeyPress(juce::KeyPress::pageDownKey, juce::ModifierKeys::commandModifier, 0))
    {
        switchSong(key.getKeyCode() == juce::KeyPress::pageUpKey ? -1 : 1);
        return true;
    }

    if (key == juce::KeyPress('o', juce::ModifierKeys::commandModifier, 0))
    {
        loadClicked();
        return true;
    }

    if (key == juce::KeyPress('e', juce::ModifierKeys::commandModifier, 0))
    {
        exportClicked();
        return true;
    }

    if (key == juce::KeyPress('s', juce::ModifierKeys::noModifiers, 0))
    {
        splitAtPlayhead();
        return true;
    }

    if (key == juce::KeyPress('r', juce::ModifierKeys::noModifiers, 0))
    {
        recordClicked();
        return true;
    }

    if (key == juce::KeyPress('l', juce::ModifierKeys::noModifiers, 0))
    {
        setLoopEnabled(!engine.isLoopEnabled());
        return true;
    }

    if (key == juce::KeyPress('t', juce::ModifierKeys::noModifiers, 0))
    {
        if (!engine.isRecording())
            setTakeMode(!engine.isTakeModeEnabled(), engine.getTakeRecBars(), engine.getTakeRestBars());
        return true;
    }

    if (key == juce::KeyPress('i', juce::ModifierKeys::noModifiers, 0))
    {
        setMonitoring(!engine.isMonitoring());
        return true;
    }

    if (key == juce::KeyPress('c', juce::ModifierKeys::noModifiers, 0))
    {
        clickButton.setToggleState(!clickButton.getToggleState(), juce::dontSendNotification);
        clickToggled();
        return true;
    }

    if (key == juce::KeyPress('=', juce::ModifierKeys::commandModifier, 0)
        || key == juce::KeyPress('+', juce::ModifierKeys::commandModifier, 0))
    {
        timeline.zoomIn();
        return true;
    }

    if (key == juce::KeyPress('-', juce::ModifierKeys::commandModifier, 0))
    {
        timeline.zoomOut();
        return true;
    }

    if (key.getKeyCode() == juce::KeyPress::leftKey || key.getKeyCode() == juce::KeyPress::rightKey)
    {
        if (!engine.isRecording())
            nudgeMarker(key.getKeyCode() == juce::KeyPress::rightKey ? 1 : -1, key.getModifiers().isCommandDown());
        return true;
    }

    return false;
}

void MainComponent::setStatus(const juce::String& message)
{
    statusText = message;
    statusSetAtMs = juce::Time::getMillisecondCounter();
    repaint(statusBounds);
}

void MainComponent::changeLibraryFolder()
{
    chooser = std::make_unique<juce::FileChooser>("Choose where TapeDeck keeps your library", libraryRoot.getParentDirectory());
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [sp = juce::Component::SafePointer<MainComponent>(this)](const juce::FileChooser& fc)
    {
        const auto picked = fc.getResult();
        if (sp == nullptr || picked == juce::File())
            return;
        // A folder that already is a library is used as it is; any other folder gets a
        // "TapeDeck Library" folder inside it.
        const bool isLibrary = picked.getFileName().equalsIgnoreCase("TapeDeck Library") || !Library::loadAll(picked).empty();
        const auto target = isLibrary ? picked : picked.getChildFile("TapeDeck Library");
        if (target == sp->libraryRoot)
            return;
        if (target.isAChildOf(sp->libraryRoot))
        {
            sp->setStatus("Pick a folder outside the current library");
            return;
        }
        const auto books = Library::loadAll(sp->libraryRoot);
        if (books.empty())
        {
            sp->moveLibraryTo(target); // nothing to ask about (moves any .backups along)
            return;
        }
        auto* alert = new juce::AlertWindow("Move your library?",
                                            "Move your " + juce::String((int) books.size()) + (books.size() == 1 ? " release" : " releases")
                                                + " to\n" + target.getFullPathName() + "\n\nor leave them where they are and start the new folder empty?",
                                            juce::MessageBoxIconType::NoIcon);
        alert->addButton("Move them", 1);
        alert->addButton("Leave them", 2);
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        alert->enterModalState(true, juce::ModalCallbackFunction::create([alert, sp, target](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(alert);
            if (sp == nullptr || result == 0)
                return;
            if (result == 1)
                sp->moveLibraryTo(target);
            else
                sp->useLibraryFolder(target);
        }));
    });
}

void MainComponent::moveLibraryTo(const juce::File& target)
{
    // An open song's audio is memory-mapped: save and close it first.
    releaseBookIfOpen(libraryRoot);
    target.createDirectory();
    int moved = 0, failed = 0;
    for (const auto& item : libraryRoot.findChildFiles(juce::File::findDirectories, false))
    {
        auto dest = target.getChildFile(item.getFileName());
        if (dest.exists())
            dest = dest.getNonexistentSibling(true);
        // Same drive: a rename. Another drive: copy, check, then remove the original.
        bool ok = item.moveFileTo(dest);
        if (!ok && item.copyDirectoryTo(dest))
            ok = item.deleteRecursively();
        ok ? ++moved : ++failed;
    }
    if (failed == 0 && libraryRoot.findChildFiles(juce::File::findFilesAndDirectories, false).isEmpty())
        libraryRoot.deleteFile();
    useLibraryFolder(target);
    setStatus(failed == 0 ? "Library moved to " + target.getFullPathName()
                          : "Moved " + juce::String(moved) + ", " + juce::String(failed) + " couldn't move - they're still in " + libraryRoot.getFullPathName());
}

void MainComponent::useLibraryFolder(const juce::File& folder)
{
    releaseBookIfOpen(libraryRoot);
    libraryRoot = folder;
    libraryRoot.createDirectory();
    if (library != nullptr)
        library->setRoot(libraryRoot);
    if (sync != nullptr)
        sync->setLibraryRoot(libraryRoot);   // sync follows the library
    saveSettings();
    setStatus("Library: " + libraryRoot.getFullPathName());
}

void MainComponent::appCameBack()
{
    checkAllFilesAccess(5); // back from Android's All files access page: rescan if it's on now
    checkIncomingFile(); // a .tdbook opened from Files / Quick Share while we were running
    if (!engine.isDeviceOpen() || engine.isRecording() || engine.isPlaying())
        return;
    inputsChanged(engine.preferUsbInterface());
}

void MainComponent::inputsChanged(const juce::String& switchedTo)
{
    // Tracks on the default input move to the interface's mic channel (a Vocaster's IN 1 is a
    // mix that includes playback, so recording it records the click).
    const int moved = engine.applyPreferredInput();
    rebuildTrackList(); // input pickers list the device's channels
    const auto mic = engine.getInputChannelName(engine.getPreferredInputChannel());
    if (switchedTo.isNotEmpty() || moved > 0)
        setStatus((switchedTo.isNotEmpty() ? "Using " + switchedTo + " for recording and playback" : juce::String("Inputs updated"))
                  + (mic.isNotEmpty() ? " - tracks record from its " + mic + " channel" : juce::String()));
}

void MainComponent::openAudioDevice()
{
    engine.openDevice(savedDeviceState.get());
    const auto usb = engine.preferUsbInterface();
    inputsChanged(usb);
    repaint();
}

bool MainComponent::sessionHasRecordings() const
{
    for (int i = 0; i < engine.getNumTracks(); ++i)
        if (engine.getTrack(i)->getNumClips() > 0)
            return true;
    return false;
}

void MainComponent::applyMusicalTimeSettings()
{
    auto& mt = engine.getMusicalTime();

    // Recorded audio stays at its speed: changing the grid under it moves it off the bars. Ask once.
    {
        const double wantTempo = std::round(juce::jlimit(20.0, 400.0, tempoEditor.getText().getDoubleValue()) * 10.0) / 10.0;
        const auto sig = juce::StringArray::fromTokens(timeSigEditor.getText(), "/", "");
        const int wantBeats = juce::jlimit(1, 32, sig[0].getIntValue());
        const int wantUnit = juce::jlimit(1, 32, sig.size() > 1 ? sig[1].getIntValue() : mt.beatUnit);
        const bool changes = std::abs(wantTempo - mt.tempoBpm) > 0.05 || wantBeats != mt.beatsPerMeasure || wantUnit != mt.beatUnit;
        if (changes && !tempoUnlocked && sessionHasRecordings())
        {
            const auto wantedTempo = tempoEditor.getText(), wantedSig = timeSigEditor.getText();
            refreshMusicalTimeEditors(); // put the old values back until confirmed
            tapTimestamps.clear();
            auto* alert = new juce::AlertWindow("Change tempo / time?",
                                                "This song has recordings. They keep their speed, so they won't line up "
                                                "with the new bars. Change it anyway?",
                                                juce::MessageBoxIconType::NoIcon);
            alert->addButton("Change anyway", 1);
            alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
            placeAboveKeyboard(*alert);
            alert->enterModalState(true, juce::ModalCallbackFunction::create(
                [alert, sp = juce::Component::SafePointer<MainComponent>(this), wantedTempo, wantedSig](int result)
                {
                    std::unique_ptr<juce::AlertWindow> owned(alert);
                    if (sp == nullptr || result != 1)
                        return;
                    sp->tempoUnlocked = true; // don't ask again for this song
                    sp->tempoEditor.setText(wantedTempo, juce::dontSendNotification);
                    sp->timeSigEditor.setText(wantedSig, juce::dontSendNotification);
                    sp->applyMusicalTimeSettings();
                }));
            return;
        }
    }

    const double rawTempo = juce::jlimit(20.0, 400.0, tempoEditor.getText().getDoubleValue());
    mt.tempoBpm = std::round(rawTempo * 10.0) / 10.0; // round to the nearest tenth - no need for finer precision

    // Parse "4/4"-style text; a missing/invalid denominator falls back to the current beatUnit
    // rather than a hardcoded default, so a lone "3" (still mid-edit) doesn't reset it to 4.
    const auto timeSigTokens = juce::StringArray::fromTokens(timeSigEditor.getText(), "/", "");
    mt.beatsPerMeasure = juce::jlimit(1, 32, timeSigTokens[0].getIntValue());
    mt.beatUnit = juce::jlimit(1, 32, timeSigTokens.size() > 1 ? timeSigTokens[1].getIntValue() : mt.beatUnit);

    mt.songLengthMeasures = juce::jlimit(1, 100000, lengthEditor.getText().getIntValue());

    // Reflect back any clamping, and keep the timeline's content width in sync with song length.
    tempoEditor.setText(juce::String(mt.tempoBpm, 1), juce::dontSendNotification);
    timeSigEditor.setText(juce::String(mt.beatsPerMeasure) + "/" + juce::String(mt.beatUnit), juce::dontSendNotification);
    lengthEditor.setText(juce::String(mt.songLengthMeasures), juce::dontSendNotification);

    timeline.relayout();
}

void MainComponent::tapTempoClicked()
{
    const double now = juce::Time::getMillisecondCounterHiRes();

    // A gap this long isn't a slow beat - treat it as starting a fresh tap sequence.
    if (!tapTimestamps.isEmpty() && (now - tapTimestamps.getLast()) > maxTapGapMs)
        tapTimestamps.clear();

    tapTimestamps.add(now);
    if (tapTimestamps.size() > maxTapHistory)
        tapTimestamps.remove(0);

    if (tapTimestamps.size() < 2)
        return; // need at least one interval to derive a tempo from

    double totalIntervalMs = 0.0;
    for (int i = 1; i < tapTimestamps.size(); ++i)
        totalIntervalMs += tapTimestamps.getUnchecked(i) - tapTimestamps.getUnchecked(i - 1);
    const double averageIntervalMs = totalIntervalMs / (tapTimestamps.size() - 1);

    const double bpm = juce::jlimit(20.0, 400.0, 60000.0 / averageIntervalMs);
    tempoEditor.setText(juce::String(bpm, 1), juce::dontSendNotification);
    applyMusicalTimeSettings();
}

void MainComponent::refreshMusicalTimeEditors()
{
    const auto& mt = engine.getMusicalTime();
    tempoEditor.setText(juce::String(mt.tempoBpm, 1), juce::dontSendNotification);
    timeSigEditor.setText(juce::String(mt.beatsPerMeasure) + "/" + juce::String(mt.beatUnit), juce::dontSendNotification);
    lengthEditor.setText(juce::String(mt.songLengthMeasures), juce::dontSendNotification);
    timeline.relayout();
}

void MainComponent::showMobileSheet(const juce::String& title, std::unique_ptr<juce::Component> content)
{
    closeFx();
    if (menuSheet != nullptr)
        toggleTouchMenu();
    retireMobileSheet(); // (a sheet replaced from one of its own buttons isn't deleted mid-click)
    mobileSheet = std::make_unique<MobileSheet>(title, std::move(content));
    mobileSheet->onClose = [this] { juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp != nullptr) sp->closeMobileSheet(); }); };
    mobileSheet->setBounds(getLocalBounds());
    addAndMakeVisible(*mobileSheet);
    mobileSheet->toFront(true);
    if (toast != nullptr && toast->isVisible())
        toast->toFront(false);
}

void MainComponent::closeMobileSheet()
{
    mobileSheet.reset();
}

void MainComponent::retireMobileSheet()
{
    if (mobileSheet == nullptr)
        return;
    mobileSheet->setVisible(false);
    removeChildComponent(mobileSheet.get());
    retiredSheets.push_back(std::move(mobileSheet));
    juce::MessageManager::callAsync([sp = juce::Component::SafePointer<MainComponent>(this)] { if (sp != nullptr) sp->retiredSheets.clear(); });
}

void MainComponent::flash(const juce::String& text, int ms)
{
    if (toast == nullptr)
        toast = std::make_unique<SyncUI::Toast>();
    toast->show(*this, text, ms);
    setStatus(text);
}

void MainComponent::placeAboveKeyboard(juce::Component& dialog)
{
    if (! Pixel::touchUi)
        return;
    // Phone keyboards cover the bottom half of a landscape screen; put text dialogs at the top.
    if (auto* parent = dialog.getParentComponent())
        dialog.setTopLeftPosition((parent->getWidth() - dialog.getWidth()) / 2, 8);
    else if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        dialog.setTopLeftPosition(display->userArea.getCentreX() - dialog.getWidth() / 2, display->userArea.getY() + 8);
}

bool MainComponent::handleBackButton()
{
    // Top-most first: open pop-up menus, modal dialogs, then our own overlays.
    if (juce::PopupMenu::dismissAllActiveMenus())
        return true;
    if (auto* modal = juce::Component::getCurrentlyModalComponent())
    {
        modal->exitModalState(0); // 0 = Cancel for every AlertWindow here
        return true;
    }
    if (mobileSheet != nullptr)
    {
        // (the sheet's own CLOSE: a running sync is cancelled rather than hidden)
        if (mobileSheet->onClose) mobileSheet->onClose();
        else closeMobileSheet();
        return true;
    }
    if (library != nullptr && library->isVisible() && library->handleBack())
        return true;
    if (menuSheet != nullptr)
    {
        toggleTouchMenu();
        return true;
    }
    if (fxPopover != nullptr)
    {
        closeFx();
        return true;
    }
    if (mixerOpen)
    {
        setMixerOpen(false);
        return true;
    }
    // Mid-take, Back stops the recording (the take is kept) - it never drops out of the app.
    if (engine.isRecording())
    {
        stopClicked();
        return true;
    }
    // From the deck, Back goes to the library (the start screen).
    if (library == nullptr || !library->isVisible())
    {
        showLibrary();
        return true;
    }
    const auto now = juce::Time::getMillisecondCounter();
    if (now - lastBackPressMs > 2000)
    {
        lastBackPressMs = now;
        setStatus("Press back again to close TapeDeck (unsaved work is autosaved)");
        return true;
    }
    return false;
}

void MainComponent::appWentToBackground()
{
    if (uiTestMode || !sessionIsDirty() || engine.isRecording())
        return;
    if (currentSongFile != juce::File())
        saveCurrentSong(); // library songs save themselves
    else
        autosaveTick(true);
}

void MainComponent::aboutClicked()
{
    if (Pixel::touchUi)
    {
        showMobileSheet("About", std::make_unique<AboutPanel>());
        return;
    }

    juce::DialogWindow::LaunchOptions options;
    auto* about = new AboutPanel();
    configureAbout(*about);
    options.content.setOwned(about);
    options.dialogTitle = "About TapeDeck";
    options.dialogBackgroundColour = Theme::woodDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void MainComponent::settingsClicked()
{
    SettingsPanel::Hooks hooks;
    configureSettings(hooks);
    if (Pixel::touchUi)
    {
        showMobileSheet("Settings", std::make_unique<SettingsPanel>(engine, hooks));
        return;
    }

    // Desktop: the page scrolls inside the dialog (it's taller than a laptop screen with ADVANCED open).
    struct SettingsPage : public juce::Component
    {
        SettingsPanel panel;
        juce::Viewport viewport;
        SettingsPage(AudioEngine& e, SettingsPanel::Hooks h) : panel(e, std::move(h))
        {
            viewport.setViewedComponent(&panel, false);
            viewport.setScrollBarsShown(true, false);
            addAndMakeVisible(viewport);
            int maxH = 760;
            if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                maxH = juce::jmin(maxH, d->userArea.getHeight() - 90);
            setSize(560, juce::jmax(360, maxH));
        }
        ~SettingsPage() override { viewport.setViewedComponent(nullptr, false); }
        void paint(juce::Graphics& g) override { g.fillAll(Theme::woodDark); }
        void resized() override
        {
            viewport.setBounds(getLocalBounds());
            panel.setSize(viewport.getMaximumVisibleWidth(), panel.getHeight());
        }
    };
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new SettingsPage(engine, hooks));
    options.dialogTitle = "Settings";
    options.dialogBackgroundColour = Theme::woodDark;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void MainComponent::newProjectClicked()
{
    auto* alert = new juce::AlertWindow("New Project", "Enter a name for the new project:", juce::MessageBoxIconType::NoIcon);
    alert->addTextEditor("name", "Untitled", "Project name:");
    alert->addButton("Create", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    placeAboveKeyboard(*alert);
    alert->enterModalState(true, juce::ModalCallbackFunction::create([this, alert](int result)
    {
        std::unique_ptr<juce::AlertWindow> ownedAlert(alert);

        if (result != 1)
            return;

        auto name = ownedAlert->getTextEditorContents("name").trim();
        if (name.isEmpty())
            name = "Untitled";

        engine.stopRecording();
        engine.stopPlayback();
        engine.clearAllTracks();
        engine.getMasterChannel().resetMix();
        engine.getMusicalTime() = MusicalTime{};
        trackCounter = 0;

        for (int i = 0; i < defaultTrackCount; ++i)
            engine.addTrack("Track " + juce::String(++trackCounter));

        projectName = name;
        rebuildTrackList();
        refreshMusicalTimeEditors();
        projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
        undoStack.clear();
        redoStack.clear();

        projectsFolder.createDirectory();
        auto file = projectsFolder.getChildFile(juce::File::createLegalFileName(name)).withFileExtension("dawproj");
        const bool ok = Project::save(engine, trackCounter, projectName, file);
        if (ok)
            markPersisted();
        else
            projectDirty = true;
        setStatus(ok ? "Created " + file.getFileName() : "Created project (failed to save file)");
        repaint();
    }));
}

void MainComponent::updateMeters()
{
    const double now = juce::Time::getMillisecondCounterHiRes();
    const float elapsed = lastMeterUpdateMs > 0.0 ? (float) juce::jlimit(0.0, 0.25, (now - lastMeterUpdateMs) / 1000.0) : 0.0f;
    lastMeterUpdateMs = now;

    // Inputs are read once per tick (take() resets them), then shared by every track on that input.
    float inputPeaks[AudioEngine::maxMeteredInputs];
    for (int ch = 0; ch < AudioEngine::maxMeteredInputs; ++ch)
        inputPeaks[ch] = engine.takeInputPeak(ch);

    trackMeterBallistics.resize((size_t) engine.getNumTracks());
    for (int i = 0; i < engine.getNumTracks(); ++i)
    {
        auto* track = engine.getTrack(i);
        float peak = track->getOutputMeter().take();

        // Armed tracks show what's coming in on their input, playing or not - that's the level
        // you set before recording.
        if (track->isArmed() && juce::isPositiveAndBelow(track->getInputChannel(), AudioEngine::maxMeteredInputs))
        {
            peak = juce::jmax(peak, inputPeaks[track->getInputChannel()]);
            if (track->isStereoInput() && track->getInputChannel() + 1 < AudioEngine::maxMeteredInputs)
                peak = juce::jmax(peak, inputPeaks[track->getInputChannel() + 1]);
        }

        const float level = trackMeterBallistics[(size_t) i].update(peak, elapsed);
        if (i < trackComponents.size())
            trackComponents.getUnchecked(i)->setMeterLevel(level);
        if (i < mixerComponents.size())
            mixerComponents.getUnchecked(i)->setMeterLevel(level);
    }

    const float left = masterMeterBallistics[0].update(engine.takeMasterPeak(0), elapsed);
    const float right = masterMeterBallistics[1].update(engine.takeMasterPeak(1), elapsed);
    masterMixerComponent.setMeterLevel(juce::jmax(left, right));
    repaint(masterMeterBounds);
}

void MainComponent::timerCallback()
{
    updateMeters();
    autosaveTick(false);

    if (Pixel::touchUi)
    {
        undoButton.setEnabled(!undoStack.empty());
        redoButton.setEnabled(!redoStack.empty());
    }

    recordButton.setToggleState(engine.isRecording(), juce::dontSendNotification);
    playButton.setToggleState(engine.isPlaying(), juce::dontSendNotification);
    repaint(lcdBounds);

    // Status bar (armed list, device info) changes rarely - refresh it a few times a second.
    if (++statusRefreshCounter % 10 == 0)
    {
        repaint(statusBounds);
        if (Pixel::touchUi)
            feelButton.repaint(); // tempo / click / count-in summary
    }
}

void MainComponent::copyRangeFromTrack(int trackIndex, double fromSeconds, double toSeconds, const juce::String& rangeDescription)
{
    auto* track = engine.getTrack(trackIndex);
    if (track == nullptr)
    {
        setStatus("Copy: no track selected");
        return;
    }

    // The clipboard holds clip references (source file + offset), never audio - pasting anywhere,
    // any number of times, costs no disk space.
    auto pieces = track->copyRange(fromSeconds, toSeconds);
    if (pieces.isEmpty())
    {
        setStatus("Copy: no clip covers that range on " + track->getName());
        return;
    }

    clipboardClips = std::move(pieces);
    clipboardTrackIndex = trackIndex;
    clipboardLength = toSeconds - fromSeconds;
    clipboardOriginalEndSeconds = toSeconds;
    hasClipboard = true;
    setStatus("Copied " + rangeDescription + " from " + track->getName());
}

void MainComponent::splitAtPlayhead()
{
    if (engine.isRecording())
        return;

    // Free or beat-snapped, on every track with a clip
    // there. The halves share the same audio, so the edit costs no disk space, and each half
    // crossfades into the other's audio - playing them back sounds exactly like before the cut.
    const auto& mt = engine.getMusicalTime();
    const double at = timeline.snapSeconds(engine.getPlayheadSeconds());

    bool anyToSplit = false;
    for (int t = 0; t < engine.getNumTracks() && !anyToSplit; ++t)
        for (int c = 0; c < engine.getTrack(t)->getNumClips(); ++c)
        {
            const auto& clip = engine.getTrack(t)->getClip(c);
            if (at > clip.startTime + 0.01 && at < clip.startTime + engine.getTrack(t)->getClipEffectiveLength(c) - 0.01)
                anyToSplit = true;
        }

    if (!anyToSplit)
    {
        setStatus("Split: no clip under the playhead at " + mt.formatPosition(at));
        return;
    }

    pushUndoSnapshot();
    int count = 0;
    for (int t = 0; t < engine.getNumTracks(); ++t)
        count += engine.getTrack(t)->splitAt(at) ? 1 : 0;

    timeline.rebuildClips();
    setStatus("Split " + juce::String(count) + " clip" + (count == 1 ? "" : "s") + " at " + mt.formatPosition(at));
}

void MainComponent::pasteClipboardAt(Track& target, double atSeconds)
{
    for (auto clip : clipboardClips)
    {
        clip.startTime += atSeconds;
        target.placeClip(std::move(clip));
    }
}

void MainComponent::pasteOntoTrack(int targetTrackIndex)
{
    if (!hasClipboard)
    {
        setStatus("Paste: nothing copied yet");
        return;
    }

    auto* targetTrack = engine.getTrack(targetTrackIndex);
    if (targetTrack == nullptr)
        return;

    const auto& mt = engine.getMusicalTime();
    const double pasteAt = pasteSnapToMeasure ? mt.snapToMeasure(engine.getPlayheadSeconds())
                                               : mt.snapToBeat(engine.getPlayheadSeconds());

    pushUndoSnapshot();
    pasteClipboardAt(*targetTrack, pasteAt);

    timeline.rebuildClips();
    resized();
    // Playhead to the end of the paste: paste again and the copies line up back to back.
    if (!engine.isPlaying())
        engine.setMarkerSeconds(pasteAt + clipboardLength);
    setStatus("Pasted onto " + targetTrack->getName() + " at " + mt.formatPosition(pasteAt) + " - paste again to continue");
}

void MainComponent::copySelection()
{
    const int row = timeline.getSelectedTrackRow();
    auto* track = engine.getTrack(row);
    const auto& mt = engine.getMusicalTime();
    if (track != nullptr && timeline.hasRangeSelection() && timeline.getSelectedClipIndex() < 0)
    {
        const auto range = timeline.getRangeSelection();
        copyRangeFromTrack(row, range.getStart(), range.getEnd(), mt.formatPosition(range.getStart()) + "-" + mt.formatPosition(range.getEnd()));
        return;
    }
    if (track != nullptr && juce::isPositiveAndBelow(timeline.getSelectedClipIndex(), track->getNumClips()))
    {
        const int c = timeline.getSelectedClipIndex();
        const auto& clip = track->getClip(c);
        const double end = clip.startTime + track->getClipEffectiveLength(c);
        copyRangeFromTrack(row, clip.startTime, end,
                           clip.getNumTakes() > 1 ? "a clip with " + juce::String(clip.getNumTakes()) + " takes" : juce::String("a clip"));
        return;
    }
    if (track != nullptr && timeline.hasRangeSelection())
    {
        const auto range = timeline.getRangeSelection();
        copyRangeFromTrack(row, range.getStart(), range.getEnd(), mt.formatPosition(range.getStart()) + "-" + mt.formatPosition(range.getEnd()));
        return;
    }
    setStatus("Copy: tap a clip (or a track, then drag across the ruler) first");
}

void MainComponent::pasteSelection()
{
    const int row = timeline.getSelectedTrackRow() >= 0 ? timeline.getSelectedTrackRow() : clipboardTrackIndex;
    pasteOntoTrack(row);
}

void MainComponent::deleteSelection(bool wholeClip)
{
    const int row = timeline.getSelectedTrackRow();
    auto* track = engine.getTrack(row);
    const int c = timeline.getSelectedClipIndex();
    if (track == nullptr || !juce::isPositiveAndBelow(c, track->getNumClips()) || engine.isRecording())
    {
        setStatus("Delete: tap a clip first");
        return;
    }
    pushUndoSnapshot();
    auto& clip = track->getClip(c);
    if (clip.getNumTakes() > 1 && !wholeClip)
    {
        const int take = clip.activeTake;
        clip.removeTake(take);
        setStatus("Deleted take " + juce::String(take + 1) + " on " + track->getName() + " (Ctrl+Z to undo)");
    }
    else
    {
        track->removeClip(c);
        timeline.selectTrackRow(row);
        setStatus("Deleted clip on " + track->getName() + " (Ctrl+Z to undo)");
    }
    timeline.rebuildClips();
    resized();
}

void MainComponent::loopFillOntoTrack(int targetTrackIndex, bool varyTakes)
{
    if (!hasClipboard)
    {
        setStatus("Loop Fill: nothing copied yet");
        return;
    }

    auto* targetTrack = engine.getTrack(targetTrackIndex);
    if (targetTrack == nullptr || clipboardLength <= 0.0)
        return;

    const double songEnd = engine.getMusicalTime().songLengthSeconds();
    double t = clipboardOriginalEndSeconds; // end of the copied range on the source track
    int count = 0;

    pushUndoSnapshot();

    const auto original = clipboardClips;
    while (t + clipboardLength <= songEnd + 0.001 && count < 10000)
    {
        if (varyTakes)
        {
            // Copy k plays the take k steps on from the copied one, so a looped section
            // cycles through every take that was recorded.
            for (int i = 0; i < clipboardClips.size(); ++i)
            {
                auto& c = clipboardClips.getReference(i);
                if (c.getNumTakes() > 1)
                    c.setActiveTake((original.getReference(i).activeTake + count + 1) % c.getNumTakes());
            }
        }
        pasteClipboardAt(*targetTrack, t);
        t += clipboardLength;
        ++count;
    }
    clipboardClips = original;

    timeline.rebuildClips();
    resized();
    setStatus("Loop-filled " + juce::String(count) + " cop" + (count == 1 ? "y" : "ies") + " onto " + targetTrack->getName());
}

void MainComponent::importFilesOntoTrack(const juce::StringArray& filePaths, int targetTrackIndex, double atSeconds)
{
    auto* targetTrack = engine.getTrack(targetTrackIndex);
    if (targetTrack == nullptr)
    {
        setStatus("Drop onto a track row to import");
        return;
    }

    pushUndoSnapshot();

    double t = atSeconds;
    int importedCount = 0;

    for (auto& path : filePaths)
    {
        juce::File file(path);
        if (!file.existsAsFile())
            continue;

        if (!engine.importAudioFileOntoTrack(file, targetTrackIndex, t, recordingsFolder))
            continue;

        ++importedCount;
        // Place any further dropped files back-to-back after this one, rather than stacked on top.
        t += targetTrack->getClipEffectiveLength(targetTrack->getNumClips() - 1);
    }

    timeline.rebuildClips();
    resized();

    setStatus(importedCount > 0
                   ? "Imported " + juce::String(importedCount) + " file" + (importedCount == 1 ? "" : "s") + " onto " + targetTrack->getName()
                   : "Import failed - unsupported or unreadable file(s)");
}

void MainComponent::saveClicked()
{
    if (currentSongFile != juce::File())
    {
        saveCurrentSong();
        return;
    }
   #if JUCE_ANDROID || JUCE_IOS
    // Mobile: no file dialogs (Android's return content URIs, not paths). Projects live in the
    // app's own "TapeDeck Projects" folder, one file per project name.
    projectsFolder.createDirectory();
    const auto file = projectsFolder.getChildFile(juce::File::createLegalFileName(projectName.isEmpty() ? "Untitled" : projectName) + ".dawproj");
    const bool ok = Project::save(engine, trackCounter, projectName, file);
    if (ok)
        markPersisted();
    setStatus(ok ? "Saved " + file.getFileNameWithoutExtension() : "Failed to save " + file.getFileName());
    repaint();
   #else
    chooser = std::make_unique<juce::FileChooser>("Save Project", projectsFolder, "*.dawproj");

    auto browserFlags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting;

    chooser->launchAsync(browserFlags, [this](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;

        if (file.getFileExtension().isEmpty())
            file = file.withFileExtension("dawproj");

        const bool ok = Project::save(engine, trackCounter, projectName, file);
        if (ok)
            markPersisted();

        setStatus(ok ? "Saved " + file.getFileName() : "Failed to save " + file.getFileName());
        repaint();
    });
   #endif
}

void MainComponent::loadProjectFile(const juce::File& file)
{
    tempoUnlocked = false;
    engine.stopRecording();
    engine.stopPlayback();

    if (Project::load(engine, trackCounter, projectName, file))
    {
        engine.applyPreferredInput(); // IN 1 on a Vocaster is a playback mix: use its mic
        rebuildTrackList();
        refreshMusicalTimeEditors();
        projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
        undoStack.clear();
        redoStack.clear();
        markPersisted();
        setStatus("Loaded " + file.getFileNameWithoutExtension());
        repaint();
    }
    else
    {
        setStatus("Failed to load " + file.getFileName());
    }
}

void MainComponent::loadClicked()
{
   #if JUCE_ANDROID || JUCE_IOS
    // Mobile: pick from the projects saved in the app's folder, newest first.
    auto files = projectsFolder.findChildFiles(juce::File::findFiles, false, "*.dawproj");
    std::sort(files.begin(), files.end(), [](const juce::File& a, const juce::File& b)
              { return a.getLastModificationTime() > b.getLastModificationTime(); });

    if (files.isEmpty())
    {
        setStatus("No saved projects yet - File > Save first");
        return;
    }

    juce::PopupMenu menu;
    for (int i = 0; i < files.size(); ++i)
        menu.addItem(i + 1, files[i].getFileNameWithoutExtension() + "   (" + files[i].getLastModificationTime().formatted("%d %b %H:%M") + ")");

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(Pixel::touchUi ? static_cast<juce::Component*>(&menuButton) : &menuBarComponent), [this, files](int result)
    {
        if (result > 0)
            loadProjectFile(files[result - 1]);
    });
   #else
    chooser = std::make_unique<juce::FileChooser>("Load Project", projectsFolder, "*.dawproj");

    auto browserFlags = juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles;

    chooser->launchAsync(browserFlags, [this](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file != juce::File{})
            loadProjectFile(file);
    });
   #endif
}

void MainComponent::exportClicked()
{
    auto* alert = new juce::AlertWindow("Export mixdown", "Render bars (inclusive start, exclusive end) to a WAV file.",
                                        juce::MessageBoxIconType::NoIcon);
    alert->addTextEditor("start", juce::String(exportStartMeasure), "From bar:");
    alert->addTextEditor("end", juce::String(exportEndMeasure), "To bar:");
    alert->addComboBox("bits", {"24-bit WAV", "16-bit WAV"}, "Resolution:");
    alert->getComboBoxComponent("bits")->setSelectedItemIndex(exportBits == 24 ? 0 : 1);
    alert->addComboBox("tail", {"Exact range", "+2 seconds", "+5 seconds", "+10 seconds"}, "Reverb tail:");
    alert->getComboBoxComponent("tail")->setSelectedItemIndex(exportTail);
    alert->getTextEditor("start")->setInputRestrictions(6, "0123456789");
    alert->getTextEditor("end")->setInputRestrictions(6, "0123456789");
    alert->addButton("Export...", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

    placeAboveKeyboard(*alert);
    alert->enterModalState(true, juce::ModalCallbackFunction::create([this, alert](int result)
    {
        std::unique_ptr<juce::AlertWindow> ownedAlert(alert);
        if (result != 1)
            return;

        exportBits = ownedAlert->getComboBoxComponent("bits")->getSelectedItemIndex() == 0 ? 24 : 16;
        exportTail = juce::jlimit(0, 3, ownedAlert->getComboBoxComponent("tail")->getSelectedItemIndex());
        exportStartMeasure = juce::jmax(1, ownedAlert->getTextEditorContents("start").getIntValue());
        exportEndMeasure = juce::jmax(1, ownedAlert->getTextEditorContents("end").getIntValue());

        const auto& mt = engine.getMusicalTime();
        const double start = mt.positionToSeconds(exportStartMeasure, 1, 1);
        const double end = mt.positionToSeconds(exportEndMeasure, 1, 1);
        if (end <= start)
        {
            setStatus("Export range invalid: end bar must be after start bar");
            return;
        }

        exportRange(start, end);
    }));
}

void MainComponent::exportRange(double start, double end)
{
   #if JUCE_ANDROID || JUCE_IOS
    // Mobile: render into the app's "TapeDeck Exports" folder, then hand it to the system share
    // sheet (Drive, messaging apps, Files...) - there's no desktop-style save dialog.
    const auto exports = recordingsFolder.getSiblingFile("TapeDeck Exports");
    exports.createDirectory();
    renderExport(exports.getChildFile(juce::File::createLegalFileName(projectName.isEmpty() ? "Untitled" : projectName)
                                      + juce::Time::getCurrentTime().formatted(" %Y-%m-%d %H%M") + ".wav"),
                 start, end, true);
   #else
    chooser = std::make_unique<juce::FileChooser>("Export Mix", recordingsFolder, "*.wav");

    auto browserFlags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting;

    chooser->launchAsync(browserFlags, [this, start, end](const juce::FileChooser& fc)
    {
        auto file = fc.getResult();
        if (file == juce::File{})
            return;

        if (file.getFileExtension().isEmpty())
            file = file.withFileExtension("wav");

        renderExport(file, start, end, false);
    });
   #endif
}

void MainComponent::setLyricsOpen(bool open)
{
   #if JUCE_ANDROID || JUCE_IOS
    juce::ignoreUnused(open);
   #else
    if (open == (lyricsSheet != nullptr))
        return;
    if (open)
    {
        juce::Component::SafePointer<MainComponent> sp(this);
        lyricsSheet = std::make_unique<LyricsSheet>([sp] { return sp != nullptr ? sp->currentSongFile : juce::File(); }, libraryRoot,
                                                    lyricsRootOverride != juce::File() ? lyricsRootOverride : InkWellLink::root());
        addAndMakeVisible(*lyricsSheet);
    }
    else
    {
        lyricsSheet.reset();
    }
    if (!uiTestMode)
        if (auto* s = appProperties.getUserSettings())
            s->setValue("lyricsOpen", open);
    resized();
   #endif
}

void MainComponent::otherDawExportClicked(int kind)
{
   #if !(JUCE_ANDROID || JUCE_IOS)
    if (engine.getNumTracks() == 0)
    {
        setStatus("Nothing to export");
        return;
    }
    if (engine.isRecording())
        stopClicked();

    // Pick the folder the export goes into (like a DAW's own Save As).
    static const char* titles[] = { "Export Ableton Live Set - choose where to put the project folder",
                                    "Export for Bitwig / Studio One / Cubase - choose where to save the .dawproject",
                                    "Export stems for Logic / Pro Tools / any DAW - choose where to put the stems folder" };
    const auto start = abletonExportFolder.isDirectory() ? abletonExportFolder
                                                         : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    chooser = std::make_unique<juce::FileChooser>(titles[juce::jlimit(0, 2, kind)], start);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [this, kind](const juce::FileChooser& fc)
    {
        const auto parent = fc.getResult();
        if (parent == juce::File{} || !parent.isDirectory())
            return;
        abletonExportFolder = parent;
        exportOtherDawTo(kind, parent, true);
    });
   #else
    juce::ignoreUnused(kind);
   #endif
}

void MainComponent::exportOtherDawTo(int kind, const juce::File& parentFolder, bool inBackground)
{
    auto snapshot = std::make_shared<AbletonExport::Snapshot>(AbletonExport::snapshot(engine, projectName));
    const auto target = kind == OtherDaw::ableton    ? AbletonExport::projectFolderFor(parentFolder, snapshot->name)
                      : kind == OtherDaw::dawProject ? DawExport::dawProjectFileFor(parentFolder, snapshot->name)
                                                     : DawExport::stemsFolderFor(parentFolder, snapshot->name);
    auto job = [this, snapshot, target, kind]
    {
        auto& pool = engine.getPool();
        auto open = [&pool](int source) { return std::make_pair(pool.createExtraReader(source), pool.getLengthSeconds(source)); };
        if (kind == OtherDaw::ableton)
        {
            const auto r = AbletonExport::write(*snapshot, open, target);
            return DawExport::Result{ r.ok, r.message, r.setFile, r.clips };
        }
        return kind == OtherDaw::dawProject ? DawExport::writeDawProject(*snapshot, open, target)
                                            : DawExport::writeStems(*snapshot, open, target);
    };
    static const char* names[] = { "Ableton Live Set", "DAWproject", "stems" };
    const juce::String name = names[juce::jlimit(0, 2, kind)];

    if (!inBackground)
    {
        const auto r = job();
        setStatus(r.message);
        static const char* tags[] = { "ABLETON_EXPORT", "DAWPROJECT_EXPORT", "STEMS_EXPORT" };
        std::cout << tags[juce::jlimit(0, 2, kind)] << (r.ok ? "_OK " : "_FAIL ") << r.message << " -> " << r.output.getFullPathName() << std::endl;
        return;
    }

    setStatus("Exporting " + name + "...");
    juce::Component::SafePointer<MainComponent> safeThis(this);
    exportThreadPool.addJob([job, safeThis, kind, name]
    {
        const auto r = job();
        juce::MessageManager::callAsync([safeThis, r, kind, name]
        {
            if (safeThis == nullptr)
                return;
            static const char* next[] = { " - open the .als in Live", " - open it in Bitwig, Studio One or Cubase",
                                          " - Read Me.txt inside says how to bring them into Logic or Pro Tools" };
            safeThis->setStatus(r.ok ? r.message + next[juce::jlimit(0, 2, kind)] : name + " export failed: " + r.message);
            if (r.ok)
                r.output.revealToUser();
        });
    });
}

void MainComponent::renderExport(const juce::File& file, double start, double end, bool shareWhenDone)
{
    exportButton.setEnabled(false);
    setStatus("Exporting " + file.getFileName() + "...");

    // Render on a background thread so a long export doesn't freeze the UI. The job accesses
    // `engine` via `this`, which is safe because ~MainComponent() blocks on
    // exportThreadPool.removeAllJobs() before any member (including engine) is torn down.
    // The completion callback instead uses a SafePointer, since it's queued via callAsync and
    // could in principle run after this component is gone.
    juce::Component::SafePointer<MainComponent> safeThis(this);

    constexpr double tails[] = {0, 2, 5, 10};
    exportThreadPool.addJob([this, safeThis, file, start, end, shareWhenDone, bits = exportBits, tail = tails[exportTail]]
    {
        const bool ok = engine.exportToFile(file, start, end, bits, tail);

        juce::MessageManager::callAsync([safeThis, ok, file, shareWhenDone]
        {
            if (safeThis == nullptr)
                return;

            safeThis->setStatus(ok ? "Exported " + file.getFileName() : "Export failed");
            safeThis->exportButton.setEnabled(true);

            if (ok && shareWhenDone)
                safeThis->shareBox = juce::ContentSharer::shareFilesScoped({juce::URL(file)}, [](bool, const juce::String&) {}, safeThis.getComponent());
        });
    });
}

void MainComponent::updateTrackPage(bool rebuild)
{
    const bool portrait = Pixel::touchUi && getHeight() > getWidth() && getWidth() > 0;
    if (!portrait || engine.getNumTracks() == 0)
    {
        trackPage.reset();
        return;
    }
    if (trackPage != nullptr && !rebuild && trackPage->getTrackIndex() == pageTrackIndex)
    {
        trackPage->setBounds(getLocalBounds());
        return;
    }
    closeFx();
    pageTrackIndex = juce::jlimit(0, engine.getNumTracks() - 1, pageTrackIndex);
    trackPage = std::make_unique<TrackPage>(engine, pageTrackIndex);
    juce::Component::SafePointer<MainComponent> sp(this);
    trackPage->onShowTrack = [sp](int i)
    {
        // Rebuilding destroys the page whose button is calling us: do it on the next message.
        juce::MessageManager::callAsync([sp, i] { if (sp) { sp->pageTrackIndex = i; sp->updateTrackPage(true); } });
    };
    trackPage->onRtz = [sp] { if (sp) sp->returnToStartClicked(); };
    trackPage->onPlayPause = [sp] { if (sp) { if (sp->engine.isRecording() || sp->engine.isPlaying()) sp->pauseClicked(); else sp->playClicked(); } };
    trackPage->onStop = [sp] { if (sp) sp->stopClicked(); };
    trackPage->onRecord = [sp] { if (sp) sp->recordClicked(); };
    trackPage->getCounterText = [sp]
    {
        if (!sp) return juce::String();
        const auto pos = sp->engine.getMusicalTime().secondsToPosition(sp->engine.getPlayheadSeconds());
        return juce::String(pos.measure).paddedLeft('0', 3) + "." + juce::String(pos.beat) + "." + juce::String(pos.tick);
    };
    trackPage->getClockText = [sp]
    {
        if (!sp) return juce::String();
        const double s = std::abs(sp->engine.getPlayheadSeconds());
        return juce::String((int) (s / 60.0)).paddedLeft('0', 2) + ":" + juce::String(std::fmod(s, 60.0), 1).paddedLeft('0', 4);
    };
    trackPage->getMeterLevel = [sp]
    {
        if (!sp || sp->pageTrackIndex >= (int) sp->trackMeterBallistics.size()) return 0.0f;
        return sp->trackMeterBallistics[(size_t) sp->pageTrackIndex].position;
    };
    trackPage->setBounds(getLocalBounds());
    addAndMakeVisible(*trackPage);
    // Library / settings / dialogs stay above the page.
    if (library != nullptr && library->isVisible())
        library->toFront(false);
    if (mobileSheet != nullptr)
        mobileSheet->toFront(false);
    if (splash != nullptr)
        splash->toFront(false);
}

void MainComponent::rebuildTrackList()
{
    // An open FX popover points at a MixerChannel that may be about to be destroyed.
    closeFx();

    trackComponents.clear();
    mixerComponents.clear();

    for (int i = 0; i < engine.getNumTracks(); ++i)
    {
        auto* track = engine.getTrack(i);
        auto* header = trackComponents.add(new TrackComponent(*track, i, engine));
        headerHolder.addAndMakeVisible(header);
        header->onDelete = [this, i] { deleteTrackClicked(i); };
        header->onFx = [this, i](juce::Component& anchor) { showFxForTrack(i, anchor); };

        auto* strip = mixerComponents.add(new MixerChannelComponent(track->getMixer(), track->getName(), Theme::trackColour(i)));
        strip->fxButton.onClick = [this, i, strip] { showFxForTrack(i, *strip); };
        mixerHolder.addAndMakeVisible(strip);
    }

    hasClipboard = false;

    timeline.rebuildClips();
    resized();
    updateTrackPage(true); // its Track* may be gone (delete / undo / load)
    repaint();
}

// ============================================================================ library

void MainComponent::showLibrary()
{
    if (library != nullptr && library->isVisible())
        return;
    leaveSessionThen([sp = juce::Component::SafePointer<MainComponent>(this)]
    {
        if (sp == nullptr)
            return;
        auto& self = *sp;
        self.closeFx();
        if (self.menuSheet != nullptr)
            self.toggleTouchMenu();
        self.setMixerOpen(false);
        if (self.library == nullptr)
        {
            self.library = std::make_unique<LibraryComponent>(self.libraryRoot, self.projectsFolder);
            self.library->onOpenSong = [sp](const Library::Book& b, int i) { if (sp) sp->openLibrarySong(b, i); };
            self.library->onOpenLoose = [sp](const juce::File& f) { if (sp) sp->openLooseProject(f); };
            self.library->onSend = [sp](const Library::Book& b, int i) { if (sp) sp->sendBook(b, i); };
            self.library->onImport = [sp] { if (sp) sp->importPackClicked(); };
            self.library->onSettings = [sp] { if (sp) sp->settingsClicked(); };
            self.library->onAbout = [sp] { if (sp) sp->aboutClicked(); };
            self.library->onOpenFolder = [sp]
            {
                if (sp == nullptr) return;
                sp->libraryRoot.createDirectory();
                sp->libraryRoot.startAsProcess(); // opens it in Explorer / Finder
            };
            self.library->onChangeFolder = [sp] { if (sp) sp->changeLibraryFolder(); };
            self.library->onBackToSong = [sp] { if (sp) sp->hideLibrary(); };
            self.library->onBookChanging = [sp](const Library::Book& b) { if (sp) sp->releaseBookIfOpen(b.folder); };
            self.library->onSongFeelChanging = [sp](const Library::Book& b, int i)
            {
                if (sp && sp->currentSongFile == b.songProject(i) && sp->sessionIsDirty())
                    sp->saveCurrentSong();
            };
            self.library->onSongFeelChanged = [sp](const Library::Book& b, int i)
            {
                if (!sp || sp->currentSongFile != b.songProject(i))
                    return;
                auto& mt = sp->engine.getMusicalTime();
                mt.tempoBpm = b.songTempo(i);
                mt.beatsPerMeasure = b.songBeats(i);
                mt.beatUnit = b.songUnit(i);
                sp->refreshMusicalTimeEditors();
            };
            self.library->placeDialog = [sp](juce::Component& c) { if (sp) sp->placeAboveKeyboard(c); };
            self.addChildComponent(*self.library);
            self.configureLibrarySync();
        }
        else
            self.library->reload();
        self.library->setCanGoBack(self.currentSongFile != juce::File(), self.currentSongTitle);
        self.library->setBounds(self.getLocalBounds());
        self.library->setVisible(true);
        self.library->toFront(true);
        if (self.mobileSheet != nullptr)
            self.mobileSheet->toFront(true);
        if (self.updateNotice != nullptr)
            self.updateNotice->toFront(false);
        if (self.splash != nullptr)
            self.splash->toFront(false);
    });
}

void MainComponent::hideLibrary()
{
    if (library != nullptr)
        library->setVisible(false);
    updateTitleDisplay(); // song titles may have been renamed in the library
    grabKeyboardFocus();
}

bool MainComponent::loadCurrentBook(Library::Book& book) const
{
    return currentSongFile != juce::File()
        && Library::loadBook(currentSongFile.getParentDirectory().getParentDirectory(), book);
}

int MainComponent::currentSongIndex(const Library::Book& book) const
{
    for (int i = 0; i < (int) book.songs.size(); ++i)
        if (book.songProject(i) == currentSongFile)
            return i;
    return -1;
}

void MainComponent::updateTitleDisplay()
{
    Library::Book book;
    const bool song = loadCurrentBook(book) && currentSongIndex(book) >= 0;
    if (song)
    {
        const auto& title = book.songs[(size_t) currentSongIndex(book)].title;
        // A single (or a song named like its book) shows just the title, not "NIGHT BUS - NIGHT BUS".
        const bool justTitle = book.kind == Library::Kind::single || book.songs.size() == 1 || title.equalsIgnoreCase(book.title);
        songTitleButton.text = (justTitle ? title : book.title + "  -  " + title).toUpperCase();
        projectNameLabel.setText(songTitleButton.text, juce::dontSendNotification);
    }
    songTitleButton.setVisible(song);
    projectNameLabel.setVisible(!song);
    resized();
    repaint();
}

juce::PopupMenu MainComponent::buildSongMenu(const Library::Book& book, int current) const
{
    juce::PopupMenu menu;
    menu.addSectionHeader(book.title.toUpperCase());
    for (int i = 0; i < (int) book.songs.size(); ++i)
        menu.addItem(1 + i, juce::String(i + 1) + ".  " + book.songs[(size_t) i].title, true, i == current);
    menu.addSeparator();
    juce::PopupMenu::Item prev("Previous song"), next("Next song"), lib("Library");
    prev.setID(1001).setEnabled(current > 0);
    next.setID(1002).setEnabled(current >= 0 && current + 1 < (int) book.songs.size());
    lib.setID(1003);
    if (!Pixel::touchUi)
    {
        prev.shortcutKeyDescription = "Ctrl+PgUp";
        next.shortcutKeyDescription = "Ctrl+PgDn";
        lib.shortcutKeyDescription = "Ctrl+L";
    }
    menu.addItem(prev);
    menu.addItem(next);
    menu.addItem(lib);
    return menu;
}

namespace
{
    /** Touch: the book's songs as big rows (current one gold); tap one to open it. */
    struct SongListPanel : public juce::Component
    {
        std::function<void(int)> onPick;
        juce::OwnedArray<juce::TextButton> rows;
        SongListPanel(const Library::Book& book, int current)
        {
            for (int i = 0; i < (int) book.songs.size(); ++i)
            {
                auto* b = rows.add(new juce::TextButton(juce::String(i + 1) + ".  " + book.songs[(size_t) i].title.toUpperCase()));
                if (i == current)
                {
                    b->setColour(juce::TextButton::buttonColourId, Theme::goldLight);
                    b->setColour(juce::TextButton::textColourOffId, Theme::ink);
                }
                b->onClick = [this, i] { if (onPick) onPick(i); };
                addAndMakeVisible(b);
            }
            setSize(600, juce::jmax(60, (int) book.songs.size() * 60 + 12));
        }
        void resized() override
        {
            int y = 6;
            for (auto* b : rows)
            {
                b->setBounds(12, y, getWidth() - 24, 52);
                y += 60;
            }
        }
    };
}

namespace
{
    /** Touch: the FEEL sheet - tempo, time signature, length, click and count-in with 44 px
        controls. Every change goes through the deck's own fields / functions (so recordings
        still ask once before the grid moves under them). */
    struct FeelPanel : public juce::Component, private juce::Timer
    {
        struct Hooks
        {
            std::function<double()> tempo;       std::function<void(double)> setTempo;   std::function<void()> tap;
            std::function<int()> beats, unit;    std::function<void(int, int)> setSig;
            std::function<int()> length;         std::function<void(int)> setLength;
            std::function<bool()> click;         std::function<void(bool)> setClick;
            std::function<int()> countIn;        std::function<void(int)> setCountIn;
        } h;
        juce::TextButton tempoMinus{"-"}, tempoPlus{"+"}, tapButton{"TAP"}, lenMinus{"-"}, lenPlus{"+"}, clickToggle;
        juce::TextEditor tempoField, sigField, lenField;
        juce::OwnedArray<juce::TextButton> sigChips, countChips;
        std::vector<std::pair<int, juce::String>> labels; // y, text
        static constexpr int rowH = 44, gap = 12, labelW = 150;

        explicit FeelPanel(Hooks hooks) : h(std::move(hooks))
        {
            auto field = [this](juce::TextEditor& e, const juce::String& allowed, juce::TextInputTarget::VirtualKeyboardType pad, std::function<void()> apply)
            {
                e.setJustification(juce::Justification::centred);
                e.setInputRestrictions(6, allowed);
                Pixel::numberField(e, Pixel::displayFont(16.0f), pad);
                e.onReturnKey = [this, apply] { apply(); unfocusAllComponents(); };
                e.onFocusLost = apply;
                addAndMakeVisible(e);
            };
            field(tempoField, "0123456789.", juce::TextInputTarget::decimalKeyboard, [this] { h.setTempo(tempoField.getText().getDoubleValue()); refresh(true); });
            field(sigField, "0123456789/", juce::TextInputTarget::phoneNumberKeyboard, [this]
            {
                const auto t = juce::StringArray::fromTokens(sigField.getText(), "/", "");
                h.setSig(t[0].getIntValue(), t.size() > 1 ? t[1].getIntValue() : h.unit());
                refresh(true);
            });
            field(lenField, "0123456789", juce::TextInputTarget::numericKeyboard, [this] { h.setLength(lenField.getText().getIntValue()); refresh(true); });
            tempoMinus.onClick = [this] { h.setTempo(std::round(h.tempo()) - 1.0); refresh(true); };
            tempoPlus.onClick = [this] { h.setTempo(std::round(h.tempo()) + 1.0); refresh(true); };
            tapButton.onClick = [this] { h.tap(); refresh(true); };
            lenMinus.onClick = [this] { h.setLength(juce::jmax(1, h.length() - 4)); refresh(true); };
            lenPlus.onClick = [this] { h.setLength(h.length() + 4); refresh(true); };
            clickToggle.onClick = [this] { h.setClick(!h.click()); refresh(true); };
            for (auto* b : {&tempoMinus, &tempoPlus, &tapButton, &lenMinus, &lenPlus, &clickToggle})
                addAndMakeVisible(*b);
            for (auto s : {"4/4", "3/4", "6/8", "5/4"})
            {
                auto* b = sigChips.add(new juce::TextButton(s));
                b->onClick = [this, s]
                {
                    const auto t = juce::StringArray::fromTokens(s, "/", "");
                    h.setSig(t[0].getIntValue(), t[1].getIntValue());
                    refresh(true);
                };
                addAndMakeVisible(b);
            }
            for (int i = 0; i < 3; ++i)
            {
                auto* b = countChips.add(new juce::TextButton(i == 0 ? "OFF" : i == 1 ? "1 BAR" : "2 BARS"));
                b->onClick = [this, i] { h.setCountIn(i); refresh(true); };
                addAndMakeVisible(b);
            }
            setSize(700, 5 * (rowH + gap) + gap + 40);
            refresh(true);
            startTimer(400); // values can change behind us (the "recordings" question, the deck)
        }

        static void gold(juce::TextButton& b, bool on)
        {
            b.setColour(juce::TextButton::buttonColourId, on ? Theme::goldLight : Theme::wood);
            b.setColour(juce::TextButton::textColourOffId, on ? Theme::ink : Theme::textOnWood);
        }

        void refresh(bool force)
        {
            const double t = h.tempo();
            if (force || !tempoField.hasKeyboardFocus(true))
                tempoField.setText(juce::String(t, std::abs(t - std::round(t)) < 0.05 ? 0 : 1), juce::dontSendNotification);
            if (force || !sigField.hasKeyboardFocus(true))
                sigField.setText(juce::String(h.beats()) + "/" + juce::String(h.unit()), juce::dontSendNotification);
            if (force || !lenField.hasKeyboardFocus(true))
                lenField.setText(juce::String(h.length()), juce::dontSendNotification);
            const auto sig = juce::String(h.beats()) + "/" + juce::String(h.unit());
            for (auto* b : sigChips)
                gold(*b, b->getButtonText() == sig);
            for (int i = 0; i < countChips.size(); ++i)
                gold(*countChips[i], i == h.countIn());
            clickToggle.setButtonText(h.click() ? "CLICK ON" : "CLICK OFF");
            gold(clickToggle, h.click());
        }

        void timerCallback() override { refresh(false); }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::woodDark);
            g.setColour(Theme::goldPale);
            g.setFont(Pixel::uiFont(13.0f));
            for (auto& [y, text] : labels)
                g.drawText(text, 16, y, labelW - 8, rowH, juce::Justification::centredLeft, false);
            g.setColour(Theme::textOnWood.withAlpha(0.7f));
            g.setFont(Pixel::uiFont(11.0f, false));
            g.drawText("Songs with recordings ask once before the bars move under them.", 16, getHeight() - 32, getWidth() - 32, 20,
                       juce::Justification::centredLeft, true);
        }

        void resized() override
        {
            labels.clear();
            int y = gap;
            auto row = [&](const juce::String& label)
            {
                labels.push_back({y, label});
                auto r = juce::Rectangle<int>(16 + labelW, y, getWidth() - 32 - labelW, rowH);
                y += rowH + gap;
                return r;
            };
            auto place = [](juce::Rectangle<int>& r, juce::Component& c, int w) { c.setBounds(r.removeFromLeft(w)); r.removeFromLeft(8); };
            auto r = row("TEMPO (BPM)");
            place(r, tempoMinus, 56); place(r, tempoField, 110); place(r, tempoPlus, 56); place(r, tapButton, 96);
            r = row("TIME");
            for (auto* b : sigChips) place(r, *b, 72);
            place(r, sigField, 80);
            r = row("LENGTH (BARS)");
            place(r, lenMinus, 56); place(r, lenField, 110); place(r, lenPlus, 56);
            r = row("CLICK");
            place(r, clickToggle, 150);
            r = row("COUNT-IN");
            for (auto* b : countChips) place(r, *b, 100);
        }
    };
}

void MainComponent::showFeelSheet()
{
    juce::Component::SafePointer<MainComponent> sp(this);
    FeelPanel::Hooks h;
    h.tempo = [sp] { return sp ? sp->engine.getMusicalTime().tempoBpm : 120.0; };
    h.setTempo = [sp](double bpm)
    {
        if (!sp) return;
        sp->tempoEditor.setText(juce::String(juce::jlimit(20.0, 400.0, bpm), 1), juce::dontSendNotification);
        sp->applyMusicalTimeSettings();
    };
    h.tap = [sp] { if (sp) sp->tapTempoClicked(); };
    h.beats = [sp] { return sp ? sp->engine.getMusicalTime().beatsPerMeasure : 4; };
    h.unit = [sp] { return sp ? sp->engine.getMusicalTime().beatUnit : 4; };
    h.setSig = [sp](int beats, int unit)
    {
        if (!sp) return;
        sp->timeSigEditor.setText(juce::String(beats) + "/" + juce::String(unit), juce::dontSendNotification);
        sp->applyMusicalTimeSettings();
    };
    h.length = [sp] { return sp ? sp->engine.getMusicalTime().songLengthMeasures : 60; };
    h.setLength = [sp](int bars)
    {
        if (!sp) return;
        sp->lengthEditor.setText(juce::String(juce::jmax(1, bars)), juce::dontSendNotification);
        sp->applyMusicalTimeSettings();
    };
    h.click = [sp] { return sp && sp->clickButton.getToggleState(); };
    h.setClick = [sp](bool on)
    {
        if (!sp) return;
        sp->clickButton.setToggleState(on, juce::dontSendNotification);
        sp->clickToggled();
    };
    h.countIn = [sp] { return sp ? sp->countInCombo.getSelectedId() - 1 : 0; };
    h.setCountIn = [sp](int i) { if (sp) sp->countInCombo.setSelectedId(i + 1, juce::dontSendNotification); };
    showMobileSheet("Feel", std::make_unique<FeelPanel>(std::move(h)));
}

void MainComponent::showSongMenu()
{
    Library::Book book;
    if (!loadCurrentBook(book))
        return;
    const int current = currentSongIndex(book);
    juce::Component::SafePointer<MainComponent> sp(this);
    if (Pixel::touchUi)
    {
        auto panel = std::make_unique<SongListPanel>(book, current);
        panel->onPick = [sp](int i)
        {
            juce::MessageManager::callAsync([sp, i] { if (sp) { sp->closeMobileSheet(); sp->openSongOfCurrentBook(i); } });
        };
        showMobileSheet(book.title, std::move(panel));
        return;
    }
    buildSongMenu(book, current).showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&songTitleButton), [sp, current](int id)
    {
        if (sp == nullptr || id == 0) return;
        if (id == 1001) sp->switchSong(-1);
        else if (id == 1002) sp->switchSong(1);
        else if (id == 1003) sp->showLibrary();
        else if (id - 1 != current) sp->openSongOfCurrentBook(id - 1);
    });
}

void MainComponent::switchSong(int delta)
{
    Library::Book book;
    if (!loadCurrentBook(book))
        return;
    const int target = currentSongIndex(book) + delta;
    if (juce::isPositiveAndBelow(target, (int) book.songs.size()))
        openSongOfCurrentBook(target);
}

void MainComponent::openSongOfCurrentBook(int index)
{
    Library::Book book;
    if (!loadCurrentBook(book) || !juce::isPositiveAndBelow(index, (int) book.songs.size()))
        return;
    // Same as going back to the library: a take in progress stops (and is kept), and the song
    // saves itself (openLibrarySong saves a changed song before loading the next).
    if (engine.isRecording())
        stopClicked();
    if (engine.isPlaying())
        engine.stopPlayback();
    openLibrarySong(book, index);
}

void MainComponent::saveCurrentSong()
{
    if (currentSongFile == juce::File())
        return;
    currentSongFile.getParentDirectory().createDirectory();
    const bool ok = Project::save(engine, trackCounter, projectName, currentSongFile);
    if (ok)
    {
        markPersisted();
        // The book's "edited" date, and the song's tempo tag as it is now.
        Library::Book book;
        if (Library::loadBook(currentSongFile.getParentDirectory().getParentDirectory(), book))
        {
            const auto& mt = engine.getMusicalTime();
            for (int i = 0; i < (int) book.songs.size(); ++i)
                if (book.songProject(i) == currentSongFile)
                {
                    auto& s = book.songs[(size_t) i];
                    const bool same = std::abs(mt.tempoBpm - book.tempo) < 0.05 && mt.beatsPerMeasure == book.beatsPerMeasure && mt.beatUnit == book.beatUnit;
                    s.tempo = same ? 0.0 : mt.tempoBpm;
                    s.beatsPerMeasure = same ? 0 : mt.beatsPerMeasure;
                    s.beatUnit = same ? 0 : mt.beatUnit;
                }
            book.modified = juce::Time::getCurrentTime();
            Library::saveBook(book);
        }
    }
    setStatus(ok ? "Saved " + currentSongTitle : "Failed to save " + currentSongTitle);
    repaint();
}

void MainComponent::leaveSessionThen(std::function<void()> next)
{
    if (engine.isRecording())
        engine.stopRecording();
    if (!sessionIsDirty() || uiTestMode)
    {
        next();
        return;
    }
    if (currentSongFile != juce::File())
    {
        saveCurrentSong(); // songs in the library save themselves
        next();
        return;
    }

    // A loose session with unsaved work: keep it as a new single, or let it go.
    auto* alert = new juce::AlertWindow("Keep this session?",
                                        "It isn't in the library yet. Keep it as a new single on the shelf?",
                                        juce::MessageBoxIconType::NoIcon);
    alert->addButton("Keep as single", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Discard", 2);
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    alert->enterModalState(true, juce::ModalCallbackFunction::create(
        [sp = juce::Component::SafePointer<MainComponent>(this), alert, next](int result)
        {
            std::unique_ptr<juce::AlertWindow> owned(alert);
            if (sp == nullptr || result == 0)
                return;
            if (result == 1)
            {
                const auto& mt = sp->engine.getMusicalTime();
                const auto title = sp->projectName.isNotEmpty() ? sp->projectName : juce::String("Untitled");
                auto book = Library::create(sp->libraryRoot, title, Library::Kind::single, 1, 0,
                                            mt.tempoBpm, mt.beatsPerMeasure, mt.beatUnit);
                sp->currentSongFile = book.songProject(0);
                sp->currentSongTitle = book.songs[0].title;
                sp->saveCurrentSong(); // audio stays where it was recorded; SEND packs it in
            }
            else
                sp->markPersisted(); // discarded: nothing to recover later
            next();
        }));
}

void MainComponent::releaseBookIfOpen(const juce::File& bookFolder)
{
    if (currentSongFile == juce::File() || !currentSongFile.isAChildOf(bookFolder))
        return;
    // Its audio is memory-mapped; Windows won't move or delete mapped files.
    if (sessionIsDirty())
        saveCurrentSong();
    engine.resetSession();
    engine.getMusicalTime() = MusicalTime{};
    trackCounter = 0;
    for (int i = 0; i < defaultTrackCount; ++i)
        engine.addTrack("Track " + juce::String(++trackCounter));
    currentSongFile = juce::File();
    currentSongTitle = {};
    projectName = "Untitled";
    recordingsFolder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("TapeDeck Recordings");
    projectNameLabel.setText(projectName.toUpperCase(), juce::dontSendNotification);
    undoStack.clear();
    redoStack.clear();
    rebuildTrackList();
    refreshMusicalTimeEditors();
    markPersisted();
    if (library != nullptr)
        library->setCanGoBack(false);
    updateTitleDisplay();
}

void MainComponent::openLibrarySong(const Library::Book& book, int songIndex)
{
    if (songIndex < 0 || songIndex >= (int) book.songs.size())
        return;
    const auto target = book.songProject(songIndex);
    if (target == currentSongFile)
    {
        hideLibrary();
        return;
    }
    if (currentSongFile != juce::File() && sessionIsDirty())
        saveCurrentSong();

    engine.resetSession();
    undoStack.clear();
    redoStack.clear();
    recordingsFolder = book.songAudio(songIndex);
    recordingsFolder.createDirectory();

    const auto& song = book.songs[(size_t) songIndex];
    bool loaded = false;
    if (target.existsAsFile())
        loaded = Project::load(engine, trackCounter, projectName, target) && engine.getNumTracks() > 0;
    if (!loaded)
    {
        auto& mt = engine.getMusicalTime();
        mt = MusicalTime{};
        mt.tempoBpm = book.songTempo(songIndex);
        mt.beatsPerMeasure = book.songBeats(songIndex);
        mt.beatUnit = book.songUnit(songIndex);
        trackCounter = 0;
        for (int i = 0; i < defaultTrackCount; ++i)
            engine.addTrack("Track " + juce::String(++trackCounter));
    }
    currentSongFile = target;
    currentSongTitle = song.title;
    tempoUnlocked = false;
    projectName = song.title;
    engine.applyPreferredInput(); // IN 1 on a Vocaster is a playback mix: use its mic
    rebuildTrackList();
    refreshMusicalTimeEditors();
    markPersisted();
    hideLibrary(); // (updates the title)
    setStatus("Opened " + song.title + " (" + book.title + ")");
    repaint();
}

void MainComponent::openLooseProject(const juce::File& file)
{
    engine.resetSession();
    currentSongFile = juce::File();
    currentSongTitle = {};
    recordingsFolder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("TapeDeck Recordings");
    loadProjectFile(file);
    hideLibrary(); // (updates the title)
}

juce::File MainComponent::exportsFolder() const
{
    return exportsFolderOverride != juce::File() ? exportsFolderOverride
                                                 : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("TapeDeck Exports");
}

juce::File MainComponent::importStartFolder()
{
   #if JUCE_ANDROID
    const juce::File downloads("/storage/emulated/0/Download");
   #else
    const auto downloads = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile("Downloads");
   #endif
    return downloads.isDirectory() ? downloads : juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
}

void MainComponent::sendBook(const Library::Book& book, int songIndex)
{
    if (currentSongFile != juce::File() && currentSongFile.isAChildOf(book.folder) && sessionIsDirty())
        saveCurrentSong();

    const auto exports = exportsFolder();
    auto name = book.title;
    if (songIndex >= 0 && songIndex < (int) book.songs.size())
        name += " - " + book.songs[(size_t) songIndex].title;
    const auto dest = exports.getChildFile(juce::File::createLegalFileName(name) + ".tdbook");
    // A second SEND of the same book replaces the first file - say so, so nothing is a surprise.
    const bool replacing = dest.existsAsFile();
    const auto replacedWhen = replacing ? dest.getLastModificationTime().formatted("%d %b %H:%M") : juce::String();
    setStatus("Packing " + name + "...");

    // Reload from disk so the pack has the latest titles.
    Library::Book fresh;
    if (!Library::loadBook(book.folder, fresh))
        fresh = book;
    const auto error = Library::pack(fresh, dest, songIndex);
    if (error.isNotEmpty())
    {
        setStatus("Send failed: " + error);
        return;
    }
    const auto mb = dest.getSize() / (1024.0 * 1024.0);
    setStatus((replacing ? "Replaced " + dest.getFileName() + " (the one from " + replacedWhen + ")" : "Packed " + dest.getFileName())
              + " - " + juce::String(mb, 1) + " MB");
    if (uiTestMode && exportsFolderOverride != juce::File())
    {
        std::cout << "SEND_OK " << dest.getFullPathName() << " replaced=" << (int) replacing << std::endl;
        return; // tests: no share sheet / Explorer window
    }
   #if JUCE_ANDROID || JUCE_IOS
    shareBox = juce::ContentSharer::shareFilesScoped({juce::URL(dest)}, [](bool, const juce::String&) {}, this);
   #else
    dest.revealToUser();
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, "Ready to send",
        dest.getFileName() + " (" + juce::String(mb, 1) + " MB) is in " + exports.getFullPathName() + ".\n"
        + (replacing ? "It replaced the copy you sent on " + replacedWhen + ".\n" : juce::String()) + "\n"
        "Copy it to your phone (USB, Quick Share, Drive...) and open it with IMPORT in TapeDeck's library.");
   #endif
}

void MainComponent::importPackClicked()
{
   #if JUCE_ANDROID
    // Android's picker filters by MIME type: .tdbook files arrive as octet-stream (or zip), so this
    // hides photos and audio without hiding the book.
    juce::FileChooser::registerCustomMimeTypeForFileExtension("application/octet-stream", "tdbook");
    juce::FileChooser::registerCustomMimeTypeForFileExtension("application/zip", "tdbook");
   #endif
    chooser = std::make_unique<juce::FileChooser>("Import a TapeDeck book", importStartFolder(), "*.tdbook");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [sp = juce::Component::SafePointer<MainComponent>(this)](const juce::FileChooser& fc)
    {
        if (sp == nullptr)
            return;
        const auto url = fc.getURLResult();
        if (url.isEmpty())
            return;
        sp->importFromUrl(url);
    });
}

void MainComponent::importPackFile(const juce::File& packFile)
{
    importPackFileWith(packFile, 0);
}

namespace
{
    /** In the "Update <book>?" prompt: one KEEP MINE tick per song that's newer on this shelf. */
    struct KeepChoices : public juce::Component
    {
        juce::OwnedArray<juce::ToggleButton> ticks;
        juce::StringArray ids;
        KeepChoices(const juce::StringArray& songIds, const juce::StringArray& titles) : ids(songIds)
        {
            for (auto& t : titles)
            {
                auto* b = ticks.add(new juce::ToggleButton("Keep mine: " + t));
                b->setToggleState(true, juce::dontSendNotification); // the newer copy wins unless you say otherwise
                b->setColour(juce::ToggleButton::textColourId, Theme::ink);
                b->setColour(juce::ToggleButton::tickColourId, Theme::ink);
                addAndMakeVisible(b);
            }
            setSize(420, rowH() * ticks.size() + 4);
        }
        static int rowH() { return Pixel::touchUi ? 48 : 28; }
        void resized() override
        {
            int y = 2;
            for (auto* b : ticks) { b->setBounds(0, y, getWidth(), rowH() - 4); y += rowH(); }
        }
        juce::StringArray kept() const
        {
            juce::StringArray out;
            for (int i = 0; i < ticks.size(); ++i)
                if (ticks[i]->getToggleState())
                    out.add(ids[i]);
            return out;
        }
    };
}

void MainComponent::importPackFileWith(const juce::File& packFile, int keepPolicy)
{
    showLibrary();
    auto info = Library::inspect(packFile, libraryRoot);
    if (!info.valid)
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, "Can't import", info.error);
        return;
    }

    auto doImport = [sp = juce::Component::SafePointer<MainComponent>(this), packFile, info](juce::StringArray keep)
    {
        if (sp == nullptr)
            return;
        if (info.existingFolder.isDirectory())
            sp->releaseBookIfOpen(info.existingFolder);
        juce::File placed;
        const auto error = Library::importPack(packFile, sp->libraryRoot, &placed, keep);
        if (error.isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::NoIcon, "Import failed", error);
            return;
        }
        if (sp->library != nullptr)
            sp->library->reload(info.book.id);
        sp->setStatus((info.existingFolder.isDirectory() ? "Updated " : "Added ") + info.book.title
                      + (keep.isEmpty() ? juce::String() : " - kept your " + juce::String(keep.size()) + (keep.size() == 1 ? " newer song" : " newer songs")));
        if (sp->uiTestMode)
            std::cout << "IMPORT_OK " << info.book.title << " kept=" << keep.size() << std::endl;
    };

    if (!info.existingFolder.isDirectory())
    {
        doImport({});
        return;
    }
    if (keepPolicy != 0)
    {
        doImport(keepPolicy == 1 ? info.newerSongIds : juce::StringArray());
        return;
    }

    auto message = "\"" + info.book.title + "\" is already on your shelf.\n\nThe " + juce::String((int) info.book.songs.size())
                 + (info.book.songs.size() == 1 ? " song" : " songs") + " in the file replace the same songs here; other songs are kept. "
                 "A backup of the book is made first.";
    std::shared_ptr<KeepChoices> choices;
    if (info.newerHere > 0)
    {
        message += "\n\n" + juce::String(info.newerHere) + (info.newerHere == 1 ? " song here was" : " songs here were")
                 + " changed more recently than the file. Ticked = keep the copy here; untick to take the file's.";
        choices = std::make_shared<KeepChoices>(info.newerSongIds, info.newerSongTitles);
    }
    auto* alert = new juce::AlertWindow("Update " + info.book.title + "?", message, juce::MessageBoxIconType::NoIcon);
    if (choices != nullptr)
        alert->addCustomComponent(choices.get());
    alert->addButton("Update", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    if (uiTestMode) // tests: inside the (off-screen) window, never a dialog on the desktop
    {
        addAndMakeVisible(alert);
        alert->setCentrePosition(getLocalBounds().getCentre());
    }
    alert->enterModalState(!uiTestMode, juce::ModalCallbackFunction::create([alert, doImport, choices](int result)
    {
        std::unique_ptr<juce::AlertWindow> owned(alert);
        const auto keep = choices != nullptr ? choices->kept() : juce::StringArray();
        if (choices != nullptr)
            owned->removeCustomComponent(0);
        if (result == 1)
            doImport(keep);
    }));
}

juce::StringArray MainComponent::getMenuBarNames()
{
    return {"File", "Edit", "Track", "View", "Help"};
}

juce::PopupMenu MainComponent::getMenuForIndex(int topLevelMenuIndex, const juce::String&)
{
    juce::PopupMenu menu;

    if (topLevelMenuIndex == 0)
    {
        menu.addItem(6, "Library   (Ctrl+L)");
        if (currentSongFile != juce::File())
        {
            Library::Book book;
            const bool ok = loadCurrentBook(book);
            const int i = ok ? currentSongIndex(book) : -1;
            if (Pixel::touchUi)
                menu.addItem(16, "Songs in this book...", ok);
            menu.addItem(14, "Previous Song   (Ctrl+PgUp)", i > 0);
            menu.addItem(15, "Next Song   (Ctrl+PgDn)", i >= 0 && i + 1 < (int) book.songs.size());
        }
        menu.addItem(1, "New Book...   (Ctrl+N)");
        menu.addItem(2, currentSongFile != juce::File() ? "Save Song   (Ctrl+S)" : "Save Project...   (Ctrl+S)");
       #if !(JUCE_ANDROID || JUCE_IOS)
        menu.addItem(3, "Open Project File...   (Ctrl+O)");
       #endif
        menu.addItem(7, "Import Book (.tdbook)...");
        menu.addItem(17, "Send Book...", currentSongFile != juce::File());
        menu.addSeparator();
        menu.addItem(4, "Export Mixdown...   (Ctrl+E)");
       #if !(JUCE_ANDROID || JUCE_IOS)
        juce::PopupMenu other;
        other.addItem(8, "Ableton Live Set (.als)...");
        other.addItem(9, "Logic / Pro Tools / any DAW (stems)...");
        other.addItem(10, "Bitwig / Studio One / Cubase (.dawproject)...");
        menu.addSubMenu("Export to Another DAW", other);
       #endif
        menu.addSeparator();
        menu.addItem(5, "Settings...");
    }
    else if (topLevelMenuIndex == 1)
    {
        menu.addItem(20, "Undo   (Ctrl+Z)", !undoStack.empty());

        menu.addItem(21, "Redo   (Ctrl+Shift+Z)", !redoStack.empty());
        menu.addSeparator();
        menu.addItem(22, "Copy   (Ctrl+C)");
        menu.addItem(11, "Paste at playhead   (Ctrl+V)", hasClipboard);
        menu.addItem(24, "Delete clip / take   (Del)", timeline.getSelectedClipIndex() >= 0);
        menu.addSeparator();
        menu.addItem(12, "Loop Fill to End", hasClipboard);
        menu.addItem(13, "Loop Fill - vary takes", hasClipboard);
    }
    else if (topLevelMenuIndex == 2)
    {
        menu.addItem(30, "Add Track");
        juce::PopupMenu del;
        for (int i = 0; i < engine.getNumTracks(); ++i)
            del.addItem(100 + i, engine.getTrack(i)->getName());
        menu.addSubMenu("Delete Track", del, engine.getNumTracks() > 0);
    }
    else if (topLevelMenuIndex == 3)
    {
        menu.addItem(40, "Mixer   (Tab)", true, mixerOpen);
       #if !(JUCE_ANDROID || JUCE_IOS)
        menu.addItem(43, "Lyrics from InkWell   (Ctrl+Shift+L)", true, lyricsSheet != nullptr);
       #endif
        menu.addSeparator();
        menu.addItem(41, "Zoom In   (Ctrl+=)");
        menu.addItem(42, "Zoom Out   (Ctrl+-)");
    }
    else if (topLevelMenuIndex == 4)
    {
        menu.addItem(50, "About TapeDeck / Licences");
    }

    return menu;
}

void MainComponent::menuItemSelected(int menuItemID, int)
{
    if (menuItemID >= 100 && menuItemID < 100 + engine.getNumTracks())
    {
        deleteTrackClicked(menuItemID - 100);
        return;
    }

    switch (menuItemID)
    {
        case 1: showLibrary(); if (library != nullptr) library->startNewBook(); break;
        case 17: { Library::Book book; if (loadCurrentBook(book)) sendBook(book, -1); break; }
        case 6: showLibrary(); break;
        case 14: switchSong(-1); break;
        case 15: switchSong(1); break;
        case 16: showSongMenu(); break;
        case 7: importPackClicked(); break;
        case 2: saveClicked(); break;
        case 3: loadClicked(); break;
        case 4: exportClicked(); break;
        case 8: otherDawExportClicked(OtherDaw::ableton); break;
        case 9: otherDawExportClicked(OtherDaw::stems); break;
        case 10: otherDawExportClicked(OtherDaw::dawProject); break;
        case 5: settingsClicked(); break;
        case 11: pasteSelection(); break;
        case 12: loopFillOntoTrack(timeline.getSelectedTrackRow() >= 0 ? timeline.getSelectedTrackRow() : clipboardTrackIndex); break;
        case 13: loopFillOntoTrack(timeline.getSelectedTrackRow() >= 0 ? timeline.getSelectedTrackRow() : clipboardTrackIndex, true); break;
        case 20: undo(); break;
        case 22: copySelection(); break;
        case 24: deleteSelection(); break;
        case 21: redo(); break;
        case 30: addTrackClicked(); break;
        case 40: setMixerOpen(!mixerOpen); break;
        case 43: setLyricsOpen(lyricsSheet == nullptr); break;
        case 41: timeline.zoomIn(); break;
        case 42: timeline.zoomOut(); break;
        case 50: aboutClicked(); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------------------------
// Wi-Fi sync (SyncController.h)

void MainComponent::startSync()
{
    sync.reset();
    if (uiTestMode)
    {
        // Tests and screenshots: never the real pair files or the network.
        if (!syncStateOverridden)
            syncOptions.stateDir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("TapeDeck UI test").getChildFile("sync-state");
        syncOptions.bind = "127.0.0.1";
        syncOptions.port = syncTestPort;
        syncOptions.discoveryPort = Pixel::touchUi ? 47899 : -1;   // (a phone screenshot run asks nobody)
        syncOptions.discoveryBind = "127.0.0.1";
        syncOptions.discoveryTargets = { "127.0.0.1" };
    }
    juce::Component::SafePointer<MainComponent> sp(this);
    auto* eng = &engine;
    const bool* fakeBusy = &syncFakeBusy;
    SyncController::Hooks h;
    h.transportBusy = [eng, fakeBusy] { return *fakeBusy || eng->isRecording() || eng->isPlaying(); };   // any thread (atomics)
    h.openSongFile = [sp] { return sp != nullptr ? sp->currentSongFile : juce::File(); };
    h.openSongDirty = [sp] { return sp != nullptr && sp->currentSongFile != juce::File() && sp->sessionIsDirty(); };
    h.saveOpenSong = [sp] { if (sp != nullptr) sp->saveCurrentSong(); };
    h.releaseOpenSong = [sp]
    {
        if (sp == nullptr || sp->currentSongFile == juce::File()) return;
        const bool libraryShown = sp->library != nullptr && sp->library->isVisible();
        sp->releaseBookIfOpen(sp->currentSongFile.getParentDirectory().getParentDirectory());
        if (libraryShown) sp->library->setVisible(true);
    };
    h.reopenSong = [sp](const juce::File& f) { if (sp != nullptr) sp->reopenSongFile(f); };
    h.applyIncoming = [sp](const juce::StringArray& changed) { if (sp != nullptr) sp->syncApplied(changed); };
    h.flash = [sp](const juce::String& t, int ms) { if (sp != nullptr) sp->flash(t, ms); };
    h.showPage = [sp](const juce::String& title, std::unique_ptr<juce::Component> c, std::function<void()> onClose)
    {
        if (sp == nullptr) return;
        sp->showMobileSheet(title, std::move(c));
        sp->mobileSheet->onClose = [sp, onClose]
        {
            juce::MessageManager::callAsync([sp, onClose] { if (sp != nullptr && onClose) onClose(); });
        };
    };
    h.closePage = [sp] { if (sp != nullptr) sp->retireMobileSheet(); };
    h.getKeepOn = [sp]
    {
        if (sp == nullptr) return true;
        if (sp->uiTestMode) return sp->syncKeepOnTest;
        auto* s = sp->appProperties.getUserSettings();
        return s == nullptr || s->getBoolValue("syncKeepOn", true);
    };
    h.setKeepOn = [sp](bool on)
    {
        if (sp == nullptr) return;
        if (sp->uiTestMode) { sp->syncKeepOnTest = on; return; }
        if (auto* s = sp->appProperties.getUserSettings())
        {
            s->setValue("syncKeepOn", on);
            s->saveIfNeeded();
        }
    };
    h.showBook = [sp](const juce::String& folder)
    {
        if (sp == nullptr) return;
        sp->showLibrary();
        if (sp->library != nullptr) sp->library->selectBookFolder(folder);
    };
    h.allFilesMissing = [] { return AllFiles::applies() && !AllFiles::granted(); };
    h.storageProblem = [sp]() -> juce::String
    {
        if (sp == nullptr || !AllFiles::applies() || AllFiles::granted()) return {};
        const auto bad = AllFiles::firstUnwritable(sp->libraryRoot);
        return bad == juce::File() ? juce::String() : bad.getRelativePathFrom(sp->libraryRoot).replaceCharacter('\\', '/');
    };
    h.openAllFilesSettings = [sp] { if (sp != nullptr) sp->openAllFilesSettings(); };
    sync = std::make_unique<SyncController>(Pixel::touchUi ? SyncController::Role::client : SyncController::Role::host,
                                            libraryRoot, std::move(h), syncOptions);
    configureLibrarySync();
}

void MainComponent::configureLibrarySync()
{
    if (library == nullptr || sync == nullptr)
        return;
    juce::Component::SafePointer<MainComponent> sp(this);
    if (sync->isPhone())
    {
        library->onSync = [sp] { if (sp != nullptr && sp->sync != nullptr) sp->sync->syncTap(); };
        library->syncEnabled = [sp] { return sp != nullptr && sp->sync != nullptr && sp->sync->canSync(); };
    }
    library->syncText = [sp] { return sp != nullptr && sp->sync != nullptr ? sp->sync->footerText() : juce::String(); };
    library->conflictWords = [sp](const Sync::Conflicts::Group& g)
    {
        return sp != nullptr && sp->sync != nullptr ? sp->sync->conflictWords(g) : Sync::Conflicts::Words{};
    };
    library->onResolveConflict = [sp](const Library::Book& b, int song, bool useTheirs)
    {
        if (sp == nullptr || sp->sync == nullptr) return;
        const auto folder = b.songFolder(song);
        const auto bookId = b.id;
        sp->sync->resolve(folder, useTheirs);
        if (sp->library != nullptr) sp->library->reload(bookId);
    };
    library->syncChanged();
}

void MainComponent::syncApplied(const juce::StringArray& changedPaths)
{
    // --ui-sync-log: one line per sync (integration runs read it)
    const juce::ScopeGuard log { [this, changedPaths]
    {
        if (syncLogFile != juce::File())
            syncLogFile.appendText("changed=" + juce::String(changedPaths.size()) + " reloads=" + juce::String(syncReloadCount)
                                   + " song=" + currentSongFile.getFileName() + " dirty=" + juce::String((int) sessionIsDirty())
                                   + " name=" + projectName + "\n");
    } };
    if (library != nullptr)
        library->reload();
    if (currentSongFile == juce::File() || !currentSongFile.isAChildOf(libraryRoot))
        return;
    // The open song: reload it if any of its files changed (it was saved before the sync, so
    // there's nothing unsaved to lose; a version that landed over unsaved edits is a conflict copy).
    const auto rel = currentSongFile.getRelativePathFrom(libraryRoot).replaceCharacter('\\', '/');
    const auto dir = rel.upToLastOccurrenceOf("/", true, false);
    bool touched = false;
    for (auto& p : changedPaths)
        if (p == rel || (p.startsWith(dir) && !p.contains(" (conflict ")))
            touched = true;
    if (!touched)
        return;
    if (!currentSongFile.existsAsFile())
    {
        const auto title = currentSongTitle;
        const bool libraryShown = library != nullptr && library->isVisible();
        releaseBookIfOpen(currentSongFile.getParentDirectory().getParentDirectory());
        if (libraryShown) library->setVisible(true);
        flash("\"" + title + "\" was deleted on the other side. It's kept in .backups/sync-deleted in the library folder.", 6000);
        return;
    }
    if (sessionIsDirty())
        saveCurrentSong();
    const auto title = currentSongTitle;
    reopenSongFile(currentSongFile);
    setStatus("Reloaded " + title + ": it changed on the other side");
}

void MainComponent::reopenSongFile(const juce::File& songFile)
{
    Library::Book book;
    if (!Library::loadBook(songFile.getParentDirectory().getParentDirectory(), book))
        return;
    for (int i = 0; i < (int) book.songs.size(); ++i)
        if (book.songProject(i) == songFile)
        {
            const bool libraryShown = library != nullptr && library->isVisible();
            if (currentSongFile == songFile)
            {
                // load it fresh from disk (openLibrarySong skips the song that's already open)
                currentSongFile = juce::File();
                markPersisted();
            }
            openLibrarySong(book, i);
            ++syncReloadCount;
            if (libraryShown && library != nullptr)
            {
                library->setCanGoBack(true, currentSongTitle);
                library->setVisible(true);
                library->toFront(false);
                if (mobileSheet != nullptr) mobileSheet->toFront(false);
                if (toast != nullptr && toast->isVisible()) toast->toFront(false);
            }
            return;
        }
}
