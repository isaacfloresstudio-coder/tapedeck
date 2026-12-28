#include "AudioEngine.h"
#include "BleedRemoval.h"
#include <limits>
#include <cmath>
#include <map>

AudioEngine::AudioEngine()
{
    scratchBuffer.setSize(2, 512); // also supports offline transport checks before a device opens
    formatManager.registerBasicFormats();
    recordingThread.startThread();

    // Always-on safety limiter on the master, so playback and exports never clip.
    masterChannel.setLimiterEnabled(true);
}

juce::String AudioEngine::preferUsbInterface()
{
   #if JUCE_ANDROID
    auto* type = deviceManager.getCurrentDeviceTypeObject();
    if (type == nullptr)
        return {};
    type->scanForDevices();
    const auto inputs = type->getDeviceNames(true), outputs = type->getDeviceNames(false);
    auto setup = deviceManager.getAudioDeviceSetup();

    juce::String usbIn;
    for (const auto& name : inputs)
        if (name.containsIgnoreCase("USB"))
            usbIn = name;

    if (usbIn.isEmpty())
    {
        // Unplugged: back to the phone's own devices if we had picked the interface.
        autoPairedUsb = {};
        if ((setup.inputDeviceName.isNotEmpty() && !inputs.contains(setup.inputDeviceName))
            || (setup.outputDeviceName.isNotEmpty() && !outputs.contains(setup.outputDeviceName)))
        {
            setup.inputDeviceName = inputs[0];
            setup.outputDeviceName = outputs[0];
            deviceManager.setAudioDeviceSetup(setup, true);
        }
        return {};
    }
    if (usbIn == autoPairedUsb)
        return {}; // already done (and maybe changed by hand since)
    // (No openAllInputs() here: Android passes only the first two channels of a USB interface;
    // the rest arrive as silence.)
    if (setup.useDefaultInputChannels == false && setup.inputChannels.countNumberOfSetBits() > 2)
    {
        setup.useDefaultInputChannels = true; // undo an earlier all-channels setup
        deviceManager.setAudioDeviceSetup(setup, true);
    }

    // The same interface's output (same product name), else any USB output.
    const auto product = usbIn.upToFirstOccurrenceOf(" USB", false, true);
    juce::String usbOut;
    for (const auto& name : outputs)
        if (name.containsIgnoreCase("USB") && (usbOut.isEmpty() || name.startsWithIgnoreCase(product)))
            usbOut = name;

    autoPairedUsb = usbIn;
    if (setup.inputDeviceName == usbIn && (usbOut.isEmpty() || setup.outputDeviceName == usbOut))
        return {};
    setup.inputDeviceName = usbIn;
    if (usbOut.isNotEmpty())
        setup.outputDeviceName = usbOut;
    setup.useDefaultInputChannels = true;
    setup.useDefaultOutputChannels = true;
    const auto error = deviceManager.setAudioDeviceSetup(setup, true);
    return error.isEmpty() ? product : juce::String();
   #else
    return {};
   #endif
}

void AudioEngine::openAllInputs()
{
    // Interfaces put the plain mic past channels 1-2 (a Vocaster's 1-2 are a "video call" mix
    // that includes playback - recording it records the click). Open every input it has.
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr)
        return;
    const int available = device->getInputChannelNames().size();
    if (available <= 2 || device->getActiveInputChannels().countNumberOfSetBits() >= available)
        return;
    auto setup = deviceManager.getAudioDeviceSetup();
    setup.useDefaultInputChannels = false;
    setup.inputChannels.clear();
    setup.inputChannels.setRange(0, available, true);
    deviceManager.setAudioDeviceSetup(setup, true);
}

namespace
{
    // USB channel order (Focusrite "Vocaster One and Vocaster Two: Channel Ordering").
    const char* const vocasterOne[] = {"CALL L", "CALL R", "MIX L", "MIX R", "MIC", "AUX",
                                       "LOOP1 L", "LOOP1 R", "LOOP2 L", "LOOP2 R"};
    const char* const vocasterTwo[] = {"CALL L", "CALL R", "MIX L", "MIX R", "HOST MIC", "GUEST MIC", "AUX L", "AUX R",
                                       "BT L", "BT R", "LOOP1 L", "LOOP1 R", "LOOP2 L", "LOOP2 R"};
}

juce::String AudioEngine::getInterfaceName() const
{
    auto* device = const_cast<juce::AudioDeviceManager&>(deviceManager).getCurrentAudioDevice();
    if (device == nullptr)
        return {};
    const auto setup = deviceManager.getAudioDeviceSetup();
    return setup.inputDeviceName.isNotEmpty() ? setup.inputDeviceName : device->getName();
}

juce::String AudioEngine::getInputChannelName(int activeIndex) const
{
    const auto name = getInterfaceName();
   #if JUCE_ANDROID
    // Android's USB driver passes a Vocaster's first two channels only, and (measured on a
    // Galaxy S25 + Vocaster One) channel 1 carries the mic MIXED with playback - recording it
    // records the click - while channel 2 is the mic alone.
    if (name.containsIgnoreCase("Vocaster"))
        return activeIndex == 0 ? "MIX" : activeIndex == 1 ? "MIC" : juce::String();
    return {};
   #endif
    // Only when the device exposes its full channel set (Windows WASAPI shows a 2-channel subset).
    if (activeInputBits.getHighestBit() < 4)
        return {};
    int physical = -1;
    for (int bit = 0, seen = 0; bit <= activeInputBits.getHighestBit(); ++bit)
        if (activeInputBits[bit] && seen++ == activeIndex)
        {
            physical = bit;
            break;
        }
    if (physical < 0)
        return {};
    if (name.containsIgnoreCase("Vocaster One") && physical < (int) std::size(vocasterOne))
        return vocasterOne[physical];
    if (name.containsIgnoreCase("Vocaster Two") && physical < (int) std::size(vocasterTwo))
        return vocasterTwo[physical];
    return {};
}

