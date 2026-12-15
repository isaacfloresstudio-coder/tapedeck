#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <memory>

/**
 * Every audio file the project plays from: recordings (one WAV per take, never rewritten),
 * imports and anything they were copied/pasted from. Clips refer to entries by index, so copy,
 * paste and loop-fill never duplicate audio - they just add clips pointing at the same file.
 *
 * Playback reads come from memory-mapped WAVs whose pages are pre-loaded when the file is added,
 * so the audio thread copies from RAM instead of waiting on the disk (antivirus, cloud sync or a
 * slow drive used to be able to cause dropouts). Files at a different sample rate from the audio
 * device are converted once to "<name> @<rate>.wav" next to the original.
 *
 * Threading: add()/clear() run on the message thread; the entry list is only ever appended to,
 * and appends happen under the engine's audio lock, so the audio thread (which holds that lock
 * for each callback) never sees a half-updated list. Entries are never removed during a session
 * (undo snapshots may still point at them).
 */
class AudioPool
{
public:
    struct Entry
    {
        juce::File file;
        std::unique_ptr<juce::AudioFormatReader> reader; // memory-mapped where possible
        juce::int64 lengthSamples = 0;
        double sampleRate = 44100.0;
        std::unique_ptr<juce::AudioThumbnail> thumbnail;

        double getLengthSeconds() const noexcept { return sampleRate > 0.0 ? (double) lengthSamples / sampleRate : 0.0; }
    };

    AudioPool(juce::AudioFormatManager& fm, juce::AudioThumbnailCache& cache, juce::CriticalSection& audioLockToUse)
        : formatManager(fm), thumbnailCache(cache), audioLock(audioLockToUse) {}

    /** The rate files are played at (the audio device's); set before adding files. */
    void setTargetSampleRate(double newRate) noexcept { targetRate = newRate > 0.0 ? newRate : targetRate; }
    double getTargetSampleRate() const noexcept { return targetRate; }

    /** Adds (or finds) a file; returns its index, or -1 if it can't be read. Message thread. */
    int add(const juce::File& file)
    {
        if (!file.existsAsFile())
            return -1;

        for (int i = 0; i < entries.size(); ++i)
            if (entries.getUnchecked(i)->file == file)
                return i;

        auto playable = file;
        {
            std::unique_ptr<juce::AudioFormatReader> probe(formatManager.createReaderFor(file));
            if (probe == nullptr || probe->lengthInSamples <= 0)
                return -1;
            if (std::abs(probe->sampleRate - targetRate) > 0.5 || !file.hasFileExtension("wav"))
            {
                playable = convertedCopy(file, *probe);
                if (playable == juce::File())
                    return -1;
                for (int i = 0; i < entries.size(); ++i)
                    if (entries.getUnchecked(i)->file == playable)
                        return i;
            }
        }

        auto entry = std::make_unique<Entry>();
        entry->file = playable;
        entry->reader = openForPlayback(playable);
        if (entry->reader == nullptr)
            return -1;
        entry->lengthSamples = entry->reader->lengthInSamples;
        entry->sampleRate = entry->reader->sampleRate;
        entry->thumbnail = std::make_unique<juce::AudioThumbnail>(512, formatManager, thumbnailCache);
        entry->thumbnail->setSource(new juce::FileInputSource(playable));

        const juce::ScopedLock sl(audioLock);
        entries.add(entry.release());
        return entries.size() - 1;
    }

    int size() const noexcept { return entries.size(); }

    /** Forgets every file (closing their memory maps, so Windows lets them be moved/deleted).
        Only when no track, clip or undo snapshot refers to the pool any more; under the audio lock. */
    void clear()
    {
        const juce::ScopedLock sl(audioLock);
        entries.clear();
    }

    /** The engine's audio lock - held by anything that adds/removes clips (array reallocation). */
    juce::CriticalSection& getAudioLock() noexcept { return audioLock; }
    const Entry* get(int index) const noexcept { return juce::isPositiveAndBelow(index, entries.size()) ? entries.getUnchecked(index) : nullptr; }
    juce::File getFile(int index) const { auto* e = get(index); return e != nullptr ? e->file : juce::File(); }
    double getLengthSeconds(int index) const noexcept { auto* e = get(index); return e != nullptr ? e->getLengthSeconds() : 0.0; }
    juce::AudioThumbnail* getThumbnail(int index) const noexcept { auto* e = get(index); return e != nullptr ? e->thumbnail.get() : nullptr; }

    /** A separate (thread-private) reader for the same file - offline export uses these. */
    std::unique_ptr<juce::AudioFormatReader> createExtraReader(int index) const
    {
        auto* e = get(index);
        return e != nullptr ? openForPlayback(e->file) : nullptr;
    }

private:
    std::unique_ptr<juce::AudioFormatReader> openForPlayback(const juce::File& file) const
    {
        juce::WavAudioFormat wav;
        if (auto* mapped = wav.createMemoryMappedReader(file))
        {
            std::unique_ptr<juce::MemoryMappedAudioFormatReader> reader(mapped);
            if (reader->mapEntireFile())
            {
                // Touch every page now (message thread) so the audio thread never page-faults
                // into the disk later.
                const auto bytesPerFrame = juce::jmax<juce::int64>(1, (juce::int64) reader->numChannels * reader->bitsPerSample / 8);
                const auto step = juce::jmax<juce::int64>(1, 4096 / bytesPerFrame);
                for (juce::int64 s = 0; s < reader->lengthInSamples; s += step)
                    reader->touchSample(s);
                return reader;
            }
        }
        return std::unique_ptr<juce::AudioFormatReader>(formatManager.createReaderFor(file));
    }

    /** Resamples/transcodes to a WAV at targetRate next to the source (once; reused after). */
    juce::File convertedCopy(const juce::File& source, juce::AudioFormatReader& reader) const
    {
        const auto out = source.getSiblingFile(source.getFileNameWithoutExtension() + " @" + juce::String(juce::roundToInt(targetRate)) + ".wav");
        if (out.existsAsFile())
            return out;

        const int channels = (int) juce::jmin(2u, reader.numChannels);
        juce::AudioFormatReaderSource readerSource(&reader, false);
        juce::ResamplingAudioSource resampler(&readerSource, false, channels);
        resampler.setResamplingRatio(reader.sampleRate / targetRate);
        resampler.prepareToPlay(4096, targetRate);

        const auto total = (juce::int64) std::ceil((double) reader.lengthInSamples * targetRate / reader.sampleRate);
        auto stream = out.createOutputStream();
        if (stream == nullptr)
            return {};
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(stream.get(), targetRate, (unsigned int) channels, 24, {}, 0));
        if (writer == nullptr)
            return {};
        stream.release();

        juce::AudioBuffer<float> block(channels, 4096);
        for (juce::int64 done = 0; done < total;)
        {
            const int n = (int) juce::jmin<juce::int64>(4096, total - done);
            juce::AudioSourceChannelInfo info(&block, 0, n);
            resampler.getNextAudioBlock(info);
            writer->writeFromAudioSampleBuffer(block, 0, n);
            done += n;
        }
        return out;
    }

    juce::AudioFormatManager& formatManager;
    juce::AudioThumbnailCache& thumbnailCache;
    juce::CriticalSection& audioLock;
    juce::OwnedArray<Entry> entries;
    double targetRate = 44100.0;
};
