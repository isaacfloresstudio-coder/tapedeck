#include "ClipComponent.h"
#include "TimelineComponent.h"
#include "PixelUI.h"
#include <cmath>

ClipComponent::ClipComponent(Track& trackToDisplay, int clipIndexToDisplay, int trackRowIndexToUse, TimelineComponent& ownerTimeline)
    : track(trackToDisplay), clipIndex(clipIndexToDisplay), trackRowIndex(trackRowIndexToUse), owner(ownerTimeline)
{
    thumbnail = track.getPool().getThumbnail(track.getClip(clipIndex).source);
    if (thumbnail != nullptr)
        thumbnail->addChangeListener(this);
    setRepaintsOnMouseActivity(true);
}

ClipComponent::~ClipComponent()
{
    if (thumbnail != nullptr)
        thumbnail->removeChangeListener(this);
}

void ClipComponent::changeListenerCallback(juce::ChangeBroadcaster*)
{
    cachedPeaks.clear();
    repaint();
}

juce::Rectangle<int> ClipComponent::getTakeBadgeBounds() const
{
    if (track.getClip(clipIndex).getNumTakes() < 2 || getWidth() < 110)
        return {};

    return {getWidth() - Pixel::line - edgeHandleWidth - 76, Pixel::line, 76, 14};
}

void ClipComponent::selectTake(int index)
{
    auto& clip = track.getClip(clipIndex);
    const int n = clip.getNumTakes();
    if (n < 2 || owner.recordingNow())
        return;

    owner.notifyBeforeClipEdit();
    const juce::ScopedLock lock(track.getPool().getAudioLock());
    clip.setActiveTake(((index % n) + n) % n);
    repaint();
}

