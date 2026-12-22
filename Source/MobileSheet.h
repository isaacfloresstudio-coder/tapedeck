#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PixelUI.h"
#include "Theme.h"
#include <functional>
#include <memory>

/**
 * Touch replacement for desktop dialog windows: a full-screen in-app page with a title bar and a
 * finger-sized CLOSE button, its content in a vertically scrolling viewport.
 *
 * Desktop dialogs (DialogWindow) close from their native title bar or Esc; on Android there is
 * neither, so a DialogWindow there can never be closed. The Android back gesture also closes
 * the sheet (MainComponent::handleBackButton).
 */
class MobileSheet : public juce::Component
{
public:
    static constexpr int barHeight = 56; // CLOSE is 44 px tall
    static constexpr int maxContentWidth = 760;

    std::function<void()> onClose;

    MobileSheet(const juce::String& titleText, std::unique_ptr<juce::Component> contentToOwn)
        : title(titleText.toUpperCase()), content(std::move(contentToOwn))
    {
        setOpaque(true);
        viewport.setScrollBarsShown(true, false);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::nonHover);
        viewport.setViewedComponent(content.get(), false);
        addAndMakeVisible(viewport);

        closeButton.setButtonText("CLOSE");
        closeButton.onClick = [this]
        {
            if (onClose)
                onClose();
        };
        addAndMakeVisible(closeButton);
    }

    ~MobileSheet() override
    {
        viewport.setViewedComponent(nullptr, false);
    }

    juce::Component* getContent() const noexcept { return content.get(); }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::woodDark);
        auto bar = getLocalBounds().removeFromTop(barHeight);
        g.setColour(Theme::wood);
        g.fillRect(bar);
        g.setColour(Theme::ink);
        g.fillRect(bar.removeFromBottom(Pixel::line));
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(16.0f));
        g.drawText(title, getLocalBounds().removeFromTop(barHeight).reduced(16, 0),
                   juce::Justification::centredLeft, false);
    }

    void resized() override
    {
        auto area = getLocalBounds();
        auto bar = area.removeFromTop(barHeight);
        closeButton.setBounds(bar.removeFromRight(140).reduced(6));
        viewport.setBounds(area.reduced(0, 6));

        // Content keeps its own height (it scrolls) and fills the width up to a readable cap.
        const int width = juce::jmin(maxContentWidth, viewport.getMaximumVisibleWidth() - 16);
        content->setSize(width, content->getHeight());
        content->setTopLeftPosition(juce::jmax(0, (viewport.getMaximumVisibleWidth() - width) / 2), 0);
    }

private:
    juce::String title;
    std::unique_ptr<juce::Component> content;
    juce::Viewport viewport;
    juce::TextButton closeButton;
};
