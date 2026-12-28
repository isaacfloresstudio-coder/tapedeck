#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "AudioEngine.h"
#include "ClipComponent.h"

/**
 * Ruler + one row per track, each showing that track's clip(s) - a track
 * may have zero, one, or several placed clips (e.g. after copy/paste).
 * Click the ruler to move the playhead; drag clips to move/trim them
 * (move snaps to the nearest beat, using the engine's tempo/time
 * signature). Ruler shows measure numbers with beat subdivisions.
 * Zoom via zoomIn()/zoomOut() or Ctrl+scroll wheel.
 */
class TimelineComponent : public juce::Component, public juce::FileDragAndDropTarget, private juce::Timer
{
public:
    explicit TimelineComponent(AudioEngine& audioEngine);

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

    // Lets external audio files (dragged in from File Explorer/Desktop) be dropped onto a track.
    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void fileDragEnter(const juce::StringArray& files, int x, int y) override;
    void fileDragMove(const juce::StringArray& files, int x, int y) override;
    void fileDragExit(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    void rebuildClips();
    void addNewPieces(Track&, int row, int first);
    void relayout();

    // Content shorter than this stretches to fill it (e.g. the viewport's own height), so the
    // dark timeline background extends all the way down instead of leaving a gap below the last
    // track when there are few tracks in a tall window. Has no effect once real content (track
    // count / song length) already exceeds it - scrolling still works normally.
    void setMinimumHeight(int newMinimumHeight);

    double getPixelsPerSecond() const noexcept { return pixelsPerSecond; }
    double snapSeconds(double seconds) const noexcept;

    void zoomIn();
    void zoomOut();
    int rulerBarStep() const; // 1, 2, 4... bars between numbered ruler lines at this zoom

    // Current ruler-drag selection (used as the loop region).
    bool freeEdit = false, rawWave = false;
    bool recordingNow() const { return engine.isRecording(); }
    bool hasRangeSelection() const noexcept { return hasSelection; }
    juce::Range<double> getRangeSelection() const noexcept { return selectedRange; }

    // Called by a ClipComponent right before it starts a move/trim drag, so the owner can push an
    // undo snapshot of the pre-drag state.
    std::function<void()> onBeforeClipEdit;
    void notifyBeforeClipEdit() { if (onBeforeClipEdit) onBeforeClipEdit(); }

    // Called when the user picks "Copy" from the right-click menu on a track row while a
    // ruler-drag range selection exists.
    std::function<void(int trackIndex, double fromSeconds, double toSeconds)> onCopyRangeRequested;

    // Called when the user picks "Paste" from the right-click menu on a track row - pastes
    // whatever's currently on the clipboard onto that track at the playhead/ruler marker.
    std::function<void(int trackIndex)> onPasteRequested;

    // Called when the user picks "Loop Fill" from the right-click menu on a track row.
    std::function<void(int trackIndex)> onLoopFillRequested;

    // Supplies whether Loop Fill has something to fill from (queried fresh each time the menu
    // opens, so this component never needs to own or cache the clipboard concept itself).
    std::function<bool()> hasClipboardForContextMenu;

    // Get/set the current paste-snap granularity (true = snap to measure, false = snap to beat),
    // shown as two ticked items in the right-click menu. Owned by MainComponent, not here -
    // mirrors hasClipboardForContextMenu.
    std::function<bool()> getPasteSnapToMeasure;
    std::function<void(bool snapToMeasure)> setPasteSnapToMeasure;

    // Called when files are dropped from outside the app onto a track row - the dropped file
    // paths, the target track row index (-1 if the drop landed outside any track row), and the
    // drop time position (already snapped to the beat grid).
    std::function<void(const juce::StringArray& filePaths, int trackIndex, double atSeconds)> onFilesDropped;

    // Shows a right-click context menu offering to copy the current ruler-drag selection from,
    // paste the clipboard onto, or loop-fill the clipboard onto the given track row, plus a
    // paste-snap granularity toggle. Called both from our own mouseDown (right-click on empty
    // track space) and from ClipComponent (right-click directly on a clip).
    void showTrackContextMenu(int trackRowIndex);

    // Selection for Copy / Paste / Delete: a track row, and optionally one clip on it.
    void selectClip(int trackRow, int clipIndex);
    void selectTrackRow(int trackRow);
    int getSelectedTrackRow() const noexcept { return selectedTrackRow; }
    int getSelectedClipIndex() const noexcept { return selectedClipIndex; }
    bool isClipSelected(int trackRow, int clipIndex) const noexcept { return trackRow == selectedTrackRow && clipIndex == selectedClipIndex; }
    std::function<void()> onSelectionChanged;
    // Clip / lane menu actions (owned by MainComponent).
    std::function<void()> onCopySelection, onPasteSelection, onDeleteSelection, onDeleteWholeClip;
    std::function<void(int trackIndex)> onLoopFillVaryRequested;

    /** The ruler stays at the top of the visible area: pass the viewport's vertical position. */
    void setRulerTop(int viewY);

    static constexpr int rulerHeight = 28;
    /** Track row height. 96 on desktop; touch sets it so exactly 3 rows fill the track area. */
    static inline int rowHeight = 96;

private:
    // The ruler, as its own strip on top of the clips so it can stay pinned while the lanes
    // scroll under it. Mouse events go to the timeline's own handlers.
    struct RulerStrip : public juce::Component
    {
        explicit RulerStrip(TimelineComponent& o) : owner(o) { setViewportIgnoreDragFlag(true); } // finger drags select, not scroll
        void paint(juce::Graphics& g) override { owner.paintRuler(g); }
        void mouseDown(const juce::MouseEvent& e) override { owner.mouseDown(e.getEventRelativeTo(&owner)); }
        void mouseDrag(const juce::MouseEvent& e) override { owner.mouseDrag(e.getEventRelativeTo(&owner)); }
        void mouseUp(const juce::MouseEvent& e) override { owner.mouseUp(e.getEventRelativeTo(&owner)); }
        TimelineComponent& owner;
    };
    void paintRuler(juce::Graphics& g);
    bool inRuler(int y) const noexcept { return y < rulerTop + rulerHeight; }
    int rowAt(int y) const noexcept { return inRuler(y) ? -1 : (y - rulerHeight) / rowHeight; }
    int rulerTop = 0;

    void timerCallback() override;
    void setPixelsPerSecond(double newValue);

    AudioEngine& engine;
    juce::OwnedArray<ClipComponent> clipComponents;
    RulerStrip rulerStrip{*this};

    double pixelsPerSecond = 100.0;
    double lastPaintedPlayheadSeconds = -1.0;
    int minimumContentHeight = 0;

    // Ruler-drag range selection - click-drag across the ruler to select a time range, then
    // right-click a track row to copy that track's audio within the range (an alternative to
    // typing measure numbers into the toolbar's Copy fields).
    int selectedTrackRow = -1, selectedClipIndex = -1;
    bool draggingRulerSelection = false;
    bool hasSelection = false;
    double rangeDragStartSeconds = 0.0;
    juce::Range<double> selectedRange;

    // External file drag (from Explorer/Desktop) hover state, for the target-row highlight.
    bool isDraggingFiles = false;
    int fileDropTrackRow = -1;
    double fileDropSeconds = 0.0;

    static constexpr double minPixelsPerSecond = 1.0; // a 10 min song fits in 600 px
    static constexpr double maxPixelsPerSecond = 500.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(TimelineComponent)
};
