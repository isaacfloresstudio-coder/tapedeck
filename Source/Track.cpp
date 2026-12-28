#include "Track.h"
#include <cmath>

Track::Track(AudioPool& poolToUse, juce::TimeSliceThread& threadToUse, juce::String trackName)
    : pool(poolToUse), backgroundThread(threadToUse), name(std::move(trackName))
{
}

Track::~Track()
{
    discardRecording();
}

void Track::prepareToPlay(int samplesPerBlockExpected, double sampleRate)
{
    mixer.prepare({sampleRate, (juce::uint32) samplesPerBlockExpected, 2});
    renderScratch.setSize(2, juce::jmax(samplesPerBlockExpected, 4096));
}

void Track::addNextAudioBlock(const juce::AudioSourceChannelInfo& bufferToFill, double blockStartSeconds, double sampleRate,
                              bool renderClips, const float* monitorLeft, const float* monitorRight)
{
    if (muted)
        return;

    bool rendered = false;
    if (renderClips && bufferToFill.numSamples <= renderScratch.getNumSamples())
    {
        rendered = ClipRender::render(clips, [this](int source)
        {
            auto* e = pool.get(source);
            return std::pair<juce::AudioFormatReader*, double>(e != nullptr ? e->reader.get() : nullptr,
                                                               e != nullptr ? e->getLengthSeconds() : 0.0);
        }, *bufferToFill.buffer, bufferToFill.startSample, renderScratch, blockStartSeconds, bufferToFill.numSamples, sampleRate);
    }

    // Input monitoring: the armed track's live input, summed in before the track's own mixer so
    // it's heard through the same EQ/comp/reverb/pan/fader as the track's playback.
    if (monitorLeft != nullptr)
        for (int ch = 0; ch < bufferToFill.buffer->getNumChannels(); ++ch)
            bufferToFill.buffer->addFrom(ch, bufferToFill.startSample, (ch == 1 && monitorRight != nullptr) ? monitorRight : monitorLeft,
                                         bufferToFill.numSamples);

    // While playing, the mixer always runs, so reverb tails keep decaying between clips.
    if (renderClips || rendered || monitorLeft != nullptr)
        mixer.process(*bufferToFill.buffer);
}

void Track::preparePeaks(double rate)
{
    if (!captureBins)
        captureBins = std::make_unique<std::atomic<float>[]>(maxBins);
    publishedBins = partialSamples = 0;
    partialPeak = 0;
    binSamples = juce::jmax(1, juce::roundToInt(rate / 100.0));
    binsPerSecond = rate / binSamples;
}

void Track::processRecordingBlock(const float* const* inputChannelData, int numInputChannels, int numSamples)
{
    if (inputChannel < 0 || inputChannel >= numInputChannels)
        return; // "None" selected, or no such input channel on this device

    if (auto* writer = activeWriter.load())
    {
        // Stereo: inputChannel + 1 as the right side (falls back to the left if the device has
        // no such channel). The writer's channel count was fixed when recording started.
        const int right = inputChannel + 1 < numInputChannels ? inputChannel + 1 : inputChannel;
        const float* channelPtrs[] = {inputChannelData[inputChannel], inputChannelData[right]};
        for (int i = 0; i < numSamples;)
        {
            const int n = juce::jmin(binSamples - partialSamples, numSamples - i);
            for (int ch = 0; ch < (isStereoInput() ? 2 : 1); ++ch)
                if (channelPtrs[ch])
                    partialPeak = juce::jmax(partialPeak, juce::FloatVectorOperations::findMaximum(
                        channelPtrs[ch] + i, n), -juce::FloatVectorOperations::findMinimum(channelPtrs[ch] + i, n));
            partialSamples += n;
            i += n;
            if (partialSamples == binSamples)
            {
                captureBins[(size_t) (publishedBins.load() % maxBins)] = partialPeak;
                ++publishedBins;
                partialPeak = 0;
                partialSamples = 0;
            }
        }
        if (!writer->write(channelPtrs, numSamples))
            droppedBlocks.fetch_add(1, std::memory_order_relaxed); // disk buffer full
    }
}

