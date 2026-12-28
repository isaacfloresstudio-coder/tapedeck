#include "TimelineComponent.h"
#include "PixelUI.h"
#include <cmath>

TimelineComponent::TimelineComponent(AudioEngine& audioEngine) : engine(audioEngine)
{
    addAndMakeVisible(rulerStrip);
    rebuildClips();
    startTimerHz(30);
}

double TimelineComponent::snapSeconds(double seconds) const noexcept
{
    return freeEdit ? seconds : engine.getMusicalTime().snapToBeat(seconds);
}

void TimelineComponent::setMinimumHeight(int newMinimumHeight)
{
    minimumContentHeight = newMinimumHeight;
}

void TimelineComponent::rebuildClips()
{
    clipComponents.clear();
    // Clip indices change on edits: keep the clip selection only if it still exists.
    if (auto* t = engine.getTrack(selectedTrackRow); t == nullptr || selectedClipIndex >= t->getNumClips())
        selectedClipIndex = -1;

    for (int trackIndex = 0; trackIndex < engine.getNumTracks(); ++trackIndex)
    {
        auto* track = engine.getTrack(trackIndex);
        for (int c = 0; c < track->getNumClips(); ++c)
        {
            auto* clip = clipComponents.add(new ClipComponent(*track, c, trackIndex, *this));
            addAndMakeVisible(clip);
        }
    }

    relayout();
}

void TimelineComponent::addNewPieces(Track& track, int row, int first)
{
    // Keep the original middle component alive while it owns mouse capture.
    for (int i = first; i < track.getNumClips(); ++i)
        addAndMakeVisible(clipComponents.add(new ClipComponent(track, i, row, *this)));
    relayout();
}

void TimelineComponent::relayout()
{
    const int numTracks = engine.getNumTracks();

    double contentEndSeconds = juce::jmax(30.0, engine.getMusicalTime().songLengthSeconds());
    for (auto* cc : clipComponents)
    {
        auto& track = cc->getTrack();
        const auto& clip = track.getClip(cc->getClipIndex());
        contentEndSeconds = juce::jmax(contentEndSeconds, clip.startTime + track.getClipEffectiveLength(cc->getClipIndex()) + 10.0);
    }

    // At least as wide as the view, so zoomed far out the ruler and grid still run edge to edge.
    int minWidth = 0;
    if (auto* viewport = findParentComponentOfClass<juce::Viewport>())
        minWidth = viewport->getMaximumVisibleWidth();
    setSize(juce::jmax(minWidth, (int) (contentEndSeconds * pixelsPerSecond)), juce::jmax(minimumContentHeight, rulerHeight + numTracks * rowHeight));

    for (auto* cc : clipComponents)
    {
        auto& track = cc->getTrack();
        const auto& clip = track.getClip(cc->getClipIndex());
        const int x = (int) (clip.startTime * pixelsPerSecond);
        const int w = juce::jmax(4, (int) (track.getClipEffectiveLength(cc->getClipIndex()) * pixelsPerSecond));
        const int y = rulerHeight + cc->getTrackRowIndex() * rowHeight;

        cc->setBounds(x, y + 6, w, rowHeight - 14);
    }

    rulerTop = juce::jlimit(0, juce::jmax(0, getHeight() - rulerHeight), rulerTop);
    rulerStrip.setBounds(0, rulerTop, getWidth(), rulerHeight);
    rulerStrip.toFront(false);
    repaint();
}

void TimelineComponent::setRulerTop(int viewY)
{
    if (viewY == rulerTop)
        return;
    rulerTop = juce::jmax(0, viewY);
    rulerStrip.setTopLeftPosition(0, rulerTop);
    repaint(); // the playhead head and selection band follow it
}

void TimelineComponent::resized()
{
    // Bounds are driven by relayout() (called whenever tracks/clips change), not by the
    // parent resizing us - our size is content-driven so we can scroll inside a Viewport.
}

