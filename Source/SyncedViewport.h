#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/**
 * juce::Viewport reports scroll position by having subclasses override its own
 * visibleAreaChanged() (there's no separate Viewport::Listener in this JUCE version) - this
 * just forwards that to a std::function so two viewports' scroll positions can be synced
 * without writing a one-off subclass for each.
 */
class SyncedViewport : public juce::Viewport
{
public:
    std::function<void(const juce::Rectangle<int>&)> onVisibleAreaChanged;

    void visibleAreaChanged(const juce::Rectangle<int>& newVisibleArea) override
    {
        juce::Viewport::visibleAreaChanged(newVisibleArea);

        if (onVisibleAreaChanged)
            onVisibleAreaChanged(newVisibleArea);
    }
};
