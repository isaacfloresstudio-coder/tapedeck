#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <map>
#include "AbletonExport.h"
#include "Theme.h"

// The app version: CMake (desktop) defines JUCE_APPLICATION_VERSION_STRING, the Projucer
// (Android) project defines JUCE_APP_VERSION.
#if defined (JUCE_APPLICATION_VERSION_STRING)
 #define TAPEDECK_VERSION_STRING JUCE_APPLICATION_VERSION_STRING
#elif defined (JUCE_APP_VERSION)
 #define TAPEDECK_VERSION_STRING JUCE_STRINGIFY (JUCE_APP_VERSION)
#else
 #define TAPEDECK_VERSION_STRING "0.1.0"
#endif

/**
 * File > Export to Another DAW: the two formats besides the Ableton Live Set (AbletonExport.h).
 *
 * - Stems (Logic, Pro Tools, any DAW): "<Name> Stems/NN Track.wav", one file per track that has
 *   audio, every file starting at 0:00 and all the same length, so a DAW lines them up by importing
 *   at the song start. 32-bit float with a BWF time stamp of 0. The audio is exactly what the
 *   timeline plays (active take, trims, clip gain, fades) but DRY: fader, pan and mute are listed in
 *   "Read Me.txt" (with Logic / Pro Tools equivalents) rather than baked in, because the whole
 *   point is to mix in the other DAW. Logic and Pro Tools project files are closed formats and their
 *   AAF import is either missing (Pro Tools Artist/Intro) or unreliable (Logic) - see
 *   docs/daw-export-research.md - so stems are the route that works everywhere.
 *
 * - DAWproject (Bitwig, Studio One Pro, Cubase 14+): "<Name>.dawproject", the open exchange format
 *   (https://github.com/bitwig/dawproject, MIT). A zip of project.xml + metadata.xml + audio/*.wav.
 *   Carries tempo, time signature, track names, fader volume, pan, mute and every clip at its bar,
 *   cut exactly like the Ableton export (AbletonExport::detail::segmentsFor), unwarped
 *   ("RAW_BEATS": arrangement in beats, clip content in seconds).
 *
 * Usage: AbletonExport::snapshot() on the message thread, write*() on any thread.
 */
namespace DawExport
{
    using AbletonExport::Snapshot;
    using AbletonExport::TrackSnapshot;
    using AbletonExport::ReaderFactory;

    struct Result
    {
        bool ok = false;
        juce::String message;
        juce::File output; // the stems folder or the .dawproject file
        int files = 0;
    };

    namespace detail
    {
        /** Private readers for every source a track uses, plus ClipRender's lookup. */
        struct TrackReaders
        {
            std::map<int, std::pair<std::unique_ptr<juce::AudioFormatReader>, double>> readers;
            int channels = 1;

            TrackReaders(const TrackSnapshot& track, const ReaderFactory& open)
            {
                for (const auto& c : track.clips)
                    if (c.source >= 0 && readers.find(c.source) == readers.end())
                    {
                        readers[c.source] = open(c.source);
                        if (auto* r = readers[c.source].first.get())
                            channels = juce::jmax(channels, juce::jmin(2, (int) r->numChannels));
                    }
            }

            std::pair<juce::AudioFormatReader*, double> lookup(int source) const
            {
                auto it = readers.find(source);
                return it != readers.end() ? std::pair<juce::AudioFormatReader*, double>(it->second.first.get(), it->second.second)
                                           : std::pair<juce::AudioFormatReader*, double>(nullptr, 0.0);
            }

            double sourceLength(int source) const
            {
                auto it = readers.find(source);
                return it != readers.end() && it->second.first != nullptr ? it->second.second : -1.0;
            }
        };

