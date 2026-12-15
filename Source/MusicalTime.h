#pragma once

#include <juce_core/juce_core.h>
#include <cmath>

/**
 * Tempo/time-signature/song-length settings, plus conversion between raw
 * seconds (what the audio engine actually runs on) and musical
 * Measure.Beat.Tick position (1-based, matching common DAW convention -
 * 1.1.1 is the very start of the song). Ticks are a display/snap
 * subdivision of a beat (default 4, configurable) - they don't affect
 * audio timing, which stays sample-accurate in seconds throughout.
 */
struct MusicalTime
{
    double tempoBpm = 120.0;
    int beatsPerMeasure = 4; // time signature numerator
    int beatUnit = 4;        // time signature denominator (4 = quarter note)
    int ticksPerBeat = 4;
    int songLengthMeasures = 80;

    double secondsPerBeat() const noexcept { return 60.0 / tempoBpm; }
    double secondsPerMeasure() const noexcept { return beatsPerMeasure * secondsPerBeat(); }
    double songLengthSeconds() const noexcept { return songLengthMeasures * secondsPerMeasure(); }

    struct Position
    {
        int measure = 1;
        int beat = 1;
        int tick = 1;
    };

    Position secondsToPosition(double seconds) const noexcept
    {
        const double totalBeats = juce::jmax(0.0, seconds) / secondsPerBeat();
        const int totalBeatsFloor = (int) std::floor(totalBeats);
        const double fractionalBeat = totalBeats - (double) totalBeatsFloor;

        Position pos;
        pos.measure = totalBeatsFloor / beatsPerMeasure + 1;
        pos.beat = totalBeatsFloor % beatsPerMeasure + 1;
        pos.tick = (int) std::floor(fractionalBeat * ticksPerBeat) + 1;
        return pos;
    }

    double positionToSeconds(int measure, int beat, int tick) const noexcept
    {
        const double beats = (double) (measure - 1) * beatsPerMeasure + (double) (beat - 1)
                              + (double) (tick - 1) / (double) juce::jmax(1, ticksPerBeat);
        return beats * secondsPerBeat();
    }

    juce::String formatPosition(double seconds) const
    {
        const auto pos = secondsToPosition(seconds);
        return juce::String(pos.measure) + "." + juce::String(pos.beat) + "." + juce::String(pos.tick);
    }

    juce::String getTimeSignatureString() const
    {
        return juce::String(beatsPerMeasure) + "/" + juce::String(beatUnit);
    }

    // Snaps a raw seconds value to the nearest beat or measure boundary.
    double snapToBeat(double seconds) const noexcept
    {
        return std::round(seconds / secondsPerBeat()) * secondsPerBeat();
    }

    double snapToMeasure(double seconds) const noexcept
    {
        return std::round(seconds / secondsPerMeasure()) * secondsPerMeasure();
    }
};
