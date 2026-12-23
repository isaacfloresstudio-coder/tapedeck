#include "SettingsPanel.h"
#include "PixelUI.h"
#if TAPEDECK_ASIO_LOGO
 #include "AsioData.h"
#endif

SettingsPanel::SettingsPanel(AudioEngine& engineToUse, Hooks hooksToUse)
    : engine(engineToUse), hooks(std::move(hooksToUse)),
      deviceSelector(engine.getDeviceManager(), 0, 32, 0, 2, false, false, false, false) // interfaces: all inputs (a Vocaster's mic is channel 5)
{
    if (Pixel::touchUi)
        deviceSelector.setItemHeight(44);
    addAndMakeVisible(deviceSelector);

    // ---- RECORDING
    offsetEditor.setInputRestrictions(6, "-0123456789.");
    offsetEditor.setJustification(juce::Justification::centred);
    offsetEditor.setText(juce::String(engine.getRecordingOffsetMs(), 1), juce::dontSendNotification);
    Pixel::numberField(offsetEditor, Pixel::displayFont(8.0f), juce::TextInputTarget::phoneNumberKeyboard); // needs "-" too
    offsetEditor.setTooltip("Added to the driver-reported latency. Raise it if takes land late, lower (negative) if early.");
    auto applyOffset = [this]
    {
        engine.setRecordingOffsetMs(offsetEditor.getText().getDoubleValue());
        offsetEditor.setText(juce::String(engine.getRecordingOffsetMs(), 1), juce::dontSendNotification);
        refreshLatencyInfo();
        repaint();
    };
    offsetEditor.onReturnKey = applyOffset;
    offsetEditor.onFocusLost = applyOffset;
    addAndMakeVisible(offsetEditor);

    for (auto text : {"OFF", "1 BAR", "2 BARS"})
    {
        auto* b = countInChips.add(new juce::TextButton(text));
        const int index = countInChips.size() - 1;
        b->onClick = [this, index] { if (hooks.setCountIn) hooks.setCountIn(index); updateCountInChips(); };
        addAndMakeVisible(b);
    }
    updateCountInChips();

    monitorToggle.setClickingTogglesState(true);
    monitorToggle.onClick = [this]
    {
        if (hooks.setMonitoring) hooks.setMonitoring(monitorToggle.getToggleState());
        updateToggle(monitorToggle, monitorToggle.getToggleState());
    };
    monitorToggle.setTooltip("Hear armed tracks' inputs through TapeDeck (I) - use headphones");
    addAndMakeVisible(monitorToggle);

    Pixel::makeValueBar(clickSlider, "CLICK VOLUME", false, false, 0.0, 1.0, 0.01, 0.6, Pixel::percentText);
    clickSlider.setValue(engine.getClickLevel(), juce::dontSendNotification);
    clickSlider.onValueChange = [this] { engine.setClickLevel((float) clickSlider.getValue()); };
    if (Pixel::touchUi)
        clickSlider.getProperties().set("large", true);
    addAndMakeVisible(clickSlider);

    // ---- LIBRARY
    changeLibraryButton.onClick = [this] { if (hooks.changeLibrary) hooks.changeLibrary(); };
    openFolderButton.onClick = [this] { if (hooks.openLibraryFolder) hooks.openLibraryFolder(); };
    addChildComponent(changeLibraryButton);
    addChildComponent(openFolderButton);
    changeLibraryButton.setVisible((bool) hooks.changeLibrary);
    openFolderButton.setVisible((bool) hooks.openLibraryFolder);

    associationToggle.setClickingTogglesState(true);
    associationToggle.onClick = [this]
    {
        if (hooks.setAssociation) hooks.setAssociation(associationToggle.getToggleState());
        updateToggle(associationToggle, hooks.getAssociation ? hooks.getAssociation() : associationToggle.getToggleState());
    };
    associationToggle.setTooltip("Double-click a .tdbook (from your phone, Quick Share, mail...) to import it. Only for your Windows account.");
    addChildComponent(associationToggle);
    associationToggle.setVisible((bool) hooks.getAssociation);

    allFilesAllowButton.setComponentID("SettingsAllFilesAllow");
    allFilesAllowButton.setColour(juce::TextButton::buttonColourId, Theme::goldLight);
    allFilesAllowButton.setColour(juce::TextButton::textColourOffId, Theme::ink);
    allFilesAllowButton.setTooltip("Opens Android's All files access page for TapeDeck");
    allFilesAllowButton.onClick = [this] { if (hooks.allowAllFiles) hooks.allowAllFiles(); };
    addChildComponent(allFilesAllowButton);

    // ---- UPDATES
    updatesToggle.setClickingTogglesState(true);
    updatesToggle.onClick = [this]
    {
        if (hooks.setUpdateChecks) hooks.setUpdateChecks(updatesToggle.getToggleState());
        updateToggle(updatesToggle, updatesToggle.getToggleState());
    };
    checkNowButton.onClick = [this] { if (hooks.checkUpdatesNow) hooks.checkUpdatesNow(); };
    addChildComponent(updatesToggle);
    addChildComponent(checkNowButton);
    updatesToggle.setVisible((bool) hooks.getUpdateChecks);
    checkNowButton.setVisible((bool) hooks.getUpdateChecks);

    // ---- SYNC
    if (hooks.makeSyncSection)
        if ((syncSection = hooks.makeSyncSection()) != nullptr)
            addAndMakeVisible(*syncSection);

    // ---- ADVANCED (folded)
    advancedButton.onClick = [this] { setAdvancedOpen(!advancedOpen); };
    addAndMakeVisible(advancedButton);

    ticksEditor.setInputRestrictions(2, "0123456789");
    ticksEditor.setJustification(juce::Justification::centred);
    ticksEditor.setText(juce::String(engine.getMusicalTime().ticksPerBeat), juce::dontSendNotification);
    Pixel::numberField(ticksEditor, Pixel::displayFont(8.0f), juce::TextInputTarget::numericKeyboard);
    auto applyTicks = [this] { engine.getMusicalTime().ticksPerBeat = juce::jlimit(1, 96, ticksEditor.getText().getIntValue()); };
    ticksEditor.onReturnKey = applyTicks;
    ticksEditor.onFocusLost = applyTicks;
    ticksEditor.setTooltip("How finely the counter's last number splits a beat (display only)");
    addChildComponent(ticksEditor);

    Pixel::makeValueBar(roomSizeSlider, "ROOM SIZE", false, false, 0.0, 1.0, 0.01, engine.getGlobalReverbRoomSize(), Pixel::percentText);
    roomSizeSlider.setValue(engine.getGlobalReverbRoomSize(), juce::dontSendNotification);
    roomSizeSlider.onValueChange = [this] { engine.setGlobalReverbRoomSize((float) roomSizeSlider.getValue()); };
    Pixel::makeValueBar(dampingSlider, "DAMPING", false, false, 0.0, 1.0, 0.01, engine.getGlobalReverbDamping(), Pixel::percentText);
    dampingSlider.setValue(engine.getGlobalReverbDamping(), juce::dontSendNotification);
    dampingSlider.onValueChange = [this] { engine.setGlobalReverbDamping((float) dampingSlider.getValue()); };
    for (auto* s : {&roomSizeSlider, &dampingSlider})
    {
        if (Pixel::touchUi)
            s->getProperties().set("large", true);
        addChildComponent(*s);
    }

    // ---- ASIO
   #if TAPEDECK_ASIO_LOGO
    asioLogo.setImage(juce::ImageCache::getFromMemory(AsioData::asio_logo_png, AsioData::asio_logo_pngSize),
                      juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yMid | juce::RectanglePlacement::onlyReduceInSize);
    hasAsioLogo = true;
   #endif
    asioLogo.setInterceptsMouseClicks(false, false);
    addChildComponent(asioLogo);
    asioNotice.setColour(juce::Label::textColourId, Theme::goldPale);
    asioNotice.setFont(Pixel::uiFont(11.0f, false));
    asioNotice.setMinimumHorizontalScale(1.0f);
    addChildComponent(asioNotice);

    engine.getDeviceManager().addChangeListener(this);
    refreshFromHooks();
    setAdvancedOpen(false);
    setSize(540, 600); // the height follows the content (resized)
    startTimer(700);
}