int AudioEngine::getPreferredInputChannel() const
{
    for (int i = 0; i < currentInputChannels; ++i)
        if (getInputChannelName(i).endsWith("MIC"))
            return i;
    return 0;
}

int AudioEngine::applyPreferredInput()
{
    const int preferred = getPreferredInputChannel();
    int moved = 0;
    for (auto* track : tracks)
    {
        const int ch = track->getInputChannel();
        const int lastNeeded = ch + (track->isStereoInput() ? 1 : 0);
        // On the default input of an interface whose IN 1 isn't the mic, or on a channel this
        // device doesn't have (it would record silence).
        const bool onDefault = preferred != 0 && ch == 0 && !track->isStereoInput();
        const bool missing = currentInputChannels > 0 && ch >= 0 && lastNeeded >= currentInputChannels;
        if (onDefault || missing)
        {
            track->setStereoInput(false);
            track->setInputChannel(preferred);
            ++moved;
        }
    }
    return moved;
}

juce::String AudioEngine::takeChannelPeaksReport()
{
    const int n = juce::jmin(maxMeteredInputs, callbackInputChannels.load());
    juce::String s = "inputs=" + juce::String(n) + " (active " + juce::String(currentInputChannels) + ") peaks dBFS:";
    for (int ch = 0; ch < n; ++ch)
    {
        const float p = channelPeaks[ch].exchange(0.0f);
        s << " " << (ch + 1) << "=" << (p > 0.0f ? juce::String(juce::Decibels::gainToDecibels(p), 0) : juce::String("-inf"));
    }
    return s;
}

AudioEngine::GlitchReport AudioEngine::takeRecordingGlitchReport()
{
    GlitchReport report;
    if (auto* device = deviceManager.getCurrentAudioDevice())
        report.deviceXruns = juce::jmax(0, device->getXRunCount() - xrunsAtRecordStart);
    for (auto* track : tracks)
        report.droppedBlocks += track->takeDroppedBlocks();
    return report;
}

void AudioEngine::openDevice(const juce::XmlElement* savedState)
{
    const bool firstTimeSetup = savedState == nullptr;
    // Opening an audio device takes a second or more on Windows: done once, after the window is up
    // (behind the loading screen), with the saved device straight away.
    if (deviceOpened)
        return;
    deviceOpened = true;

    auto error = deviceManager.initialise(2, 2, savedState, true);
    if (error.isNotEmpty())
        deviceManager.initialise(0, 2, nullptr, true); // fall back to output-only if no input device/permission

   #if JUCE_ANDROID || JUCE_IOS
    // Mobile: the mic needs a runtime permission. Until it's granted the device runs
    // output-only (playback works); once granted, reopen it with inputs.
    if (!juce::RuntimePermissions::isGranted(juce::RuntimePermissions::recordAudio))
    {
        juce::RuntimePermissions::request(juce::RuntimePermissions::recordAudio, [this](bool granted)
        {
            if (granted)
                deviceManager.initialise(2, 2, nullptr, true);
        });
    }
   #endif

   #if ! JUCE_ANDROID
    if (firstTimeSetup)
        openAllInputs(); // a multi-input interface: all of them (a Vocaster's mic is channel 5)
   #else
    juce::ignoreUnused(firstTimeSetup);
   #endif
    deviceManager.addAudioCallback(this);
}

AudioEngine::~AudioEngine()
{
    deviceManager.removeAudioCallback(this);
    recordingThread.stopThread(2000);
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    currentSampleRate = device->getCurrentSampleRate();
    pool.setTargetSampleRate(currentSampleRate);
    currentInputChannels = device->getActiveInputChannels().countNumberOfSetBits();
    activeInputBits = device->getActiveInputChannels();
    const auto blockSize = device->getCurrentBufferSizeSamples();

    scratchBuffer.setSize(2, blockSize);
    masterChannel.prepare({currentSampleRate, (juce::uint32) blockSize, 2});
    clickLengthSamples = juce::jmax(1, (int) (0.060 * currentSampleRate));

    const juce::ScopedLock sl(tracksLock);
    for (auto* track : tracks)
        track->prepareToPlay(blockSize, currentSampleRate);
}

void AudioEngine::audioDeviceStopped()
{
    const juce::ScopedLock sl(tracksLock);
    for (auto* track : tracks)
        track->releaseResources();
}

