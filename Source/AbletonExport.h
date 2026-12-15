#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <memory>
#include "BinaryData.h"
#include "ClipRender.h"
#include "MusicalTime.h"

/**
 * File > Export > Ableton Live Set: writes "<Name> Project/<Name>.als" + Samples/Imported/*.wav.
 *
 * What goes over: track names/order, fader volume, pan, mute, tempo and time signature, and the
 * audio exactly as the timeline shows it - one Ableton clip per TapeDeck clip at the same bar.
 * Each clip's audio is rendered through ClipRender (the same code playback and mixdown use), so
 * the active take, trims, clip gain and the 10 ms edge crossfades are baked in and unused takes or
 * hidden audio never leave TapeDeck. Arrangement tracks in Live can't overlap clips, so where two
 * clips crossfade the cut goes in the middle of the crossfade and both sides of the cut contain the
 * sum of everything TapeDeck plays there: the track sounds sample-identical in Live.
 * No EQ/compressor/reverb (that's what the bigger DAW is for).
 *
 * The .als is gzipped XML. The skeletons in Resources/ableton come from Live 12 itself (its built-in
 * DefaultLiveSet + one arrangement clip, see the README there); Live upgrades older sets on open.
 *
 * Usage: snapshot() on the message thread, write() on any thread.
 */
namespace AbletonExport
{
    struct TrackSnapshot
    {
        juce::String name;
        float gainDb = 0.0f, pan = 0.0f;
        bool muted = false;
        juce::Array<Clip> clips;
    };

    struct Snapshot
    {
        juce::String name;
        MusicalTime time;
        double sampleRate = 48000.0;
        std::vector<TrackSnapshot> tracks;
    };

    /** Opens a private reader for a pool source; returns {reader, sourceLengthSeconds}. */
    using ReaderFactory = std::function<std::pair<std::unique_ptr<juce::AudioFormatReader>, double>(int source)>;

    struct Result
    {
        bool ok = false;
        juce::String message;
        juce::File setFile;
        int clips = 0;
    };

    // ---------------------------------------------------------------------------------------------
    namespace detail
    {
        inline std::unique_ptr<juce::XmlElement> parse(const char* data, int size)
        {
            return juce::parseXML(juce::String::fromUTF8(data, size));
        }

        inline juce::XmlElement* path(juce::XmlElement* e, const juce::String& slashPath)
        {
            for (auto& part : juce::StringArray::fromTokens(slashPath, "/", {}))
                if (e != nullptr)
                    e = e->getChildByName(part);
            return e;
        }

        inline void setValue(juce::XmlElement* root, const juce::String& slashPath, const juce::String& value)
        {
            if (auto* e = path(root, slashPath))
                e->setAttribute("Value", value);
            else
                jassertfalse; // the Live skeleton changed - regenerate Resources/ableton
        }

        inline juce::String num(double v) { return juce::String(v, 10).trimCharactersAtEnd("0").trimCharactersAtEnd("."); }

        /** Every automation/modulation target and pointee in a cloned track needs a set-unique id. */
        inline void renumberTargets(juce::XmlElement& e, int& nextId)
        {
            for (auto* child : e.getChildIterator())
            {
                const auto tag = child->getTagName();
                if (child->hasAttribute("Id") && (tag.endsWith("Target") || tag == "Pointee"))
                    child->setAttribute("Id", nextId++);
                renumberTargets(*child, nextId);
            }
        }

        // Live's time-signature enum: (log2(denominator) * 99) + numerator - 1.
        inline int timeSignatureEnum(int numerator, int denominator)
        {
            int log2 = 0;
            while ((1 << (log2 + 1)) <= denominator)
                ++log2;
            return log2 * 99 + juce::jlimit(1, 99, numerator) - 1;
        }

        // A few of Live's clip colours, cycled per track.
        constexpr int trackColours[] = { 2, 9, 14, 18, 21, 5, 12, 25 };

        struct Segment { double start, end; };