void ClipComponent::showClipMenu(double atSeconds)
{
    const auto& clip = track.getClip(clipIndex);
    const int n = clip.getNumTakes();
    const double splitAt = owner.snapSeconds(atSeconds);
    const bool canSplit = splitAt > clip.startTime + 0.01 && splitAt < clip.startTime + track.getClipEffectiveLength(clipIndex) - 0.01;

    juce::PopupMenu menu;
    if (n > 1)
    {
        for (int k = 0; k < n; ++k)
            menu.addItem(100 + k, "Take " + juce::String(k + 1), true, k == clip.activeTake);
        menu.addItem(1, "Delete take " + juce::String(clip.activeTake + 1) + "   (Del)");
        menu.addItem(8, "Delete whole clip (all takes)");
        menu.addItem(2, "Keep only take " + juce::String(clip.activeTake + 1));
        menu.addSeparator();
    }

    menu.addItem(4, "Split here   (S at playhead)", canSplit);
    menu.addItem(5, "Copy clip" + juce::String(n > 1 ? " (all takes)" : "") + "   (Ctrl+C)");
    menu.addItem(6, "Paste at playhead   (Ctrl+V)", owner.hasClipboardForContextMenu && owner.hasClipboardForContextMenu());
    if (n <= 1)
        menu.addItem(7, "Delete clip   (Del)");

    menu.addItem(13, "Free editing (no beat snap)", true, owner.freeEdit);
    menu.addItem(14, "Raw waveforms", true, owner.rawWave);
    juce::PopupMenu gain;
    gain.addItem(10, "+3 dB");
    gain.addItem(11, "-3 dB");
    gain.addItem(12, "Reset to 0 dB", std::abs(clip.gainDb) > 0.01f);
    gain.addItem(15, "Normalize clip peak to -1 dBFS", !owner.recordingNow());
    gain.addItem(16, "Isolate ruler selection", owner.hasRangeSelection() && !owner.recordingNow()
                 && owner.getRangeSelection().getIntersectionWith({clip.startTime, clip.startTime + track.getClipEffectiveLength(clipIndex)}).getLength() >= 0.01);
    juce::PopupMenu fadeIn, fadeOut;
    int id = 20;
    for (int ms : {0, 20, 50, 100, 250, 500, 1000, 2000})
    {
        const auto label = ms == 0 ? juce::String("Off") : juce::String(ms) + " ms";
        fadeIn.addItem(id, label, true, juce::roundToInt(clip.fadeInSeconds * 1000) == ms);
        fadeOut.addItem(id + 10, label, true, juce::roundToInt(clip.fadeOutSeconds * 1000) == ms);
        ++id;
    }
    menu.addSubMenu("Fade in", fadeIn);
    menu.addSubMenu("Fade out", fadeOut);
    menu.addSubMenu("Clip gain (" + Pixel::dbText(clip.gainDb) + " dB)", gain);
    menu.addSeparator();
    menu.addItem(3, "Track options...");

    juce::Component::SafePointer<ClipComponent> safeThis(this);
    juce::Component::SafePointer<TimelineComponent> timeline(&owner);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis, timeline, splitAt](int result)
    {
        if (safeThis == nullptr || timeline == nullptr || result == 0)
            return;

        auto& self = *safeThis;
        if (result == 13) { timeline->freeEdit = !timeline->freeEdit; return; }
        if (result == 14) { timeline->rawWave = !timeline->rawWave; timeline->repaint(); return; }
        if (timeline->recordingNow()) return;
        auto& c = self.track.getClip(self.clipIndex);
        if (result >= 100)
        {
            self.selectTake(result - 100);
            return;
        }
        if (result == 3)
        {
            self.owner.showTrackContextMenu(self.trackRowIndex);
            return;
        }
        if (result >= 5 && result <= 8)
        {
            // MainComponent does these (undo, clipboard, rebuild); this component may be
            // destroyed by them, so run them after the menu callback returns.
            auto& tl = self.owner;
            tl.selectClip(self.trackRowIndex, self.clipIndex);
            auto action = result == 5 ? tl.onCopySelection : result == 6 ? tl.onPasteSelection
                        : result == 7 ? tl.onDeleteSelection : tl.onDeleteWholeClip;
            juce::MessageManager::callAsync([timeline, action] { if (timeline != nullptr && action) action(); });
            return;
        }

        if (result == 15)
        {
            // Scan a private reader on a worker. A subsequent trim or take switch invalidates this result.
            const auto file = self.track.getPool().getFile(c.source);
            const auto offset = c.sourceOffset, length = self.track.getClipEffectiveLength(self.clipIndex);
            const auto prior = c.gainDb;
            juce::Thread::launch([safeThis, file, offset, length, prior]
            {
                juce::WavAudioFormat wav;
                auto input = file.createInputStream();
                if (!input) return;
                std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(input.release(), true));
                if (!reader) return;
                float l = 0, h = 0, r = 0, s = 0;
                reader->readMaxLevels(std::llround(offset * reader->sampleRate), std::llround(length * reader->sampleRate), l, h, r, s);
                const float peak = juce::jmax(std::abs(l), std::abs(h), std::abs(r), std::abs(s));
                if (peak <= 0) return;
                juce::MessageManager::callAsync([safeThis, offset, length, peak, prior]
                {
                    if (!safeThis || safeThis->owner.recordingNow()) return;
                    auto& t = safeThis->track;
                    auto& clip = t.getClip(safeThis->clipIndex);
                    if (clip.sourceOffset != offset || t.getClipEffectiveLength(safeThis->clipIndex) != length || clip.gainDb != prior) return;
                    safeThis->owner.notifyBeforeClipEdit();
                    const juce::ScopedLock guard(t.getPool().getAudioLock());
                    clip.gainDb = juce::jlimit(-60.0f, 24.0f, -1.0f - juce::Decibels::gainToDecibels(peak));
                    safeThis->repaint();
                });
            });
            return;
        }
        self.owner.notifyBeforeClipEdit();
        const juce::ScopedLock guard(self.track.getPool().getAudioLock());
        if (result == 16)
        {
            self.track.isolateRange(self.clipIndex, timeline->getRangeSelection());
            juce::MessageManager::callAsync([timeline] { if (timeline) timeline->rebuildClips(); });
            return;
        }
        if (result >= 20 && result <= 37)
        {
            constexpr int ms[] = {0, 20, 50, 100, 250, 500, 1000, 2000};
            (result < 30 ? c.fadeInSeconds : c.fadeOutSeconds) = ms[result % 10] * 0.001;
            self.repaint();
            return;
        }
        if (result == 4)
        {
            // Rebuilding the clip components destroys this one, so do it after we've returned.
            self.track.splitAt(splitAt);
            juce::MessageManager::callAsync([timeline] { if (timeline != nullptr) timeline->rebuildClips(); });
            return;
        }
        if (result == 1)
            c.removeTake(c.activeTake);
        else if (result == 2)
        {
            const double keep = c.sourceOffset;
            c.takeOffsets.clear();
            c.activeTake = 0;
            c.sourceOffset = keep;
        }
        else if (result == 10 || result == 11)
            c.gainDb = juce::jlimit(-60.0f, 24.0f, c.gainDb + (result == 10 ? 3.0f : -3.0f));
        else if (result == 12)
            c.gainDb = 0.0f;
        self.repaint();
    });
}

