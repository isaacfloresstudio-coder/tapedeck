#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <cmath>

/**
 * Lock-free peak hand-off from the audio thread to the UI.
 *
 * The audio thread calls push() with each block's peak (it only ever raises the stored value,
 * via a compare-exchange max - no locks, no allocation); the UI thread calls take() on its
 * timer, which returns the highest peak seen since the previous take() and resets it to 0.
 */
class PeakMeter
{
public:
    void push(float peak) noexcept
    {
        float previous = value.load(std::memory_order_relaxed);
        while (peak > previous && !value.compare_exchange_weak(previous, peak, std::memory_order_relaxed))
        {
        }
    }

    float take() noexcept { return value.exchange(0.0f, std::memory_order_relaxed); }

    static float blockPeak(const float* data, int numSamples) noexcept
    {
        if (data == nullptr || numSamples <= 0)
            return 0.0f;
        const auto range = juce::FloatVectorOperations::findMinAndMax(data, numSamples);
        return juce::jmax(-range.getStart(), range.getEnd());
    }

private:
    std::atomic<float> value{0.0f};
};

/** UI-side meter ballistics: instant attack, ~20 dB/s release, -60..+6 dBFS mapped to 0..1. */
struct MeterBallistics
{
    float position = 0.0f;

    float update(float linearPeak, float secondsElapsed) noexcept
    {
        const float db = linearPeak > 1.0e-6f ? 20.0f * std::log10(linearPeak) : -120.0f;
        const float target = juce::jlimit(0.0f, 1.0f, (db - minDb) / (maxDb - minDb));
        const float fallen = position - (releaseDbPerSecond / (maxDb - minDb)) * secondsElapsed;
        position = juce::jmax(target, fallen, 0.0f);
        return position;
    }

    static constexpr float minDb = -60.0f;
    static constexpr float maxDb = 6.0f;
    static constexpr float releaseDbPerSecond = 20.0f;
};
