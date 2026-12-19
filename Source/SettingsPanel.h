#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "AudioEngine.h"

/** Preferences panel: audio input/output device selection, ticks-per-beat, and global reverb
    character (room size/damping - shared by every channel's reverb send). */
class SettingsPanel : public juce::Component, private juce::ChangeListener
{
public:
    explicit SettingsPanel(AudioEngine& engineToUse);
    ~SettingsPanel() override;

    void resized() override;

private:
    static void sizeChannelRows(juce::Component&);
    void changeListenerCallback(juce::ChangeBroadcaster*) override { refreshLatencyInfo(); resized(); }
    AudioEngine& engine;
    juce::AudioDeviceSelectorComponent deviceSelector;
    juce::Label ticksLabel{"", "Ticks per beat"};
    juce::TextEditor ticksEditor;

    juce::Label clickLabel{"", "Click volume"};
    juce::Slider clickSlider;

    juce::Label offsetLabel{"", "Recording offset (ms)"};
    juce::TextEditor offsetEditor;
    juce::Label latencyInfoLabel;
    void refreshLatencyInfo();

    // Steinberg's licence: the "ASIO compatible" logo and the trademark line appear wherever
    // ASIO is chosen (shown while the ASIO driver type is selected).
    juce::ImageComponent asioLogo;
    juce::Label asioNotice{"", "ASIO is a trademark of Steinberg Media Technologies GmbH, registered in Europe and other countries."};
    bool hasAsioLogo = false;

    juce::Label reverbSectionLabel{"", "Reverb (Global)"};
    juce::Label roomSizeLabel{"", "Room Size"};
    juce::Slider roomSizeSlider;
    juce::Label dampingLabel{"", "Damping"};
    juce::Slider dampingSlider;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsPanel)
};
