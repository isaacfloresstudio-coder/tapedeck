#include "MixerChannelComponent.h"
#include "KnobLookAndFeel.h"
#include "PixelUI.h"
#include <cmath>

MixerChannelComponent::MixerChannelComponent(MixerChannel& channelToControl, juce::String channelName, juce::Colour chipColour, bool isMaster)
    : channel(channelToControl), name(channelName.toUpperCase()), chip(chipColour), master(isMaster)
{
    gainSlider.setSliderStyle(juce::Slider::LinearVertical);
    gainSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    gainSlider.setRange(-60.0, 6.0, 0.1);
    gainSlider.setSkewFactorFromMidPoint(-12.0);
    gainSlider.setDoubleClickReturnValue(true, 0.0);
    gainSlider.setTooltip("Gain (double-click for 0 dB)");
    gainSlider.onValueChange = [this]
    {
        channel.setGainDb((float) gainSlider.getValue());
        gainValueLabel.setText(juce::String(gainSlider.getValue(), 1), juce::dontSendNotification);
    };
    addAndMakeVisible(gainSlider);

    gainValueLabel.setJustificationType(juce::Justification::centred);
    gainValueLabel.setFont(Pixel::displayFont(8.0f));
    gainValueLabel.setColour(juce::Label::textColourId, Theme::inkHeading);
    gainValueLabel.setColour(juce::Label::backgroundColourId, Theme::paperLight);
    gainValueLabel.setColour(juce::Label::outlineColourId, Theme::ink);
    gainValueLabel.setEditable(true, false, false);
    gainValueLabel.setTooltip("Click to type a gain in dB");
    gainValueLabel.onTextChange = [this]
    {
        const double newValue = juce::jlimit(-60.0, 6.0, gainValueLabel.getText().getDoubleValue());
        gainSlider.setValue(newValue, juce::sendNotification);
    };
    addAndMakeVisible(gainValueLabel);

    auto eq = [this](juce::Slider& s, const char* caption, const char* tip, std::function<void(float)> apply)
    {
        Pixel::makeValueBar(s, caption, true, true, -15.0, 15.0, 0.5, 0.0, Pixel::dbText);
        s.setTooltip(juce::String(tip) + " - drag up/down, double-click for 0 dB");
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [this, &s, apply] { apply((float) s.getValue()); repaint(); };
        addAndMakeVisible(s);
    };
    eq(lowKnob, "LO", "Low shelf, 80 Hz", [this](float v) { channel.setLowGainDb(v); });
    eq(midKnob, "MID", "Mid peak, 1 kHz", [this](float v) { channel.setMidGainDb(v); });
    eq(highKnob, "HI", "High shelf, 12 kHz", [this](float v) { channel.setHighGainDb(v); });

    auto amount = [this](juce::Slider& s, const char* caption, const char* tip, std::function<void(float)> apply)
    {
        Pixel::makeValueBar(s, caption, true, false, 0.0, 1.0, 0.01, 0.0, Pixel::percentText);
        s.setTooltip(tip);
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [&s, apply] { apply((float) s.getValue()); };
        addAndMakeVisible(s);
    };
    amount(compKnob, "COMP", "Compressor amount", [this](float v) { channel.setCompressionAmount(v); });
    amount(reverbKnob, "REV", "Reverb send", [this](float v) { channel.setReverbMix(v); });

    Pixel::makePanBar(panKnob, true);
    panKnob.setLookAndFeel(&KnobLookAndFeel::getInstance());
    panKnob.onValueChange = [this] { channel.setPan((float) panKnob.getValue()); };
    addAndMakeVisible(panKnob);

    if (Pixel::touchUi)
        for (auto* slider : {&lowKnob, &midKnob, &highKnob, &compKnob, &reverbKnob, &panKnob, &gainSlider})
            slider->setViewportIgnoreDragFlag(true);

    syncFromChannel();
    gainValueLabel.setText(juce::String(gainSlider.getValue(), 1), juce::dontSendNotification);
    startTimerHz(10);
}

