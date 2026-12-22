#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <cstring>
#include <vector>
#include "Theme.h"

/**
 * Pixel-art drawing helpers shared by every component. Everything is drawn
 * with integer rectangles in logical pixels (no paths, no antialiased
 * edges), so it stays crisp at the whole-number UI scale Main.cpp selects.
 */
namespace Pixel
{
    constexpr int line = 2; // outline / bevel thickness, logical px

    /** Phones/tablets: no menu bar, bigger touch targets, no keyboard hints.
        TAPEDECK_TOUCH_PREVIEW (CMake option) builds the touch layout on the desktop, so the phone
        layout can be checked with --ui-size + --ui-snapshot without a device. */
   #if JUCE_ANDROID || JUCE_IOS || TAPEDECK_TOUCH_PREVIEW
    constexpr bool touchUi = true;
   #else
    constexpr bool touchUi = false;
   #endif

    /** Pan has 16 steps each side: readout "L16" .. "C" .. "R16" (value -1..1). */
    constexpr int panSteps = 16;
    inline juce::String panText(double value)
    {
        const int step = juce::roundToInt(value * panSteps);
        return step == 0 ? juce::String("C") : (step < 0 ? "L" + juce::String(-step) : "R" + juce::String(step));
    }

    /**
     * Pixel value bar (drawn by ConsoleLookAndFeel::drawLinearSlider): groove, gold fill - from
     * the centre notch for ranges straddling 0, else from the start - and a paper thumb.
     * Horizontal bars also draw their caption (left) and readout (right) above the groove, so
     * give them ~26 px of height; vertical bars draw only the bar (owner paints the labels).
     */
    inline void makeValueBar(juce::Slider& slider, const juce::String& caption, bool onPaper, bool vertical,
                             double minValue, double maxValue, double interval, double defaultValue,
                             std::function<juce::String(double)> format)
    {
        slider.setSliderStyle(vertical ? juce::Slider::LinearVertical : juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        slider.setRange(minValue, maxValue, interval);
        slider.setDoubleClickReturnValue(true, defaultValue);
        slider.setSliderSnapsToMousePosition(false); // drag the thumb, don't jump to the finger
        slider.textFromValueFunction = std::move(format);
        slider.getProperties().set("valueBar", true);
        slider.getProperties().set("caption", caption);
        slider.getProperties().set("onPaper", onPaper);
    }

    inline void makePanBar(juce::Slider& slider, bool onPaper)
    {
        makeValueBar(slider, "PAN", onPaper, false, -1.0, 1.0, 1.0 / panSteps, 0.0, panText);
        slider.setTooltip("Pan - drag left/right, double-click to centre");
    }

    /** EQ band gain, dB: "0", "+3.5", "-12". */
    inline juce::String dbText(double db)
    {
        if (std::abs(db) < 0.05)
            return "0";
        const bool whole = std::abs(db - std::round(db)) < 0.05;
        return (db > 0 ? "+" : "") + juce::String(db, whole ? 0 : 1);
    }

    inline juce::String percentText(double amount0to1) { return juce::String(juce::roundToInt(amount0to1 * 100.0)) + "%"; }

    /**
     * Touch screens have no right button: a press held ~0.45 s without dragging stands in for it.
     * Check this in mouseUp (JUCE only knows the press length once it ends).
     */
    inline bool isLongPress(const juce::MouseEvent& e)
    {
        // Distance, not mouseWasDraggedSinceMouseDown(): JUCE counts a 1px finger wobble as a drag.
        return e.source.isTouch() && e.getDistanceFromDragStart() < 10 && e.getLengthOfMousePress() >= 450;
    }

    /** Press Start 2P, bundled via BinaryData. Designed on an 8px grid: use 8, 16 or 24. */
    juce::Font displayFont(float height);

    /** Segoe UI on Windows (as in PocketLog); elsewhere the platform sans (Roboto on Android). */
    inline juce::String uiTypefaceName()
    {
       #if JUCE_WINDOWS
        return "Segoe UI";
       #elif JUCE_ANDROID
        return "Roboto"; // JUCE's Android lookup matches /system/fonts file names, not "<Sans-Serif>"
       #else
        return juce::Font::getDefaultSansSerifFontName();
       #endif
    }

    /** Labels and body text: Segoe UI, as in PocketLog. */
    /**
     * Number boxes (tempo, bars, offsets): one font for the text that's there AND what gets
     * typed (TextEditor::setFont alone only affects new text), the right phone keypad instead of
     * the full keyboard, and tap-to-type-over.
     */
    inline void numberField(juce::TextEditor& editor, const juce::Font& font,
                            juce::TextInputTarget::VirtualKeyboardType keypad = juce::TextInputTarget::decimalKeyboard)
    {
        editor.setFont(font);
        editor.applyFontToAllText(font);
        editor.setKeyboardType(keypad);
        editor.setSelectAllWhenFocused(true);
    }

    inline juce::Font uiFont(float height, bool bold = true)
    {
        return juce::Font(juce::FontOptions(uiTypefaceName(), height, bold ? juce::Font::bold : juce::Font::plain));
    }

    /** Square ink-outlined box with a hard 2px bevel (light top/left, dark bottom/right). */
    inline void frame(juce::Graphics& g, juce::Rectangle<int> r, juce::Colour fill, bool raised = true, int border = line)
    {
        g.setColour(Theme::ink);
        g.fillRect(r);
        auto inner = r.reduced(border);
        g.setColour(fill);
        g.fillRect(inner);

        if (inner.getWidth() < 2 * line || inner.getHeight() < 2 * line)
            return;

        const auto hi = raised ? Theme::bevelLight(fill) : Theme::bevelDark(fill);
        const auto lo = raised ? Theme::bevelDark(fill) : Theme::bevelLight(fill);
        g.setColour(hi);
        g.fillRect(inner.getX(), inner.getY(), inner.getWidth(), line);
        g.fillRect(inner.getX(), inner.getY(), line, inner.getHeight());
        g.setColour(lo);
        g.fillRect(inner.getX(), inner.getBottom() - line, inner.getWidth(), line);
        g.fillRect(inner.getRight() - line, inner.getY(), line, inner.getHeight());
    }

    /** Flat ink-outlined box (fields, grooves, LCDs). */
    inline void box(juce::Graphics& g, juce::Rectangle<int> r, juce::Colour fill, juce::Colour outline = Theme::ink, int border = line)
    {
        g.setColour(outline);
        g.fillRect(r);
        g.setColour(fill);
        g.fillRect(r.reduced(border));
    }

    /**
     * Draws a tiny bitmap icon. Each string is one row; '#' = colour, 'k' = ink, 'w' = white-ish
     * highlight, anything else transparent. Drawn at the largest whole-number scale that fits.
     */
    inline void glyph(juce::Graphics& g, std::initializer_list<const char*> rows, juce::Rectangle<int> area,
                      juce::Colour colour, juce::Colour highlight = Theme::recPale, int forcedScale = 0)
    {
        const int h = (int) rows.size();
        int w = 0;
        for (auto* row : rows)
            w = juce::jmax(w, (int) std::strlen(row));
        if (w == 0 || h == 0)
            return;

        const int scale = forcedScale > 0 ? forcedScale : juce::jmax(1, juce::jmin(area.getWidth() / w, area.getHeight() / h));
        const int ox = area.getX() + (area.getWidth() - w * scale) / 2;
        const int oy = area.getY() + (area.getHeight() - h * scale) / 2;

        int y = 0;
        for (auto* row : rows)
        {
            for (int x = 0; row[x] != 0; ++x)
            {
                const char c = row[x];
                if (c == '#')      g.setColour(colour);
                else if (c == 'k') g.setColour(Theme::ink);
                else if (c == 'w') g.setColour(highlight);
                else continue;
                g.fillRect(ox + x * scale, oy + y * scale, scale, scale);
            }
            ++y;
        }
    }

    /** Segmented LED meter, bottom-up (vertical) or left-right. level is 0..1 (linear-to-meter mapped). */
    inline void meter(juce::Graphics& g, juce::Rectangle<int> r, float level, bool vertical)
    {
        g.setColour(Theme::ink);
        g.fillRect(r);
        const int span = vertical ? r.getHeight() - 2 : r.getWidth() - 2;
        const int n = juce::jmax(1, span / 4);
        for (int k = 0; k < n; ++k)
        {
            const float f = (float) k / (float) n;
            const bool on = f < level;
            juce::Colour c = f > 0.88f ? (on ? Theme::recHot : juce::Colour(0xff4a2420))
                           : f > 0.70f ? (on ? Theme::meterWarn : juce::Colour(0xff4a3f22))
                                       : (on ? Theme::meterOk : juce::Colour(0xff2c3522));
            g.setColour(c);
            if (vertical)
                g.fillRect(r.getX() + 2, r.getBottom() - 4 - k * 4, r.getWidth() - 4, 3);
            else
                g.fillRect(r.getX() + 2 + k * 4, r.getY() + 2, 3, r.getHeight() - 4);
        }
    }
}

/** Button that paints a pixel glyph (see Pixel::glyph) on the standard pixel button background. */
class PixelIconButton : public juce::Button
{
public:
    PixelIconButton(const juce::String& name, std::initializer_list<const char*> glyphRows, juce::Colour glyphColour)
        : juce::Button(name), rows(glyphRows), colour(glyphColour) {}

