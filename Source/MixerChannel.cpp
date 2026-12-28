#include "MixerChannel.h"

void MixerChannel::prepare(const juce::dsp::ProcessSpec& spec)
{
    sampleRate = spec.sampleRate;
    chain.prepare(spec);

    // SmoothedValue::reset() takes a rate in steps/second; getNextValue() is called once per
    // process() block below, so pass "blocks per second" rather than the sample rate to make
    // the ramp actually take smoothingTimeSeconds of wall-clock time.
    const double blockRate = juce::jmax(1.0 / smoothingTimeSeconds,
        spec.sampleRate / (double) juce::jmax<juce::uint32>(1, spec.maximumBlockSize));

    smoothedLowGainDb.reset(blockRate, smoothingTimeSeconds);
    smoothedMidGainDb.reset(blockRate, smoothingTimeSeconds);
    smoothedHighGainDb.reset(blockRate, smoothingTimeSeconds);
    smoothedCompressionAmount.reset(blockRate, smoothingTimeSeconds);
    smoothedPan.reset(blockRate, smoothingTimeSeconds);
    smoothedReverbMix.reset(blockRate, smoothingTimeSeconds);

    smoothedLowGainDb.setCurrentAndTargetValue(lowGainDb);
    smoothedMidGainDb.setCurrentAndTargetValue(midGainDb);
    smoothedHighGainDb.setCurrentAndTargetValue(highGainDb);
    const float amount = compBypassed() ? 0.0f : getCompressionAmount();
    smoothedCompressionAmount.setCurrentAndTargetValue(amount);
    roomRamp.reset(blockRate, smoothingTimeSeconds);
    dampingRamp.reset(blockRate, smoothingTimeSeconds);
    roomRamp.setCurrentAndTargetValue(getSpace());
    dampingRamp.setCurrentAndTargetValue(spaceOverride() < 0 ? getReverbDamping() : 0.65f - 0.5f * getSpace());
    lastAttack = lastRelease = -1;
    reductionDb = 0;
    reverbDrain = 0;
    smoothedPan.setCurrentAndTargetValue(panValue);
    smoothedReverbMix.setCurrentAndTargetValue(verbBypassed() ? 0.0f : getReverbMix());

    updateLowShelf(lowGainDb);
    updateMidPeak(midGainDb);
    updateHighShelf(highGainDb);
    updateReverb(smoothedReverbMix.getCurrentValue());

    chain.get<compressorIndex>().setAttack(compressorAttackMs);
    chain.get<compressorIndex>().setRelease(compressorReleaseMs);
    updateCompressor(amount);

    chain.get<gainIndex>().setRampDurationSeconds(smoothingTimeSeconds);
    chain.get<gainIndex>().setGainDecibels(gainDb);
    *chain.get<lowCutIndex>().state = juce::dsp::IIR::ArrayCoefficients<float>::makeHighPass(sampleRate, lowCutHz, 0.707f);
    chain.get<makeupIndex>().setRampDurationSeconds(smoothingTimeSeconds);
    chain.get<makeupIndex>().setGainDecibels(makeupGainDb(amount));
    limiterGain = 1.0f;
    limiterReleaseCoeff = (float) std::exp(-1.0 / (0.080 * spec.sampleRate));
    chain.get<pannerIndex>().setPan(panValue);
    chain.reset();
}