void TimelineComponent::paint(juce::Graphics& g)
{
    const auto& mt = engine.getMusicalTime();
    const double secondsPerBeat = mt.secondsPerBeat();
    const double secondsPerMeasure = mt.secondsPerMeasure();
    const int numTracks = engine.getNumTracks();

    // Lanes: alternating paper rows, a 2px card-border separator under each.
    g.fillAll(Theme::paper);
    for (int i = 0; i < numTracks; ++i)
    {
        const int y = rulerHeight + i * rowHeight;
        if (i % 2 == 1)
        {
            g.setColour(Theme::paperLight);
            g.fillRect(0, y, getWidth(), rowHeight);
        }
        g.setColour(Theme::borderCard);
        g.fillRect(0, y + rowHeight - Pixel::line, getWidth(), Pixel::line);
    }

    // Beat / bar grid through the lanes (bars darker), drawn before the clips sit on top.
    if (secondsPerBeat * pixelsPerSecond >= 6.0)
    {
        g.setColour(Theme::borderCard.withAlpha(0.45f));
        for (double t = 0.0; t * pixelsPerSecond < getWidth(); t += secondsPerBeat)
            g.fillRect((int) std::round(t * pixelsPerSecond), rulerHeight, Pixel::line, getHeight() - rulerHeight);
    }
    // Zoomed far out, only every Nth bar gets a line - the same bars the ruler numbers.
    const int barStep = rulerBarStep();
    g.setColour(Theme::inkMuted.withAlpha(0.35f));
    for (double t = 0.0; t * pixelsPerSecond < getWidth(); t += secondsPerMeasure * barStep)
        g.fillRect((int) std::round(t * pixelsPerSecond), rulerHeight, Pixel::line, getHeight() - rulerHeight);

}

void TimelineComponent::paintRuler(juce::Graphics& g)
{
    // Drawn by the pinned ruler strip, in its own coordinates (same width as the timeline).
    const auto& mt = engine.getMusicalTime();
    const double secondsPerBeat = mt.secondsPerBeat();
    const double secondsPerMeasure = mt.secondsPerMeasure();

    // Ruler: card strip, ink bar lines with pixel-font bar numbers, small beat ticks.
    g.setColour(Theme::paperCard);
    g.fillRect(0, 0, getWidth(), rulerHeight);
    g.setColour(Theme::ink);
    g.fillRect(0, rulerHeight - Pixel::line, getWidth(), Pixel::line);

    // Zoomed out, bars are numbered and lined every 2nd/4th/8th... bar (1, 3, 5... then
    // 1, 5, 9...); the bars in between keep a short tick while there's room for one, and beat
    // ticks disappear once they'd be closer than 6 px.
    g.setFont(Pixel::displayFont(8.0f));
    const int barStep = rulerBarStep();
    const double measurePx = secondsPerMeasure * pixelsPerSecond;
    const bool showBeats = secondsPerBeat * pixelsPerSecond >= 6.0;
    int measureNumber = 1;
    for (double t = 0.0; t * pixelsPerSecond < getWidth(); t += secondsPerMeasure, ++measureNumber)
    {
        const int x = (int) std::round(t * pixelsPerSecond);
        if ((measureNumber - 1) % barStep != 0)
        {
            if (measurePx >= 4.0)
            {
                g.setColour(Theme::borderCard);
                g.fillRect(x, rulerHeight - 8, Pixel::line, 6);
            }
            continue;
        }

        g.setColour(Theme::inkMuted);
        g.fillRect(x, 0, Pixel::line, rulerHeight - Pixel::line);
        g.setColour(Theme::inkHeading);
        g.drawText(juce::String(measureNumber), x + 4, 4, 48, 10, juce::Justification::centredLeft, false);

        if (!showBeats)
            continue;
        g.setColour(Theme::borderCard);
        for (int b = 1; b < mt.beatsPerMeasure; ++b)
        {
            const int bx = (int) std::round((t + b * secondsPerBeat) * pixelsPerSecond);
            if (bx < getWidth())
                g.fillRect(bx, rulerHeight - 8, Pixel::line, 6);
        }
    }

    // Loop region: gold band in the ruler with ink end caps (also shows a take-mode cycle).
    if (engine.isLoopEnabled())
    {
        const int lx1 = (int) std::round(engine.getLoopStartSeconds() * pixelsPerSecond);
        const int lx2 = (int) std::round(engine.getLoopEndSeconds() * pixelsPerSecond);
        juce::Rectangle<int> band(lx1, 14, juce::jmax(4, lx2 - lx1), 6);
        Pixel::box(g, band, engine.isTakeRecording() ? Theme::recHot : Theme::goldLight, Theme::ink, 1);
        g.setColour(Theme::ink);
        g.fillRect(lx1, 10, Pixel::line, rulerHeight - 12);
        g.fillRect(lx2 - Pixel::line, 10, Pixel::line, rulerHeight - 12);
    }

}