void SettingsPanel::timerCallback()
{
    if (hooks.getMonitoring && hooks.getMonitoring() != monitorToggle.getToggleState())
        updateToggle(monitorToggle, hooks.getMonitoring());
    updateCountInChips();
    if (hooks.getLibraryText && hooks.getLibraryText() != shownLibraryText)
        resized();
    else if (hooks.getAllFilesAccess && hooks.getAllFilesAccess() != shownAllFiles)
        resized(); // (turned on in Android's settings page while this was open)
}

SettingsPanel::~SettingsPanel()
{
    engine.getDeviceManager().removeChangeListener(this);
}

int SettingsPanel::rowHeight() const { return Pixel::touchUi ? 44 : 28; }

void SettingsPanel::updateToggle(juce::TextButton& b, bool on)
{
    b.setToggleState(on, juce::dontSendNotification);
    b.setButtonText(on ? "ON" : "OFF");
    b.setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
    b.setColour(juce::TextButton::textColourOnId, Theme::ink);
}

void SettingsPanel::updateCountInChips()
{
    const int current = hooks.getCountIn ? hooks.getCountIn() : 0;
    for (int i = 0; i < countInChips.size(); ++i)
    {
        countInChips[i]->setColour(juce::TextButton::buttonColourId, i == current ? Theme::goldLight : Theme::wood);
        countInChips[i]->setColour(juce::TextButton::textColourOffId, i == current ? Theme::ink : Theme::textOnWood);
    }
}

