#include "Project.h"

namespace
{
    juce::var mixerToVar(const MixerChannel& mixer)
    {
        auto* obj = new juce::DynamicObject();
        obj->setProperty("gainDb", mixer.getGainDb());
        obj->setProperty("lowGainDb", mixer.getLowGainDb());
        obj->setProperty("midGainDb", mixer.getMidGainDb());
        obj->setProperty("highGainDb", mixer.getHighGainDb());
        obj->setProperty("compressionAmount", mixer.getCompressionAmount());
        obj->setProperty("legacyFader", mixer.isLegacy());
        obj->setProperty("attackMs", mixer.getAttack());
        obj->setProperty("space", mixer.spaceOverride());
        obj->setProperty("compBypass", mixer.compBypassed());
        obj->setProperty("verbBypass", mixer.verbBypassed());
        obj->setProperty("pan", mixer.getPan());
        obj->setProperty("reverbMix", mixer.getReverbMix());
        if (mixer.isLowCutOn())
            obj->setProperty("lowCut", true);
        return juce::var(obj);
    }

    void applyMixerFromVar(MixerChannel& mixer, const juce::var& v)
    {
        mixer.setGainDb((float) (double) v.getProperty("gainDb", 0.0));
        mixer.setLowGainDb((float) (double) v.getProperty("lowGainDb", 0.0));
        mixer.setMidGainDb((float) (double) v.getProperty("midGainDb", 0.0));
        mixer.setHighGainDb((float) (double) v.getProperty("highGainDb", 0.0));
        mixer.setCompressionAmount((float) (double) v.getProperty("compressionAmount", 0.0));
        mixer.setLegacy((bool) v.getProperty("legacyFader", true));
        mixer.setAttack((float) (double) v.getProperty("attackMs", 10.0));
        mixer.setSpace((float) (double) v.getProperty("space", -1.0));
        mixer.bypassComp((bool) v.getProperty("compBypass", false));
        mixer.bypassVerb((bool) v.getProperty("verbBypass", false));
        mixer.setPan((float) (double) v.getProperty("pan", 0.0));
        mixer.setReverbMix((float) (double) v.getProperty("reverbMix", 0.0));
        mixer.setLowCut((bool) v.getProperty("lowCut", false));
    }