        /** Windows of audio to export for one track (see the header comment). */
        inline std::vector<Segment> segmentsFor(const juce::Array<Clip>& clips, const std::function<double(int)>& sourceLength)
        {
            struct Window { double start, end, clipStart, clipEnd; int index; };
            std::vector<Window> windows;
            const double half = ClipRender::fadeSeconds * 0.5;
            for (int i = 0; i < clips.size(); ++i)
            {
                const auto& c = clips.getReference(i);
                const double srcLen = sourceLength(c.source);
                const double len = ClipRender::effectiveLength(c, srcLen);
                if (c.source < 0 || len <= 0.0)
                    continue;
                const double pre = juce::jlimit(0.0, half, c.sourceOffset);
                const double post = juce::jlimit(0.0, half, srcLen - (c.sourceOffset + len));
                windows.push_back({ juce::jmax(0.0, c.startTime - pre), c.startTime + len + post, c.startTime, c.startTime + len, i });
            }
            std::sort(windows.begin(), windows.end(), [](const Window& a, const Window& b) { return a.clipStart < b.clipStart; });

            std::vector<Segment> out;
            double lastClipEnd = -1.0;
            for (const auto& w : windows)
            {
                if (!out.empty() && w.start < out.back().end)
                {
                    if (w.clipStart < lastClipEnd - 1.0e-6)
                    {
                        // Clips really overlap (not just their fade run-outs): keep them as one clip.
                        out.back().end = juce::jmax(out.back().end, w.end);
                        lastClipEnd = juce::jmax(lastClipEnd, w.clipEnd);
                        continue;
                    }
                    // Crossfade: cut in the middle of the shared fade region.
                    const double cut = 0.5 * (w.start + out.back().end);
                    out.back().end = cut;
                    out.push_back({ cut, w.end });
                }
                else
                {
                    out.push_back({ w.start, w.end });
                }
                lastClipEnd = w.clipEnd;
            }
            return out;
        }
    }

    /** Copies what the export needs (message thread). */
    template <typename Engine>
    Snapshot snapshot(Engine& engine, const juce::String& name)
    {
        Snapshot s;
        s.name = name.trim().isEmpty() ? juce::String("Untitled") : name.trim();
        s.time = engine.getMusicalTime();
        s.sampleRate = engine.getPool().getTargetSampleRate();
        for (int i = 0; i < engine.getNumTracks(); ++i)
        {
            auto* t = engine.getTrack(i);
            TrackSnapshot ts;
            ts.name = t->getName();
            ts.gainDb = t->getMixer().getGainDb();
            ts.pan = t->getMixer().getPan();
            ts.muted = t->isMuted();
            ts.clips = t->getClips();
            s.tracks.push_back(std::move(ts));
        }
        return s;
    }

    /** "<parent>/<Name> Project" (or the next free "<Name> Project 2" ...). */
    inline juce::File projectFolderFor(const juce::File& parent, const juce::String& name)
    {
        const auto base = juce::File::createLegalFileName(name) + " Project";
        auto folder = parent.getChildFile(base);
        for (int n = 2; folder.exists(); ++n)
            folder = parent.getChildFile(base + " " + juce::String(n));
        return folder;
    }

