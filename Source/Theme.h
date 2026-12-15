#pragma once

#include <juce_graphics/juce_graphics.h>

/**
 * TapeDeck's 8-bit palette. Values are lifted 1:1 from PocketLog's
 * scripts/design_tokens.gd so both apps share one visual language
 * (see docs/mockup/TapeDeck 8-bit Mockup.html, the approved design).
 *
 * Rules: square frames with a 2px ink outline and a hard 2px bevel - no
 * gradients, rounded corners or blurred shadows. Selected = gold, armed /
 * recording = red, muted = amber.
 */
namespace Theme
{
    // Ink
    const juce::Colour ink{0xff211810};        // outlines (PocketLog icon-contract ink)
    const juce::Colour inkText{0xff49382f};    // DESIGN.INK - body text on paper
    const juce::Colour inkMuted{0xff755445};   // DESIGN.INK_MUTED
    const juce::Colour inkHeading{0xff573527}; // DESIGN.INK_HEADING

    // Surfaces
    const juce::Colour paper{0xffead9ad};
    const juce::Colour paperLight{0xfff0dfb5};
    const juce::Colour paperCard{0xffead7a5};
    const juce::Colour borderCard{0xffc49a58};
    const juce::Colour wood{0xff68452f};
    const juce::Colour woodHover{0xff805637};
    const juce::Colour woodSelected{0xff7a5236};
    const juce::Colour woodDark{0xff38272a};
    const juce::Colour menuBar{0xff2a1d1a};
    const juce::Colour groove{0xff1c1412};     // fader / slider grooves
    const juce::Colour hud{0xff25283a};        // tape-counter LCD / status bar
    const juce::Colour hudHover{0xff33374d};
    const juce::Colour hudText{0xffc9cde0};
    const juce::Colour hudLabel{0xff9aa0b8};

    // Text on wood
    const juce::Colour textOnWood{0xfff7e5ae};
    const juce::Colour textOnWoodHover{0xfffff0bd};

    // Accents
    const juce::Colour gold{0xffd2a35e};
    const juce::Colour goldLight{0xfff4d58a};  // DESIGN.SELECTED_FILL
    const juce::Colour goldPale{0xfff1d79d};
    const juce::Colour selectedBorder{0xffc8954d};
    const juce::Colour fieldFocus{0xfffff0c5};
    const juce::Colour rec{0xffc8453a};
    const juce::Colour recHot{0xffff6b5a};
    const juce::Colour recDark{0xff7d2a24};
    const juce::Colour recPale{0xffffd2c4};
    const juce::Colour meterOk{0xff8fae5a};
    const juce::Colour meterWarn{0xffe8c15a};
    const juce::Colour ledOff{0xff5a4636};      // unlit LED dot on wood
    const juce::Colour ledOffPaper{0xffd8c08a}; // unlit LED dot on paper

    // Per-track clip colours (PocketLog skill-node state colours + clay)
    const juce::Colour clay{0xffb5653f};
    const juce::Colour leaf{0xff637947};
    const juce::Colour slate{0xff74859a};
    const juce::Colour mauve{0xff6f5a8f};

    inline juce::Colour trackColour(int index)
    {
        static const juce::Colour colours[] = {clay, leaf, slate, mauve, gold};
        return colours[(index % 5 + 5) % 5];
    }

    // Bevel tints (mockup: inset rgba(255,240,200,.22) / rgba(0,0,0,.28))
    inline juce::Colour bevelLight(juce::Colour c) { return c.interpolatedWith(juce::Colour(0xfffff0c8), 0.22f); }
    inline juce::Colour bevelDark(juce::Colour c)  { return c.interpolatedWith(juce::Colours::black, 0.30f); }
}
