#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "Track.h"

class TimelineComponent;

/**
 * Visual representation of one clip (a placed region) on the timeline:
 * draws the waveform (via the track's AudioThumbnail, restricted to this
 * clip's source range) and lets you drag the body to move the clip
 * (snapped to the grid) or drag the edges to trim it.
 */
class ClipComponent : public juce::Component, private juce::ChangeListener
{
public:
    ClipComponent(Track& trackToDisplay, int clipIndexToDisplay, int trackRowIndexToUse, TimelineComponent& ownerTimeline);
    ~ClipComponent() override;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

    void refreshGain();
    Track& getTrack() noexcept { return track; }
    int getClipIndex() const noexcept { return clipIndex; }
    int getTrackRowIndex() const noexcept { return trackRowIndex; }

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    enum class DragMode
    {
        none,
        move,
        trimLeft,
        gain, trimRight
    };

    DragMode hitTest(int x) const;

    // Take switcher badge in the title strip (only when the clip holds several takes).
    juce::Rectangle<int> getTakeBadgeBounds() const;
    void selectTake(int index);
    void showClipMenu(double atSeconds); // takes (if any), split here, clip gain, track options

    bool gainStarted = false, editStarted = false;
    float gainStart = 0;
    int gainY() const;
    void setDraggedGain(float db);
    float displayedDb = 0;
    std::vector<float> cachedPeaks;
    double cachedOffset = -1, cachedLength = -1;
    Track& track;
    juce::AudioThumbnail* thumbnail = nullptr; // the clip's source file's (owned by the pool)
    int clipIndex;
    int trackRowIndex;
    TimelineComponent& owner;

    DragMode dragMode = DragMode::none;
    double startTimeAtDragStart = 0.0;
    double sourceOffsetAtDragStart = 0.0;
    double clipLengthAtDragStart = 0.0;

    static constexpr int edgeHandleWidth = 8;
    static constexpr double minClipLength = 0.05;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ClipComponent)
};