void TimelineComponent::paintOverChildren(juce::Graphics& g)
{
    const int numTracks = engine.getNumTracks();

    // Live "recording in progress": rec-red box from the record start to the playhead - or, in
    // take mode, the take window itself, filling as the take is played, labelled with the take.
    if (engine.isRecording())
    {
        const bool takeMode = engine.isTakeRecording();
        const auto status = engine.getTakeStatus();
        const double recStart = engine.getRecordStartSeconds();
        const double playhead = engine.getPlayheadSeconds();

        for (int trackIndex = 0; trackIndex < numTracks; ++trackIndex)
        {
            auto* track = engine.getTrack(trackIndex);
            if (!track->isRecording())
                continue;

            const int x1 = (int) (recStart * pixelsPerSecond);
            const int y = rulerHeight + trackIndex * rowHeight;

            auto drawCapture = [&](juce::Rectangle<int> area)
            {
                const auto visible = area.withTrimmedTop(16).reduced(2).getIntersection(g.getClipBounds());
                const int mid = area.getCentreY() + 8;
                const float scale = rawWave ? 1.0f : juce::Decibels::decibelsToGain(track->getMixer().getGainDb());
                g.setColour(Theme::recPale);
                for (int x = visible.getX(); x < visible.getRight(); x += 3)
                {
                    const double from = engine.captureOffset() + (x - x1) / pixelsPerSecond;
                    float peak = 0;
                    for (double t = from; t < from + 3.0 / pixelsPerSecond; t += 0.01)
                        peak = juce::jmax(peak, track->capturePeak(t));
                    const int h = juce::jmax(1, juce::roundToInt(juce::jmin(1.0f, peak * scale) * (float) (area.getHeight()/2 - 10)));
                    g.fillRect(x, mid - h, 2, h * 2);
                }
            };
            if (takeMode)
            {
                const int x2 = (int) (engine.getTakeRecordEndSeconds() * pixelsPerSecond);
                juce::Rectangle<int> window(x1, y + 6, juce::jmax(6, x2 - x1), rowHeight - 12);
                Pixel::box(g, window, status.recording ? Theme::rec.withAlpha(0.35f) : Theme::ink.withAlpha(0.12f), Theme::rec);
                if (status.recording)
                {
                    const int px = (int) (playhead * pixelsPerSecond);
                    Pixel::box(g, window.withRight(juce::jlimit(x1 + 6, x2, px)), Theme::rec);
                }
                g.setColour(Theme::ink.withAlpha(0.45f));
                g.fillRect(window.reduced(Pixel::line).removeFromTop(14));
                g.setColour(Theme::recPale);
                g.setFont(Pixel::uiFont(10.0f));
                if (status.recording) drawCapture(window.withRight((int) (playhead * pixelsPerSecond)));
                const auto label = status.recording ? "TAKE " + juce::String(status.takeNumber) + " - REC"
                                                    : "NEXT: TAKE " + juce::String(status.takeNumber) + " IN " + juce::String(status.beatsUntilNextTake);
                if (window.getWidth() > 60)
                    g.drawText(label, window.reduced(6, 2).removeFromTop(14), juce::Justification::centredLeft, false);
            }
            else
            {
                const int x2 = (int) (playhead * pixelsPerSecond);
                juce::Rectangle<int> take(x1, y + 6, juce::jmax(6, x2 - x1), rowHeight - 12);
                Pixel::box(g, take, Theme::rec);
                g.setColour(Theme::ink.withAlpha(0.45f));
                g.fillRect(take.reduced(Pixel::line).removeFromTop(14));
                g.setColour(Theme::recPale);
                g.setFont(Pixel::uiFont(10.0f));
                drawCapture(take);
                if (take.getWidth() > 40)
                    g.drawText("REC", take.reduced(6, 2).removeFromTop(14), juce::Justification::centredLeft, false);
            }
        }
    }

    // Ruler-drag range selection - a gold band across the full height with ink edges, so it's
    // clear at a glance which range a right-click Copy would use.
    if (hasSelection)
    {
        const int selX1 = (int) (selectedRange.getStart() * pixelsPerSecond);
        const int selX2 = (int) (selectedRange.getEnd() * pixelsPerSecond);

        g.setColour(Theme::goldLight.withAlpha(0.22f));
        g.fillRect(selX1, 0, juce::jmax(1, selX2 - selX1), getHeight());
        g.setColour(Theme::gold);
        g.fillRect(selX1, rulerTop + 6, juce::jmax(1, selX2 - selX1), 6);
        g.setColour(Theme::ink);
        g.fillRect(selX1, 0, Pixel::line, getHeight());
        g.fillRect(selX2 - Pixel::line, 0, Pixel::line, getHeight());
    }

    // External file drag hover - highlight the target row and show where the file would land.
    if (isDraggingFiles && fileDropTrackRow >= 0 && fileDropTrackRow < engine.getNumTracks())
    {
        const int y = rulerHeight + fileDropTrackRow * rowHeight;
        g.setColour(Theme::goldLight.withAlpha(0.30f));
        g.fillRect(0, y, getWidth(), rowHeight);

        const int dropX = (int) (fileDropSeconds * pixelsPerSecond);
        g.setColour(Theme::ink);
        g.fillRect(dropX - 1, y, 4, rowHeight);
        g.setColour(Theme::gold);
        g.fillRect(dropX, y, 2, rowHeight);
    }

    // Marker: where Play starts and Pause/Stop return to. A dark-gold flag in the ruler plus a
    // faint line through the lanes; it only shows apart from the playhead while playing.
    const int mx = (int) (engine.getMarkerSeconds() * pixelsPerSecond);
    g.setColour(Theme::gold.withAlpha(0.55f));
    g.fillRect(mx - 3, rulerTop + rulerHeight, Pixel::line, getHeight());
    Pixel::glyph(g, {"kkkkkkk",
                     "k#####k",
                     "kk###kk",
                     " kk#kk ",
                     "  kkk  "},
                 {mx - 9, rulerTop + rulerHeight - 12, 14, 10}, Theme::gold, Theme::gold, 2);

    // Playhead: 2px ink + 2px gold line with a gold pentagon head in the ruler.
    const int x = (int) (engine.getPlayheadSeconds() * pixelsPerSecond);
    g.setColour(Theme::ink);
    g.fillRect(x - 1, 0, Pixel::line, getHeight());
    g.setColour(Theme::goldLight);
    g.fillRect(x - 3, 0, Pixel::line, getHeight());

    // Head sits in the lower half of the ruler, below the bar numbers.
    Pixel::glyph(g, {"kkkkkkk",
                     "k#####k",
                     "kk###kk",
                     " kk#kk ",
                     "  kkk  "},
                 {x - 9, rulerTop + rulerHeight - 12, 14, 10}, Theme::goldLight, Theme::recPale, 2);
}