void ClipComponent::refreshGain()
{
    const auto db = track.getMixer().getGainDb();
    if (db != displayedDb)
    {
        displayedDb = db;
        if (!owner.rawWave) repaint();
    }
}

void ClipComponent::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds();
    const auto colour = Theme::trackColour(trackRowIndex);
    const bool hovered = isMouseOverOrDragging();

    // Body: track colour, 2px ink outline, light top-left bevel.
    Pixel::box(g, bounds, colour);
    g.setColour(Theme::bevelLight(colour));
    g.fillRect(Pixel::line, Pixel::line, bounds.getWidth() - 2 * Pixel::line, Pixel::line);
    g.fillRect(Pixel::line, Pixel::line, Pixel::line, bounds.getHeight() - 2 * Pixel::line);

    // Title strip
    auto inner = bounds.reduced(Pixel::line);
    auto title = inner.removeFromTop(14);
    g.setColour(Theme::ink.withAlpha(0.45f));
    g.fillRect(title);
    g.setColour(Theme::paperLight);
    g.setFont(Pixel::uiFont(10.0f));
    const auto badge = getTakeBadgeBounds();
    if (title.getWidth() > 24)
    {
        auto nameArea = title.reduced(edgeHandleWidth + 2, 0);
        if (!badge.isEmpty())
            nameArea.setRight(badge.getX() - 4);

        // Clip gain tag, e.g. "+3 DB", right of the name.
        const float clipGain = track.getClip(clipIndex).gainDb;
        if (std::abs(clipGain) > 0.01f && nameArea.getWidth() > 90)
        {
            g.setColour(Theme::goldLight);
            g.drawText(Pixel::dbText(clipGain) + " DB", nameArea.removeFromRight(48), juce::Justification::centredRight, false);
            g.setColour(Theme::paperLight);
        }
        g.drawText(track.getName().toUpperCase(), nameArea, juce::Justification::centredLeft, true);
    }

    // Take switcher: gold badge "< 2/5 >" - the arrows switch takes, right-click for more.
    if (!badge.isEmpty())
    {
        const auto& clip = track.getClip(clipIndex);
        Pixel::box(g, badge, Theme::goldLight, Theme::ink, 1);
        g.setColour(Theme::ink);
        auto arrows = badge.reduced(3, 2);
        // 3x5 pixel arrows at 2x
        Pixel::glyph(g, {"  k", " kk", "kkk", " kk", "  k"}, arrows.removeFromLeft(8).withSizeKeepingCentre(6, 10), Theme::ink, Theme::ink, 2);
        Pixel::glyph(g, {"k  ", "kk ", "kkk", "kk ", "k  "}, arrows.removeFromRight(8).withSizeKeepingCentre(6, 10), Theme::ink, Theme::ink, 2);
        g.setFont(Pixel::displayFont(8.0f));
        g.drawText(juce::String(clip.activeTake + 1) + "/" + juce::String(clip.getNumTakes()), arrows, juce::Justification::centred, false);
    }

    // Stepped waveform: one 2px bar every 3px, height from the thumbnail's min/max in that span.
    if (thumbnail != nullptr)
    {
        const auto& clip = track.getClip(clipIndex);
        const double length = track.getClipEffectiveLength(clipIndex);
        auto& thumb = *thumbnail;
        const float clipGain = owner.rawWave ? 1.0f : juce::Decibels::decibelsToGain(clip.gainDb + track.getMixer().getGainDb());
        auto wave = inner.reduced(edgeHandleWidth, 4);
        const int mid = wave.getCentreY();
        const int half = wave.getHeight() / 2;
        const double secondsPerPx = length / juce::jmax(1, wave.getWidth());

        g.setColour(track.isMuted() ? Theme::ink.withAlpha(0.25f) : Theme::bevelDark(colour).darker(0.35f));
        const int bars = juce::jmax(0, (wave.getWidth() + 1) / 3);
        if (cachedOffset != clip.sourceOffset || cachedLength != length || (int) cachedPeaks.size() != bars)
        {
            cachedOffset = clip.sourceOffset;
            cachedLength = length;
            cachedPeaks.assign((size_t) bars, -1.0f);
        }
        const auto visible = g.getClipBounds().getIntersection(wave);
        for (int x = juce::jmax(0, visible.getX() - wave.getX()) / 3 * 3;
             x / 3 < bars && x + wave.getX() < visible.getRight(); x += 3)
        {
            auto& raw = cachedPeaks[(size_t) (x / 3)];
            if (raw < 0)
            {
                const double t0 = clip.sourceOffset + x * secondsPerPx;
                const double t1 = t0 + 3 * secondsPerPx;
                float lo = 0.0f, hi = 0.0f, minR = 0.0f, maxR = 0.0f;
                thumb.getApproximateMinMax(t0, t1, 0, lo, hi);
                if (thumb.getNumChannels() > 1)
                {
                    thumb.getApproximateMinMax(t0, t1, 1, minR, maxR);
                    lo = juce::jmin(lo, minR);
                    hi = juce::jmax(hi, maxR);
                }
                raw = juce::jmax(std::abs(lo), std::abs(hi));
            }
            const double local = (x + 1.5) * secondsPerPx;
            double fade = 1;
            if (!owner.rawWave && clip.fadeInSeconds > 0) fade = juce::jmin(fade, local / clip.fadeInSeconds);
            if (!owner.rawWave && clip.fadeOutSeconds > 0) fade = juce::jmin(fade, (length - local) / clip.fadeOutSeconds);
            const float adjusted = raw * clipGain * (float) juce::jmax(0.0, fade);
            const float peak = juce::jmin(1.0f, adjusted);
            const int a = juce::jmax(1, (int) std::round(peak * (float) half / 2.0f) * 2);
            g.fillRect(wave.getX() + x, mid - a, 2, juce::jmax(2, a * 2));
            if (adjusted > 1.0f)
            {
                juce::Graphics::ScopedSaveState save(g);
                g.setColour(Theme::rec);
                g.fillRect(wave.getX() + x, mid - a, 2, 3);
                g.fillRect(wave.getX() + x, mid + a - 3, 2, 3);
            }
        }

        g.setColour(Theme::paperLight.withAlpha(0.35f));
        g.fillRect(wave.getX(), mid, wave.getWidth(), 1);
    }

    // Trim handles: darker edge strips with two grip pixels, brighter while hovered.
    auto drawTrimHandle = [&](juce::Rectangle<int> handleArea)
    {
        g.setColour(hovered ? Theme::goldLight.withAlpha(0.85f) : Theme::ink.withAlpha(0.30f));
        g.fillRect(handleArea);
        g.setColour(hovered ? Theme::ink : Theme::paperLight.withAlpha(0.7f));
        const int cx = handleArea.getCentreX() - 1;
        const int cy = handleArea.getCentreY();
        g.fillRect(cx, cy - 6, 2, 2);
        g.fillRect(cx, cy - 1, 2, 2);
        g.fillRect(cx, cy + 4, 2, 2);
    };

    auto body = bounds.reduced(Pixel::line);
    drawTrimHandle(body.removeFromLeft(edgeHandleWidth));
    drawTrimHandle(body.removeFromRight(edgeHandleWidth));

    // Selected (Copy / Delete target): gold frame inside the ink outline.
    if (owner.isClipSelected(trackRowIndex, clipIndex))
    {
        g.setColour(Theme::goldLight);
        g.drawRect(bounds.reduced(Pixel::line), 3);
        const int y = gainY();
        g.fillRect(8, y - 1, juce::jmax(0, getWidth() - 16), 2);
        g.fillRect(getWidth()/2 - 5, y - 3, 10, 6);
        if (getWidth() > 65)
        {
            g.setColour(Theme::ink);
            g.fillRect(8, 2, 57, 14);
            g.setColour(Theme::goldLight);
            g.setFont(Pixel::uiFont(10));
            g.drawText(juce::String(track.getClip(clipIndex).gainDb, 1) + " dB", 8, 2, 57, 14, juce::Justification::centred);
        }
    }
}

