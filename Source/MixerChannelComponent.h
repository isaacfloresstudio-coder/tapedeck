#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "MixerChannel.h"

/**
 * One mixer-drawer channel strip: name band with colour chip, LOW/MID/HIGH EQ knobs on the
 * left, COMP/REVERB/PAN on the right, a vertical gain fader with LED meter, and an editable
 * gain readout. Controls initialise from - and re-sync to - the MixerChannel on a timer, so
 * they always show the channel's real values (e.g. after loading a project) and stay in step
 * with the same parameters edited from the track header or FX popover.
 */
class MixerChannelComponent : public juce::Component, private juce::Timer
{
public:
    MixerChannelComponent(MixerChannel& channelToControl, juce::String channelName, juce::Colour chipColour, bool isMaster = false);

    juce::TextButton fxButton{"FX"};
    void resized() override;
    void paint(juce::Graphics& g) override;

    /** 0..1 meter position, set by the owner from the engine's level readings. */
    void setMeterLevel(float newLevel);

    static constexpr int preferredWidth = 132;
    static constexpr int masterWidth = 150;
    static constexpr int preferredHeight = 226;

private:
    void timerCallback() override;
    void syncFromChannel();

    MixerChannel& channel;
    juce::String name;
    juce::Colour chip;
    bool master;
    float meterLevel = 0.0f;

    juce::Slider gainSlider;
    juce::Label gainValueLabel; // editable, numeric-only
    juce::Slider lowKnob, midKnob, highKnob, compKnob, reverbKnob, panKnob;
    juce::Rectangle<int> meterBounds;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerChannelComponent)
};
