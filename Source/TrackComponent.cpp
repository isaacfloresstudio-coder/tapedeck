#include "TrackComponent.h"
#include "PixelUI.h"
#include "InputChoices.h"

TrackComponent::TrackComponent(Track& trackToDisplay, int trackIndex, const AudioEngine& audioEngine) : track(trackToDisplay), index(trackIndex)
{
    nameLabel.setText(track.getName().toUpperCase(), juce::dontSendNotification);
    nameLabel.setFont(Pixel::uiFont(13.0f));
    nameLabel.setColour(juce::Label::textColourId, Theme::textOnWood);
    nameLabel.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(nameLabel);

    fxButton.setTooltip("EQ, compressor and reverb for this track");
    fxButton.onClick = [this]
    {
        if (onFx)
            onFx(fxButton);
    };
    addAndMakeVisible(fxButton);

    armButton.setClickingTogglesState(true);
    armButton.setColour(juce::TextButton::buttonOnColourId, Theme::rec);
    armButton.setColour(juce::TextButton::textColourOnId, Theme::recPale);
    armButton.setTooltip("Arm for recording");
    // Reflect the track's actual state - this component is destroyed and recreated by
    // rebuildTrackList() (Add/Delete Track, Undo/Redo, project load), which would otherwise
    // silently reset the button to "off" while the track stayed armed underneath.
    armButton.setToggleState(track.isArmed(), juce::dontSendNotification);
    armButton.onClick = [this] { track.setArmed(armButton.getToggleState()); repaint(); };
    addAndMakeVisible(armButton);

    muteButton.setClickingTogglesState(true);
    muteButton.setColour(juce::TextButton::buttonOnColourId, Theme::gold);
    muteButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
    muteButton.setTooltip("Mute");
    muteButton.setToggleState(track.isMuted(), juce::dontSendNotification);
    muteButton.onClick = [this] { track.setMuted(muteButton.getToggleState()); };
    addAndMakeVisible(muteButton);

    soloButton.setClickingTogglesState(true);
    soloButton.setColour(juce::TextButton::buttonOnColourId, Theme::meterOk);
    soloButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
    soloButton.setTooltip("Solo - while any track is soloed, only soloed tracks play");
    soloButton.setToggleState(track.isSoloed(), juce::dontSendNotification);
    soloButton.onClick = [this] { track.setSoloed(soloButton.getToggleState()); };
    addAndMakeVisible(soloButton);

    InputChoices::fill(inputCombo, audioEngine, track); // every device input, named on known interfaces
    inputCombo.onChange = [this] { InputChoices::apply(inputCombo, track); };
    addAndMakeVisible(inputCombo);
    // Touch: dragging on these edits them; dragging anywhere else on the header scrolls tracks.
    inputCombo.setViewportIgnoreDragFlag(true);
    volSlider.setViewportIgnoreDragFlag(true);
    panKnob.setViewportIgnoreDragFlag(true);
    if (Pixel::touchUi)
        nameLabel.setFont(Pixel::uiFont(15.0f));

    Pixel::makePanBar(panKnob, false);
    panKnob.onValueChange = [this] { track.getMixer().setPan((float) panKnob.getValue()); };
    addAndMakeVisible(panKnob);

    volSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    volSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    volSlider.setRange(-60.0, 18.0, 0.1);
    volSlider.setSkewFactorFromMidPoint(-12.0);
    volSlider.setDoubleClickReturnValue(true, 0.0);
    volSlider.setTooltip("Volume (double-click for 0 dB)");
    volSlider.onValueChange = [this]
    {
        track.getMixer().setGainDb((float) volSlider.getValue());
        repaint(volValueBounds);
    };
    addAndMakeVisible(volSlider);

    syncFromTrack();
    startTimerHz(15);
}

void TrackComponent::syncFromTrack()
{
    auto& mixer = track.getMixer();
    if (!panKnob.isMouseButtonDown())
        panKnob.setValue(mixer.getPan(), juce::dontSendNotification);
    if (!volSlider.isMouseButtonDown())
        volSlider.setValue(mixer.getGainDb(), juce::dontSendNotification);
}

void TrackComponent::setMeterLevel(float newLevel)
{
    if (std::abs(newLevel - meterLevel) > 0.004f)
    {
        meterLevel = newLevel;
        repaint(meterBounds);
    }
}

