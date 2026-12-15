#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "AudioEngine.h"

/**
 * The recording-input picker shared by the deck's track headers and the phone's track page.
 * Lists every active input channel of the current device (mono, then stereo pairs), with real
 * names for interfaces we know - e.g. a Focusrite Vocaster's channel 1 is a "Video Call" mix,
 * not the microphone (that's channel 5).
 *
 * Combo ids: 3 = none, 100 + c = mono channel c, 200 + c = stereo c / c + 1.
 */
namespace InputChoices
{
    inline juce::String channelName(const AudioEngine& engine, int channel)
    {
        const auto known = engine.getInputChannelName(channel);
        return known.isNotEmpty() ? known : "IN " + juce::String(channel + 1);
    }

    inline void fill(juce::ComboBox& combo, const AudioEngine& engine, const Track& track)
    {
        combo.clear(juce::dontSendNotification);
        const int inputs = juce::jmax(2, engine.getNumActiveInputs()); // offer 1/2 even before a device is open
        for (int c = 0; c < inputs; ++c)
            combo.addItem(channelName(engine, c), 100 + c);
        for (int c = 0; c + 1 < inputs; c += 2)
        {
            const auto left = engine.getInputChannelName(c);
            const auto pair = left.endsWithIgnoreCase(" L") ? left.dropLastCharacters(2) + " L+R"
                                                            : "IN " + juce::String(c + 1) + "+" + juce::String(c + 2);
            combo.addItem(pair, 200 + c);
        }
        combo.addItem("NONE", 3);

        const int ch = track.getInputChannel();
        int id = ch < 0 ? 3 : (track.isStereoInput() ? 200 : 100) + ch;
        if (combo.indexOfItemId(id) < 0)
            combo.addItem("IN " + juce::String(ch + 1) + (track.isStereoInput() ? "+" + juce::String(ch + 2) : juce::String()), id); // not on this device
        combo.setSelectedId(id, juce::dontSendNotification);
        combo.setTooltip("Recording input" + juce::String(engine.getInputChannelName(0).isNotEmpty()
                                                              ? " - named for " + engine.getInterfaceName()
                                                              : juce::String()));
    }

    inline void apply(const juce::ComboBox& combo, Track& track)
    {
        const int id = combo.getSelectedId();
        if (id == 3)
        {
            track.setStereoInput(false);
            track.setInputChannel(-1);
            return;
        }
        track.setStereoInput(id >= 200);
        track.setInputChannel(id >= 200 ? id - 200 : id - 100);
    }
}
