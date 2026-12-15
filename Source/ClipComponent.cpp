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
    if (n < 2)
        return;

    owner.notifyBeforeClipEdit();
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

    juce::PopupMenu gain;
    gain.addItem(10, "+3 dB");
    gain.addItem(11, "-3 dB");
    gain.addItem(12, "Reset to 0 dB", std::abs(clip.gainDb) > 0.01f);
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

        self.owner.notifyBeforeClipEdit();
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
            c.gainDb = juce::jlimit(-24.0f, 12.0f, c.gainDb + (result == 10 ? 3.0f : -3.0f));
        else if (result == 12)
            c.gainDb = 0.0f;
        self.repaint();
    });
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
        const float clipGain = juce::Decibels::decibelsToGain(clip.gainDb);
        auto wave = inner.reduced(edgeHandleWidth, 4);
        const int mid = wave.getCentreY();
        const int half = wave.getHeight() / 2;
        const double secondsPerPx = length / juce::jmax(1, wave.getWidth());

        g.setColour(track.isMuted() ? Theme::ink.withAlpha(0.25f) : Theme::bevelDark(colour).darker(0.35f));
        for (int x = 0; x + 2 <= wave.getWidth(); x += 3)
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
            const float peak = juce::jlimit(0.0f, 1.0f, juce::jmax(std::abs(lo), std::abs(hi)) * clipGain);
            const int a = juce::jmax(1, (int) std::round(peak * (float) half / 2.0f) * 2);
            g.fillRect(wave.getX() + x, mid - a, 2, juce::jmax(2, a * 2));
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
    }
}

void ClipComponent::mouseUp(const juce::MouseEvent& e)
{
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

    owner.notifyBeforeClipEdit();

    dragMode = hitTest(e.x);
    const auto& clip = track.getClip(clipIndex);
    startTimeAtDragStart = clip.startTime;
    sourceOffsetAtDragStart = clip.sourceOffset;
    clipLengthAtDragStart = track.getClipEffectiveLength(clipIndex);
}

void ClipComponent::mouseDrag(const juce::MouseEvent& e)
{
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