        /** Renders [startSample, startSample + total) of one track to a 32-bit float WAV. */
        inline juce::String renderToWav(const TrackSnapshot& track, const TrackReaders& tr, double sr,
                                        juce::int64 startSample, juce::int64 total, const juce::File& file,
                                        const juce::StringPairArray& metadata = {})
        {
            std::unique_ptr<juce::OutputStream> out(file.createOutputStream().release());
            if (out == nullptr)
                return "Can't write " + file.getFullPathName();
            juce::WavAudioFormat wav;
            // 32-bit float: clip gain can push past 0 dBFS and must not clip on the way over.
            std::unique_ptr<juce::AudioFormatWriter> writer(wav.createWriterFor(out.get(), sr, (unsigned) tr.channels, 32, metadata, 0));
            if (writer == nullptr)
                return "Can't write " + file.getFullPathName();
            out.release(); // the writer owns it now

            const int blockSize = 1 << 15;
            juce::AudioBuffer<float> block(tr.channels, blockSize), temp(2, blockSize);
            auto lookup = [&tr](int source) { return tr.lookup(source); };
            for (juce::int64 done = 0; done < total; done += blockSize)
            {
                // std::min, not jmin<int64>: on Android juce_dsp's SIMD jmin overload breaks the build.
                const int count = (int) std::min<juce::int64>((juce::int64) blockSize, total - done);
                block.clear();
                ClipRender::render(track.clips, lookup, block, 0, temp, (double) (startSample + done) / sr, count, sr);
                if (!writer->writeFromAudioSampleBuffer(block, 0, count))
                    return "Disk full? Couldn't write " + file.getFileName();
            }
            return {};
        }

        /** End of the last audible sample on a track (incl. the fade run-out), in seconds. */
        inline double trackEndSeconds(const TrackSnapshot& track, const TrackReaders& tr)
        {
            double end = 0.0;
            for (const auto& seg : AbletonExport::detail::segmentsFor(track.clips, [&tr](int s) { return tr.sourceLength(s); }))
                end = juce::jmax(end, seg.end);
            return end;
        }

        inline juce::String fileStem(int index, const juce::String& name)
        {
            return juce::String(index).paddedLeft('0', 2) + " " + juce::File::createLegalFileName(name.trim().isEmpty() ? "Track" : name.trim());
        }

        inline juce::String num(double v) { return juce::String(v, 6).trimCharactersAtEnd("0").trimCharactersAtEnd("."); }

        /** TapeDeck's pan readout: L16 .. C .. R16. */
        inline juce::String panText(double pan)
        {
            const int step = juce::roundToInt(pan * 16.0);
            return step == 0 ? juce::String("C") : (step < 0 ? "L" + juce::String(-step) : "R" + juce::String(step));
        }

        /** Logic's pan knob is -64..+63; Pro Tools shows <100 .. 0 .. 100>. */
        inline juce::String logicPan(double pan) { return juce::String(juce::jlimit(-64, 63, juce::roundToInt(pan * 64.0))); }
        inline juce::String proToolsPan(double pan)
        {
            const int v = juce::roundToInt(std::abs(pan) * 100.0);
            return v == 0 ? juce::String("0") : (pan < 0 ? "<" + juce::String(v) : juce::String(v) + ">");
        }

        inline juce::File nextFree(const juce::File& parent, const juce::String& base, const juce::String& extension)
        {
            auto f = parent.getChildFile(base + extension);
            for (int n = 2; f.exists(); ++n)
                f = parent.getChildFile(base + " " + juce::String(n) + extension);
            return f;
        }
    }

    inline juce::File stemsFolderFor(const juce::File& parent, const juce::String& name)
    {
        return detail::nextFree(parent, juce::File::createLegalFileName(name) + " Stems", {});
    }

    inline juce::File dawProjectFileFor(const juce::File& parent, const juce::String& name)
    {
        return detail::nextFree(parent, juce::File::createLegalFileName(name), ".dawproject");
    }