void TimelineComponent::mouseDown(const juce::MouseEvent& e)
{
    if (e.mods.isRightButtonDown())
    {
        if (!inRuler(e.y))
            showTrackContextMenu(rowAt(e.y));
        return;
    }

    if (!inRuler(e.y))
    {
        // Empty lane: select that track (paste target) and put the marker there (while playing,
        // playback jumps to it).
        selectTrackRow(rowAt(e.y));
        if (!engine.isRecording())
        {
            engine.setMarkerSeconds(snapSeconds(juce::jmax(0.0, e.x / pixelsPerSecond)));
            repaint();
        }
        return;
    }

    if (inRuler(e.y))
    {
        draggingRulerSelection = true;
        hasSelection = false;
        rangeDragStartSeconds = snapSeconds(juce::jmax(0.0, e.x / pixelsPerSecond));
        if (!engine.isRecording())
            engine.setMarkerSeconds(rangeDragStartSeconds);
        repaint();
    }
}

void TimelineComponent::mouseDrag(const juce::MouseEvent& e)
{
    if (!draggingRulerSelection)
        return;

    const double dragSeconds = snapSeconds(juce::jmax(0.0, e.x / pixelsPerSecond));

    if (std::abs(dragSeconds - rangeDragStartSeconds) < 1.0e-9)
    {
        hasSelection = false;
    }
    else
    {
        selectedRange = juce::Range<double>(juce::jmin(rangeDragStartSeconds, dragSeconds),
                                             juce::jmax(rangeDragStartSeconds, dragSeconds));
        hasSelection = true;
    }

    repaint();
}

