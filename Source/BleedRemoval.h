#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

/**
 * Playback-bleed removal for a finished take.
 *
 * Some interfaces (e.g. a Focusrite Vocaster on Android, where only its "mix" input channels
 * reach the phone) put whatever the app plays - the click, other tracks, the monitored input -
 * into the input the take is recorded from. That copy is digital: a fixed delay and gain of
 * exactly what we sent out (measured: removing it leaves the leak > 50 dB down). So while
 * recording, the engine also writes its output ("reference", sample-aligned with the take files)
 * and after Stop this finds the delay, fits the gain and subtracts it.
 *
 * Conservative: does nothing unless the reference clearly shows up in the take.
 */
namespace BleedRemoval
{
    struct Result
    {
        bool applied = false;
        double reductionDb = 0.0; // how much quieter the take's bleed-carrying part got
        int delaySamples = -1;
    };

    namespace detail
    {
        inline bool read(const juce::File& file, juce::AudioBuffer<float>& buffer, double& sampleRate, int maxSamples)
        {
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
            if (reader == nullptr || reader->lengthInSamples <= 0 || reader->lengthInSamples > maxSamples)
                return false;
            sampleRate = reader->sampleRate;
            buffer.setSize((int) reader->numChannels, (int) reader->lengthInSamples);
            return reader->read(&buffer, 0, buffer.getNumSamples(), 0, true, true);
        }

        /** Lag d >= 0 (take lags reference) maximising |sum take[n] * ref[n - d]|, and how clearly. */
        inline int findDelay(const float* take, const float* ref, int numSamples, int maxLag, double& prominence)
        {
            int order = 1;
            while ((1 << order) < numSamples + maxLag && order < 22)
                ++order;
            const int size = 1 << order;
            const int used = juce::jmin(numSamples, size - maxLag);
            juce::dsp::FFT fft(order);
            std::vector<float> a((size_t) size * 2, 0.0f), b((size_t) size * 2, 0.0f);
            std::copy(take, take + used, a.begin());
            std::copy(ref, ref + used, b.begin());
            fft.performRealOnlyForwardTransform(a.data());
            fft.performRealOnlyForwardTransform(b.data());
            for (int k = 0; k < size; ++k) // the whole (two-sided) spectrum the inverse expects
            {
                // a * conj(b): correlation of take against reference
                const float ar = a[(size_t) 2 * k], ai = a[(size_t) 2 * k + 1];
                const float br = b[(size_t) 2 * k], bi = b[(size_t) 2 * k + 1];
                const float re = ar * br + ai * bi, im = ai * br - ar * bi;
                // GCC-PHAT: keep only the phase, so tonal music still gives one sharp peak at
                // the true delay instead of a broad hump.
                const float mag = std::sqrt(re * re + im * im) + 1.0e-12f;
                a[(size_t) 2 * k] = re / mag;
                a[(size_t) 2 * k + 1] = im / mag;
            }
            fft.performRealOnlyInverseTransform(a.data());

            int best = -1;
            float bestValue = 0.0f;
            std::vector<float> magnitudes;
            magnitudes.reserve((size_t) maxLag + 1);
            for (int d = 0; d <= maxLag; ++d)
            {
                const float v = std::abs(a[(size_t) d]);
                magnitudes.push_back(v);
                if (v > bestValue)
                {
                    bestValue = v;
                    best = d;
                }
            }
            std::nth_element(magnitudes.begin(), magnitudes.begin() + (long) magnitudes.size() / 2, magnitudes.end());
            const float median = magnitudes[magnitudes.size() / 2];
            prominence = median > 0.0f ? bestValue / median : 0.0;
            return best;
        }
    }

