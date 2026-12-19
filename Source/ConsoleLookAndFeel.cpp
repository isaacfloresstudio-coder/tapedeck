#include "ConsoleLookAndFeel.h"
#include "PixelUI.h"
#include "BinaryData.h"

juce::Font Pixel::displayFont(float height)
{
    static juce::Typeface::Ptr typeface =
        juce::Typeface::createSystemTypefaceFor(BinaryData::PressStart2PRegular_ttf, (size_t) BinaryData::PressStart2PRegular_ttfSize);
    return juce::Font(juce::FontOptions(typeface).withHeight(height));
}

ConsoleLookAndFeel& ConsoleLookAndFeel::getInstance()
{
    static ConsoleLookAndFeel instance;
    return instance;
}

ConsoleLookAndFeel::ConsoleLookAndFeel()
{
    setDefaultSansSerifTypefaceName(Pixel::uiTypefaceName());

    // Scheme first: setColourScheme() resets every widget colour, so the explicit setColour()
    // calls below must come after it. It also keeps widgets we don't override in the palette.
    auto scheme = getCurrentColourScheme();
    scheme.setUIColour(ColourScheme::windowBackground, Theme::woodDark);
    scheme.setUIColour(ColourScheme::widgetBackground, Theme::paperLight);
    scheme.setUIColour(ColourScheme::menuBackground, Theme::paperLight);
    scheme.setUIColour(ColourScheme::outline, Theme::ink);
    scheme.setUIColour(ColourScheme::defaultText, Theme::textOnWood);
    scheme.setUIColour(ColourScheme::defaultFill, Theme::gold);
    scheme.setUIColour(ColourScheme::highlightedText, Theme::ink);
    scheme.setUIColour(ColourScheme::highlightedFill, Theme::goldLight);
    scheme.setUIColour(ColourScheme::menuText, Theme::inkHeading);
    setColourScheme(scheme);


    setColour(juce::ResizableWindow::backgroundColourId, Theme::woodDark);
    setColour(juce::DocumentWindow::backgroundColourId, Theme::woodDark);

    setColour(juce::TextButton::buttonColourId, Theme::wood);
    setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
    setColour(juce::TextButton::textColourOffId, Theme::textOnWood);
    setColour(juce::TextButton::textColourOnId, Theme::inkHeading);

    setColour(juce::Label::textColourId, Theme::textOnWood);
    setColour(juce::Label::textWhenEditingColourId, Theme::inkHeading);
    setColour(juce::Label::backgroundWhenEditingColourId, Theme::fieldFocus);
    setColour(juce::Label::outlineWhenEditingColourId, Theme::ink);

    setColour(juce::TextEditor::backgroundColourId, Theme::paperLight);
    setColour(juce::TextEditor::textColourId, Theme::inkHeading);
    setColour(juce::TextEditor::highlightColourId, Theme::goldLight);
    setColour(juce::TextEditor::highlightedTextColourId, Theme::ink);
    setColour(juce::TextEditor::outlineColourId, Theme::ink);
    setColour(juce::TextEditor::focusedOutlineColourId, Theme::ink);
    setColour(juce::CaretComponent::caretColourId, Theme::ink);

    setColour(juce::ComboBox::backgroundColourId, Theme::paperLight);
    setColour(juce::ComboBox::textColourId, Theme::inkHeading);
    setColour(juce::ComboBox::outlineColourId, Theme::ink);
    setColour(juce::ComboBox::arrowColourId, Theme::inkHeading);

    setColour(juce::PopupMenu::backgroundColourId, Theme::paperLight);
    setColour(juce::PopupMenu::textColourId, Theme::inkHeading);
    setColour(juce::PopupMenu::headerTextColourId, Theme::inkMuted);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, Theme::goldLight);
    setColour(juce::PopupMenu::highlightedTextColourId, Theme::ink);

    setColour(juce::Slider::textBoxTextColourId, Theme::inkHeading);
    setColour(juce::Slider::textBoxBackgroundColourId, Theme::paperLight);
    setColour(juce::Slider::textBoxOutlineColourId, Theme::ink);
    setColour(juce::Slider::trackColourId, Theme::gold);
    setColour(juce::Slider::thumbColourId, Theme::paperLight);

    setColour(juce::ScrollBar::thumbColourId, Theme::wood);
    setColour(juce::ScrollBar::trackColourId, Theme::woodDark);

    setColour(juce::AlertWindow::backgroundColourId, Theme::paper);
    setColour(juce::AlertWindow::textColourId, Theme::inkHeading);
    setColour(juce::AlertWindow::outlineColourId, Theme::ink);

    setColour(juce::TooltipWindow::backgroundColourId, Theme::paperLight);
    setColour(juce::TooltipWindow::textColourId, Theme::inkHeading);
    setColour(juce::TooltipWindow::outlineColourId, Theme::ink);

    setColour(juce::ListBox::backgroundColourId, Theme::paperLight);
    setColour(juce::ListBox::textColourId, Theme::inkHeading);
    setColour(juce::ToggleButton::textColourId, Theme::textOnWood);
    setColour(juce::ToggleButton::tickColourId, Theme::ink); // readable on the cream tick boxes
    setColour(juce::ToggleButton::tickDisabledColourId, Theme::inkMuted);

}