void TimelineComponent::mouseUp(const juce::MouseEvent& e)
{
    draggingRulerSelection = false;

    if (Pixel::isLongPress(e) && !inRuler(e.getMouseDownY()))
        showTrackContextMenu(rowAt(e.getMouseDownY()));
}

void TimelineComponent::selectClip(int trackRow, int clipIndex)
{
    selectedTrackRow = trackRow;
    selectedClipIndex = clipIndex;
    for (auto* child : getChildren())
        child->repaint();
    if (onSelectionChanged)
        onSelectionChanged();
}

void TimelineComponent::selectTrackRow(int trackRow)
{
    selectClip(juce::isPositiveAndBelow(trackRow, engine.getNumTracks()) ? trackRow : -1, -1);
}

void TimelineComponent::showTrackContextMenu(int trackRowIndex)
{
    if (trackRowIndex < 0 || trackRowIndex >= engine.getNumTracks())
        return;

    auto* track = engine.getTrack(trackRowIndex);
    const auto range = selectedRange;
    const bool canCopy = hasSelection;
    const bool canFill = hasClipboardForContextMenu && hasClipboardForContextMenu();
    const bool snapToMeasure = getPasteSnapToMeasure ? getPasteSnapToMeasure() : true;
    const auto markerPosition = engine.getMusicalTime().formatPosition(engine.getMarkerSeconds());

    juce::PopupMenu menu;
    menu.addItem(1, "Copy selection from " + track->getName() + "   (Ctrl+C)", canCopy);
    menu.addItem(2, "Paste onto " + track->getName() + " at " + markerPosition + "   (Ctrl+V)", canFill);
    menu.addItem(3, "Loop Fill onto " + track->getName(), canFill);
    menu.addItem(6, "Loop Fill - vary takes (copy 1 plays take 2, then 3...)", canFill);
    menu.addSeparator();
    menu.addItem(7, "Free editing (no beat snap)", true, freeEdit);
    menu.addItem(8, "Raw waveforms", true, rawWave);
    menu.addItem(4, "Paste: Measure", true, snapToMeasure);
    menu.addItem(5, "Paste: Beat", true, !snapToMeasure);

    menu.showMenuAsync(juce::PopupMenu::Options(), [this, trackRowIndex, range, canCopy, canFill](int result)
    {
        if (result == 7) freeEdit = !freeEdit;
        if (result == 8) { rawWave = !rawWave; repaint(); }
        if (result == 1 && canCopy && onCopyRangeRequested)
            onCopyRangeRequested(trackRowIndex, range.getStart(), range.getEnd());
        else if (result == 2 && onPasteRequested)
            onPasteRequested(trackRowIndex);
        else if (result == 3 && canFill && onLoopFillRequested)
            onLoopFillRequested(trackRowIndex);
        else if (result == 6 && canFill && onLoopFillVaryRequested)
            onLoopFillVaryRequested(trackRowIndex);
        else if (result == 4 && setPasteSnapToMeasure)
            setPasteSnapToMeasure(true);
        else if (result == 5 && setPasteSnapToMeasure)
            setPasteSnapToMeasure(false);
    });
}

