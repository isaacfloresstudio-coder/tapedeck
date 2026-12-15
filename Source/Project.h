#pragma once

#include "AudioEngine.h"

/**
 * Project persistence: a JSON description of tracks (name, clips, mixer
 * settings, arm/mute/input) plus tempo/time signature and the master mixer.
 * Audio stays as WAV files on disk, written once and never rewritten: a
 * "sources" list holds their paths and each clip refers to one by index
 * (version 2). Version 1 files (one "file" per track) still load.
 *
 * Two flavours of the same underlying state:
 *  - save()/load() write/read a *.dawproj file, with audio paths stored
 *    relative to the file's folder when possible (so a project + its
 *    recordings folder can be moved together).
 *  - captureState()/restoreState() round-trip the same state as an
 *    in-memory juce::var (absolute audio paths, no file involved) -
 *    used for undo/redo snapshots.
 */
namespace Project
{
    bool save(AudioEngine& engine, int trackCounter, const juce::String& projectName, const juce::File& file);

    // On success, replaces every track in the engine with the ones from the file and writes the
    // restored track-name counter and project name back out. Leaves the engine untouched on failure.
    bool load(AudioEngine& engine, int& trackCounter, juce::String& projectName, const juce::File& file);

    juce::var captureState(AudioEngine& engine, int trackCounter, const juce::String& projectName);
    void restoreState(AudioEngine& engine, int& trackCounter, juce::String& projectName, const juce::var& state);
}