void SettingsPanel::refreshFromHooks()
{
    updateToggle(monitorToggle, hooks.getMonitoring && hooks.getMonitoring());
    updateToggle(associationToggle, hooks.getAssociation && hooks.getAssociation());
    updateToggle(updatesToggle, hooks.getUpdateChecks && hooks.getUpdateChecks());
    updateCountInChips();
    refreshLatencyInfo();
    repaint();
}

void SettingsPanel::setAdvancedOpen(bool open)
{
    advancedOpen = open;
    advancedButton.setButtonText(open ? "ADVANCED  -" : "ADVANCED  +");
    advancedButton.setTooltip(open ? "Hide the advanced settings" : "Ticks per beat and the reverb's room (rarely needed)");
    for (auto* c : std::initializer_list<juce::Component*>{&ticksEditor, &roomSizeSlider, &dampingSlider})
        c->setVisible(open);
    resized();
}

void SettingsPanel::refreshLatencyInfo()
{
    latencyText = "Driver reports " + juce::String(engine.getReportedRoundTripLatencySeconds() * 1000.0, 1)
                + " ms round trip; takes are shifted earlier by " + juce::String(engine.getRecordingLatencySeconds() * 1000.0, 1) + " ms.";
    const bool asio = hasAsioLogo && engine.getDeviceManager().getCurrentAudioDeviceType() == "ASIO";
    asioLogo.setVisible(asio);
    asioNotice.setVisible(asio);
}

void SettingsPanel::childBoundsChanged(juce::Component* child)
{
    // The device picker resizes itself when the driver / device changes: lay out again.
    if ((child == &deviceSelector || (syncSection != nullptr && child == syncSection.get())) && !laying)
        resized();
}