int ClipComponent::gainY() const
{
    const float db = track.getClip(clipIndex).gainDb;
    const float position = db >= 0 ? 0.5f - db / 48 : 0.5f - db / 120;
    return 21 + juce::roundToInt(juce::jmax(0, getHeight() - 29) * position);
}

void ClipComponent::setDraggedGain(float db)
{
    if (owner.recordingNow()) return;
    if (!gainStarted)
    {
        owner.notifyBeforeClipEdit();
        gainStarted = true;
        const auto& c = track.getClip(clipIndex);
        const auto range = owner.getRangeSelection();
        if (owner.hasRangeSelection() && range.getIntersectionWith({c.startTime, c.startTime + track.getClipEffectiveLength(clipIndex)}).getLength() >= 0.01)
        {
            const int before = track.getNumClips();
            track.isolateRange(clipIndex, range);
            owner.addNewPieces(track, trackRowIndex, before);
        }
    }
    const juce::ScopedLock lock(track.getPool().getAudioLock());
    track.getClip(clipIndex).gainDb = juce::jlimit(-60.0f, 24.0f, std::round(db * 10) / 10);
    repaint();
}

void ClipComponent::mouseUp(const juce::MouseEvent& e)
{
    if (dragMode == DragMode::gain)
    {
        dragMode = DragMode::none;
        gainStarted = false;
        return;
    }
    if (!Pixel::isLongPress(e) || getTakeBadgeBounds().contains(e.getMouseDownPosition()))
        return;

    showClipMenu(track.getClip(clipIndex).startTime + e.getMouseDownX() / owner.getPixelsPerSecond());
}

