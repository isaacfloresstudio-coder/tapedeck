#pragma once

#include "ConsoleLookAndFeel.h"

/** Rotary knob look for the light (paper) mixer strips: the shared LED-ring knob, paper-tinted. */
class KnobLookAndFeel : public ConsoleLookAndFeel
{
public:
    void drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                          float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider) override;

    static KnobLookAndFeel& getInstance();
};