void MixerChannelComponent::syncFromChannel()
{
    auto sync = [](juce::Slider& s, float v)
    {
        if (!s.isMouseButtonDown() && std::abs(s.getValue() - (double) v) > 1.0e-4)
            s.setValue(v, juce::dontSendNotification);
    };

    const double oldGain = gainSlider.getValue();
    sync(gainSlider, channel.getGainDb());
    sync(lowKnob, channel.getLowGainDb());
    sync(midKnob, channel.getMidGainDb());
    sync(highKnob, channel.getHighGainDb());
    sync(compKnob, channel.getCompressionAmount());
    sync(reverbKnob, channel.getReverbMix());
    sync(panKnob, channel.getPan());

    if (gainSlider.getValue() != oldGain && !gainValueLabel.isBeingEdited())
        gainValueLabel.setText(juce::String(gainSlider.getValue(), 1), juce::dontSendNotification);
}

void MixerChannelComponent::timerCallback()
{
    syncFromChannel();
}

void MixerChannelComponent::setMeterLevel(float newLevel)
{
    if (std::abs(newLevel - meterLevel) > 0.004f)
    {
        meterLevel = newLevel;
        repaint(meterBounds);
    }
}

void MixerChannelComponent::paint(juce::Graphics& g)
{
    Pixel::frame(g, getLocalBounds(), master ? Theme::goldPale : Theme::paperCard);

    // Name band with colour chip
    juce::Rectangle<int> band(Pixel::line, Pixel::line, getWidth() - 2 * Pixel::line, 20);
    g.setColour(Theme::wood);
    g.fillRect(band);
    g.setColour(Theme::ink);
    g.fillRect(band.getX(), band.getBottom(), band.getWidth(), Pixel::line);
    Pixel::box(g, {band.getX() + 5, band.getY() + 5, 10, 10}, chip);
    g.setColour(Theme::textOnWood);
    g.setFont(Pixel::uiFont(10.0f));
    g.drawText(name, band.withTrimmedLeft(20).reduced(2, 0), juce::Justification::centredLeft, true);

    // EQ: value above each bar, band name below.
    for (auto* s : {&lowKnob, &midKnob, &highKnob})
    {
        const auto b = s->getBounds();
        const double v = s->getValue();
        g.setFont(Pixel::uiFont(10.0f)); // narrow columns: "-3.5" doesn't fit in the pixel font
        g.setColour(std::abs(v) < 0.05 ? Theme::inkMuted : Theme::inkHeading);
        g.drawText(Pixel::dbText(v), b.getX() - 6, b.getY() - 15, b.getWidth() + 12, 12, juce::Justification::centred, false);
        g.setFont(Pixel::uiFont(8.0f));
        g.setColour(Theme::inkMuted);
        g.drawText(s->getProperties()["caption"].toString(), b.getX() - 6, b.getBottom() + 4, b.getWidth() + 12, 10,
                   juce::Justification::centred, false);
    }

    Pixel::meter(g, meterBounds, meterLevel, true);
}

void MixerChannelComponent::resized()
{
    if (Pixel::touchUi)
    {
        lowKnob.setBounds(6, 44, 68, 142);
        midKnob.setBounds(78, 44, 68, 142);
        highKnob.setBounds(150, 44, 68, 142);
        compKnob.setBounds(224, 22, 110, 68);
        reverbKnob.setBounds(224, 90, 110, 68);
        panKnob.setBounds(224, 158, 110, 68);
        gainSlider.setBounds(340, 30, 68, 160);
        meterBounds = {412, 30, 10, 160};
        gainValueLabel.setBounds(340, 194, 68, 24);
        return;
    }
    // Left column (74 wide): EQ bars, then COMP / REV / PAN bars. Right: gain fader + meter.
    const int col1 = 6, colW = 74;
    const int eqTop = 42, eqH = 56;
    lowKnob.setBounds(col1 + 2, eqTop, 18, eqH);
    midKnob.setBounds(col1 + 28, eqTop, 18, eqH);
    highKnob.setBounds(col1 + 54, eqTop, 18, eqH);
    compKnob.setBounds(col1, 118, colW, 26);
    reverbKnob.setBounds(col1, 148, colW, 26);
    panKnob.setBounds(col1, 178, colW, 26);

    const int top = 28;
    const int faderX = master ? 96 : 86;
    gainSlider.setBounds(faderX, top + 2, 24, 160);
    meterBounds = {faderX + 28, top + 2, 10, 160};
    gainValueLabel.setBounds(faderX - 6, getHeight() - 28, master ? 50 : 44, 20);
}
