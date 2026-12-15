#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

/** --ui-audio-probe=<report.txt>[:<name filter>]: measures every Windows driver mode TapeDeck can
    use with one interface (default: the first device whose name contains "SSL"), then quits.

    For each driver type (Windows Audio shared / Exclusive / Low Latency, DirectSound) and each
    buffer size it opens the interface at 2 in / 2 out, outputs SILENCE, simulates a 30% DSP load in
    the callback for 6 seconds, and records: the block sizes actually delivered, the callback
    period, late callbacks (gap > 1.8x the buffer period = an audible dropout), the driver's xrun
    count where it has one, and the input + output latency the driver reports (which is what
    TapeDeck uses to line up takes). Nothing in the app's settings is touched. */
namespace AudioProbe
{
struct Stats final : public juce::AudioIODeviceCallback
{
    static constexpr int maxCallbacks = 40000;
    std::vector<juce::int64> ticks = std::vector<juce::int64>((size_t) maxCallbacks);
    std::vector<int> sizes = std::vector<int>((size_t) maxCallbacks);
    std::atomic<int> count { 0 };
    double sampleRate = 48000.0;
    double loadFraction = 0.3;
    float inputPeak = 0.0f;

    void audioDeviceIOCallbackWithContext(const float* const* in, int numIn, float* const* out, int numOut,
                                          int numSamples, const juce::AudioIODeviceCallbackContext&) override
    {
        const auto start = juce::Time::getHighResolutionTicks();
        const int n = count.load();
        if (n < maxCallbacks)
        {
            ticks[(size_t) n] = start;
            sizes[(size_t) n] = numSamples;
            count.store(n + 1);
        }
        for (int c = 0; c < numIn; ++c)
            if (in[c] != nullptr)
                for (int i = 0; i < numSamples; ++i)
                    inputPeak = std::max(inputPeak, std::abs(in[c][i]));
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
                juce::FloatVectorOperations::clear(out[c], numSamples);
        // a mixing load: spin for loadFraction of the block's duration
        const auto busy = juce::Time::secondsToHighResolutionTicks(loadFraction * numSamples / sampleRate);
        while (juce::Time::getHighResolutionTicks() - start < busy) {}
    }