// ---------------------------------------------------------------------------------------------
// Buttons: square ink frame, hard bevel, 2px ink "drop" under the button that disappears (and
// the face shifts down 2px) while pressed.

void ConsoleLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& backgroundColour,
                                              bool shouldDrawButtonAsHighlighted, bool shouldDrawButtonAsDown)
{
    auto bounds = button.getLocalBounds();
    auto face = bounds.withTrimmedBottom(Pixel::line);

    auto base = backgroundColour;
    if (!button.isEnabled())
        base = base.interpolatedWith(Theme::woodDark, 0.45f);
    else if (shouldDrawButtonAsHighlighted && !shouldDrawButtonAsDown)
        base = base.interpolatedWith(juce::Colour(0xfffff0c8), 0.10f);

    if (shouldDrawButtonAsDown)
    {
        face.translate(0, Pixel::line);
        Pixel::frame(g, face, base.interpolatedWith(juce::Colours::black, 0.08f), false);
    }
    else
    {
        g.setColour(Theme::ink);
        g.fillRect(bounds.withTop(bounds.getBottom() - Pixel::line).reduced(Pixel::line, 0));
        Pixel::frame(g, face, base, true);
    }
}

juce::Font ConsoleLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return Pixel::uiFont(juce::jmin(12.0f, (float) buttonHeight * 0.5f));
}

void ConsoleLookAndFeel::drawButtonText(juce::Graphics& g, juce::TextButton& button, bool, bool shouldDrawButtonAsDown)
{
    auto font = getTextButtonFont(button, button.getHeight());
    g.setFont(font);

    auto colour = button.findColour(button.getToggleState() ? juce::TextButton::textColourOnId
                                                            : juce::TextButton::textColourOffId);
    if (!button.isEnabled())
        colour = colour.withMultipliedAlpha(0.5f);
    g.setColour(colour);

    auto area = button.getLocalBounds().withTrimmedBottom(Pixel::line).reduced(4, 0);
    if (shouldDrawButtonAsDown)
        area.translate(0, Pixel::line);

    g.drawFittedText(button.getButtonText().toUpperCase(), area, juce::Justification::centred, 1, 0.8f);
}

// ---------------------------------------------------------------------------------------------
// Sliders

void ConsoleLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                          float minSliderPos, float maxSliderPos, const juce::Slider::SliderStyle style,
                                          juce::Slider& slider)
{
    if ((bool) slider.getProperties().getWithDefault("valueBar", false))
    {
        // Pixel value bar (see Pixel::makeValueBar): groove, centre notch for bipolar ranges,
        // gold fill from the centre (or the start), paper thumb.
        const bool onPaper = (bool) slider.getProperties().getWithDefault("onPaper", false);
        const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0
                             && !(bool) slider.getProperties().getWithDefault("fillFromStart", false);
        const auto captionColour = onPaper ? Theme::inkMuted : Theme::goldPale;
        const auto valueColour = onPaper ? Theme::inkHeading : Theme::goldLight;
        const auto fillColour = onPaper ? Theme::clay : Theme::goldLight;
        const int pos = juce::roundToInt(sliderPos);
        // "large" bars (the phone track page): everything twice the size for fingers.
        const int k = (bool) slider.getProperties().getWithDefault("large", false) ? 2 : 1;

        if (style == juce::Slider::LinearVertical)
        {
            const int cx = x + width / 2;
            juce::Rectangle<int> grooveRect(cx - 5 * k, y - 4, 10 * k, height + 8);
            Pixel::box(g, grooveRect, Theme::groove);
            const int origin = bipolar ? y + height / 2 : y + height;
            g.setColour(fillColour);
            g.fillRect(grooveRect.getX() + 2, juce::jmin(origin, pos), grooveRect.getWidth() - 4, std::abs(pos - origin));
            if (bipolar)
            {
                g.setColour(captionColour);
                g.fillRect(grooveRect.getX() - 3, origin - 1, grooveRect.getWidth() + 6, 2);
            }
            juce::Rectangle<int> thumb(cx - 9 * k, pos - 3 * k, 18 * k, 6 * k); // slim, so the fill behind it stays visible
            Pixel::frame(g, thumb, Theme::paperLight);
            return;
        }

        const auto bounds = slider.getLocalBounds().withSizeKeepingCentre(slider.getWidth(),
            Pixel::touchUi ? juce::jmin(slider.getHeight(), 28 * k) : slider.getHeight());
        g.setColour(captionColour);
        g.setFont(Pixel::uiFont(k == 2 ? 13.0f : 8.0f));
        g.drawText(slider.getProperties().getWithDefault("caption", "").toString(), bounds.getX(), bounds.getY(), 44 * k * 2, 10 * k,
                   juce::Justification::centredLeft, false);
        g.setColour(valueColour);
        g.setFont(Pixel::displayFont(8.0f * (float) k));
        g.drawText(slider.getTextFromValue(slider.getValue()), bounds.getRight() - 40 * k * 2, bounds.getY() + 1, 40 * k * 2, 9 * k,
                   juce::Justification::centredRight, false);

        const int grooveY = bounds.getY() + 13 * k + (k - 1) * 4;
        juce::Rectangle<int> grooveRect(x - 4, grooveY, width + 8, 10 * k);
        Pixel::box(g, grooveRect, Theme::groove);

        const int origin = bipolar ? x + width / 2 : x;
        g.setColour(fillColour);
        g.fillRect(juce::jmin(origin, pos), grooveRect.getY() + 2, std::abs(pos - origin), grooveRect.getHeight() - 4);
        if (bipolar)
        {
            g.setColour(captionColour);
            g.fillRect(origin - 1, grooveRect.getY() - 3, 2, grooveRect.getHeight() + 6);
        }

        juce::Rectangle<int> thumb(pos - 4 * k, grooveRect.getCentreY() - 9 * k, 8 * k, 18 * k);
        Pixel::frame(g, thumb, Theme::paperLight);
        return;
    }

    if (style == juce::Slider::LinearVertical)
    {
        // Groove + wide fader cap with a centre line.
        const int cx = x + width / 2;
        Pixel::box(g, {cx - 4, y, 8, height}, Theme::groove);

        const int capW = juce::jmin(width, 28);
        const int capH = 14;
        const int capY = juce::roundToInt(sliderPos) - capH / 2;
        juce::Rectangle<int> cap(cx - capW / 2, capY, capW, capH);
        Pixel::frame(g, cap, Theme::wood);
        g.setColour(Theme::textOnWood);
        g.fillRect(cap.getX() + 4, cap.getCentreY() - 1, cap.getWidth() - 8, 2);
        return;
    }

    if (style == juce::Slider::LinearHorizontal || style == juce::Slider::LinearBar)
    {
        // Groove, gold fill up to the value, paper cap.
        const int cy = y + height / 2;
        juce::Rectangle<int> grooveRect(x, cy - 5, width, 10);
        Pixel::box(g, grooveRect, Theme::groove);
        const int pos = juce::roundToInt(sliderPos);
        g.setColour(Theme::gold);
        g.fillRect(grooveRect.getX() + 2, grooveRect.getY() + 2, juce::jmax(0, pos - grooveRect.getX() - 2), grooveRect.getHeight() - 4);

        juce::Rectangle<int> cap(pos - 6, cy - 9, 12, 18);
        Pixel::frame(g, cap, Theme::paperLight);
        return;
    }

    LookAndFeel_V4::drawLinearSlider(g, x, y, width, height, sliderPos, minSliderPos, maxSliderPos, style, slider);
}

void ConsoleLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int width, int height, float sliderPos,
                                          float, float, juce::Slider& slider)
{
    // 8 LEDs on a 270-degree ring (same geometry as the mockup), lit up to the value; bipolar
    // sliders (range straddling 0, e.g. pan / EQ gain) light outward from the centre instead.
    static constexpr int pts[8][2] = {{3, 20}, {1, 13}, {3, 6}, {9, 2}, {17, 2}, {23, 6}, {25, 13}, {23, 20}};

    const bool onPaper = (bool) slider.getProperties().getWithDefault("onPaper", false);
    const auto lit = Theme::goldLight;
    const auto litOnPaper = Theme::clay;
    const auto off = onPaper ? Theme::ledOffPaper : Theme::ledOff;

    // Design grid is 28x26 units with a 2-unit margin; draw at the largest integer scale that fits.
    const int scale = juce::jmax(1, juce::jmin(width / 32, height / 30));
    const int ox = x + (width - 32 * scale) / 2 + 2 * scale;
    const int oy = y + (height - 30 * scale) / 2 + 2 * scale;

    const bool bipolar = slider.getMinimum() < 0.0 && slider.getMaximum() > 0.0;
    const float zeroPos = bipolar ? (float) ((0.0 - slider.getMinimum()) / (slider.getMaximum() - slider.getMinimum())) : 0.0f;

    for (int i = 0; i < 8; ++i)
    {
        const float centre = ((float) i + 0.5f) / 8.0f;
        bool on;
        if (bipolar)
            on = sliderPos >= zeroPos ? (centre >= zeroPos - 0.0625f && centre <= sliderPos + 0.0001f)
                                      : (centre <= zeroPos + 0.0625f && centre >= sliderPos - 0.0001f);
        else
            on = centre <= sliderPos + 0.0001f && sliderPos > 0.001f;

        const int px = ox + pts[i][0] * scale;
        const int py = oy + pts[i][1] * scale;
        g.setColour(Theme::ink);
        g.fillRect(px - 2 * scale, py - 2 * scale, 6 * scale, 6 * scale);
        g.setColour(on ? (onPaper ? litOnPaper : lit) : off);
        g.fillRect(px - scale, py - scale, 4 * scale, 4 * scale);
    }

    // Cap
    g.setColour(Theme::ink);
    g.fillRect(ox + 8 * scale, oy + 7 * scale, 12 * scale, 12 * scale);
    g.setColour(Theme::wood);
    g.fillRect(ox + 10 * scale, oy + 9 * scale, 8 * scale, 8 * scale);
    g.setColour(Theme::woodHover);
    g.fillRect(ox + 10 * scale, oy + 9 * scale, 8 * scale, 2 * scale);
}

// ---------------------------------------------------------------------------------------------
// Fields

void ConsoleLookAndFeel::drawComboBox(juce::Graphics& g, int width, int height, bool isButtonDown,
                                      int, int, int, int, juce::ComboBox& box)
{
    juce::Rectangle<int> r(0, 0, width, height);
    Pixel::box(g, r, box.hasKeyboardFocus(true) || isButtonDown ? Theme::fieldFocus : box.findColour(juce::ComboBox::backgroundColourId));

    // Pixel down-arrow
    const int ax = width - 14, ay = height / 2 - 2;
    g.setColour(box.findColour(juce::ComboBox::arrowColourId));
    g.fillRect(ax, ay, 8, 2);
    g.fillRect(ax + 2, ay + 2, 4, 2);
}

juce::Font ConsoleLookAndFeel::getComboBoxFont(juce::ComboBox& box)
{
    return Pixel::uiFont(juce::jmin(12.0f, (float) box.getHeight() * 0.55f));
}

void ConsoleLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(4, 1, box.getWidth() - 20, box.getHeight() - 2);
    label.setFont(getComboBoxFont(box));
}

void ConsoleLookAndFeel::fillTextEditorBackground(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour(editor.hasKeyboardFocus(true) && !editor.isReadOnly() ? Theme::fieldFocus
                                                                       : editor.findColour(juce::TextEditor::backgroundColourId));
    g.fillRect(0, 0, width, height);
}

void ConsoleLookAndFeel::drawTextEditorOutline(juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    if (!editor.isEnabled())
        return;

    const auto outline = editor.findColour(editor.hasKeyboardFocus(true) ? juce::TextEditor::focusedOutlineColourId
                                                                          : juce::TextEditor::outlineColourId);
    if (outline.isTransparent())
        return;

    g.setColour(outline);
    g.drawRect(0, 0, width, height, Pixel::line);
}

juce::Font ConsoleLookAndFeel::getLabelFont(juce::Label& label)
{
    return label.getFont();
}

// ---------------------------------------------------------------------------------------------
// Menus

