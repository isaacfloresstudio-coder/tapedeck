#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"
#include "PixelUI.h"
#include "Theme.h"
#include <functional>

/**
 * Help > About TapeDeck: version, copyright, and the licence + third-party notices
 * (Resources/legal/*.txt, embedded so they always ship with the program - the AGPLv3
 * and the bundled libraries' licences require them).
 */
class AboutPanel : public juce::Component
{
public:
    AboutPanel()
    {
        text.setMultiLine(true, true);
        text.setReadOnly(true);
        text.setCaretVisible(false);
        text.setScrollbarsShown(true);
        text.setFont(Pixel::uiFont(13.0f, false));
        text.setColour(juce::TextEditor::backgroundColourId, Theme::paperLight);
        text.setColour(juce::TextEditor::textColourId, Theme::inkText);
        text.setColour(juce::TextEditor::outlineColourId, Theme::ink);
        text.setColour(juce::TextEditor::focusedOutlineColourId, Theme::ink);
        text.setText(resource("LICENSE.txt") + "\n\n" + resource("THIRD_PARTY_NOTICES.txt"), false);
        addAndMakeVisible(text);

        settingsLink.setTooltip("The opt-in update check lives in Settings > UPDATES");
        settingsLink.onClick = [this] { if (openSettings) openSettings(); };
        addChildComponent(settingsLink);
        setSize(640, 560);
    }

    /** Desktop: a link to Settings > UPDATES (the update check moved there). */
    void setSettingsLink(std::function<void()> onOpenSettings)
    {
        openSettings = std::move(onOpenSettings);
        settingsLink.setVisible(true);
        setSize(640, 560 + linkRowHeight);
        resized();
    }

    static juce::String versionLine()
    {
        if (auto* app = juce::JUCEApplication::getInstance())
            return "VERSION " + app->getApplicationVersion();
        return {};
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::woodDark);
        auto area = getLocalBounds().reduced(20).removeFromTop(headerHeight);
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(24.0f));
        g.drawText("TAPEDECK", area.removeFromTop(32), juce::Justification::centredLeft);
        g.setColour(Theme::textOnWood);
        g.setFont(Pixel::displayFont(8.0f));
        area.removeFromTop(8);
        g.drawText(versionLine(), area.removeFromTop(16), juce::Justification::centredLeft);
        g.drawText(juce::CharPointer_UTF8("\xc2\xa9 2026 ISAAC FLORES. FREE SOFTWARE (AGPLV3)."), area.removeFromTop(16), juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(20);
        area.removeFromTop(headerHeight + 8);
        if (settingsLink.isVisible())
        {
            settingsLink.setBounds(area.removeFromBottom(30).removeFromLeft(300));
            area.removeFromBottom(12);
        }
        text.setBounds(area);
    }

private:
    static constexpr int headerHeight = 80;
    static constexpr int linkRowHeight = 42;
    juce::TextEditor text;
    juce::TextButton settingsLink{"UPDATE CHECK: SETTINGS..."};
    std::function<void()> openSettings;

    static juce::String resource(const char* name)
    {
        for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
            if (juce::String(BinaryData::originalFilenames[i]) == name)
            {
                int size = 0;
                if (auto* data = BinaryData::getNamedResource(BinaryData::namedResourceList[i], size))
                    return juce::String::fromUTF8(data, size).replace("\r\n", "\n");
            }
        return {};
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AboutPanel)
};