    // ---------------------------------------------------------------------------------------------
    /** Writes the stems + Read Me into `folder` (created). Any thread. */
    inline Result writeStems(const Snapshot& snap, const ReaderFactory& openReader, const juce::File& folder)
    {
        using namespace detail;
        const double sr = snap.sampleRate;

        std::vector<std::unique_ptr<TrackReaders>> readers;
        double songEnd = 0.0;
        for (const auto& t : snap.tracks)
        {
            readers.push_back(std::make_unique<TrackReaders>(t, openReader));
            songEnd = juce::jmax(songEnd, trackEndSeconds(t, *readers.back()));
        }
        if (songEnd <= 0.0)
            return { false, "Nothing to export - no track has audio yet" };
        if (!folder.createDirectory())
            return { false, "Can't create " + folder.getFullPathName() };

        // Every stem: 0:00 to the end of the last clip on any track, so they line up on import.
        const auto total = (juce::int64) std::ceil(songEnd * sr);
        const auto& mt = snap.time;
        Result result;
        juce::String table;
        juce::StringArray skipped;
        int index = 0;
        for (size_t t = 0; t < snap.tracks.size(); ++t)
        {
            const auto& track = snap.tracks[t];
            if (trackEndSeconds(track, *readers[t]) <= 0.0)
            {
                skipped.add(track.name);
                continue;
            }
            const auto stem = fileStem(++index, track.name);
            const auto file = folder.getChildFile(stem + ".wav");
            // BWF time stamp 0 = the song start (Logic: Edit > Move > To Recorded Position;
            // Pro Tools: Spot to Original Time Stamp) - belt and braces, they all start at 0:00 anyway.
            const auto bwav = juce::WavAudioFormat::createBWAVMetadata(snap.name + " - " + track.name, "TapeDeck", {},
                                                                     juce::Time::getCurrentTime(), 0, {});
            if (const auto error = renderToWav(track, *readers[t], sr, 0, total, file, bwav); error.isNotEmpty())
                return { false, error };
            ++result.files;

            table << stem.paddedRight(' ', 26).substring(0, 26) << "  "
                  << (juce::String(track.gainDb, 1) + " dB").paddedLeft(' ', 8) << "  "
                  << panText(track.pan).paddedRight(' ', 5)
                  << logicPan(track.pan).paddedLeft(' ', 5) << "   "
                  << proToolsPan(track.pan).paddedRight(' ', 12)
                  << (track.muted ? "MUTED" : "-") << "\r\n";
        }

        juce::String readMe;
        readMe << snap.name << " - stems exported from TapeDeck\r\n"
               << "=================================================================\r\n\r\n"
               << "Tempo:          " << num(mt.tempoBpm) << " BPM" << (mt.beatUnit != 4 ? " (" + juce::String(mt.beatUnit) + "th-note beats; "
                                                                        + num(mt.tempoBpm * 4.0 / mt.beatUnit) + " in quarter notes)" : juce::String()) << "\r\n"
               << "Time signature: " << mt.beatsPerMeasure << "/" << mt.beatUnit << "\r\n"
               << "Sample rate:    " << juce::String(juce::roundToInt(sr)) << " Hz, 32-bit float WAV\r\n"
               << "Length:         " << juce::String(songEnd, 2) << " s\r\n\r\n"
               << "Every file starts at bar 1 (0:00) and they are all the same length, so import\r\n"
               << "them all at the start of the song and they line up exactly.\r\n\r\n"
               << "The audio is what TapeDeck plays (chosen takes, trims, clip gain, fades) but it\r\n"
               << "is DRY: fader, pan and mute are NOT applied. Set them in your DAW from this table\r\n"
               << "(muted tracks are included so you can decide):\r\n\r\n"
               << "File                          Volume  Pan  Logic   Pro Tools   Mute\r\n"
               << "--------------------------  --------  ---  -----   ---------   -----\r\n"
               << table;
        if (!skipped.isEmpty())
            readMe << "\r\nTracks with no audio (not exported): " << skipped.joinIntoString(", ") << "\r\n";
        readMe << "\r\n"
               << "LOGIC PRO\r\n"
               << "  1. File > New, then set the tempo and time signature in the control bar, and\r\n"
               << "     the sample rate in File > Project Settings > Audio.\r\n"
               << "  2. Select all the WAV files in Finder and drag them into the Tracks area at\r\n"
               << "     bar 1. Choose \"Create new tracks\" (one track per file).\r\n"
               << "  3. Set each track's volume, pan and mute from the table.\r\n\r\n"
               << "PRO TOOLS (any edition, including Intro and Artist)\r\n"
               << "  1. Create a session at the sample rate above. Set the tempo and meter in the\r\n"
               << "     Tempo / Meter rulers (double-click the first marker).\r\n"
               << "  2. File > Import > Audio, select all the WAV files, Copy, then choose\r\n"
               << "     Destination: New track, Location: Session Start.\r\n"
               << "  3. Set each track's fader, pan and mute from the table.\r\n\r\n"
               << "ANY OTHER DAW\r\n"
               << "  Set the tempo first, then import or drag all the files in at the very start\r\n"
               << "  of the song (bar 1), one track per file.\r\n";
        if (!folder.getChildFile("Read Me.txt").replaceWithText(readMe))
            return { false, "Can't write the Read Me in " + folder.getFullPathName() };

        result.ok = true;
        result.output = folder;
        result.message = "Exported " + juce::String(result.files) + " stems to " + folder.getFileName();
        return result;
    }