void Track::prepareRecording(const juce::File& fileToRecordTo, double sampleRate, int numChannels)
{
    discardRecording();
    preparePeaks(sampleRate);
    pendingWriter.reset();
    fileToRecordTo.getParentDirectory().createDirectory();
    fileToRecordTo.deleteFile();
    if (auto stream = fileToRecordTo.createOutputStream())
    {
        juce::WavAudioFormat wavFormat;
        if (auto* writer = wavFormat.createWriterFor(stream.get(), sampleRate, (unsigned int) numChannels, 24, {}, 0))
        {
            stream.release();
            // ~4 s of slack: phone storage (Android's shared Documents) can stall for a while.
            const int bufferSamples = juce::jmax(32768, (int) (sampleRate * 4.0));
            pendingWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(writer, backgroundThread, bufferSamples);
            pendingFile = fileToRecordTo;
        }
    }
}

void Track::beginPreparedRecording()
{
    if (pendingWriter == nullptr)
        return;
    threadedWriter = std::move(pendingWriter);
    captureFile = pendingFile;
    droppedBlocks = 0;
    activeWriter.store(threadedWriter.get());
    recording = true;
}

void Track::startRecording(const juce::File& fileToRecordTo, double sampleRate, int numChannels)
{
    discardRecording();
    preparePeaks(sampleRate);

    fileToRecordTo.getParentDirectory().createDirectory();
    fileToRecordTo.deleteFile();

    if (auto stream = fileToRecordTo.createOutputStream())
    {
        juce::WavAudioFormat wavFormat;

        if (auto* writer = wavFormat.createWriterFor(stream.get(), sampleRate, (unsigned int) numChannels, 24, {}, 0))
        {
            stream.release(); // writer now owns the stream
            threadedWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(writer, backgroundThread, 32768);
            activeWriter.store(threadedWriter.get());
            captureFile = fileToRecordTo;
            recording = true;
        }
    }
}

juce::File Track::finishRecording()
{
    if (!recording.load())
        return {};

    activeWriter.store(nullptr);
    threadedWriter.reset(); // flushes the FIFO and closes the file
    recording = false;

    auto file = captureFile;
    captureFile = juce::File();
    return file.existsAsFile() ? file : juce::File();
}

void Track::discardRecording()
{
    if (!recording.load())
        return;

    activeWriter.store(nullptr);
    threadedWriter.reset();
    recording = false;

    captureFile.deleteFile();
    captureFile = juce::File();
}

double Track::effectiveEnd(const Clip& clip) const noexcept
{
    return clip.startTime + ClipRender::effectiveLength(clip, pool.getLengthSeconds(clip.source));
}

void Track::addClip(int source, double startTime, double sourceOffset, double length)
{
    Clip clip;
    clip.source = source;
    clip.startTime = startTime;
    clip.sourceOffset = sourceOffset;
    clip.length = length;
    placeClip(std::move(clip));
}

void Track::placeClip(Clip clip)
{
    const juce::ScopedLock sl(pool.getAudioLock());
    clip.startTime = juce::jmax(0.0, clip.startTime);
    if (clip.sourceOffset < 0.0)
        clip.shiftSource(-clip.sourceOffset);

    const double newClipEnd = effectiveEnd(clip);

    // A newly-placed clip (paste/loop-fill) takes priority over whatever it overlaps - trim,
    // split, or remove existing clips so the new one is authoritative in its own time range,
    // rather than leaving overlapping clips whose playback order silently depends on array
    // insertion order (which clip "wins" wasn't previously well-defined, and in practice the
    // originally-recorded clip always won, making pasted-over audio inaudible).
    for (int i = clips.size(); --i >= 0;)
    {
        auto& existing = clips.getReference(i);
        const double existingEnd = effectiveEnd(existing);

        if (existingEnd <= clip.startTime || existing.startTime >= newClipEnd)
            continue; // no overlap

        const bool existingStartsBeforeNew = existing.startTime < clip.startTime;
        const bool existingEndsAfterNew = existingEnd > newClipEnd;

        if (existingStartsBeforeNew && existingEndsAfterNew)
        {
            // New clip sits entirely inside the existing one - split it into a left remnant
            // (truncated in place below) and a right remnant (appended as a new clip).
            Clip rightRemnant = existing; // keeps any takes, all shifted together
            rightRemnant.startTime = newClipEnd;
            rightRemnant.shiftSource(newClipEnd - existing.startTime);
            rightRemnant.length = existing.length < 0.0 ? -1.0 : (existingEnd - newClipEnd);
            rightRemnant.fadeInSeconds = 0;
            existing.fadeOutSeconds = 0;
            existing.length = clip.startTime - existing.startTime;
            clips.add(rightRemnant); // may invalidate existing
        }
        else if (existingStartsBeforeNew)
        {
            // Overlap on the existing clip's tail only - truncate its end.
            existing.length = clip.startTime - existing.startTime;
        }
        else if (existingEndsAfterNew)
        {
            // Overlap on the existing clip's head only - truncate its start.
            const double delta = newClipEnd - existing.startTime;
            existing.startTime = newClipEnd;
            existing.shiftSource(delta);
            existing.length = existing.length < 0.0 ? -1.0 : (existingEnd - existing.startTime);
        }
        else
        {
            // Existing clip is entirely covered by the new one - remove it.
            clips.remove(i);
        }
    }

    clips.add(clip);
}