    /** Renders the samples and writes the set into `projectFolder` (created). Any thread. */
    inline Result write(const Snapshot& snap, const ReaderFactory& openReader, const juce::File& projectFolder)
    {
        Result result;
        using namespace detail;

        auto liveSet = parse(BinaryData::LiveSet_xml, BinaryData::LiveSet_xmlSize);
        auto trackTemplate = parse(BinaryData::AudioTrack_xml, BinaryData::AudioTrack_xmlSize);
        auto clipTemplate = parse(BinaryData::AudioClip_xml, BinaryData::AudioClip_xmlSize);
        auto* ls = liveSet != nullptr ? liveSet->getChildByName("LiveSet") : nullptr;
        auto* tracksXml = ls != nullptr ? ls->getChildByName("Tracks") : nullptr;
        if (tracksXml == nullptr || trackTemplate == nullptr || clipTemplate == nullptr)
            return { false, "Ableton template missing" };

        const auto samplesFolder = projectFolder.getChildFile("Samples").getChildFile("Imported");
        if (!samplesFolder.createDirectory())
            return { false, "Can't create " + samplesFolder.getFullPathName() };

        // Live's tempo is always quarter notes per minute; TapeDeck's beat is the denominator note.
        const auto& mt = snap.time;
        const double tempo = juce::jlimit(20.0, 999.0, mt.tempoBpm * 4.0 / juce::jmax(1, mt.beatUnit));
        const double beatsPerSecond = tempo / 60.0;
        const int sigEnum = timeSignatureEnum(mt.beatsPerMeasure, mt.beatUnit);

        auto* mainMixer = path(ls, "MainTrack/DeviceChain/Mixer");
        setValue(mainMixer, "Tempo/Manual", num(tempo));
        setValue(mainMixer, "TimeSignature/Manual", juce::String(sigEnum));
        // The arrangement reads tempo/signature from the main track's automation, not Manual.
        const auto tempoId = path(mainMixer, "Tempo/AutomationTarget")->getStringAttribute("Id");
        const auto sigId = path(mainMixer, "TimeSignature/AutomationTarget")->getStringAttribute("Id");
        if (auto* envelopes = path(ls, "MainTrack/AutomationEnvelopes/Envelopes"))
            for (auto* env : envelopes->getChildIterator())
            {
                const auto target = path(env, "EnvelopeTarget/PointeeId")->getStringAttribute("Value");
                if (target == tempoId)
                    setValue(env, "Automation/Events/FloatEvent", num(tempo));
                else if (target == sigId)
                    setValue(env, "Automation/Events/EnumEvent", juce::String(sigEnum));
            }

        int nextId = path(ls, "NextPointeeId")->getIntAttribute("Value");
        int clipId = 0, insertAt = 0;
        juce::WavAudioFormat wav;
        const double sr = snap.sampleRate;

        for (size_t t = 0; t < snap.tracks.size(); ++t)
        {
            const auto& track = snap.tracks[t];
            auto trackXml = std::make_unique<juce::XmlElement>(*trackTemplate);
            trackXml->setAttribute("Id", 1000 + (int) t);
            renumberTargets(*trackXml, nextId);
            setValue(trackXml.get(), "Name/EffectiveName", track.name);
            setValue(trackXml.get(), "Name/UserName", track.name);
            const int colour = trackColours[t % (sizeof(trackColours) / sizeof(trackColours[0]))];
            setValue(trackXml.get(), "Color", juce::String(colour));
            auto* mixer = path(trackXml.get(), "DeviceChain/Mixer");
            // Same fader dB (Live's fader is linear gain, -70..+6 dB; TapeDeck's is -60..+6 dB),
            // same pan position (both -1..1 balance), mute = track activator off.
            setValue(mixer, "Volume/Manual", num(juce::jlimit(0.0003162277, 1.99526231, (double) juce::Decibels::decibelsToGain(track.gainDb, -100.0f))));
            setValue(mixer, "Pan/Manual", num(juce::jlimit(-1.0f, 1.0f, track.pan)));
            setValue(mixer, "Speaker/Manual", track.muted ? "false" : "true");

            // Private readers for every source this track uses.
            std::map<int, std::pair<std::unique_ptr<juce::AudioFormatReader>, double>> readers;
            int channels = 1;
            for (const auto& c : track.clips)
                if (c.source >= 0 && readers.find(c.source) == readers.end())
                {
                    readers[c.source] = openReader(c.source);
                    if (auto* r = readers[c.source].first.get())
                        channels = juce::jmax(channels, juce::jmin(2, (int) r->numChannels));
                }
            auto lookup = [&readers](int source)
            {
                auto it = readers.find(source);
                return it != readers.end() ? std::pair<juce::AudioFormatReader*, double>(it->second.first.get(), it->second.second)
                                           : std::pair<juce::AudioFormatReader*, double>(nullptr, 0.0);
            };
            auto sourceLength = [&readers](int source) { auto it = readers.find(source); return it != readers.end() && it->second.first != nullptr ? it->second.second : -1.0; };

            auto* events = path(trackXml.get(), "DeviceChain/MainSequencer/Sample/ArrangerAutomation/Events");
            const int blockSize = 1 << 15;
            juce::AudioBuffer<float> block(channels, blockSize), temp(2, blockSize);
            int n = 0;

            for (const auto& seg : segmentsFor(track.clips, sourceLength))
            {
                const auto startSample = (juce::int64) std::llround(seg.start * sr);
                const auto total = (juce::int64) std::llround(seg.end * sr) - startSample;
                if (total <= 0)
                    continue;

                const auto fileName = juce::File::createLegalFileName(track.name) + " " + juce::String(++n).paddedLeft('0', 3) + ".wav";
                const auto file = samplesFolder.getChildFile(fileName);
                {
                    std::unique_ptr<juce::OutputStream> out(file.createOutputStream().release());
                    if (out == nullptr)
                        return { false, "Can't write " + file.getFullPathName() };
                    // 32-bit float: clip gain can push past 0 dBFS and must not clip on the way over.
                    std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(out.get(), sr, (unsigned) channels, 32, {}, 0));
                    if (writer == nullptr)
                        return { false, "Can't write " + file.getFullPathName() };
                    out.release(); // the writer owns it now

                    for (juce::int64 done = 0; done < total; done += blockSize)
                    {
                        // std::min, not jmin<int64>: on Android juce_dsp's SIMD jmin overload breaks the build.
                        const int count = (int) std::min<juce::int64>((juce::int64) blockSize, total - done);
                        block.clear();
                        // Sample-index timing so consecutive blocks tile exactly.
                        ClipRender::render(track.clips, lookup, block, 0, temp, (double) (startSample + done) / sr, count, sr);
                        if (!writer->writeFromAudioSampleBuffer(block, 0, count))
                            return { false, "Disk full? Couldn't write " + fileName };
                    }
                }

                const double startSec = (double) startSample / sr;
                const double lengthSec = (double) total / sr;
                const double startBeat = startSec * beatsPerSecond, endBeat = (startSec + lengthSec) * beatsPerSecond;

                auto clip = std::make_unique<juce::XmlElement>(*clipTemplate);
                clip->setAttribute("Id", clipId++);
                clip->setAttribute("Time", num(startBeat));
                setValue(clip.get(), "CurrentStart", num(startBeat));
                setValue(clip.get(), "CurrentEnd", num(endBeat));
                // Unwarped clip: loop/markers are in seconds of the file.
                setValue(clip.get(), "Loop/LoopStart", "0");
                setValue(clip.get(), "Loop/LoopEnd", num(lengthSec));
                setValue(clip.get(), "Loop/OutMarker", num(lengthSec));
                setValue(clip.get(), "Loop/HiddenLoopEnd", num(lengthSec));
                setValue(clip.get(), "Loop/LoopOn", "false");
                setValue(clip.get(), "Name", fileName.upToLastOccurrenceOf(".", false, false));
                setValue(clip.get(), "Color", juce::String(colour));
                setValue(clip.get(), "TimeSignature/TimeSignatures/RemoteableTimeSignature/Numerator", juce::String(mt.beatsPerMeasure));
                setValue(clip.get(), "TimeSignature/TimeSignatures/RemoteableTimeSignature/Denominator", juce::String(mt.beatUnit));
                setValue(clip.get(), "ScrollerTimePreserver/RightTime", num(lengthSec));
                setValue(clip.get(), "IsWarped", "false");
                setValue(clip.get(), "Fade", "false"); // fades are already in the audio
                setValue(clip.get(), "SampleVolume", "1");
                setValue(clip.get(), "SampleRef/FileRef/RelativePathType", "1"); // relative to the project folder
                setValue(clip.get(), "SampleRef/FileRef/RelativePath", "Samples/Imported/" + fileName);
                setValue(clip.get(), "SampleRef/FileRef/Path", file.getFullPathName().replaceCharacter('\\', '/'));
                setValue(clip.get(), "SampleRef/FileRef/OriginalFileSize", juce::String(file.getSize()));
                setValue(clip.get(), "SampleRef/LastModDate", juce::String(file.getLastModificationTime().toMilliseconds() / 1000));
                setValue(clip.get(), "SampleRef/DefaultDuration", juce::String(total));
                setValue(clip.get(), "SampleRef/DefaultSampleRate", juce::String((int) std::lround(sr)));
                if (auto* markers = clip->getChildByName("WarpMarkers"))
                {
                    markers->deleteAllChildElements();
                    for (int m = 0; m < 2; ++m)
                    {
                        auto* marker = markers->createNewChildElement("WarpMarker");
                        marker->setAttribute("Id", m);
                        marker->setAttribute("SecTime", num(m == 0 ? 0.0 : lengthSec));
                        marker->setAttribute("BeatTime", num(m == 0 ? 0.0 : lengthSec * beatsPerSecond));
                    }
                }
                events->addChildElement(clip.release());
                ++result.clips;
            }

            tracksXml->insertChildElement(trackXml.release(), insertAt++); // before the return tracks
        }

        setValue(ls, "NextPointeeId", juce::String(nextId));

        result.setFile = projectFolder.getChildFile(juce::File::createLegalFileName(snap.name) + ".als");
        {
            juce::FileOutputStream file(result.setFile);
            if (!file.openedOk() || !file.setPosition(0) || !file.truncate().wasOk())
                return { false, "Can't write " + result.setFile.getFullPathName() };
            juce::GZIPCompressorOutputStream gz(file, 9, juce::GZIPCompressorOutputStream::windowBitsGZIP);
            liveSet->writeTo(gz, juce::XmlElement::TextFormat().singleLine());
            gz.flush();
        }

        result.ok = true;
        result.message = "Exported " + juce::String((int) snap.tracks.size()) + " tracks, " + juce::String(result.clips)
                       + " clips to " + projectFolder.getFileName();
        return result;
    }
}