    void audioDeviceAboutToStart(juce::AudioIODevice* d) override { sampleRate = d->getCurrentSampleRate(); }
    void audioDeviceStopped() override {}
};

inline juce::String pickName(const juce::StringArray& names, const juce::String& filter, bool preferUnnumbered)
{
    juce::StringArray hits;
    for (auto& n : names)
        if (n.containsIgnoreCase(filter))
            hits.add(n);
    if (hits.isEmpty())
        return {};
    if (preferUnnumbered)   // WASAPI lists "Input (SSL...)" (both channels) and "Input 1 (...)", "Input 2 (...)"
        for (auto& h : hits)
            if (h.startsWithIgnoreCase("Input (") || h.containsIgnoreCase("1/2"))
                return h;
    return hits[0];
}

inline juce::String run(const juce::File& report, const juce::String& filter)
{
    juce::String out;
    auto line = [&](const juce::String& s) { out << s << "\n"; std::cout << s << std::endl; report.replaceWithText(out); };

    juce::AudioDeviceManager manager;
    juce::OwnedArray<juce::AudioIODeviceType> types;
    manager.createAudioDeviceTypes(types);
    line("TapeDeck audio probe  " + juce::Time::getCurrentTime().toString(true, true) + "  filter \"" + filter + "\"");
    line("Each run: 2 in / 2 out, silent output, 30% simulated DSP load, 6 s.");
    line("late = callback gap > 1.8x the buffer period (an audible dropout).");
    line("");

    for (auto* type : types)
    {
        type->scanForDevices();
        const auto outs = type->getDeviceNames(false);
        const auto ins = type->getDeviceNames(true);
        const auto outName = pickName(outs, filter, true);
        const auto inName = pickName(ins, filter, true);
        line("== " + type->getTypeName() + "   out: " + (outName.isEmpty() ? "-" : outName) + "   in: " + (inName.isEmpty() ? "-" : inName));
        if (outName.isEmpty() && inName.isEmpty())
            continue;

        std::unique_ptr<juce::AudioIODevice> device(type->createDevice(outName, inName));
        if (device == nullptr)
        {
            line("   could not create the device");
            continue;
        }
        const auto rates = device->getAvailableSampleRates();
        const double rate = rates.contains(48000.0) ? 48000.0 : (rates.isEmpty() ? 0.0 : rates[0]);
        juce::StringArray rateText;
        for (auto r : rates) rateText.add(juce::String((int) r));
        juce::StringArray bufText;
        for (auto b : device->getAvailableBufferSizes()) bufText.add(juce::String(b));
        line("   rates: " + rateText.joinIntoString(" ") + "   buffers: " + bufText.joinIntoString(" ")
             + "   default buffer: " + juce::String(device->getDefaultBufferSize()));

        // the smallest buffer, then the usual sizes the device offers
        juce::Array<int> tryBuffers;
        const auto avail = device->getAvailableBufferSizes();
        if (! avail.isEmpty())
            tryBuffers.add(avail[0]);
        for (int b : { 32, 64, 128, 256, 512 })
            if (avail.contains(b))
                tryBuffers.addIfNotAlreadyThere(b);
        if (tryBuffers.isEmpty())
            tryBuffers.add(device->getDefaultBufferSize());

        for (int buffer : tryBuffers)
        {
            juce::BigInteger inCh, outCh;
            inCh.setRange(0, juce::jmin(2, device->getInputChannelNames().size()), true);
            outCh.setRange(0, juce::jmin(2, device->getOutputChannelNames().size()), true);
            const auto err = device->open(inCh, outCh, rate, buffer);
            if (err.isNotEmpty())
            {
                line("   buffer " + juce::String(buffer) + ": OPEN FAILED - " + err);
                device->close();
                continue;
            }
            Stats stats;
            stats.sampleRate = device->getCurrentSampleRate();
            const int xrunsBefore = device->getXRunCount();
            device->start(&stats);
            juce::Thread::sleep(6000);
            device->stop();
            const int xrunsAfter = device->getXRunCount();
            const int actualBuffer = device->getCurrentBufferSizeSamples();
            const int inLat = device->getInputLatencyInSamples();
            const int outLat = device->getOutputLatencyInSamples();
            const double sr = device->getCurrentSampleRate();
            device->close();

            const int n = stats.count.load();
            int minSize = 1 << 30, maxSize = 0, late = 0;
            double maxGapMs = 0.0, sumGapMs = 0.0;
            for (int i = 0; i < n; ++i)
            {
                minSize = std::min(minSize, stats.sizes[(size_t) i]);
                maxSize = std::max(maxSize, stats.sizes[(size_t) i]);
            }
            // ignore the first half second (start-up)
            const int skip = (int) (0.5 * sr / juce::jmax(1, actualBuffer));
            for (int i = juce::jmax(1, skip); i < n; ++i)
            {
                const double gapMs = 1000.0 * juce::Time::highResolutionTicksToSeconds(stats.ticks[(size_t) i] - stats.ticks[(size_t) i - 1]);
                const double expected = 1000.0 * stats.sizes[(size_t) i - 1] / sr;
                maxGapMs = std::max(maxGapMs, gapMs);
                sumGapMs += gapMs;
                if (gapMs > 1.8 * expected)
                    ++late;
            }
            const int counted = juce::jmax(1, n - juce::jmax(1, skip));
            const double bufMs = 1000.0 * actualBuffer / sr;
            line(juce::String::formatted("   buffer %4d -> got %4d (%.2f ms) @ %d Hz | blocks %d-%d | callbacks %d, avg %.2f ms, max gap %.2f ms | late %d | xruns %ls | reported latency in %d + out %d = %d smp (%.1f ms round trip)",
                                         buffer, actualBuffer, bufMs, (int) sr, minSize == (1 << 30) ? 0 : minSize, maxSize, n,
                                         sumGapMs / counted, maxGapMs, late,
                                         xrunsBefore < 0 ? L"n/a" : juce::String(xrunsAfter - xrunsBefore).toWideCharPointer(),
                                         inLat, outLat, inLat + outLat, 1000.0 * (inLat + outLat) / sr));
            if (n == 0)
                line("      NO CALLBACKS - the driver never ran");
        }
        line("");
    }
    line("PROBE_DONE");
    return out;
}
} // namespace AudioProbe