void AudioEngine::audioDeviceIOCallbackWithContext(const float* const* inputChannelData, int numInputChannels,
                                                    float* const* outputChannelData, int numOutputChannels,
                                                    int numSamples, const juce::AudioIODeviceCallbackContext&)
{
    for (int ch = 0; ch < numOutputChannels; ++ch)
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear(outputChannelData[ch], numSamples);

    const juce::ScopedLock sl(tracksLock);

    // Test input (dev flag): a looping buffer stands in for every device input channel.
    const float* testPointers[8] = {};
    if (testInput.getNumSamples() > 0 && numSamples <= testInputScratch.getNumSamples())
    {
        for (int i = 0; i < numSamples; ++i)
        {
            testInputScratch.setSample(0, i, testInput.getSample(0, testInputPosition));
            testInputPosition = (testInputPosition + 1) % testInput.getNumSamples();
        }
        for (auto& p : testPointers)
            p = testInputScratch.getReadPointer(0);
        inputChannelData = testPointers;
        numInputChannels = (int) std::size(testPointers);
    }

    // Input levels - measured every callback, playing or not, for the armed-track meters.
    if (inputChannelData != nullptr)
        for (int ch = 0; ch < juce::jmin(numInputChannels, maxMeteredInputs); ++ch)
        {
            const float peak = inputChannelData[ch] != nullptr ? PeakMeter::blockPeak(inputChannelData[ch], numSamples) : 0.0f;
            inputMeters[ch].push(peak);
            if (peak > channelPeaks[ch].load(std::memory_order_relaxed))
                channelPeaks[ch].store(peak, std::memory_order_relaxed);
        }
    callbackInputChannels.store(inputChannelData != nullptr ? numInputChannels : 0, std::memory_order_relaxed);

    const bool isPlayingNow = playing.load();
    const bool isMonitoringNow = monitoring.load() && inputChannelData != nullptr;
    const double sr = currentSampleRate;
    const bool loopOn = loopEnabled.load(std::memory_order_relaxed);
    const double loopStart = loopStartSeconds.load(std::memory_order_relaxed);
    const double loopEnd = loopEndSeconds.load(std::memory_order_relaxed);
    const double recordStart = recordWriteStartSeconds.load(std::memory_order_relaxed);
    const double halfSample = 0.5 / sr;

    // The block is processed in segments, split exactly where the loop jumps back and where
    // recording begins, so neither lands up to a block late.
    double position = playheadSeconds.load(std::memory_order_relaxed);
    const double seek = seekRequestSeconds.exchange(-1.0, std::memory_order_acquire);
    if (seek >= 0.0 && !recording.load())
    {
        position = seek;
        lastClickBeatIndex = std::numeric_limits<juce::int64>::min();
    }
    int done = 0;
    while (done < numSamples)
    {
        int n = numSamples - done;
        if (isPlayingNow)
        {
            const double segmentEnd = position + n / sr;
            if (loopOn && position < loopEnd - halfSample && segmentEnd > loopEnd + halfSample)
                n = juce::jlimit(1, n, (int) std::round((loopEnd - position) * sr));
            if (recording.load() && !recordWriting.load() && position < recordStart - halfSample && position + n / sr > recordStart + halfSample)
                n = juce::jlimit(1, n, (int) std::round((recordStart - position) * sr));
        }

        processSegment(inputChannelData, numInputChannels, outputChannelData, numOutputChannels, done, n, position,
                       isPlayingNow, isMonitoringNow);
        done += n;

        if (isPlayingNow)
        {
            const double segmentStart = position;
            position += n / sr;
            if (loopOn && segmentStart < loopEnd - halfSample && position >= loopEnd - halfSample)
            {
                position = loopStart;
                lastClickBeatIndex = std::numeric_limits<juce::int64>::min();
                loopWraps.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    if (isPlayingNow)
        playheadSeconds.store(position, std::memory_order_relaxed);
}

void AudioEngine::processSegment(const float* const* inputChannelData, int numInputChannels, float* const* outputChannelData,
                                 int numOutputChannels, int offset, int numSamples, double segmentStartSeconds,
                                 bool isPlayingNow, bool isMonitoringNow)
{
    // Views of this segment of the device buffers (no allocation: fixed-size pointer arrays).
    constexpr int maxChannels = 32;
    const float* inputs[maxChannels] = {};
    float* outputs[maxChannels] = {};
    numInputChannels = inputChannelData != nullptr ? juce::jmin(numInputChannels, maxChannels) : 0;
    numOutputChannels = juce::jmin(numOutputChannels, maxChannels);
    for (int ch = 0; ch < numInputChannels; ++ch)
        inputs[ch] = inputChannelData[ch] != nullptr ? inputChannelData[ch] + offset : nullptr;
    for (int ch = 0; ch < numOutputChannels; ++ch)
        outputs[ch] = outputChannelData[ch] + offset;

    const bool isRecordingNow = recording.load();
    const double muteFrom = recordMuteFrom.load(std::memory_order_relaxed);
    const double muteTo = recordMuteTo.load(std::memory_order_relaxed);

    // Stopped + monitoring still runs the mix (armed tracks' live input through their channel
    // and the master) - clip playback, playhead movement and the click stay transport-only.
    if (isPlayingNow || isMonitoringNow)
    {
        juce::AudioBuffer<float> output(outputs, numOutputChannels, numSamples);
        juce::AudioBuffer<float> scratch(scratchBuffer.getArrayOfWritePointers(), scratchBuffer.getNumChannels(), numSamples);

        bool anySolo = false;
        for (auto* track : tracks)
            anySolo = anySolo || track->isSoloed();

        for (auto* track : tracks)
        {
            const int inCh = track->getInputChannel();
            const bool monitorThis = isMonitoringNow && track->isArmed() && inCh >= 0 && inCh < numInputChannels;
            const float* monitorLeft = monitorThis ? inputs[inCh] : nullptr;
            const float* monitorRight = (monitorThis && track->isStereoInput() && inCh + 1 < numInputChannels) ? inputs[inCh + 1] : nullptr;

            // A track being recorded doesn't play back the audio it's replacing; while anything
            // is soloed, only soloed tracks play (live monitoring of armed tracks still works).
            const bool muteForRecording = track->isRecording() && segmentStartSeconds >= muteFrom - 1.0e-9 && segmentStartSeconds < muteTo;
            const bool renderClips = isPlayingNow && !muteForRecording && (!anySolo || track->isSoloed());
            if (!renderClips && monitorLeft == nullptr)
                continue;

            scratch.clear();
            juce::AudioSourceChannelInfo info(&scratch, 0, numSamples);
            track->addNextAudioBlock(info, segmentStartSeconds, currentSampleRate, renderClips, monitorLeft, monitorRight);

            float trackPeak = 0.0f;
            for (int ch = 0; ch < scratch.getNumChannels(); ++ch)
                trackPeak = juce::jmax(trackPeak, PeakMeter::blockPeak(scratch.getReadPointer(ch), numSamples));
            track->getOutputMeter().push(trackPeak);

            for (int ch = 0; ch < numOutputChannels; ++ch)
                output.addFrom(ch, 0, scratch, juce::jmin(ch, scratch.getNumChannels() - 1), 0, numSamples);
        }

        if (numOutputChannels > 0)
        {
            masterChannel.process(output);

            for (int ch = 0; ch < juce::jmin(numOutputChannels, 2); ++ch)
                masterMeters[ch].push(PeakMeter::blockPeak(output.getReadPointer(ch), numSamples));

            // Added after the mixer/master processing so it's never coloured by track EQ/reverb,
            // and only touches the output buffer, never the input capture path used for
            // recording. Forced on through a count-in, and for the whole of a take-mode recording
            // (rest bars included), regardless of the Click toggle.
            const bool inCountIn = isRecordingNow && segmentStartSeconds < pendingRecordStartSeconds.load(std::memory_order_relaxed);
            const bool takeLoop = isRecordingNow && activeTakeRecording;
            if (isPlayingNow && (clickEnabled.load() || inCountIn || takeLoop))
                renderClick(output, segmentStartSeconds, numSamples, currentSampleRate);

            if (outputDump != nullptr)
                outputDump->write(output.getArrayOfReadPointers(), numSamples);
        }
    }

    // Samples are only written once the count-in (if any) has elapsed and the playhead has reached
    // the real start point - after that, continuously until Stop (loop jumps included).
    if (testLoopback.load() && numOutputChannels > 0)
    {
        for (auto& p : inputs)
            p = outputs[0];
        numInputChannels = maxChannels;
    }

    if (isRecordingNow && numInputChannels > 0)
    {
        if (!recordWriting.load() && segmentStartSeconds >= recordWriteStartSeconds.load(std::memory_order_relaxed) - 0.5 / currentSampleRate)
            recordWriting = true;

        if (recordWriting.load())
        {
            for (auto* track : tracks)
                if (track->isArmed())
                    track->processRecordingBlock(inputs, numInputChannels, numSamples);
            if (auto* ref = activeBleedRef.load(); ref != nullptr && numOutputChannels > 0)
            {
                const float* refChannels[] = {outputs[0], outputs[numOutputChannels > 1 ? 1 : 0]};
                ref->write(refChannels, numSamples);
            }
        }
    }
}

void AudioEngine::setTestInput(const juce::AudioBuffer<float>& buffer)
{
    juce::AudioBuffer<float> mono(1, buffer.getNumSamples());
    mono.copyFrom(0, 0, buffer, 0, 0, buffer.getNumSamples());
    juce::AudioBuffer<float> scratch(1, 16384);

    const juce::ScopedLock sl(tracksLock);
    testInput = std::move(mono);
    testInputScratch = std::move(scratch);
    testInputPosition = 0;
}

bool AudioEngine::startOutputDump(const juce::File& file)
{
    file.deleteFile();
    auto stream = file.createOutputStream();
    if (stream == nullptr)
        return false;

    juce::WavAudioFormat wav;
    auto* writer = wav.createWriterFor(stream.get(), currentSampleRate, 2, 16, {}, 0);
    if (writer == nullptr)
        return false;
    stream.release();

    auto threaded = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(writer, recordingThread, 65536);
    const juce::ScopedLock sl(tracksLock);
    outputDump = std::move(threaded);
    return true;
}

void AudioEngine::stopOutputDump()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> finished;
    {
        const juce::ScopedLock sl(tracksLock);
        finished = std::move(outputDump);
    }
}

Track& AudioEngine::addTrack(const juce::String& name)
{
    const juce::ScopedLock sl(tracksLock);
    auto* track = tracks.add(new Track(pool, recordingThread, name));
    track->setInputChannel(getPreferredInputChannel()); // the mic on a known interface
    track->prepareToPlay(scratchBuffer.getNumSamples() > 0 ? scratchBuffer.getNumSamples() : 512, currentSampleRate);
    track->getMixer().setReverbRoomSize(globalReverbRoomSize);
    track->getMixer().setReverbDamping(globalReverbDamping);
    return *track;
}

void AudioEngine::setGlobalReverbRoomSize(float newRoomSize0to1)
{
    globalReverbRoomSize = juce::jlimit(0.0f, 1.0f, newRoomSize0to1);

    const juce::ScopedLock sl(tracksLock);
    for (auto* track : tracks)
        track->getMixer().setReverbRoomSize(globalReverbRoomSize);
    masterChannel.setReverbRoomSize(globalReverbRoomSize);
}

void AudioEngine::setGlobalReverbDamping(float newDamping0to1)
{
    globalReverbDamping = juce::jlimit(0.0f, 1.0f, newDamping0to1);

    const juce::ScopedLock sl(tracksLock);
    for (auto* track : tracks)
        track->getMixer().setReverbDamping(globalReverbDamping);
    masterChannel.setReverbDamping(globalReverbDamping);
}

void AudioEngine::removeTrack(int index)
{
    const juce::ScopedLock sl(tracksLock);
    tracks.remove(index);
}

void AudioEngine::clearAllTracks()
{
    const juce::ScopedLock sl(tracksLock);
    tracks.clear();
}

void AudioEngine::resetSession()
{
    stopRecording();
    stopPlayback();
    clearAllTracks();
    masterChannel.resetMix();
    pool.clear();
}

void AudioEngine::settleMixers()
{
    // Re-prepare every mixer while the transport is stopped: prepare() snaps all parameter
    // smoothers (and the reverb's internal dry/wet ramp) to the current settings, so playback
    // starts at the right level instead of fading in over the first ~15 ms. Allocates, so it's
    // message-thread only and done under the audio lock (the callback just waits a moment).
    if (playing.load())
        return;
    const int blockSize = scratchBuffer.getNumSamples() > 0 ? scratchBuffer.getNumSamples() : 512;
    const juce::ScopedLock sl(tracksLock);
    for (auto* track : tracks)
        track->prepareToPlay(blockSize, currentSampleRate);
    masterChannel.prepare({currentSampleRate, (juce::uint32) blockSize, 2});
}

void AudioEngine::startPlayback()
{
    settleMixers();
    playing = true;
}

void AudioEngine::stopPlayback()
{
    playing = false;
}

void AudioEngine::startRecording(const juce::File& projectFolder, int countInMeasures)
{
    const double secondsPerMeasure = musicalTime.secondsPerMeasure();
    double intendedStart = playheadSeconds.load(std::memory_order_relaxed);
    seekRequestSeconds.store(-1.0, std::memory_order_relaxed); // the count-in rewind below wins

    settleMixers();
    activeTakeRecording = takeModeEnabled;
    if (activeTakeRecording)
    {
        // Takes are whole bars: snap to the nearest bar line, then loop [rest bars | take bars].
        intendedStart = juce::jmax(0.0, musicalTime.snapToMeasure(intendedStart));
        takeRecordStart = intendedStart;
        takeRecordEnd = intendedStart + takeRecBars * secondsPerMeasure;
        takeCycleSeconds = (takeRecBars + takeRestBars) * secondsPerMeasure;

        loopWasEnabled = loopEnabled.load();
        savedLoopStart = loopStartSeconds.load();
        savedLoopEnd = loopEndSeconds.load();
        setLoop(true, intendedStart - takeRestBars * secondsPerMeasure, takeRecordEnd);

        // The first take gets the same lead-in as every later one.
        countInMeasures = juce::jmax(countInMeasures, takeRestBars);
        recordMuteFrom.store(takeRecordStart);
        recordMuteTo.store(takeRecordEnd);
    }
    else
    {
        recordMuteFrom.store(intendedStart);
        recordMuteTo.store(std::numeric_limits<double>::max());
    }

    captureFolder = projectFolder;
    loopWraps = 0;
    recordWriting = false;

    // Each capture gets its own uniquely-named file; it's merged into the track's file on stop.
    const auto takeSuffix = "_take_" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S_") + juce::String(juce::Random::getSystemRandom().nextInt(10000));

    // Each track records mono from its own selected input channel (see Track::inputChannel);
    // "None" (channel < 0) tracks stay armed but simply won't receive any samples.
    // The files are created WITHOUT the audio lock (creating files on phone storage can take
    // long enough to drop audio); going live is then a pointer swap under it. Only this (message)
    // thread adds/removes tracks, so the list can't change in between.
    juce::Array<Track*> armedTracks;
    for (auto* track : tracks)
        if (track->isArmed())
        {
            track->prepareRecording(projectFolder.getChildFile(track->getName() + takeSuffix + ".wav"), currentSampleRate,
                                    track->getNumRecordChannels());
            armedTracks.add(track);
        }

    // The output, written in step with the takes (not in the loopback self-test, whose input IS
    // the output on purpose).
    bleedRefWriter.reset();
    bleedRefFile = juce::File();
    if (!armedTracks.isEmpty() && !testLoopback.load())
    {
        const auto ref = projectFolder.getChildFile(".bleedref" + takeSuffix + ".wav");
        ref.deleteFile();
        juce::WavAudioFormat wav;
        if (auto stream = ref.createOutputStream())
            if (auto* writer = wav.createWriterFor(stream.get(), currentSampleRate, 2, 32, {}, 0))
            {
                stream.release();
                bleedRefWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(writer, recordingThread,
                                                                                         juce::jmax(32768, (int) (currentSampleRate * 4.0)));
                bleedRefFile = ref;
            }
    }
    {
        const juce::ScopedLock sl(tracksLock);
        for (auto* track : armedTracks)
            track->beginPreparedRecording();
        activeBleedRef.store(bleedRefWriter.get());
    }
    if (auto* device = deviceManager.getCurrentAudioDevice())
        xrunsAtRecordStart = device->getXRunCount();

    // Writing starts one handle early: the beat before the record point is kept in the file so
    // the clip's start can crossfade into what was actually played there.
    recordHandle = getRecordHandleSeconds();
    pendingRecordStartSeconds.store(intendedStart, std::memory_order_relaxed);
    recordWriteStartSeconds.store(intendedStart - recordHandle, std::memory_order_relaxed);
    takeLatencySeconds = getRecordingLatencySeconds();

    // Rewind the live playhead to count in from. Deliberately allowed to go negative (not
    // clamped to 0) - recording almost always starts at or near the very beginning of the
    // timeline, and clamping would silently cancel the count-in for exactly that case. The
    // audio callback, click renderer and clip lookups all treat negative time as "before
    // anything", which is exactly what a pre-roll needs.
    playheadSeconds.store(intendedStart - juce::jmax(juce::jmax(0, countInMeasures) * secondsPerMeasure, recordHandle),
                          std::memory_order_relaxed);

    recording = true;
    playing = true;
}

int AudioEngine::stopRecording()
{
    if (!recording.load())
        return 0;

    const bool anythingWritten = recordWriting.load();
    recording = false;
    playing = false;

    if (activeTakeRecording)
        setLoop(loopWasEnabled, savedLoopStart, savedLoopEnd);

    // Close the writers under the lock (quick); adding the captures to the pool happens after.
    juce::Array<std::pair<Track*, juce::File>> captures;
    {
        const juce::ScopedLock sl(tracksLock);
        for (auto* track : tracks)
        {
            if (!track->isRecording())
                continue;

            if (anythingWritten)
                captures.add({track, track->finishRecording()});
            else
                track->discardRecording(); // stopped during the count-in
        }
        activeBleedRef.store(nullptr);
    }
    bleedRefWriter.reset(); // flushes and closes the reference

    // Subtract any of our own output that leaked into the takes (see BleedRemoval.h).
    if (bleedRefFile.existsAsFile())
    {
        double worst = 0.0;
        for (auto& [track, file] : captures)
            if (file.existsAsFile())
            {
                const auto r = BleedRemoval::process(file, bleedRefFile);
                if (r.applied)
                    worst = juce::jmax(worst, r.reductionDb);
                juce::Logger::writeToLog("TapeDeck bleed: " + file.getFileName() + " applied=" + juce::String((int) r.applied)
                                         + " delay=" + juce::String(r.delaySamples) + " reduction=" + juce::String(r.reductionDb, 1) + " dB");
            }
        if (worst > 0.0)
            lastBleedReport = "Removed playback bleed from the take (" + juce::String(worst, 0) + " dB)";
        bleedRefFile.deleteFile();
        bleedRefFile = juce::File();
    }

    int mostTakes = 0;
    for (auto& [track, file] : captures)
        if (file != juce::File())
            mostTakes = juce::jmax(mostTakes, commitCapture(track, file));

    activeTakeRecording = false;
    return mostTakes;
}

int AudioEngine::commitCapture(Track* track, const juce::File& capture)
{
    const int source = pool.add(capture); // the capture IS the recording - no copy, no rewrite
    const double captured = pool.getLengthSeconds(source);
    if (source < 0 || captured <= 0.0)
        return 0;

    // File time 0 is (record point - handle) as heard by the player, delayed by the round trip.
    const double latency = juce::jlimit(0.0, juce::jmax(0.0, captured - 0.01), takeLatencySeconds);
    const double lead = recordHandle + latency; // file time of the record point
    int numTakes = 0;

    if (!activeTakeRecording)
    {
        const double length = captured - lead;
        if (length > 0.01)
        {
            track->addClip(source, pendingRecordStartSeconds.load(), lead, length);
            numTakes = 1;
        }
    }
    else
    {
        // File time lead + t is take floor(t / cycle). A take exists once at least one beat of it
        // was recorded; a pass cut short by Stop keeps what was played (the rest reads as silence,
        // past the end of the file). Each take's neighbours in the file - the rest bars before
        // it and the next pass's lead-in after it - are its crossfade handles.
        const double takeLength = takeRecordEnd - takeRecordStart;
        const double minimumTake = musicalTime.secondsPerBeat();
        while (numTakes < 99 && numTakes * takeCycleSeconds + lead + minimumTake <= captured)
            ++numTakes;

        if (numTakes > 0)
        {
            Clip clip;
            clip.source = source;
            clip.startTime = takeRecordStart;
            clip.length = takeLength;
            int lastComplete = -1;
            for (int k = 0; k < numTakes; ++k)
            {
                clip.takeOffsets.add(k * takeCycleSeconds + lead);
                if (k * takeCycleSeconds + lead + takeLength <= captured + 1.0e-3)
                    lastComplete = k;
            }

            clip.setActiveTake(lastComplete >= 0 ? lastComplete : numTakes - 1);
            if (numTakes == 1)
                clip.takeOffsets.clear();
            track->placeClip(std::move(clip));
        }
    }

    return numTakes;
}

AudioEngine::TakeStatus AudioEngine::getTakeStatus() const noexcept
{
    TakeStatus status;
    if (!recording.load() || !activeTakeRecording)
        return status;

    status.active = true;
    const double position = playheadSeconds.load(std::memory_order_relaxed);
    const int wraps = loopWraps.load(std::memory_order_relaxed);
    status.recording = position >= takeRecordStart && position < takeRecordEnd;
    status.takeNumber = wraps + 1;
    if (!status.recording)
        status.beatsUntilNextTake = juce::jmax(1, (int) std::ceil((takeRecordStart - position) / musicalTime.secondsPerBeat() - 1.0e-6));
    return status;
}

double AudioEngine::getReportedRoundTripLatencySeconds() const
{
    auto* device = deviceManager.getCurrentAudioDevice();
    if (device == nullptr || device->getCurrentSampleRate() <= 0.0)
        return 0.0;

    return (device->getInputLatencyInSamples() + device->getOutputLatencyInSamples()) / device->getCurrentSampleRate();
}

double AudioEngine::getRecordingLatencySeconds() const
{
    return juce::jmax(0.0, getReportedRoundTripLatencySeconds() + recordingOffsetMs / 1000.0);
}

void AudioEngine::renderClick(juce::AudioBuffer<float>& output, double blockStartSeconds, int numSamples, double sampleRate)
{
    const double secondsPerBeat = musicalTime.secondsPerBeat();
    const double blockEndSeconds = blockStartSeconds + numSamples / sampleRate;

    // Find any beat boundary that falls within this block and hasn't been triggered yet, and
    // (re)arm the click envelope for it. At normal tempos/block sizes there's at most one.
    juce::int64 beatIndex = (juce::int64) std::floor(blockStartSeconds / secondsPerBeat + 1e-9);
    int triggerSampleOffset = -1;

    for (; beatIndex * secondsPerBeat < blockEndSeconds; ++beatIndex)
    {
        const double beatStartSeconds = beatIndex * secondsPerBeat;
        if (beatStartSeconds < blockStartSeconds || beatIndex == lastClickBeatIndex)
            continue;

        lastClickBeatIndex = beatIndex;
        triggerSampleOffset = (int) std::round((beatStartSeconds - blockStartSeconds) * sampleRate);
        // Woodblock-ish: a pitched knock (fundamental + an inharmonic partial) with a fast
        // exponential decay - cuts through a mix without the harshness of a sine beep.
        clickFrequency = (beatIndex % juce::jmax(1, musicalTime.beatsPerMeasure) == 0) ? 1760.0 : 1240.0;
        clickSamplesRemaining = clickLengthSamples;
        clickPhase = 0.0;
    }

    if (clickSamplesRemaining <= 0)
        return;

    const int startSample = juce::jmax(0, triggerSampleOffset);
    const double phaseIncrement = clickFrequency * juce::MathConstants<double>::twoPi / sampleRate;
    const float level = clickLevel.load(std::memory_order_relaxed);
    const double decayPerSample = std::exp(-1.0 / (0.012 * sampleRate)); // ~12 ms time constant

    for (int i = startSample; i < numSamples && clickSamplesRemaining > 0; ++i)
    {
        const int elapsed = clickLengthSamples - clickSamplesRemaining;
        const float envelope = (float) std::pow(decayPerSample, (double) elapsed);
        const float tone = (float) (std::sin(clickPhase) + 0.35 * std::sin(clickPhase * 2.76));
        const float sample = tone * envelope * level * 0.75f;

        for (int ch = 0; ch < output.getNumChannels(); ++ch)
            output.addSample(ch, i, sample);

        clickPhase += phaseIncrement;
        --clickSamplesRemaining;
    }
}

namespace
{
    void copyMixerParameters(const MixerChannel& source, MixerChannel& destination)
    {
        destination.setGainDb(source.getGainDb());
        destination.setLowGainDb(source.getLowGainDb());
        destination.setMidGainDb(source.getMidGainDb());
        destination.setHighGainDb(source.getHighGainDb());
        destination.setCompressionAmount(source.getCompressionAmount());
        destination.setPan(source.getPan());
        destination.setReverbMix(source.getReverbMix());
        destination.setReverbRoomSize(source.getReverbRoomSize());
        destination.setReverbDamping(source.getReverbDamping());
        destination.setSpace(source.spaceOverride());
        destination.setLegacy(source.isLegacy());
        destination.setAttack(source.getAttack());
        destination.bypassComp(source.compBypassed());
        destination.bypassVerb(source.verbBypassed());
        destination.setLowCut(source.isLowCutOn());
        destination.setLimiterEnabled(source.isLimiterEnabled());
    }

    struct RenderTrack
    {
        MixerChannel mixer;
        juce::Array<Clip> clips;
    };
}

bool AudioEngine::exportToFile(const juce::File& outputFile, double startSeconds, double endSeconds,
                               int bits, double tailSeconds)
{
    if (endSeconds <= startSeconds || (bits != 16 && bits != 24) || tailSeconds < 0 || tailSeconds > 30)
        return false;

    const double sr = currentSampleRate > 0.0 ? currentSampleRate : 44100.0;
    constexpr int blockSize = 4096;

    // Never truncate an existing mix before we know its replacement rendered successfully.
    juce::TemporaryFile temporary(outputFile);
    auto stream = temporary.getFile().createOutputStream();
    if (stream == nullptr)
        return false;

    juce::WavAudioFormat wavFormat;
    std::unique_ptr<juce::AudioFormatWriter> writer(wavFormat.createWriterFor(stream.get(), sr, 2, bits, {}, 0));
    if (writer == nullptr)
        return false;
    stream.release(); // writer now owns the stream

    // Capture source paths while the project is locked. Do not dereference the pool after
    // unlocking: a user can switch songs while export runs.
    std::map<int, juce::File> sources;
    juce::OwnedArray<RenderTrack> renderTracks;
    MixerChannel masterRender;
    {
        const juce::ScopedLock sl(tracksLock);
        bool anySolo = false;
        for (auto* track : tracks)
            anySolo = anySolo || track->isSoloed();

        copyMixerParameters(masterChannel, masterRender);
        for (auto* track : tracks)
        {
            for (const auto& clip : track->getClips())
            {
                const auto source = pool.getFile(clip.source);
                if (source == outputFile) return false;
                sources.emplace(clip.source, source);
            }
            if (!track->hasAudio() || track->isMuted() || (anySolo && !track->isSoloed()))
                continue;

            auto* rt = renderTracks.add(new RenderTrack());
            rt->clips = track->getClips();

            // Parameters first, then prepare: prepare() snaps the smoothers to the current values,
            // so the render doesn't start with a fade-in from the defaults.
            copyMixerParameters(track->getMixer(), rt->mixer);
            // Prepare outside the callback lock.
        }
    }

    for (auto* rt : renderTracks) rt->mixer.prepare({sr, (juce::uint32) blockSize, 2});
    masterRender.prepare({sr, (juce::uint32) blockSize, 2});

    juce::AudioBuffer<float> mixBuffer(2, blockSize);
    juce::AudioBuffer<float> trackBuffer(2, blockSize);
    juce::AudioBuffer<float> temp(2, blockSize);

    // Export reads through its own readers (one per source), never the live ones.
    std::map<int, std::unique_ptr<juce::AudioFormatReader>> readers;
    for (const auto* rt : renderTracks)
        for (const auto& clip : rt->clips)
        {
            auto& reader = readers[clip.source];
            if (!reader)
            {
                auto input = sources.at(clip.source).createInputStream();
                if (!input) return false;
                reader.reset(wavFormat.createReaderFor(input.release(), true));
            }
            if (!reader) return false;
        }
    auto lookup = [&readers](int source)
    {
        auto* reader = readers.at(source).get();
        return std::pair<juce::AudioFormatReader*, double>(reader, reader->lengthInSamples / reader->sampleRate);
    };

    const auto dryFrames = (juce::int64) std::llround((endSeconds - startSeconds) * sr);
    const auto totalFrames = dryFrames + (juce::int64) std::llround(tailSeconds * sr);
    for (juce::int64 frame = 0; frame < totalFrames;)
    {
        const double t = startSeconds + frame / sr;
        const int numSamples = (int) juce::jmin((juce::int64) blockSize, totalFrames - frame);
        const int inputCount = (int) juce::jlimit((juce::int64) 0, (juce::int64) numSamples, dryFrames - frame);
        mixBuffer.clear();

        for (auto* rt : renderTracks)
        {
            // Every track's mixer runs every block (reverb tails continue between clips), same as
            // live playback.
            trackBuffer.clear();
            if (inputCount > 0)
                ClipRender::render(rt->clips, lookup, trackBuffer, 0, temp, t, inputCount, sr);
            juce::AudioBuffer<float> view(trackBuffer.getArrayOfWritePointers(), 2, numSamples);
            rt->mixer.process(view);

            for (int ch = 0; ch < 2; ++ch)
                mixBuffer.addFrom(ch, 0, trackBuffer, ch, 0, numSamples);
        }

        juce::AudioBuffer<float> mixView(mixBuffer.getArrayOfWritePointers(), 2, numSamples);
        masterRender.process(mixView);
        if (!writer->writeFromAudioSampleBuffer(mixBuffer, 0, numSamples))
            return false;
        frame += numSamples;
    }
    if (!writer->flush()) return false;
    writer.reset();
    return temporary.overwriteTargetFileWithTemporary();
}

bool AudioEngine::importAudioFileOntoTrack(const juce::File& sourceFile, int targetTrackIndex, double startAtSeconds,
                                            const juce::File& audioFolder)
{
    auto* targetTrack = getTrack(targetTrackIndex);
    if (targetTrack == nullptr || !sourceFile.existsAsFile())
        return false;

    auto local = sourceFile;
    if (!sourceFile.isAChildOf(audioFolder))
    {
        // Same file imported again (same name + size) reuses the earlier copy.
        local = audioFolder.getChildFile(sourceFile.getFileName());
        if (!(local.existsAsFile() && local.getSize() == sourceFile.getSize()))
        {
            audioFolder.createDirectory();
            local = audioFolder.getNonexistentChildFile(sourceFile.getFileNameWithoutExtension(), sourceFile.getFileExtension(), false);
            if (!sourceFile.copyFileTo(local))
                return false;
        }
    }

    const int source = pool.add(local);
    if (source < 0)
        return false;

    targetTrack->addClip(source, startAtSeconds, 0.0, pool.getLengthSeconds(source));
    return true;
}
