#pragma once

#include <juce_dsp/juce_dsp.h>

/**
 * New mixes use EQ -> compression -> space -> pan -> fader -> safety limiter.
 * Old projects retain the input fader and pan before reverb. UI writes atomic
 * targets only. The audio thread owns the DSP and ramps with its
 * own SmoothedValue, recomputed once per process() call rather than
 * once per sample - cheap, and enough to turn a knob-turn's instant
 * coefficient swap (audible click) into a ~50ms fade. Recomputing IIR
 * coefficients is allocation-free: updateLowShelf()/updateMidPeak()/
 * updateHighShelf() use IIR::ArrayCoefficients (a plain stack
 * std::array) rather than IIR::Coefficients::makeLowShelf() et al.
 * (which always heap-allocate a new wrapper object internally), and
 * assign the result into the already-allocated shared state object.
 */
class MixerChannel
{
public:
    MixerChannel() = default;

    void prepare(const juce::dsp::ProcessSpec& spec);
    void process(juce::AudioBuffer<float>& buffer);
    void reset();

    void resetMix()
    {
        setLegacy(false);
        setAttack(10); setSpace(-1); bypassComp(false); bypassVerb(false);
        setGainDb(0); setPan(0); setLowCut(false);
        setLowGainDb(0); setMidGainDb(0); setHighGainDb(0);
        setCompressionAmount(0); setReverbMix(0);
    }
    void setAttack(float ms) { attackMs = juce::jlimit(1.0f, 100.0f, ms); }
    float getAttack() const { return attackMs.load(); }
    float getReduction() const { return reductionDb.load(); }
    void setLegacy(bool on) { legacy = on; }
    bool isLegacy() const { return legacy.load(); }
    void bypassComp(bool on) { compOff = on; }
    void bypassVerb(bool on) { verbOff = on; }
    bool compBypassed() const { return compOff.load(); }
    bool verbBypassed() const { return verbOff.load(); }
    void setSpace(float value) { space = juce::jlimit(-1.0f, 1.0f, value); }
    float spaceOverride() const { return space.load(); }
    float getSpace() const { const float v = space.load(); return v < 0 ? getReverbRoomSize() : v; }

    void setGainDb(float newGainDb);
    void setLowGainDb(float newGainDb);
    void setMidGainDb(float newGainDb);
    void setHighGainDb(float newGainDb);
    void setCompressionAmount(float amount0to1); // 0 (off) .. 1 (max squash)
    void setPan(float newPan);          // -1 (L) .. 0 (C) .. 1 (R)
    void setReverbMix(float wet0to1);   // 0 (dry) .. 1 (fully wet)
    void setLowCut(bool enabled);       // 100 Hz high-pass (rumble/boom on mics)
    void setLimiterEnabled(bool enabled); // safety ceiling at limiterCeilingDb (the master uses it)

    // Reverb "character" (room size/damping) - shared across all channels via AudioEngine's
    // global reverb settings (see Settings dialog), unlike reverbMix which is per-channel.
    void setReverbRoomSize(float newRoomSize0to1);
    void setReverbDamping(float newDamping0to1);

    float getGainDb() const noexcept { return gainDb; }
    float getLowGainDb() const noexcept { return lowGainDb; }
    float getMidGainDb() const noexcept { return midGainDb; }
    float getHighGainDb() const noexcept { return highGainDb; }
    float getCompressionAmount() const noexcept { return compressionAmount; }
    float getPan() const noexcept { return panValue; }
    float getReverbMix() const noexcept { return reverbMix; }
    bool isLowCutOn() const noexcept { return lowCut.load(); }
    bool isLimiterEnabled() const noexcept { return limiterOn.load(); }

    // Compressor makeup: roughly half the gain reduction a signal at 0 dBFS would get, so
    // turning the amount up evens the level out instead of only making the track quieter.
    static float makeupGainDb(float amount) noexcept
    {
        const float threshold = compressorThresholdFloorDb * amount;
        const float ratio = 1.0f + (compressorMaxRatio - 1.0f) * amount;
        return -threshold * (1.0f - 1.0f / ratio) * (0.3f + 0.25f * amount);
    }
    float getReverbRoomSize() const noexcept { return reverbRoomSize; }
    float getReverbDamping() const noexcept { return reverbDamping; }

    static constexpr float lowFrequencyHz = 80.0f;
    static constexpr float midFrequencyHz = 1000.0f;
    static constexpr float highFrequencyHz = 12000.0f;
    static constexpr float smoothingTimeSeconds = 0.05f;

    static constexpr float compressorAttackMs = 10.0f;
    static constexpr float compressorReleaseMs = 120.0f;
    static constexpr float compressorThresholdFloorDb = -30.0f;
    static constexpr float compressorMaxRatio = 10.0f;
    static constexpr float lowCutHz = 100.0f;
    static constexpr float limiterCeilingDb = -0.3f;

private:
    void updateLowShelf(float currentGainDb);
    void updateMidPeak(float currentGainDb);
    void updateHighShelf(float currentGainDb);
    void updateCompressor(float currentAmount);
    void updateReverb(float currentWet);
    std::atomic<float> space{-1}, attackMs{10}, reductionDb{0};
    std::atomic<bool> legacy{false}, compOff{false}, verbOff{false};
    juce::SmoothedValue<float> roomRamp, dampingRamp;
    int reverbDrain = 0;
    float lastAttack = -1, lastRelease = -1;

    enum
    {
        gainIndex,
        lowCutIndex,
        lowShelfIndex,
        midPeakIndex,
        highShelfIndex,
        compressorIndex,
        makeupIndex,
        pannerIndex,
        reverbIndex
    };

    using IirDuplicator = juce::dsp::ProcessorDuplicator<juce::dsp::IIR::Filter<float>, juce::dsp::IIR::Coefficients<float>>;

    juce::dsp::ProcessorChain<juce::dsp::Gain<float>, IirDuplicator, IirDuplicator, IirDuplicator, IirDuplicator,
                               juce::dsp::Compressor<float>, juce::dsp::Gain<float>, juce::dsp::Panner<float>, juce::dsp::Reverb>
        chain;
    std::atomic<bool> lowCut{false}, limiterOn{false};

    // Safety limiter (not juce::dsp::Limiter, which also compresses everything above -10 dB and
    // normalises to 0 dBFS): transparent below the ceiling; above it, the gain drops instantly to
    // keep every sample under the ceiling and recovers over ~80 ms. Stereo-linked.
    void applyLimiter(juce::AudioBuffer<float>& buffer) noexcept;
    float limiterGain = 1.0f, limiterReleaseCoeff = 0.9997f;

    double sampleRate = 44100.0;

    // Authoritative "what the user asked for" values (reported by getters, persisted on save).
    std::atomic<float> gainDb{0.0f};
    std::atomic<float> lowGainDb{0.0f};
    std::atomic<float> midGainDb{0.0f};
    std::atomic<float> highGainDb{0.0f};
    std::atomic<float> compressionAmount{0.0f};
    std::atomic<float> panValue{0.0f};
    std::atomic<float> reverbMix{0.0f};
    std::atomic<float> reverbRoomSize{0.5f};
    std::atomic<float> reverbDamping{0.4f};

    // Block-rate ramps toward the values above, applied to the DSP in process().
    juce::SmoothedValue<float> smoothedLowGainDb, smoothedMidGainDb, smoothedHighGainDb, smoothedCompressionAmount,
                                smoothedPan, smoothedReverbMix;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MixerChannel)
};
