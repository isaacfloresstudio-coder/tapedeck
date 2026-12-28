#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "Track.h"
#include "MixerChannel.h"
#include "MusicalTime.h"

/**
 * Owns the audio device, the track list, and the transport (play/record).
 * Mixes every track's playback into the output and, while recording,
 * pushes live input into every armed track.
 */
class AudioEngine : public juce::AudioIODeviceCallback
{
public:
    AudioEngine();
    /** Opens the audio device (saved state, or the default). Call once, after the window shows. */
    void openDevice(const juce::XmlElement* savedState = nullptr);
    bool isDeviceOpen() const noexcept { return deviceOpened; }
    /**
     * After a recording: audio-device dropouts (xruns) and input blocks lost to slow storage
     * since it started. Either one means clicks in the take. Resets the storage count.
     */
    struct GlitchReport { int deviceXruns = 0, droppedBlocks = 0; };
    GlitchReport takeRecordingGlitchReport();
    /**
     * Phones: when a USB audio interface is plugged in, use it for BOTH input and output (one
     * clock - a USB input with the phone's speaker as output drifts and crackles). Called at
     * start-up and when the app comes back to the front. Returns the interface's name when it
     * switched, else {}.
     */
    juce::String preferUsbInterface();

    // ---- Inputs, by name. Track input indices count the device's ACTIVE input channels.
    int getNumActiveInputs() const noexcept { return currentInputChannels; }
    /** Known interfaces' channel names ("MIC", "MIX L"...); {} when unknown. */
    juce::String getInputChannelName(int activeIndex) const;
    juce::String getInterfaceName() const;
    /** The channel a voice/instrument track should record from: the mic on a Vocaster, else 0. */
    int getPreferredInputChannel() const;
    /** Tracks still on the default input (IN 1, mono) move to the preferred one. Returns how many. */
    int applyPreferredInput();
    /** Opens every input channel of the current device (only for interfaces with more than 2). */
    void openAllInputs();
    ~AudioEngine() override;

    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                           float* const* outputChannelData, int numOutputChannels,
                                           int numSamples, const juce::AudioIODeviceCallbackContext& context) override;

    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }
    juce::AudioFormatManager& getFormatManager() noexcept { return formatManager; }
    MixerChannel& getMasterChannel() noexcept { return masterChannel; }

    // Level metering (UI thread): highest peak since the previous call, then reset. Inputs are
    // measured whenever the device runs (so armed tracks show their input level while stopped);
    // master is the post-master-channel mix, before the metronome click is added.
    float takeInputPeak(int inputChannel) noexcept { return juce::isPositiveAndBelow(inputChannel, maxMeteredInputs) ? inputMeters[inputChannel].take() : 0.0f; }
    float takeMasterPeak(int channel) noexcept { return juce::isPositiveAndBelow(channel, 2) ? masterMeters[channel].take() : 0.0f; }
    static constexpr int maxMeteredInputs = 16;
    /** Loudest sample per input channel since the last call (diagnostics: which channel has what). */
    juce::String takeChannelPeaksReport();
    /** After Stop: what bleed removal did ("" = nothing found). */
    juce::String takeBleedReport() { return std::exchange(lastBleedReport, {}); }

    // Message-thread-only (never touched by the audio callback, which stays in raw seconds).
    MusicalTime& getMusicalTime() noexcept { return musicalTime; }

    Track& addTrack(const juce::String& name);
    void removeTrack(int index);
    void clearAllTracks();
    /** New session: no tracks and no audio files held open (the pool is emptied). */
    void resetSession();
    int getNumTracks() const noexcept { return tracks.size(); }
    Track* getTrack(int index) const noexcept { return tracks[index]; }

    void startPlayback();
    void stopPlayback();

    // Starts recording into every armed track (raw captures go in projectFolder).
    // countInMeasures > 0 rewinds the live playhead by that many measures first and holds off
    // actually writing samples (though the click still sounds and any existing clips still play)
    // until it reaches the originally-intended start point.
    //
    // With take mode on (setTakeMode), recording snaps to the nearest bar and loops: record
    // `recBars`, rest `restBars` (the rest bars are the ones just before the take, so they work as
    // a lead-in), record again... until Stop. Every pass becomes a take of one clip; the last
    // complete one is active. The click is forced on throughout.
    void startRecording(const juce::File& projectFolder, int countInMeasures);

    // Ends recording and commits each armed track's capture: the capture WAV joins the audio
    // pool as-is (never rewritten) and is placed as a clip (or a stack of takes) - the track's
    // other clips are kept. Writing starts one handle (getRecordHandleSeconds) before the
    // record point, so the clip can crossfade into what was played just before it.
    // Returns the number of takes committed on the busiest track (0 = nothing recorded).
    int stopRecording();

    // Take mode (message thread; applies to the next recording).
    void setTakeMode(bool enabled, int recBars, int restBars) noexcept
    {
        takeModeEnabled = enabled;
        takeRecBars = juce::jlimit(1, 64, recBars);
        takeRestBars = juce::jlimit(0, 16, restBars);
    }
    bool isTakeModeEnabled() const noexcept { return takeModeEnabled; }
    int getTakeRecBars() const noexcept { return takeRecBars; }
    int getTakeRestBars() const noexcept { return takeRestBars; }

    struct TakeStatus
    {
        bool active = false;      // a take-mode recording is running
        bool recording = false;   // inside a record window (else resting / counting in)
        int takeNumber = 1;       // the take being (or about to be) recorded, 1-based
        int beatsUntilNextTake = 0;
    };
    TakeStatus getTakeStatus() const noexcept;

    // Live recording region for the timeline's in-progress drawing.
    double getRecordStartSeconds() const noexcept { return pendingRecordStartSeconds.load(std::memory_order_relaxed); }
    double captureOffset() const noexcept
    {
        return getRecordStartSeconds() - recordWriteStartSeconds.load()
             + (activeTakeRecording.load() ? loopWraps.load() * takeCycleSeconds : 0.0);
    }
    bool isTakeRecording() const noexcept { return recording.load() && activeTakeRecording.load(); }
    double getTakeRecordEndSeconds() const noexcept { return takeRecordEnd; }

    // Loop playback: when enabled and the playhead reaches loopEnd from before it, it jumps back
    // to loopStart, sample-accurately. Message thread sets; the audio thread reads.
    void setLoop(bool enabled, double startSeconds, double endSeconds) noexcept
    {
        loopStartSeconds.store(juce::jmin(startSeconds, endSeconds), std::memory_order_relaxed);
        loopEndSeconds.store(juce::jmax(startSeconds, endSeconds), std::memory_order_relaxed);
        loopEnabled.store(enabled && std::abs(endSeconds - startSeconds) > 0.05, std::memory_order_relaxed);
    }
    bool isLoopEnabled() const noexcept { return loopEnabled.load(std::memory_order_relaxed); }
    double getLoopStartSeconds() const noexcept { return loopStartSeconds.load(std::memory_order_relaxed); }
    double getLoopEndSeconds() const noexcept { return loopEndSeconds.load(std::memory_order_relaxed); }

    // Dev/test hooks (command-line flags only): replace the device input with a looping buffer,
    // and/or dump everything sent to the output (incl. the click) to a WAV. Message thread.
    void setTestInput(const juce::AudioBuffer<float>& buffer);
    // Records the engine's own output (click included) as the input, with zero delay - a perfect
    // "player" for checking take alignment end to end.
    void setTestLoopback(bool enabled) noexcept { testLoopback = enabled; }
    bool startOutputDump(const juce::File& file);
    void stopOutputDump();

    bool isRecording() const noexcept { return recording.load(); }

    // Input monitoring: armed tracks' live input is heard through their channel + master, even
    // while stopped. Off by default (speakers + open mic = feedback).
    void setMonitoring(bool shouldMonitor) noexcept { monitoring = shouldMonitor; }
    bool isMonitoring() const noexcept { return monitoring.load(); }

    // Recording latency compensation: each finished take is shifted earlier by the device's
    // reported input + output latency plus a user trim (ms, may be negative) for drivers that
    // misreport it. Message thread only.
    double getReportedRoundTripLatencySeconds() const;
    double getRecordingLatencySeconds() const;
    void setRecordingOffsetMs(double ms) noexcept { recordingOffsetMs = juce::jlimit(-500.0, 500.0, ms); }
    double getRecordingOffsetMs() const noexcept { return recordingOffsetMs; }
    bool isPlaying() const noexcept { return playing.load(); }

    // Metronome click, heard on playback/recording only - never written to a recording, since it
    // (like all played-back audio) is added to the output mix, not the raw input capture path.
    void setClickEnabled(bool shouldBeEnabled) noexcept { clickEnabled = shouldBeEnabled; }
    void setClickLevel(float level0to1) noexcept { clickLevel = juce::jlimit(0.0f, 1.0f, level0to1); }
    float getClickLevel() const noexcept { return clickLevel.load(); }
    bool isClickEnabled() const noexcept { return clickEnabled; }

    // Reverb "character" (room size/damping), shared by every track's reverb send and the
    // master's - set once here (from the Settings dialog) rather than per-channel, matching the
    // "Reverb (Global)" section of the original design. Each channel still has its own wet/dry
    // mix amount (MixerChannel::setReverbMix), which is NOT global.
    void setGlobalReverbRoomSize(float newRoomSize0to1);
    void setGlobalReverbDamping(float newDamping0to1);
    float getGlobalReverbRoomSize() const noexcept { return globalReverbRoomSize; }
    float getGlobalReverbDamping() const noexcept { return globalReverbDamping; }

    // Global timeline position, in seconds. Safe to read/write from the message thread while
    // the audio thread advances it during playback.
    // Setting it while playing is a seek: the audio callback picks it up at its next block
    // (a plain store could be overwritten by the callback finishing the block in flight).
    double getPlayheadSeconds() const noexcept { return playheadSeconds.load(std::memory_order_relaxed); }
    void setPlayheadSeconds(double seconds) noexcept
    {
        seconds = juce::jmax(0.0, seconds);
        playheadSeconds.store(seconds, std::memory_order_relaxed);
        seekRequestSeconds.store(seconds, std::memory_order_release);
    }

    // The marker: where Play starts and where Pause/Stop send the playhead back to. It only
    // moves when the user puts it somewhere (click, arrows, Enter/Home, paste). Message thread.
    double getMarkerSeconds() const noexcept { return markerSeconds; }
    void setMarkerSeconds(double seconds) noexcept
    {
        markerSeconds = juce::jmax(0.0, seconds);
        if (!isRecording())
            setPlayheadSeconds(markerSeconds);
    }
    void returnToMarker() noexcept { setPlayheadSeconds(markerSeconds); }

    // Offline mixdown of [startSeconds, endSeconds) to a stereo 16/24-bit WAV with optional tail. Renders through
    // temporary readers/mixers (copies of each track's current parameters) rather than the live
    // per-track readers/mixers, so it can't race with the audio thread or disturb playback state.
    // Runs synchronously on the calling thread (export worker in the UI).
    bool exportToFile(const juce::File& outputFile, double startSeconds, double endSeconds, int bits = 16, double tailSeconds = 0);

    // Imports an external audio file (dropped from Explorer, or picked via a file chooser) onto
    // targetTrackIndex at startAtSeconds. The file is copied into audioFolder once (and, if it
    // isn't a WAV at the device rate, converted once there), so projects never depend on files
    // left in e.g. Downloads. Any format registered with getFormatManager() can be read.
    bool importAudioFileOntoTrack(const juce::File& sourceFile, int targetTrackIndex, double startAtSeconds,
                                  const juce::File& audioFolder);

    AudioPool& getPool() noexcept { return pool; }

    // Every recording keeps this much audio before its start (and, in take mode, after each take)
    // as a "handle", so clip edges can crossfade into real audio. One beat at the current tempo.
    double getRecordHandleSeconds() const noexcept { return musicalTime.secondsPerBeat(); }