void ConsoleLookAndFeel::drawPopupMenuBackground(juce::Graphics& g, int width, int height)
{
    g.fillAll(findColour(juce::PopupMenu::backgroundColourId));
    g.setColour(Theme::ink);
    g.drawRect(0, 0, width, height, Pixel::line);
    g.setColour(Theme::selectedBorder);
    g.drawRect(Pixel::line, Pixel::line, width - 2 * Pixel::line, height - 2 * Pixel::line, Pixel::line);
}

void ConsoleLookAndFeel::getIdealPopupMenuItemSize(const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                                   int& idealWidth, int& idealHeight)
{
    LookAndFeel_V4::getIdealPopupMenuItemSize(text, isSeparator, standardMenuItemHeight, idealWidth, idealHeight);
    if (Pixel::touchUi && !isSeparator)
    {
        idealHeight = juce::jmax(idealHeight, 40); // finger-sized rows (take/track menus, project list)
        idealWidth = juce::jmax(idealWidth + 24, 220);
    }
}

juce::Font ConsoleLookAndFeel::getPopupMenuFont()
{
    return Pixel::uiFont(13.0f);
}

void ConsoleLookAndFeel::drawMenuBarBackground(juce::Graphics& g, int width, int height, bool, juce::MenuBarComponent&)
{
    g.fillAll(Theme::menuBar);
    g.setColour(Theme::ink);
    g.fillRect(0, height - Pixel::line, width, Pixel::line);
}

juce::Font ConsoleLookAndFeel::getMenuBarFont(juce::MenuBarComponent&, int, const juce::String&)
{
    return Pixel::uiFont(11.0f);
}

void ConsoleLookAndFeel::drawMenuBarItem(juce::Graphics& g, int width, int height, int, const juce::String& itemText,
                                         bool isMouseOverItem, bool isMenuOpen, bool, juce::MenuBarComponent&)
{
    if (isMenuOpen || isMouseOverItem)
    {
        g.setColour(isMenuOpen ? Theme::goldLight : Theme::wood);
        g.fillRect(0, 0, width, height - Pixel::line);
    }

    g.setColour(isMenuOpen ? Theme::ink : Theme::textOnWood);
    g.setFont(Pixel::uiFont(11.0f));
    g.drawFittedText(itemText.toUpperCase(), 0, 0, width, height - Pixel::line, juce::Justification::centred, 1);
}

// ---------------------------------------------------------------------------------------------
// Misc

void ConsoleLookAndFeel::drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height,
                                       bool isScrollbarVertical, int thumbStartPosition, int thumbSize,
                                       bool isMouseOver, bool isMouseDown)
{
    g.setColour(Theme::woodDark);
    g.fillRect(x, y, width, height);

    if (thumbSize <= 0)
        return;

    juce::Rectangle<int> thumb = isScrollbarVertical ? juce::Rectangle<int>(x, thumbStartPosition, width, thumbSize)
                                                     : juce::Rectangle<int>(thumbStartPosition, y, thumbSize, height);
    Pixel::frame(g, thumb.reduced(1), isMouseDown ? Theme::gold : (isMouseOver ? Theme::woodHover : Theme::wood));
}

void ConsoleLookAndFeel::drawTooltip(juce::Graphics& g, const juce::String& text, int width, int height)
{
    Pixel::box(g, {0, 0, width, height}, Theme::paperLight);
    g.setColour(Theme::inkHeading);
    g.setFont(Pixel::uiFont(12.0f));
    g.drawFittedText(text, 6, 2, width - 12, height - 4, juce::Justification::centredLeft, 3);
}

juce::Rectangle<int> ConsoleLookAndFeel::getTooltipBounds(const juce::String& tipText, juce::Point<int> screenPos,
                                                          juce::Rectangle<int> parentArea)
{
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(Pixel::uiFont(12.0f), tipText, 0.0f, 0.0f);
    const int w = juce::jmin(360, (int) glyphs.getBoundingBox(0, -1, true).getWidth() + 16);
    const int h = 24;
    return juce::Rectangle<int>(screenPos.x > parentArea.getCentreX() ? screenPos.x - (w + 12) : screenPos.x + 24,
                                screenPos.y > parentArea.getCentreY() ? screenPos.y - (h + 6) : screenPos.y + 6, w, h)
        .constrainedWithin(parentArea);
}

juce::Font ConsoleLookAndFeel::getAlertWindowTitleFont()   { return Pixel::displayFont(16.0f); }
juce::Font ConsoleLookAndFeel::getAlertWindowMessageFont() { return Pixel::uiFont(14.0f, false); }
juce::Font ConsoleLookAndFeel::getAlertWindowFont()        { return Pixel::uiFont(13.0f); }