void MixerChannel::process(juce::AudioBuffer<float>& buffer)
{
    chain.get<gainIndex>().setGainDecibels(getGainDb());
    smoothedLowGainDb.setTargetValue(getLowGainDb());
    smoothedMidGainDb.setTargetValue(getMidGainDb());
    smoothedHighGainDb.setTargetValue(getHighGainDb());
    smoothedPan.setTargetValue(getPan());
    smoothedCompressionAmount.setTargetValue(compBypassed() ? 0.0f : getCompressionAmount());
    smoothedReverbMix.setTargetValue(verbBypassed() ? 0.0f : getReverbMix());
    roomRamp.setTargetValue(getSpace());
    dampingRamp.setTargetValue(spaceOverride() < 0 ? getReverbDamping() : 0.65f - 0.5f * getSpace());
    if (smoothedLowGainDb.isSmoothing())
        updateLowShelf(smoothedLowGainDb.getNextValue());

    if (smoothedMidGainDb.isSmoothing())
        updateMidPeak(smoothedMidGainDb.getNextValue());

    if (smoothedHighGainDb.isSmoothing())
        updateHighShelf(smoothedHighGainDb.getNextValue());

    if (smoothedCompressionAmount.isSmoothing())
    {
        updateCompressor(smoothedCompressionAmount.getNextValue());
        if (smoothedCompressionAmount.getCurrentValue() == 0)
            chain.get<compressorIndex>().reset();
    }

    if (smoothedPan.isSmoothing())
        chain.get<pannerIndex>().setPan(smoothedPan.getNextValue());

    if (smoothedReverbMix.isSmoothing() || roomRamp.isSmoothing() || dampingRamp.isSmoothing())
    {
        roomRamp.getNextValue();
        dampingRamp.getNextValue();
        updateReverb(smoothedReverbMix.getNextValue());
    }

    juce::dsp::AudioBlock<float> block(buffer);
    juce::dsp::ProcessContextReplacing<float> context(block);
    const bool old = isLegacy();
    if (old) chain.get<gainIndex>().process(context);
    if (lowCut.load()) chain.get<lowCutIndex>().process(context);
    chain.get<lowShelfIndex>().process(context);
    chain.get<midPeakIndex>().process(context);
    chain.get<highShelfIndex>().process(context);

    // Meter the actual attenuation before makeup, including short transients.
    auto& comp = chain.get<compressorIndex>();
    float reduction = 0;
    if (smoothedCompressionAmount.getCurrentValue() > 0)
    {
        const float attack = getAttack();
        const float release = old ? compressorReleaseMs : 70.0f + 6.0f * juce::jmin(24.0f, reductionDb.load());
        if (attack != lastAttack) comp.setAttack(lastAttack = attack);
        if (release != lastRelease) comp.setRelease(lastRelease = release);
        float minRatio = 1;
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            auto* data = buffer.getWritePointer(ch);
            for (int i = 0; i < buffer.getNumSamples(); ++i)
            {
                const float x = data[i];
                data[i] = comp.processSample(ch, x);
                if (std::abs(x) > 1.e-6f) minRatio = juce::jmin(minRatio, std::abs(data[i] / x));
            }
        }
        reduction = -juce::Decibels::gainToDecibels(minRatio);
    }
    reductionDb = juce::jmax(reduction, reductionDb.load() - (float) (30 * buffer.getNumSamples() / sampleRate));
    chain.get<makeupIndex>().process(context);
    if (old) chain.get<pannerIndex>().process(context);
    if (smoothedReverbMix.getCurrentValue() > 0 || old)
        reverbDrain = (int) (sampleRate * 0.1);
    if (reverbDrain > 0)
    {
        chain.get<reverbIndex>().process(context);
        reverbDrain -= buffer.getNumSamples();
        if (reverbDrain <= 0 && !old) chain.get<reverbIndex>().reset();
    }
    if (!old)
    {
        chain.get<pannerIndex>().process(context);
        chain.get<gainIndex>().process(context);
    }

    if (limiterOn.load())
        applyLimiter(buffer);
}

void MixerChannel::applyLimiter(juce::AudioBuffer<float>& buffer) noexcept
{
    const float ceiling = juce::Decibels::decibelsToGain(limiterCeilingDb);
    const int channels = buffer.getNumChannels();
    auto* const* data = buffer.getArrayOfWritePointers();

    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        float peak = 0.0f;
        for (int ch = 0; ch < channels; ++ch)
            peak = juce::jmax(peak, std::abs(data[ch][i]));

        // Release towards unity, but never above what this sample allows.
        limiterGain = 1.0f - (1.0f - limiterGain) * limiterReleaseCoeff;
        if (peak * limiterGain > ceiling)
            limiterGain = ceiling / peak;

        if (limiterGain < 1.0f)
            for (int ch = 0; ch < channels; ++ch)
                data[ch][i] *= limiterGain;
    }
}