private:
    bool deviceOpened = false;
    int xrunsAtRecordStart = 0;
    juce::BigInteger activeInputBits; // physical channels behind the active indices
    juce::String autoPairedUsb; // the interface we last switched to (don't fight a manual choice)
    void settleMixers();
    void renderClick(juce::AudioBuffer<float>& output, double blockStartSeconds, int numSamples, double sampleRate);

    // Turns one track's finished capture into a clip / take stack (see stopRecording).
    int commitCapture(Track* track, const juce::File& capture);

    void processSegment(const float* const* inputChannelData, int numInputChannels, float* const* outputChannelData,
                        int numOutputChannels, int offset, int numSamples, double segmentStartSeconds,
                        bool isPlayingNow, bool isMonitoringNow);

    juce::AudioDeviceManager deviceManager;
    juce::AudioFormatManager formatManager;
    juce::TimeSliceThread recordingThread{"Recording Thread"};
    juce::AudioThumbnailCache thumbnailCache{32};

    juce::OwnedArray<Track> tracks;
    juce::CriticalSection tracksLock;
    AudioPool pool{formatManager, thumbnailCache, tracksLock};
    MixerChannel masterChannel;
    MusicalTime musicalTime;
    float globalReverbRoomSize = 0.5f;
    float globalReverbDamping = 0.4f;

    juce::AudioBuffer<float> scratchBuffer;
    PeakMeter inputMeters[maxMeteredInputs];
    std::atomic<float> channelPeaks[maxMeteredInputs] {};
    std::atomic<int> callbackInputChannels {0};
    // Playback-bleed reference: exactly what went to the outputs, written alongside the take
    // files (same samples), so bleed of it into the input can be subtracted after Stop.
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> bleedRefWriter;
    std::atomic<juce::AudioFormatWriter::ThreadedWriter*> activeBleedRef {nullptr};
    juce::File bleedRefFile;
    juce::String lastBleedReport;
    PeakMeter masterMeters[2];
    double currentSampleRate = 44100.0;
    int currentInputChannels = 0;
    std::atomic<double> playheadSeconds{0.0};
    std::atomic<double> seekRequestSeconds{-1.0}; // < 0 = none; consumed by the audio callback
    double markerSeconds = 0.0;

    std::atomic<bool> playing{false};
    std::atomic<bool> recording{false};
    std::atomic<bool> monitoring{false};
    double recordingOffsetMs = 0.0;
    double takeLatencySeconds = 0.0; // captured at startRecording, applied at stopRecording

    // Set once the playhead first reaches the record start; from then on every sample is written
    // (including rest bars and loop jumps, so file time maps linearly onto take cycles).
    std::atomic<bool> recordWriting{false};
    // Clip playback is muted on recording tracks over the region being recorded.
    std::atomic<double> recordMuteFrom{0.0}, recordMuteTo{0.0};
    juce::File captureFolder;

    // Take mode
    bool takeModeEnabled = false;
    int takeRecBars = 2, takeRestBars = 1;
    std::atomic<bool> activeTakeRecording{false}; // the current recording is a take-mode one
    double takeRecordStart = 0.0, takeRecordEnd = 0.0, takeCycleSeconds = 0.0;
    bool loopWasEnabled = false;
    double savedLoopStart = 0.0, savedLoopEnd = 0.0;

    std::atomic<bool> loopEnabled{false};
    std::atomic<double> loopStartSeconds{0.0}, loopEndSeconds{0.0};
    std::atomic<int> loopWraps{0};

    // Test hooks (see setTestInput / startOutputDump)
    juce::AudioBuffer<float> testInput, testInputScratch;
    int testInputPosition = 0;
    std::atomic<bool> testLoopback{false};
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> outputDump;

    // The real (post-count-in) recording start point, in the same raw-seconds timeline as
    // playheadSeconds. During a count-in the live playhead sits before this; the audio callback
    // uses the comparison to gate actual sample writes and to force the click audible.
    std::atomic<double> pendingRecordStartSeconds{0.0};
    std::atomic<double> recordWriteStartSeconds{0.0}; // pendingRecordStart - recordHandle
    double recordHandle = 0.0;

    // Click track state - message thread only sets clickEnabled; the rest is audio-thread-only.
    std::atomic<bool> clickEnabled{false};
    std::atomic<float> clickLevel{0.6f};
    juce::int64 lastClickBeatIndex = -1;
    int clickSamplesRemaining = 0;
    double clickPhase = 0.0;
    double clickFrequency = 1000.0;
    int clickLengthSamples = 1200; // recomputed for ~27ms in audioDeviceAboutToStart, once the real sample rate is known

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(AudioEngine)
};
