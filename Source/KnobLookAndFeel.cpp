#include "KnobLookAndFeel.h"

KnobLookAndFeel& KnobLookAndFeel::getInstance()
{
    static KnobLookAndFeel instance;
    return instance;
}

void KnobLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                       float rotaryStartAngle, float rotaryEndAngle, juce::Slider& slider)
{
    slider.getProperties().set("onPaper", true);
    ConsoleLookAndFeel::drawRotarySlider(g, x, y, width, height, sliderPos, rotaryStartAngle, rotaryEndAngle, slider);
}