    // relativeToFolder == nullptr means "store/expect absolute paths" (in-memory undo snapshots);
    // otherwise audio paths are stored relative to *relativeToFolder and resolved back against it.
    juce::var buildStateVar(AudioEngine& engine, int trackCounter, const juce::String& projectName,
                             const juce::File* relativeToFolder)
    {
        auto* root = new juce::DynamicObject();
        root->setProperty("version", 2);
        root->setProperty("trackCounter", trackCounter);
        root->setProperty("projectName", projectName);

        const auto& mt = engine.getMusicalTime();
        auto* musicalTimeObj = new juce::DynamicObject();
        musicalTimeObj->setProperty("tempoBpm", mt.tempoBpm);
        musicalTimeObj->setProperty("beatsPerMeasure", mt.beatsPerMeasure);
        musicalTimeObj->setProperty("beatUnit", mt.beatUnit);
        musicalTimeObj->setProperty("ticksPerBeat", mt.ticksPerBeat);
        musicalTimeObj->setProperty("songLengthMeasures", mt.songLengthMeasures);
        root->setProperty("musicalTime", juce::var(musicalTimeObj));

        root->setProperty("globalReverbRoomSize", engine.getGlobalReverbRoomSize());
        root->setProperty("globalReverbDamping", engine.getGlobalReverbDamping());

        // Audio files actually used by some clip, in first-use order. Clips store an index into
        // this list (not the session's pool index), so the saved file lists only what it needs.
        auto& pool = engine.getPool();
        juce::Array<int> usedSources;
        juce::Array<juce::var> sourceArray;
        auto sourceIndex = [&](int poolIndex)
        {
            const int existing = usedSources.indexOf(poolIndex);
            if (existing >= 0)
                return existing;
            const auto file = pool.getFile(poolIndex);
            usedSources.add(poolIndex);
            sourceArray.add(relativeToFolder != nullptr ? file.getRelativePathFrom(*relativeToFolder) : file.getFullPathName());
            return usedSources.size() - 1;
        };

        juce::Array<juce::var> trackArray;
        for (int i = 0; i < engine.getNumTracks(); ++i)
        {
            auto* track = engine.getTrack(i);

            juce::Array<juce::var> clipArray;
            for (int c = 0; c < track->getNumClips(); ++c)
            {
                const auto& clip = track->getClip(c);
                auto* clipObj = new juce::DynamicObject();
                if (clip.source < 0)
                    continue;
                clipObj->setProperty("source", sourceIndex(clip.source));
                clipObj->setProperty("startTime", clip.startTime);
                clipObj->setProperty("sourceOffset", clip.sourceOffset);
                clipObj->setProperty("length", clip.length);
                if (clip.fadeInSeconds > 0) clipObj->setProperty("fadeIn", clip.fadeInSeconds);
                if (clip.fadeOutSeconds > 0) clipObj->setProperty("fadeOut", clip.fadeOutSeconds);
                if (std::abs(clip.gainDb) > 0.001f)
                    clipObj->setProperty("gainDb", clip.gainDb);
                if (clip.getNumTakes() > 1)
                {
                    juce::Array<juce::var> takes;
                    for (auto offset : clip.takeOffsets)
                        takes.add(offset);
                    clipObj->setProperty("takes", takes);
                    clipObj->setProperty("activeTake", clip.activeTake);
                }
                clipArray.add(juce::var(clipObj));
            }

            auto* t = new juce::DynamicObject();
            t->setProperty("name", track->getName());
            t->setProperty("clips", clipArray);
            t->setProperty("mixer", mixerToVar(track->getMixer()));
            t->setProperty("armed", track->isArmed());
            t->setProperty("muted", track->isMuted());
            if (track->isSoloed())
                t->setProperty("soloed", true);
            if (track->isStereoInput())
                t->setProperty("stereoInput", true);
            t->setProperty("inputChannel", track->getInputChannel());

            trackArray.add(juce::var(t));
        }

        root->setProperty("sources", sourceArray);
        root->setProperty("tracks", trackArray);
        root->setProperty("master", mixerToVar(engine.getMasterChannel()));

        return juce::var(root);
    }

