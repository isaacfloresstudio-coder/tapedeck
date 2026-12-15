#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Track.h"

/**
 * One track header row (matches the approved mockup): colour chip + name, FX button, ARM
 * (lights red, with an LED), M (mute, amber), input selector, LED pan knob, VOL slider and a
 * vertical level meter. Right-click for Delete. Pan/volume edit the track's MixerChannel
 * directly and re-sync from it on a timer, so the header, mixer drawer and FX popover always
 * agree.
 */
class TrackComponent : public juce::Component, private juce::Timer
{
public:
    TrackComponent(Track& trackToDisplay, int trackIndex, const class AudioEngine& audioEngine);

    void resized() override;
    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override; // touch: long-press opens the track menu

    /** 0..1 meter position, set by the owner from the engine's level readings. */
    void setMeterLevel(float newLevel);

    // Set by the owner after construction.
    std::function<void()> onDelete;
    std::function<void(juce::Component& anchor)> onFx;

private:
    void showMenu();
    void timerCallback() override;
    void syncFromTrack();

    Track& track;
    int index;
    float meterLevel = 0.0f;

    juce::Label nameLabel;
    juce::TextButton fxButton{"FX"};
    juce::TextButton armButton{"Arm"};
    juce::TextButton muteButton{"M"};
    juce::TextButton soloButton{"S"};
    juce::ComboBox inputCombo;
    juce::Slider panKnob;
    juce::Slider volSlider;

    juce::Rectangle<int> meterBounds, volValueBounds, panLabelBounds, volLabelBounds, chipBounds{8, 8, 22, 22}, ledBounds{192, 13, 8, 8};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TrackComponent)
};