void SettingsPanel::resized()
{
    if (laying)
        return;
    const juce::ScopedValueSetter<bool> guard(laying, true);
    texts.clear();
    const int pad = 16, rowH = rowHeight(), gap = Pixel::touchUi ? 10 : 8;
    const int width = getWidth(), inner = width - 2 * pad;
    const int labelW = juce::jmin(190, inner / 2);
    int y = 10;

    auto header = [&](const juce::String& s)
    {
        y += 6;
        texts.push_back({{pad, y, inner, 22}, s, 0});
        y += 22 + gap;
    };
    auto row = [&](const juce::String& label, int lw = -1)
    {
        lw = lw < 0 ? labelW : lw;
        texts.push_back({{pad, y, lw, rowH}, label, 1});
        auto r = juce::Rectangle<int>(pad + lw, y, inner - lw, rowH);
        y += rowH + gap;
        return r;
    };
    auto note = [&](const juce::String& s, int lines = 1)
    {
        const int h = lines * 15;
        texts.push_back({{pad, y - gap + 2, inner, h}, s, 2});
        y += h;
    };

    // AUDIO
    header("AUDIO");
    deviceSelector.setBounds(0, y, width, juce::jmax(deviceSelector.getHeight(), 120));
    deviceSelector.resized(); // it sets its own height from its content
    deviceSelector.setBounds(0, y, width, deviceSelector.getHeight());
    y = deviceSelector.getBottom() + 4;
    if (asioLogo.isVisible())
    {
        // Steinberg's logo + trademark line, right next to the ASIO choice.
        asioLogo.setBounds(pad, y, 110, 44);
        asioNotice.setBounds(pad + 118, y, inner - 118, 44);
        y += 44 + gap;
    }

    // RECORDING
    header("RECORDING");
    {
        auto r = row("LATENCY OFFSET (MS)");
        offsetEditor.setBounds(r.removeFromLeft(90).withSizeKeepingCentre(90, juce::jmin(rowH, 28 + (Pixel::touchUi ? 16 : 0))));
        note(latencyText, 2);
        y += gap;
    }
    {
        auto r = row("COUNT-IN");
        const int w = juce::jmin(96, (r.getWidth() - 12) / 3);
        for (auto* b : countInChips)
        {
            b->setBounds(r.removeFromLeft(w));
            r.removeFromLeft(6);
        }
    }
    {
        auto r = row("MONITOR INPUTS (I)");
        monitorToggle.setBounds(r.removeFromLeft(90));
        note("Use headphones. If your interface already plays the mic (direct monitoring), leave this off.", 2);
        y += gap;
    }
    clickSlider.setBounds(pad, y, inner, Pixel::touchUi ? 44 : 28);
    y += clickSlider.getHeight() + gap;

    // LIBRARY
    header("LIBRARY");
    {
        texts.push_back({{pad, y, 90, rowH}, "SAVED IN", 1});
        shownLibraryText = hooks.getLibraryText ? hooks.getLibraryText() : juce::String();
        texts.push_back({{pad + 90, y, inner - 90, rowH}, shownLibraryText, 3});
        y += rowH + gap;
        if (changeLibraryButton.isVisible() || openFolderButton.isVisible())
        {
            auto r = juce::Rectangle<int>(pad + 90, y, inner - 90, rowH);
            if (openFolderButton.isVisible()) { openFolderButton.setBounds(r.removeFromLeft(128)); r.removeFromLeft(6); }
            if (changeLibraryButton.isVisible()) changeLibraryButton.setBounds(r.removeFromLeft(110));
            y += rowH + gap;
        }
        if (associationToggle.isVisible())
        {
            auto r = row("OPEN .TDBOOK FILES WITH TAPEDECK", inner - 96);
            associationToggle.setBounds(r.removeFromRight(90));
            note("Double-click a book from your phone to import it. Just for your Windows account.");
            y += gap;
        }
        if (hooks.getAllFilesAccess)
        {
            shownAllFiles = hooks.getAllFilesAccess();
            auto r = row("ALL FILES ACCESS");
            texts.push_back({r.removeFromLeft(60), shownAllFiles ? "ON" : "OFF", 3});
            allFilesAllowButton.setVisible(!shownAllFiles);
            if (!shownAllFiles)
            {
                allFilesAllowButton.setBounds(r.removeFromLeft(120));
                note("Lets TapeDeck open, save and sync every song in Documents/TapeDeck Library, including ones made before it was reinstalled.", 2);
                y += gap;
            }
        }
    }

    // SYNC WITH PHONE (it paints its own header and sets its own height)
    if (syncSection != nullptr)
    {
        syncSection->setBounds(0, y, width, juce::jmax(40, syncSection->getHeight()));
        syncSection->resized();
        y = syncSection->getBottom() + gap;
    }

    // UPDATES
    if (updatesToggle.isVisible())
    {
        header("UPDATES");
        auto r = row("CHECK WHEN TAPEDECK STARTS", inner - 212);
        checkNowButton.setBounds(r.removeFromRight(110));
        r.removeFromRight(6);
        updatesToggle.setBounds(r.removeFromRight(90));
        note("Asks GitHub for the latest version number. Nothing else is sent.");
        y += gap;
    }

    // ADVANCED
    y += 6;
    advancedButton.setBounds(pad, y, 170, rowH);
    y += rowH + gap;
    if (advancedOpen)
    {
        auto r = row("TICKS PER BEAT");
        ticksEditor.setBounds(r.removeFromLeft(70).withSizeKeepingCentre(70, juce::jmin(rowH, 28 + (Pixel::touchUi ? 16 : 0))));
        texts.push_back({{pad, y, inner, 18}, "REVERB (ALL TRACKS)", 1});
        y += 20;
        for (auto* s : {&roomSizeSlider, &dampingSlider})
        {
            s->setBounds(pad, y, inner, Pixel::touchUi ? 44 : 28);
            y += s->getHeight() + gap;
        }
    }

    y += 10;
    if (getHeight() != y)
        setSize(width, y);
    repaint();
}