void MixerChannel::setLowCut(bool enabled)
{
    lowCut = enabled;
}

void MixerChannel::setLimiterEnabled(bool enabled)
{
    limiterOn = enabled;
}

void MixerChannel::reset()
{
    chain.reset();
}

void MixerChannel::setGainDb(float newGainDb)
{
    gainDb = newGainDb;
}

void MixerChannel::setLowGainDb(float newGainDb)
{
    lowGainDb = newGainDb;
}

void MixerChannel::setMidGainDb(float newGainDb)
{
    midGainDb = newGainDb;
}

void MixerChannel::setHighGainDb(float newGainDb)
{
    highGainDb = newGainDb;
}

void MixerChannel::setCompressionAmount(float amount0to1)
{
    compressionAmount = juce::jlimit(0.0f, 1.0f, amount0to1);
}

void MixerChannel::setPan(float newPan)
{
    panValue = juce::jlimit(-1.0f, 1.0f, newPan);
}

void MixerChannel::setReverbMix(float wet0to1)
{
    reverbMix = juce::jlimit(0.0f, 1.0f, wet0to1);
}

void MixerChannel::setReverbRoomSize(float newRoomSize0to1)
{
    reverbRoomSize = juce::jlimit(0.0f, 1.0f, newRoomSize0to1);
}

void MixerChannel::setReverbDamping(float newDamping0to1)
{
    reverbDamping = juce::jlimit(0.0f, 1.0f, newDamping0to1);
}

void MixerChannel::updateLowShelf(float currentGainDb)
{
    // ArrayCoefficients (unlike Coefficients::makeLowShelf) returns a plain stack std::array, not
    // a new heap-allocated Coefficients object, so assigning it into our already-allocated state
    // object is allocation-free - see the class doc comment above.
    *chain.get<lowShelfIndex>().state =
        juce::dsp::IIR::ArrayCoefficients<float>::makeLowShelf(sampleRate, lowFrequencyHz, 0.707f,
                                                                 juce::Decibels::decibelsToGain(currentGainDb));
}

void MixerChannel::updateMidPeak(float currentGainDb)
{
    *chain.get<midPeakIndex>().state =
        juce::dsp::IIR::ArrayCoefficients<float>::makePeakFilter(sampleRate, midFrequencyHz, 1.0f,
                                                                   juce::Decibels::decibelsToGain(currentGainDb));
}

void MixerChannel::updateHighShelf(float currentGainDb)
{
    *chain.get<highShelfIndex>().state =
        juce::dsp::IIR::ArrayCoefficients<float>::makeHighShelf(sampleRate, highFrequencyHz, 0.707f,
                                                                  juce::Decibels::decibelsToGain(currentGainDb));
}

void MixerChannel::updateCompressor(float currentAmount)
{
    chain.get<compressorIndex>().setThreshold(compressorThresholdFloorDb * currentAmount);
    chain.get<compressorIndex>().setRatio(1.0f + (compressorMaxRatio - 1.0f) * currentAmount);
    chain.get<makeupIndex>().setGainDecibels(makeupGainDb(currentAmount));
}

void MixerChannel::updateReverb(float currentWet)
{
    juce::dsp::Reverb::Parameters params;
    params.roomSize = roomRamp.getCurrentValue();
    params.damping = dampingRamp.getCurrentValue();
    params.wetLevel = currentWet;
    // juce::Reverb internally multiplies dryLevel by 2 (its dryScaleFactor), so passing
    // (1 - wet) made every channel +6 dB louder at a 0 reverb send - track + master compounded
    // to +12 dB and clipped playback and exports. Halve it so the dry path is exactly unity.
    params.dryLevel = (1.0f - currentWet) * 0.5f;
    params.width = 1.0f;
    params.freezeMode = 0.0f;

    chain.get<reverbIndex>().setParameters(params);
}