    void applyStateVar(AudioEngine& engine, int& trackCounter, juce::String& projectName, const juce::var& state,
                        const juce::File* relativeToFolder)
    {
        engine.clearAllTracks();

        trackCounter = (int) state.getProperty("trackCounter", 0);
        projectName = state.getProperty("projectName", "Untitled").toString();

        auto musicalTimeVar = state.getProperty("musicalTime", {});
        auto& mt = engine.getMusicalTime();
        mt.tempoBpm = (double) musicalTimeVar.getProperty("tempoBpm", 120.0);
        mt.beatsPerMeasure = (int) musicalTimeVar.getProperty("beatsPerMeasure", 4);
        mt.beatUnit = (int) musicalTimeVar.getProperty("beatUnit", 4);
        mt.ticksPerBeat = (int) musicalTimeVar.getProperty("ticksPerBeat", 4);
        mt.songLengthMeasures = (int) musicalTimeVar.getProperty("songLengthMeasures", 80);

        // Set before the track-creation loop below, since addTrack() applies the *current*
        // global reverb settings to each newly-created track's mixer.
        engine.setGlobalReverbRoomSize((float) (double) state.getProperty("globalReverbRoomSize", 0.5));
        engine.setGlobalReverbDamping((float) (double) state.getProperty("globalReverbDamping", 0.4));

        auto& pool = engine.getPool();
        auto resolve = [relativeToFolder](const juce::String& storedPath)
        {
            return (relativeToFolder == nullptr || juce::File::isAbsolutePath(storedPath)) ? juce::File(storedPath)
                                                                                         : relativeToFolder->getChildFile(storedPath);
        };

        // v2: one shared source list; clips refer to it by index. (Re-adding a file the pool
        // already has is just a lookup, so undo/redo restores are cheap.)
        juce::Array<int> sourceMap;
        if (auto* sources = state.getProperty("sources", {}).getArray())
            for (auto& s : *sources)
                sourceMap.add(pool.add(resolve(s.toString())));

        if (auto* tracksArray = state.getProperty("tracks", {}).getArray())
        {
            for (auto& t : *tracksArray)
            {
                auto name = t.getProperty("name", "Track").toString();
                auto& track = engine.addTrack(name);

                // v1: one audio file per track, every clip reading from it.
                int legacySource = -1;
                auto storedPath = t.getProperty("file", "").toString();
                if (storedPath.isNotEmpty())
                    legacySource = pool.add(resolve(storedPath));

                if (auto* clipArray = t.getProperty("clips", {}).getArray())
                {
                    for (auto& c : *clipArray)
                    {
                        Clip clip;
                        const auto sourceVar = c.getProperty("source", {});
                        clip.source = sourceVar.isVoid() ? legacySource : sourceMap[(int) sourceVar];
                        if (clip.source < 0)
                            continue; // missing audio file
                        clip.fadeInSeconds = juce::jlimit(0.0, 30.0, (double) c.getProperty("fadeIn", 0.0));
                        clip.fadeOutSeconds = juce::jlimit(0.0, 30.0, (double) c.getProperty("fadeOut", 0.0));
                        clip.gainDb = (float) (double) c.getProperty("gainDb", 0.0);
                        clip.startTime = (double) c.getProperty("startTime", 0.0);
                        clip.sourceOffset = (double) c.getProperty("sourceOffset", 0.0);
                        clip.length = (double) c.getProperty("length", -1.0);
                        if (auto* takes = c.getProperty("takes", {}).getArray(); takes != nullptr && takes->size() > 1)
                        {
                            for (auto& offset : *takes)
                                clip.takeOffsets.add((double) offset);
                            clip.setActiveTake(juce::jlimit(0, takes->size() - 1, (int) c.getProperty("activeTake", 0)));
                        }
                        track.placeClip(std::move(clip));
                    }
                }

                track.setArmed(t.getProperty("armed", false));
                track.setMuted(t.getProperty("muted", false));
                track.setSoloed(t.getProperty("soloed", false));
                track.setStereoInput(t.getProperty("stereoInput", false));
                track.setInputChannel((int) t.getProperty("inputChannel", 0));

                applyMixerFromVar(track.getMixer(), t.getProperty("mixer", {}));
            }
        }

        applyMixerFromVar(engine.getMasterChannel(), state.getProperty("master", {}));
    }
}

bool Project::save(AudioEngine& engine, int trackCounter, const juce::String& projectName, const juce::File& file)
{
    auto folder = file.getParentDirectory();
    auto state = buildStateVar(engine, trackCounter, projectName, &folder);
    return file.replaceWithText(juce::JSON::toString(state));
}

bool Project::load(AudioEngine& engine, int& trackCounter, juce::String& projectName, const juce::File& file)
{
    auto parsed = juce::JSON::parse(file);
    if (!parsed.isObject())
        return false;

    auto folder = file.getParentDirectory();
    applyStateVar(engine, trackCounter, projectName, parsed, &folder);
    return true;
}

juce::var Project::captureState(AudioEngine& engine, int trackCounter, const juce::String& projectName)
{
    return buildStateVar(engine, trackCounter, projectName, nullptr);
}

void Project::restoreState(AudioEngine& engine, int& trackCounter, juce::String& projectName, const juce::var& state)
{
    if (state.isObject())
        applyStateVar(engine, trackCounter, projectName, state, nullptr);
}