ClipComponent::DragMode ClipComponent::hitTest(int x) const
{
    if (x < edgeHandleWidth)
        return DragMode::trimLeft;
    if (x > getWidth() - edgeHandleWidth)
        return DragMode::trimRight;
    return DragMode::move;
}

void ClipComponent::mouseMove(const juce::MouseEvent& e)
{
    if (getTakeBadgeBounds().contains(e.getPosition()))
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        return;
    }

    if (owner.isClipSelected(trackRowIndex, clipIndex) && std::abs(e.y - gainY()) <= 5)
    {
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        return;
    }
    switch (hitTest(e.x))
    {
        case DragMode::trimLeft:
        case DragMode::trimRight:
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
            break;
        default:
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            break;
    }
}

void ClipComponent::mouseDown(const juce::MouseEvent& e)
{
    if (owner.recordingNow()) { dragMode = DragMode::none; return; }
    const bool wasSelected = owner.isClipSelected(trackRowIndex, clipIndex);
    owner.selectClip(trackRowIndex, clipIndex);
    if (e.mods.isRightButtonDown())
    {
        showClipMenu(track.getClip(clipIndex).startTime + e.x / owner.getPixelsPerSecond());
        dragMode = DragMode::none;
        return;
    }

    if (const auto badge = getTakeBadgeBounds(); badge.contains(e.getPosition()))
    {
        const auto& clip = track.getClip(clipIndex);
        const bool previous = e.x < badge.getCentreX();
        selectTake(clip.activeTake + (previous ? -1 : 1));
        dragMode = DragMode::none;
        return;
    }

    if ((wasSelected && std::abs(e.y - gainY()) <= (Pixel::touchUi ? 10 : 5) && hitTest(e.x) == DragMode::move)
        || e.mods.isAltDown())
    {
        dragMode = DragMode::gain;
        gainStart = track.getClip(clipIndex).gainDb;
        gainStarted = false;
        if (e.getNumberOfClicks() > 1) setDraggedGain(0);
        return;
    }
    editStarted = false;
    dragMode = hitTest(e.x);
    const auto& clip = track.getClip(clipIndex);
    startTimeAtDragStart = clip.startTime;
    sourceOffsetAtDragStart = clip.sourceOffset;
    clipLengthAtDragStart = track.getClipEffectiveLength(clipIndex);
}

