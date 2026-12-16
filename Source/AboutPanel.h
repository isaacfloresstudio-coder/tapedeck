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

        autoCheck.setButtonText("Check for updates when TapeDeck starts");
        autoCheck.setColour(juce::ToggleButton::textColourId, Theme::textOnWood);
        autoCheck.setColour(juce::ToggleButton::tickColourId, Theme::goldLight);
        autoCheck.onClick = [this] { if (setAutoCheck) setAutoCheck(autoCheck.getToggleState()); };
        checkNow.onClick = [this] { if (checkUpdatesNow) checkUpdatesNow(); };
        updateNote.setText("Asks GitHub for the latest version number. Nothing else is sent.", juce::dontSendNotification);
        updateNote.setFont(Pixel::uiFont(12.0f, false));
        updateNote.setColour(juce::Label::textColourId, Theme::textOnWood.withAlpha(0.75f));
        addChildComponent(autoCheck);
        addChildComponent(checkNow);
        addChildComponent(updateNote);
        setSize(640, 560);
    }

    /** Show the update controls (desktop builds). */
    void setUpdateControls(bool checkAtStart, std::function<void(bool)> onAutoChange, std::function<void()> onCheckNow)
    {
        setAutoCheck = std::move(onAutoChange);
        checkUpdatesNow = std::move(onCheckNow);
        autoCheck.setToggleState(checkAtStart, juce::dontSendNotification);
        for (auto* c : std::initializer_list<juce::Component*>{&autoCheck, &checkNow, &updateNote})
            c->setVisible(true);
        setSize(640, 560 + updateRowsHeight);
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
        if (autoCheck.isVisible())
        {
            auto rows = area.removeFromBottom(updateRowsHeight - 12);
            area.removeFromBottom(12);
            auto top = rows.removeFromTop(30);
            checkNow.setBounds(top.removeFromRight(120));
            autoCheck.setBounds(top);
            updateNote.setBounds(rows.removeFromTop(20));
        }
        text.setBounds(area);
    }

private:
    static constexpr int headerHeight = 80;
    static constexpr int updateRowsHeight = 64;
    juce::TextEditor text;
    juce::ToggleButton autoCheck;
    juce::TextButton checkNow{"Check now"};
    juce::Label updateNote;
    std::function<void(bool)> setAutoCheck;
    std::function<void()> checkUpdatesNow;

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