void SettingsPanel::paint(juce::Graphics& g)
{
    g.fillAll(Theme::woodDark);
    for (const auto& t : texts)
    {
        if (t.kind == 0)
        {
            // Section header: gold pixel title over an ink rule.
            g.setColour(Theme::goldLight);
            g.setFont(Pixel::displayFont(8.0f));
            g.drawText(t.s, t.r.withTrimmedBottom(6), juce::Justification::bottomLeft, false);
            g.setColour(Theme::ink);
            g.fillRect(t.r.getX(), t.r.getBottom() - Pixel::line, t.r.getWidth(), Pixel::line);
            g.setColour(Theme::bevelLight(Theme::woodDark));
            g.fillRect(t.r.getX(), t.r.getBottom(), t.r.getWidth(), Pixel::line / 2);
        }
        else if (t.kind == 1)
        {
            g.setColour(Theme::goldPale);
            g.setFont(Pixel::uiFont(Pixel::touchUi ? 12.0f : 10.0f));
            g.drawText(t.s, t.r, juce::Justification::centredLeft, true);
        }
        else if (t.kind == 2)
        {
            g.setColour(Theme::textOnWood.withAlpha(0.7f));
            g.setFont(Pixel::uiFont(11.0f, false));
            g.drawFittedText(t.s, t.r, juce::Justification::topLeft, 2, 1.0f);
        }
        else
        {
            // A path: keep the end (the folder names matter more than the drive).
            auto text = t.s;
            const auto font = Pixel::uiFont(11.0f, false);
            while (text.length() > 8 && juce::GlyphArrangement::getStringWidthInt(font, text) > t.r.getWidth())
                text = "..." + text.substring(4);
            g.setColour(Theme::textOnWood);
            g.setFont(font);
            g.drawText(text, t.r, juce::Justification::centredLeft, false);
        }
    }
}