void ClipComponent::mouseDrag(const juce::MouseEvent& e)
{
    if (dragMode == DragMode::none || owner.recordingNow() || e.getDistanceFromDragStart() < 1) return;
    if (dragMode == DragMode::gain)
    {
        setDraggedGain(gainStart - e.getDistanceFromDragStartY() * (e.mods.isShiftDown() ? 0.1f : 0.25f));
        return;
    }
    if (!editStarted)
    {
        owner.notifyBeforeClipEdit();
        editStarted = true;
    }
    const juce::ScopedLock guard(track.getPool().getAudioLock());
    const double deltaSeconds = e.getDistanceFromDragStartX() / owner.getPixelsPerSecond();
    auto& clip = track.getClip(clipIndex);

    switch (dragMode)
    {
        case DragMode::move:
        {
            const double newStart = owner.snapSeconds(juce::jmax(0.0, startTimeAtDragStart + deltaSeconds));
            clip.startTime = newStart;
            break;
        }

        case DragMode::trimLeft:
        {
            const double snappedStart = owner.snapSeconds(juce::jmax(0.0, startTimeAtDragStart + deltaSeconds));
            const double maxSourceOffset = sourceOffsetAtDragStart + clipLengthAtDragStart - minClipLength;
            const double newSourceOffset = juce::jlimit(0.0, juce::jmax(0.0, maxSourceOffset),
                                                          sourceOffsetAtDragStart + (snappedStart - startTimeAtDragStart));
            const double appliedDelta = newSourceOffset - sourceOffsetAtDragStart;

            clip.startTime = juce::jmax(0.0, startTimeAtDragStart + appliedDelta);
            clip.shiftSource(newSourceOffset - clip.sourceOffset); // every take trims together
            clip.length = clipLengthAtDragStart - appliedDelta;
            break;
        }

        case DragMode::trimRight:
        {
            const double snappedEnd = owner.snapSeconds(startTimeAtDragStart + clipLengthAtDragStart + deltaSeconds);
            const double maxLength = juce::jmax(minClipLength, track.getSourceLengthSeconds(clip) - sourceOffsetAtDragStart);
            const double newLength = juce::jlimit(minClipLength, maxLength, snappedEnd - startTimeAtDragStart);
            clip.length = newLength;
            break;
        }

        case DragMode::none:
        default:
            break;
    }

    owner.relayout();
}