    // ---------------------------------------------------------------------------------------------
    /** Writes `file` (.dawproject). Renders the clips into a temp folder first. Any thread. */
    inline Result writeDawProject(const Snapshot& snap, const ReaderFactory& openReader, const juce::File& file)
    {
        using namespace detail;
        const double sr = snap.sampleRate;
        const auto& mt = snap.time;
        // DAWproject beats are quarter notes; TapeDeck's beat is the time signature's denominator.
        const double tempo = juce::jlimit(20.0, 999.0, mt.tempoBpm * 4.0 / juce::jmax(1, mt.beatUnit));
        const double beatsPerSecond = tempo / 60.0;

        const auto work = juce::File::createTempFile("dawproject");
        if (!work.createDirectory())
            return { false, "Can't create a temp folder" };
        struct Cleanup { juce::File f; ~Cleanup() { f.deleteRecursively(); } } cleanup { work };

        int nextId = 0;
        auto newId = [&nextId] { return "id" + juce::String(nextId++); };

        juce::XmlElement project("Project");
        project.setAttribute("version", "1.0");
        auto* app = project.createNewChildElement("Application");
        app->setAttribute("name", "TapeDeck");
        app->setAttribute("version", TAPEDECK_VERSION_STRING);

        auto* transport = project.createNewChildElement("Transport");
        auto* tempoXml = transport->createNewChildElement("Tempo");
        tempoXml->setAttribute("unit", "bpm");
        tempoXml->setAttribute("value", num(tempo));
        tempoXml->setAttribute("id", newId());
        auto* sig = transport->createNewChildElement("TimeSignature");
        sig->setAttribute("numerator", mt.beatsPerMeasure);
        sig->setAttribute("denominator", mt.beatUnit);
        sig->setAttribute("id", newId());

        auto* structure = project.createNewChildElement("Structure");
        auto addChannel = [&newId](juce::XmlElement* track, const juce::String& role, int channels, bool muted, double pan,
                                   double gainDb, const juce::String& destination)
        {
            auto* ch = track->createNewChildElement("Channel");
            ch->setAttribute("audioChannels", channels);
            if (destination.isNotEmpty())
                ch->setAttribute("destination", destination);
            ch->setAttribute("role", role);
            ch->setAttribute("solo", "false");
            const auto channelId = newId();
            ch->setAttribute("id", channelId);
            // Element order per Project.xsd: Mute, Pan, Volume.
            auto* m = ch->createNewChildElement("Mute");
            m->setAttribute("value", muted ? "true" : "false");
            m->setAttribute("id", newId());
            auto* p = ch->createNewChildElement("Pan");
            p->setAttribute("unit", "normalized"); // 0 = left, 0.5 = centre, 1 = right
            p->setAttribute("value", num(juce::jlimit(0.0, 1.0, 0.5 + 0.5 * pan)));
            p->setAttribute("id", newId());
            auto* v = ch->createNewChildElement("Volume");
            v->setAttribute("unit", "linear");
            v->setAttribute("value", num(juce::Decibels::decibelsToGain(gainDb, -100.0)));
            v->setAttribute("id", newId());
            return channelId;
        };

        auto* master = structure->createNewChildElement("Track");
        master->setAttribute("contentType", "audio");
        master->setAttribute("loaded", "true");
        master->setAttribute("id", newId());
        master->setAttribute("name", "Master");
        const auto masterChannel = addChannel(master, "master", 2, false, 0.0, 0.0, {});

        auto* arrangement = project.createNewChildElement("Arrangement");
        arrangement->setAttribute("id", newId());
        auto* lanes = arrangement->createNewChildElement("Lanes");
        lanes->setAttribute("timeUnit", "beats");
        lanes->setAttribute("id", newId());

        const auto audioFolder = work.getChildFile("audio");
        audioFolder.createDirectory();
        juce::ZipFile::Builder zip;
        Result result;

        for (size_t t = 0; t < snap.tracks.size(); ++t)
        {
            const auto& track = snap.tracks[t];
            TrackReaders tr(track, openReader);

            auto* trackXml = structure->createNewChildElement("Track");
            trackXml->setAttribute("contentType", "audio");
            trackXml->setAttribute("loaded", "true");
            const auto trackId = newId();
            trackXml->setAttribute("id", trackId);
            trackXml->setAttribute("name", track.name);
            trackXml->setAttribute("color", "#" + Theme::trackColour((int) t).toDisplayString(false));
            addChannel(trackXml, "regular", tr.channels, track.muted, track.pan, track.gainDb, masterChannel);

            auto* clips = lanes->createNewChildElement("Clips");
            clips->setAttribute("track", trackId);
            clips->setAttribute("id", newId());

            int n = 0;
            for (const auto& seg : AbletonExport::detail::segmentsFor(track.clips, [&tr](int s) { return tr.sourceLength(s); }))
            {
                const auto startSample = (juce::int64) std::llround(seg.start * sr);
                const auto total = (juce::int64) std::llround(seg.end * sr) - startSample;
                if (total <= 0)
                    continue;
                const auto stem = fileStem((int) t + 1, track.name) + " " + juce::String(++n).paddedLeft('0', 3);
                const auto wavFile = audioFolder.getChildFile(stem + ".wav");
                if (const auto error = renderToWav(track, tr, sr, startSample, total, wavFile); error.isNotEmpty())
                    return { false, error };
                zip.addFile(wavFile, 0, "audio/" + wavFile.getFileName()); // stored: WAV barely compresses

                const double startSec = (double) startSample / sr, lengthSec = (double) total / sr;
                auto* clip = clips->createNewChildElement("Clip");
                clip->setAttribute("time", num(startSec * beatsPerSecond));
                clip->setAttribute("duration", num(lengthSec * beatsPerSecond));
                clip->setAttribute("contentTimeUnit", "seconds");
                clip->setAttribute("playStart", "0");
                clip->setAttribute("playStop", num(lengthSec));
                clip->setAttribute("name", stem);
                auto* audio = clip->createNewChildElement("Audio");
                audio->setAttribute("channels", tr.channels);
                audio->setAttribute("sampleRate", juce::roundToInt(sr));
                audio->setAttribute("duration", num(lengthSec));
                audio->setAttribute("timeUnit", "seconds");
                audio->setAttribute("id", newId());
                auto* ref = audio->createNewChildElement("File");
                ref->setAttribute("path", "audio/" + wavFile.getFileName());
                ref->setAttribute("external", "false");
                ++result.files;
            }
        }
        project.createNewChildElement("Scenes");

        const auto projectXml = work.getChildFile("project.xml");
        const auto metadataXml = work.getChildFile("metadata.xml");
        juce::XmlElement metadata("MetaData");
        metadata.createNewChildElement("Title")->addTextElement(snap.name);
        metadata.createNewChildElement("Comment")->addTextElement("Exported from TapeDeck");
        if (!project.writeTo(projectXml) || !metadata.writeTo(metadataXml))
            return { false, "Can't write the project XML" };
        zip.addFile(metadataXml, 9, "metadata.xml");
        zip.addFile(projectXml, 9, "project.xml");

        const auto temp = file.getSiblingFile(file.getFileName() + ".part");
        {
            juce::FileOutputStream out(temp);
            if (!out.openedOk() || !out.setPosition(0) || !out.truncate().wasOk() || !zip.writeToStream(out, nullptr))
            {
                temp.deleteFile();
                return { false, "Can't write " + file.getFullPathName() };
            }
        }
        if (!temp.moveFileTo(file))
            return { false, "Can't write " + file.getFullPathName() };

        result.ok = true;
        result.output = file;
        result.message = "Exported " + juce::String((int) snap.tracks.size()) + " tracks, " + juce::String(result.files)
                       + " clips to " + file.getFileName();
        return result;
    }
}