bool TimelineComponent::isInterestedInFileDrag(const juce::StringArray& files)
{
    const auto wildcard = engine.getFormatManager().getWildcardForAllFormats();

    for (auto& f : files)
        if (juce::File(f).hasFileExtension(wildcard))
            return true;

    return false;
}

void TimelineComponent::fileDragEnter(const juce::StringArray& files, int x, int y)
{
    fileDragMove(files, x, y);
}

void TimelineComponent::fileDragMove(const juce::StringArray&, int x, int y)
{
    isDraggingFiles = true;
    fileDropTrackRow = rowAt(y);
    fileDropSeconds = snapSeconds(juce::jmax(0.0, x / pixelsPerSecond));
    repaint();
}

void TimelineComponent::fileDragExit(const juce::StringArray&)
{
    isDraggingFiles = false;
    repaint();
}

void TimelineComponent::filesDropped(const juce::StringArray& files, int x, int y)
{
    isDraggingFiles = false;
    repaint();

    const int trackRow = rowAt(y);
    const double atSeconds = snapSeconds(juce::jmax(0.0, x / pixelsPerSecond));

    if (onFilesDropped)
        onFilesDropped(files, trackRow, atSeconds);
}

void TimelineComponent::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (!e.mods.isCtrlDown())
    {
        Component::mouseWheelMove(e, wheel);
        return;
    }

    if (wheel.deltaY > 0.0f)
        zoomIn();
    else if (wheel.deltaY < 0.0f)
        zoomOut();
}

int TimelineComponent::rulerBarStep() const
{
    // Smallest power-of-two bar step whose numbers don't collide (8 px font: ~8 px a digit).
    const double measurePx = engine.getMusicalTime().secondsPerMeasure() * pixelsPerSecond;
    const int lastBar = 1 + (int) (getWidth() / juce::jmax(0.5, measurePx));
    const double needed = juce::String(lastBar).length() * 8.0 + 10.0;
    int step = 1;
    while (step < 1024 && step * measurePx < needed)
        step *= 2;
    return step;
}

void TimelineComponent::zoomIn()
{
    setPixelsPerSecond(pixelsPerSecond * 1.25);
}

void TimelineComponent::zoomOut()
{
    setPixelsPerSecond(pixelsPerSecond / 1.25);
}

void TimelineComponent::setPixelsPerSecond(double newValue)
{
    pixelsPerSecond = juce::jlimit(minPixelsPerSecond, maxPixelsPerSecond, newValue);
    relayout();
}

void TimelineComponent::timerCallback()
{
    // Repaint continuously while playing/recording (the playhead and, while recording, the
    // growing red indicator both move every frame). Otherwise only repaint when the playhead
    // actually moved since last frame - e.g. Stop resetting it to 0 while nothing is playing,
    // which wouldn't otherwise trigger a redraw and would leave the old position drawn on screen.
    for (auto* clip : clipComponents) clip->refreshGain();
    const double currentPlayhead = engine.getPlayheadSeconds();

    if (engine.isPlaying() || currentPlayhead != lastPaintedPlayheadSeconds)
    {
        lastPaintedPlayheadSeconds = currentPlayhead;
        repaint();
    }
}