void TrackComponent::resized()
{
    if (Pixel::touchUi)
    {
        // Phones: three finger-sized lines, every control at least 44 px tall (MainComponent
        // gives touch rows >= 160 px):
        //   chip + name ......... [input]
        //   [ARM] [M] [S] [FX]
        //   VOL =================== -2.0
        // Pan lives in the mixer drawer (and the portrait track page).
        const int h = getHeight(), meterX = getWidth() - 18, lineH = 44, gap = 6;
        const int top = juce::jmax(6, (h - 3 * lineH - 2 * gap) / 2);
        chipBounds = {8, top + 9, 26, 26};
        inputCombo.setBounds(meterX - 6 - 96, top, 96, lineH);
        nameLabel.setBounds(40, top, inputCombo.getX() - 40 - 6, lineH);
        ledBounds = {nameLabel.getX() + juce::jmin(nameLabel.getWidth() - 10, juce::GlyphArrangement::getStringWidthInt(nameLabel.getFont(), nameLabel.getText()) + 12), top + 18, 8, 8};
        const int by = top + lineH + gap;
        int x = 8;
        const int unit = (meterX - 6 - 8 - 3 * gap) / 6; // ARM 2 units, M 1, S 1, FX 2
        armButton.setBounds(x, by, unit * 2, lineH);   x += unit * 2 + gap;
        muteButton.setBounds(x, by, unit, lineH);      x += unit + gap;
        soloButton.setBounds(x, by, unit, lineH);      x += unit + gap;
        fxButton.setBounds(x, by, meterX - 6 - x, lineH);
        const int vy = by + lineH + gap;
        volLabelBounds = {8, vy + 12, 30, 20};
        volSlider.setBounds(40, vy, meterX - 6 - 40 - 58, lineH); // the whole 44 px strip drags
        volValueBounds = {volSlider.getRight() + 6, vy + 15, 56, 14};
        panKnob.setVisible(false);
        panLabelBounds = {};
        meterBounds = {meterX, 6, 12, h - 14};
        return;
    }

    // Fixed pixel grid from the mockup (header is 288 wide, row 96 tall).
    chipBounds = {8, 8, 22, 22};
    ledBounds = {192, 13, 8, 8};
    nameLabel.setBounds(34, 6, 150, 22);
    fxButton.setBounds(212, 6, 46, 24);

    {
        armButton.setBounds(8, 36, 48, 24);
        muteButton.setBounds(60, 36, 26, 24);
        soloButton.setBounds(90, 36, 26, 24);
        inputCombo.setBounds(120, 37, 66, 22);
    }
    panKnob.setBounds(192, 36, 74, 26); // pan bar (draws its own PAN caption + readout)
    panLabelBounds = {};

    volLabelBounds = {8, 66, 40, 10};
    volSlider.setBounds(8, 74, 150, 18);
    volValueBounds = {164, 76, 60, 14};

    meterBounds = {getWidth() - 18, 6, 12, getHeight() - 14};
}

void TrackComponent::paint(juce::Graphics& g)
{
    Pixel::frame(g, getLocalBounds().withTrimmedBottom(Pixel::line), track.isArmed() ? Theme::woodSelected : Theme::wood);
    g.setColour(Theme::ink);
    g.fillRect(0, getHeight() - Pixel::line, getWidth(), Pixel::line);

    // Colour chip with the track number.
    const auto chip = chipBounds;
    Pixel::box(g, chip, Theme::trackColour(index));
    g.setColour(Theme::ink);
    g.setFont(Pixel::displayFont(8.0f));
    g.drawText(juce::String(index + 1), chip, juce::Justification::centred, false);

    // Status LED next to the name: dark = empty, green = has audio, red = recording.
    juce::Colour led = Theme::ledOff;
    if (track.isRecording())
        led = Theme::recHot;
    else if (track.hasAudio())
        led = Theme::meterOk;
    Pixel::box(g, ledBounds, led);

    g.setFont(Pixel::uiFont(9.0f));
    g.setColour(Theme::goldPale);
    g.drawText("VOL", volLabelBounds, juce::Justification::centredLeft, false);

    const double db = volSlider.getValue();
    g.setFont(Pixel::displayFont(8.0f));
    g.setColour(Theme::goldLight);
    g.drawText(db <= -59.95 ? "-INF" : (db >= 0.05 ? "+" : "") + juce::String(db, 1), volValueBounds,
               juce::Justification::centredLeft, false);

    Pixel::meter(g, meterBounds, meterLevel, true);
}

void TrackComponent::paintOverChildren(juce::Graphics& g)
{
    // LED square inside the ARM button: dim red when off, pale when armed.
    auto b = armButton.getBounds();
    const int y = b.getY() + (b.getHeight() - 6) / 2 - 1 + (armButton.isDown() ? 2 : 0);
    Pixel::box(g, {b.getX() + 7, y, 6, 6}, track.isArmed() ? Theme::recPale : Theme::rec, Theme::ink, 1);
}

void TrackComponent::mouseUp(const juce::MouseEvent& e)
{
    if (Pixel::isLongPress(e))
        showMenu();
}

void TrackComponent::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
        showMenu();
}

void TrackComponent::showMenu()
{
    juce::PopupMenu menu;
    menu.addItem(1, "Delete " + track.getName());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this), [this](int result)
    {
        if (result == 1 && onDelete)
            onDelete();
    });
}

void TrackComponent::timerCallback()
{
    syncFromTrack();
    if (armButton.getToggleState() != track.isArmed())
        armButton.setToggleState(track.isArmed(), juce::dontSendNotification);
    repaint(ledBounds.expanded(2)); // status LED
}
