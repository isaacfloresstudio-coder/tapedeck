#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <cmath>

/**
 * One placed region of audio on a track's timeline: starts at startTime (timeline seconds) and
 * plays `source` (an AudioPool entry) from sourceOffset seconds for `length` seconds (-1 = to the
 * end of the file). Several clips can share a source (copy/paste/loop-fill/split never copy audio).
 */
struct Clip
{
    double startTime = 0.0;
    double sourceOffset = 0.0;
    double length = -1.0;
    int source = -1;      // AudioPool index
    float gainDb = 0.0f;  // clip gain
    double fadeInSeconds = 0, fadeOutSeconds = 0; // additional edge fades, inside the clip

    // Loop-recorded takes: alternative source offsets (same file, same length) for this one slot
    // on the timeline. Empty for an ordinary clip. Invariant while non-empty:
    // sourceOffset == takeOffsets[activeTake], so playback/export/copy only ever read sourceOffset.
    juce::Array<double> takeOffsets;
    int activeTake = 0;

    int getNumTakes() const noexcept { return takeOffsets.size(); }

    void setActiveTake(int index) noexcept
    {
        if (!juce::isPositiveAndBelow(index, takeOffsets.size()))
            return;
        activeTake = index;
        sourceOffset = takeOffsets.getUnchecked(index);
    }

    // Moves the read position of every take together (trims, overlap splits), keeping them aligned.
    void shiftSource(double delta) noexcept
    {
        sourceOffset += delta;
        for (auto& offset : takeOffsets)
            offset += delta;
    }

    void removeTake(int index)
    {
        if (takeOffsets.size() <= 1 || !juce::isPositiveAndBelow(index, takeOffsets.size()))
            return;
        takeOffsets.remove(index);
        setActiveTake(juce::jmin(activeTake > index ? activeTake - 1 : activeTake, takeOffsets.size() - 1));
        if (takeOffsets.size() == 1)
            takeOffsets.clear(); // a single remaining take is just an ordinary clip
    }
};

/**
 * Sample-accurate clip mixing, shared by live playback and offline export.
 *
 * Every clip edge gets a short equal-length fade. Where the source has audio beyond the edge (the
 * 1-beat recording handles, or the neighbouring part of the same file after a split) the fade is
 * centred on the edge and runs into that audio, so adjacent clips crossfade instead of clicking -
 * and two halves of a split clip sum back to exactly the original.
 */
namespace ClipRender
{
    constexpr double fadeSeconds = 0.010;

    /** Length of a clip in seconds, given its source's length. */
    inline double effectiveLength(const Clip& clip, double sourceLengthSeconds) noexcept
    {
        return clip.length >= 0.0 ? clip.length : juce::jmax(0.0, sourceLengthSeconds - clip.sourceOffset);
    }

    /**
     * Adds every clip overlapping [blockStart, blockStart + numSamples / sampleRate) into
     * dest[destStart ...]. `lookup(source)` returns {AudioFormatReader*, sourceLengthSeconds}
     * (reader nullptr = skip). `temp` must have >= 2 channels and >= numSamples samples.
     * Returns true if anything was rendered. No allocation.
     */
    template <typename Lookup>
    bool render(const juce::Array<Clip>& clips, Lookup&& lookup, juce::AudioBuffer<float>& dest, int destStart,
                juce::AudioBuffer<float>& temp, double blockStart, int numSamples, double sampleRate)
    {
        // Quantise in the same absolute frame space as the exported regions. At 44.1 kHz
        // a 5 ms handle is 220.5 frames. Rounding relative to each block can include
        // a different last sample when the host changes the starting frame.
        const auto firstFrame = (juce::int64) std::llround(blockStart * sampleRate);
        const auto endFrame = firstFrame + numSamples;
        const double half = fadeSeconds * 0.5;
        bool any = false;

        for (const auto& clip : clips)
        {
            const auto [reader, sourceLength] = lookup(clip.source);
            if (reader == nullptr)
                continue;

            const double length = effectiveLength(clip, sourceLength);
            if (length <= 0.0)
                continue;

            const double cs = clip.startTime, ce = cs + length;
            const double pre = juce::jlimit(0.0, half, clip.sourceOffset);
            const double post = juce::jlimit(0.0, half, sourceLength - (clip.sourceOffset + length));
            const auto start = (juce::int64) std::llround((cs - pre) * sampleRate);
            const auto stop = (juce::int64) std::llround((ce + post) * sampleRate);
            if (stop <= firstFrame || start >= endFrame)
                continue;
            const int s0 = (int) (juce::jmax(firstFrame, start) - firstFrame);
            const int s1 = (int) (juce::jmin(endFrame, stop) - firstFrame);
            const int count = s1 - s0;
            if (count <= 0)
                continue;

            const double t0 = (double) (firstFrame + s0) / sampleRate;
            const auto filePos = firstFrame + s0 + (juce::int64) std::llround((clip.sourceOffset - cs) * sampleRate);
            reader->read(&temp, 0, count, filePos, true, true);

            const float gain = juce::Decibels::decibelsToGain(clip.gainDb);
            const bool flat = t0 >= cs + juce::jmax(half, clip.fadeInSeconds)
                           && (double) (firstFrame + s1) / sampleRate <= ce - juce::jmax(half, clip.fadeOutSeconds);
            const int channels = juce::jmin(dest.getNumChannels(), temp.getNumChannels());

            if (flat)
            {
                for (int ch = 0; ch < channels; ++ch)
                    dest.addFrom(ch, destStart + s0, temp, ch, 0, count, gain);
            }
            else
            {
                const double fadeIn = half + pre, fadeOut = half + post;
                for (int i = 0; i < count; ++i)
                {
                    const double t = t0 + i / sampleRate;
                    const double gIn = juce::jlimit(0.0, 1.0, (t - (cs - pre)) / fadeIn);
                    const double gOut = juce::jlimit(0.0, 1.0, ((ce + post) - t) / fadeOut);
                    double envelope = juce::jmin(gIn, gOut);
                    if (clip.fadeInSeconds > 0)
                        envelope = juce::jmin(envelope, juce::jmax(0.0, (t - cs) / clip.fadeInSeconds));
                    if (clip.fadeOutSeconds > 0)
                        envelope = juce::jmin(envelope, juce::jmax(0.0, (ce - t) / clip.fadeOutSeconds));
                    const float g = gain * (float) envelope;
                    for (int ch = 0; ch < channels; ++ch)
                        dest.addSample(ch, destStart + s0 + i, temp.getSample(ch, i) * g);
                }
            }
            any = true;
        }
        return any;
    }
}