    void setGlyphColour(juce::Colour c) { colour = c; repaint(); }
    void setLabelText(const juce::String& newText) { labelText = newText; repaint(); }
    /** Label under the glyph instead of beside it (tall square buttons). */
    void setStackedLabel(bool shouldStack) { stacked = shouldStack; repaint(); }

    void paintButton(juce::Graphics& g, bool highlighted, bool down) override
    {
        auto bg = findColour(getToggleState() ? juce::TextButton::buttonOnColourId : juce::TextButton::buttonColourId);
        getLookAndFeel().drawButtonBackground(g, *this, bg, highlighted, down);

        auto area = getLocalBounds().reduced(8, 10);
        if (down)
            area.translate(0, Pixel::line);

        if (labelText.isNotEmpty() && stacked)
        {
            auto textArea = area.removeFromBottom(14);
            area.removeFromBottom(4);
            g.setColour(colour);
            g.setFont(Pixel::uiFont(11.0f));
            g.drawText(labelText, textArea, juce::Justification::centred);
        }
        else if (labelText.isNotEmpty())
        {
            auto textArea = area.removeFromRight(area.getWidth() / 2);
            g.setColour(Theme::recPale);
            g.setFont(Pixel::uiFont(11.0f));
            g.drawText(labelText, textArea, juce::Justification::centredLeft);
        }

        std::vector<const char*> v(rows.begin(), rows.end());
        drawRows(g, v, area);
    }

private:
    void drawRows(juce::Graphics& g, const std::vector<const char*>& v, juce::Rectangle<int> area)
    {
        const int h = (int) v.size();
        int w = 0;
        for (auto* row : v)
            w = juce::jmax(w, (int) std::strlen(row));
        const int fit = juce::jmin(area.getWidth() / juce::jmax(1, w), area.getHeight() / juce::jmax(1, h));
        const int scale = juce::jlimit(1, maxScale, fit);
        const int ox = area.getX() + (area.getWidth() - w * scale) / 2;
        const int oy = area.getY() + (area.getHeight() - h * scale) / 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; v[(size_t) y][x] != 0; ++x)
            {
                const char c = v[(size_t) y][x];
                if (c == '#')      g.setColour(colour);
                else if (c == 'k') g.setColour(Theme::ink);
                else if (c == 'w') g.setColour(Theme::recPale);
                else continue;
                g.fillRect(ox + x * scale, oy + y * scale, scale, scale);
            }
    }

    std::vector<const char*> rows;
    juce::Colour colour;
    int maxScale = 3; // icons read as chunky pixel art, not stretched to fill the button
    juce::String labelText;
    bool stacked = false;
};
