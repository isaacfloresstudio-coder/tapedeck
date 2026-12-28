#pragma once

#include "PeakMeter.h"
#include "ClipRender.h"
#include "AudioPool.h"

#include <juce_audio_utils/juce_audio_utils.h>
#include "MixerChannel.h"

/**
 * One audio track: a list of clips (each pointing at an AudioPool file), its mixer channel, and
 * live recording into a capture file. Recording writes through JUCE's
 * AudioFormatWriter::ThreadedWriter, which is safe to call from the audio thread (samples go into
 * a lock-free FIFO and are flushed to disk on a background thread). Playback reads the pool's
 * memory-mapped files, so neither direction touches the disk on the audio thread.
 */
class Track
{
public:
    Track(AudioPool& poolToUse, juce::TimeSliceThread& threadToUse, juce::String trackName);
    ~Track();

    void prepareToPlay(int samplesPerBlockExpected, double sampleRate);
    void releaseResources() {}

    // Renders this track into bufferToFill (already cleared by the caller) and runs it through
    // the track's mixer. renderClips = false skips clip playback (transport stopped);
    // monitorInput (nullable) is a live input channel summed in before the mixer.
    void addNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill, double blockStartSeconds, double sampleRate,
                           bool renderClips = true, const float* monitorLeft = nullptr, const float* monitorRight = nullptr);

    // Called from the audio thread while armed and the engine is recording.
    void processRecordingBlock(const float* const* inputChannelData, int numInputChannels, int numSamples);

    // Recording writes only a capture file; when it stops, the engine adds the file to the pool
    // and places a clip (or a stack of takes) for it - the track's other clips are kept.
    void startRecording(const juce::File& fileToRecordTo, double sampleRate, int numChannels);
    juce::File finishRecording();   // finalises the capture; returns it ({} if not recording)
    void discardRecording();        // aborts (e.g. Stop during count-in) and deletes the capture
    // Two-step start so the (slow) file creation happens off the audio lock: prepare opens the
    // file and its disk buffer; begin (quick, under the lock) makes it live.
    void prepareRecording(const juce::File& fileToRecordTo, double sampleRate, int numChannels);
    void beginPreparedRecording();
    /** Input blocks lost because the disk couldn't keep up (since the last call). */
    int takeDroppedBlocks() noexcept { return droppedBlocks.exchange(0); }

    // Clip list. Index-based since ClipComponent re-fetches its clip after drags mutate it.
    int getNumClips() const noexcept { return clips.size(); }
    Clip& getClip(int index) noexcept { return clips.getReference(index); }
    const Clip& getClip(int index) const noexcept { return clips.getReference(index); }
    const juce::Array<Clip>& getClips() const noexcept { return clips; }
    double getClipEffectiveLength(int index) const noexcept;
    double getSourceLengthSeconds(const Clip& clip) const noexcept { return pool.getLengthSeconds(clip.source); }

    void addClip(int source, double startTime, double sourceOffset, double length);

    // Places a clip, trimming/splitting whatever it overlaps so it's authoritative in its range.
    void placeClip(Clip clip);
    void isolateRange(int index, juce::Range<double> range);
    void removeClip(int index);
    void clearClips();

    // Splits the clip spanning `atSeconds` into two adjacent clips (same source, takes kept on
    // both). Returns false if no clip spans that point.
    bool splitAt(double atSeconds);

    // The clips covering [from, to), trimmed to it, startTime relative to `from` (clipboard).
    juce::Array<Clip> copyRange(double from, double to) const;

    // One 10 ms peak per slot. The UI only reads samples already captured.
    float capturePeak(double seconds) const noexcept
    {
        const int slot = (int) (seconds * binsPerSecond);
        const int end = publishedBins.load();
        return slot >= 0 && slot >= end - maxBins && slot < end
            ? captureBins[(size_t) (slot % maxBins)].load() : 0.0f;
    }

    AudioPool& getPool() noexcept { return pool; }
    MixerChannel& getMixer() noexcept { return mixer; }

    void setArmed(bool shouldBeArmed) noexcept { armed = shouldBeArmed; }
    bool isArmed() const noexcept { return armed; }
    bool isRecording() const noexcept { return recording.load(); }
    bool hasAudio() const noexcept { return !clips.isEmpty(); }

    void setMuted(bool shouldBeMuted) noexcept { muted = shouldBeMuted; }
    bool isMuted() const noexcept { return muted; }

    // Solo: while any track is soloed, only soloed tracks play (the engine applies it).
    void setSoloed(bool shouldBeSoloed) noexcept { soloed = shouldBeSoloed; }
    bool isSoloed() const noexcept { return soloed.load(); }

    // Stereo input: records/monitors inputChannel and inputChannel + 1 as L/R.
    void setStereoInput(bool shouldBeStereo) noexcept { stereoInput = shouldBeStereo; }
    bool isStereoInput() const noexcept { return stereoInput.load(); }
    int getNumRecordChannels() const noexcept { return stereoInput.load() ? 2 : 1; }

    // Which device input channel this track records from (0-based); -1 means "None" (no input).
    void setInputChannel(int channelIndex) noexcept { inputChannel = channelIndex; }
    int getInputChannel() const noexcept { return inputChannel; }

    const juce::String& getName() const noexcept { return name; }
    PeakMeter& getOutputMeter() noexcept { return outputMeter; }

private:
    double effectiveEnd(const Clip& clip) const noexcept;

    // Allocate only when arming a recording, never in the audio callback.
    static constexpr int maxBins = 90000; // rolling 15 minutes of live preview
    double binsPerSecond = 100;
    std::unique_ptr<std::atomic<float>[]> captureBins;
    std::atomic<int> publishedBins{0};
    int binSamples = 441, partialSamples = 0;
    float partialPeak = 0;
    void preparePeaks(double rate);
    AudioPool& pool;
    juce::TimeSliceThread& backgroundThread;
    juce::String name;
    juce::File captureFile;

    MixerChannel mixer;
    juce::Array<Clip> clips;
    juce::AudioBuffer<float> renderScratch;

    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threadedWriter;
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> activeWriter{nullptr};
    std::atomic<int> droppedBlocks{0};
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> pendingWriter;
    juce::File pendingFile;
    std::atomic<bool> recording{false};
    PeakMeter outputMeter;
    bool armed = false;
    std::atomic<bool> muted{false}, soloed{false}, stereoInput{false};
    int inputChannel = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Track)
};