    /** Rewrites `take` in place with the reference's bleed subtracted (when it's clearly there). */
    inline Result process(const juce::File& take, const juce::File& reference)
    {
        Result result;
        constexpr int maxSamples = 48000 * 60 * 20; // 20 minutes
        juce::AudioBuffer<float> t, r;
        double sr = 0.0, refSr = 0.0;
        if (!detail::read(take, t, sr, maxSamples) || !detail::read(reference, r, refSr, maxSamples) || sr != refSr)
            return result;

        const int n = juce::jmin(t.getNumSamples(), r.getNumSamples());
        if (n < (int) sr) // under a second: not worth it
            return result;

        // Mono reference for finding the delay; L/R kept for the fit (panned tracks).
        std::vector<float> mono((size_t) n);
        const auto* rl = r.getReadPointer(0);
        const auto* rr = r.getReadPointer(juce::jmin(1, r.getNumChannels() - 1));
        float refPeak = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            mono[(size_t) i] = 0.5f * (rl[i] + rr[i]);
            refPeak = juce::jmax(refPeak, std::abs(mono[(size_t) i]));
        }
        if (refPeak < 1.0e-5f)
            return result; // nothing was playing

        std::vector<float> takeMono((size_t) n, 0.0f);
        for (int c = 0; c < t.getNumChannels(); ++c)
            juce::FloatVectorOperations::add(takeMono.data(), t.getReadPointer(c), n);

        const int maxLag = juce::jmin((int) sr, n / 2); // round trips are well under a second
        const int analyse = juce::jmin(n, (int) (sr * 20.0));
        double prominence = 0.0;
        const int delay = detail::findDelay(takeMono.data(), mono.data(), analyse, maxLag, prominence);
        if (delay < 0 || prominence < 12.0)
            return result; // no clear copy of the output in the take
        result.delaySamples = delay;

        double before = 0.0, after = 0.0;
        for (int c = 0; c < t.getNumChannels(); ++c)
        {
            float* x = t.getWritePointer(c);
            // Least squares: x[i] ~ gl * L[i - delay] + gr * R[i - delay] (falls back to mono).
            double ll = 0, lr = 0, rr2 = 0, xl = 0, xr = 0;
            for (int i = delay; i < n; ++i)
            {
                const double L = rl[i - delay], R = rr[i - delay], X = x[i];
                ll += L * L; lr += L * R; rr2 += R * R; xl += X * L; xr += X * R;
            }
            double gl = 0, gr = 0;
            const double det = ll * rr2 - lr * lr;
            if (det > 1.0e-6 * (ll * rr2 + 1.0e-30))
            {
                gl = (xl * rr2 - xr * lr) / det;
                gr = (xr * ll - xl * lr) / det;
            }
            else if (ll + rr2 > 0)
                gl = gr = (xl + xr) / (ll + rr2 + 2.0 * lr + 1.0e-30); // L == R: one gain on each
            for (int i = delay; i < n; ++i)
            {
                const double est = gl * rl[i - delay] + gr * rr[i - delay];
                before += (double) x[i] * x[i];
                const float cleaned = (float) (x[i] - est);
                after += (double) cleaned * cleaned;
                x[i] = cleaned;
            }
        }
        if (after >= before * 0.98) // < 0.1 dB: leave the take exactly as recorded
            return result;

        // Same format as the capture (24-bit WAV), written next to it, then swapped in.
        juce::WavAudioFormat wav;
        const auto temp = take.getSiblingFile(take.getFileNameWithoutExtension() + ".clean.tmp");
        temp.deleteFile();
        {
            std::unique_ptr<juce::AudioFormatWriter> writer(
                wav.createWriterFor(temp.createOutputStream().release(), sr, (unsigned int) t.getNumChannels(), 24, {}, 0));
            if (writer == nullptr || !writer->writeFromAudioSampleBuffer(t, 0, t.getNumSamples()))
            {
                temp.deleteFile();
                return result;
            }
        }
        if (!temp.moveFileTo(take))
        {
            temp.deleteFile();
            return result;
        }
        result.applied = true;
        result.reductionDb = 10.0 * std::log10(before / juce::jmax(after, 1.0e-30));
        return result;
    }
}