void Track::removeClip(int index)
{
    const juce::ScopedLock sl(pool.getAudioLock());
    clips.remove(index);
}

void Track::clearClips()
{
    const juce::ScopedLock sl(pool.getAudioLock());
    clips.clear();
}

double Track::getClipEffectiveLength(int index) const noexcept
{
    const auto& clip = clips.getReference(index);
    return ClipRender::effectiveLength(clip, pool.getLengthSeconds(clip.source));
}

bool Track::splitAt(double atSeconds)
{
    for (int i = 0; i < clips.size(); ++i)
    {
        auto& clip = clips.getReference(i);
        const double end = effectiveEnd(clip);
        if (atSeconds <= clip.startTime + 0.01 || atSeconds >= end - 0.01)
            continue;

        const juce::ScopedLock sl(pool.getAudioLock());
        Clip right = clip; // same source; takes kept, all shifted together
        right.startTime = atSeconds;
        right.shiftSource(atSeconds - clip.startTime);
        right.length = end - atSeconds;
        right.fadeInSeconds = 0;
        clip.fadeOutSeconds = 0;
        clip.length = atSeconds - clip.startTime;
        clips.add(right);
        return true;
    }
    return false;
}

// Keep the middle at the same index throughout a drag. Other components are rebuilt on release.
void Track::isolateRange(int index, juce::Range<double> range)
{
    const juce::ScopedLock lock(pool.getAudioLock());
    const Clip original = clips.getReference(index);
    const double begin = original.startTime, end = effectiveEnd(original);
    range = range.getIntersectionWith({begin, end});
    if (range.getLength() < 0.01) return;
    auto piece = [&](double a, double b)
    {
        Clip part = original;
        part.shiftSource(a - begin);
        part.startTime = a;
        part.length = b - a;
        if (a > begin) part.fadeInSeconds = 0;
        if (b < end) part.fadeOutSeconds = 0;
        return part;
    };
    const double a = range.getStart() - begin < 0.01 ? begin : range.getStart();
    const double b = end - range.getEnd() < 0.01 ? end : range.getEnd();
    clips.set(index, piece(a, b));
    if (a > begin) clips.add(piece(begin, a));
    if (b < end) clips.add(piece(b, end));
}

juce::Array<Clip> Track::copyRange(double from, double to) const
{
    juce::Array<Clip> pieces;
    for (const auto& clip : clips)
    {
        const double start = juce::jmax(from, clip.startTime);
        const double end = juce::jmin(to, effectiveEnd(clip));
        if (end - start < 0.001)
            continue;

        Clip piece;
        piece.source = clip.source;
        piece.gainDb = clip.gainDb;
        if (start == clip.startTime) piece.fadeInSeconds = clip.fadeInSeconds;
        if (end == effectiveEnd(clip)) piece.fadeOutSeconds = clip.fadeOutSeconds;
        piece.startTime = start - from;
        piece.sourceOffset = clip.sourceOffset + (start - clip.startTime);
        piece.length = end - start;
        // Takes come along: every pasted copy can play a different take.
        for (auto offset : clip.takeOffsets)
            piece.takeOffsets.add(offset + (start - clip.startTime));
        piece.activeTake = clip.activeTake;
        pieces.add(piece);
    }
    return pieces;
}
