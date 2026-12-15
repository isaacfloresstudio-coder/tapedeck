# TapeDeck → Logic Pro / Pro Tools export: research report (Dec 2026)

**Outcome:**
- **Built:** stems (Logic, Pro Tools, any DAW) and DAWproject (Bitwig, Studio One, Cubase), both in `Source/DawExport.h`.
- **Deferred:** AAF, until a Pro Tools Studio/Ultimate user can test it.
- **Skipped:** FCPXML.

Legend: **[V]** = verified from the cited page; **[R]** = user or third-party reports only; **[U]** = unverified or inferred.

## 1. Logic Pro import options

| Route | Status |
|---|---|
| **AAF** | **[V]** File > Import > AAF, or File > Open on the .aaf file. Apple says AAF can be used "to import multiple audio tracks, inclusive of references to tracks, time positions, and volume automation." https://support.apple.com/en-us/guide/logicpro/aaf-files-lgcp6f2262ba/mac |
| **Final Cut Pro XML** | **[V]** File > Import > Final Cut Pro XML. If sample rates are mixed, Logic offers to convert the project rate or keep it. https://support.apple.com/guide/logicpro/final-cut-pro-xml-files-lgcp9b2d2456/mac — **[U]** Apple doesn't say which FCPXML versions Logic accepts, or whether an audio-only, hand-written FCPXML (no video format) imports cleanly. The DTD and spec are here: https://developer.apple.com/documentation/professional-video-applications/fcpxml-reference |
| **DAWproject** | **[R]** Not supported as of mid-2026, and Apple has announced nothing. https://doseedo.com/guides/dawproject-logic-ableton ; there's a user feature request (June 2025): https://www.logicprohelp.com/forums/topic/160570-dawproject-file-format |
| **BWF stems** | **[V]** Edit > Move > To Recorded Position works on "imported Broadcast Wave files"; timestamped files show a clock icon. https://support.apple.com/guide/logicpro/move-regions-lgcpf7c0d489/mac |

**What a Logic AAF import carries:**
- Region positions, track assignment and volume automation are documented (above).
- **Tempo is not carried.** [R] Logic's own AAF exports have no tempo; the workaround is a separate MIDI file for the tempo map: https://www.logicprohelp.com/forums/topic/124568-exporting-aaf-missing-tempo-changes/ ; https://www.talkbass.com/threads/importing-aaf-files-into-logic-kill-me-now.1647008/
- Pan, mute and clip names are **[U]**. Apple doesn't document them.

**Pitfalls [R]:**
- Logic's AAF import has a long record of being flaky. "Logic has never been able to properly import OMF or AAF files": https://www.logicprohelp.com/forums/topic/152785-logic-pro-x-importing-omf-aaf-files/
- Timing offsets with Premiere AAFs: https://reddit.com/r/Logic_Studio/comments/1chsph4/aaf_audio_not_syncing_properly_into_logic
- Crashes when the AAF has embedded video: https://reddit.com/r/Logic_Studio/comments/gq0l14/logic_crashes_when_importing_aaf_file
- I found no Apple documentation on which AAF flavour Logic needs (embedded vs external media). Some users recommend embedded media for Logic: https://reddit.com/r/AudioPost/comments/16y3x5b/issue_exporting_aaf_from_premiere_pro_to_logic

## 2. Pro Tools import options

**Which editions can import AAF/OMF:**
- **Studio and Ultimate can. Artist and Intro cannot** [R, consistent across sources]:
  - Tier table "AAF / OMF import: Artist No, Studio Yes, Ultimate Yes": https://www.forte-ai.com/blog/pro-tools-artist-vs-studio-vs-ultimate
  - Artist 2022.10 can't import: https://www.reddit.com/r/protools/comments/ziimpe/cannot_import_omf_or_aaf_into_pro_tools_artist/
  - Artist 2023.6 gets "this version of protools does not support this file type": https://reddit.com/r/protools/comments/1b8elkj/issue_with_importing_descript_aaf_into_protools
  - Avid forum, Dec 2024, "PT Intro AND Artist can't import .aaf": https://duc.avid.com/showthread.php?t=430285
- Avid's official comparison page is https://www.avid.com/pro-tools/comparison. It returned 403 to my fetcher, so I couldn't confirm the row myself.
- **This is the biggest limitation:** most home musicians on Artist or Intro cannot use AAF at all.

**How to import:**
- [V] File > Import > Session Data, or open the AAF directly. The Pro Tools Reference Guide 2024.6 has the sections "Importing AAF and OMF Sequences" and "…as a Pro Tools Session": https://resources.avid.com/SupportFiles/PT/Pro_Tools_Reference_Guide_2024.6.pdf
- There are separate import options for **clip gain** and **volume automation** (since PT10): https://www.soundonsound.com/techniques/transfer-windows ; https://resources.avid.com/supportfiles/attach/AudioVideo_Editing_Workflows.pdf
- Pan automation travels in AAF/OMF [R]: https://www.production-expert.com/production-expert-1/importing-video-and-omf-aaf-files-into-pro-tools

**What is not carried:**
- **Tempo, markers and the tempo map** [R]: https://facebook.com/groups/protools/posts/10163396135224347 ; https://www.soundbetter.com/kb/protools-logic-session-exchange (sample rate, bit depth and frame rate "aren't inherently imported").

**Pitfalls:**
- **Interleaved stereo files.** "Pro Tools does not support import of AAF/OMF references to multi-channel audio files." Write **split-mono** (.L/.R) WAVs for referenced media, or embed: https://apriltucker.com/pro-tools-does-not-support-import-of-aaf-omf-references-to-multi-channel-audio-files/ ; https://www.forte-ai.com/blog/why-your-aaf-wont-import-into-pro-tools
- **Composition mob.** Pro Tools needs "one and only one composition" that links everything; a missing CompositionMob was the fix in pyaaf2 issue #37, and "PT is very finicky about the AAF it gets": https://github.com/markreidvfx/pyaaf2/issues/37
- **Usage_TopLevel** [U]. I couldn't confirm it's required, but setting `UsageCode = Usage_TopLevel` on that single composition is the safe choice.
- **otio-aaf-adapter output.** It has an open bug, "Pro Tools cannot open the aaf exported by converter" (2025–26): https://github.com/OpenTimelineIO/otio-aaf-adapter/issues/55
- **Sample rate.** Pro Tools handles one sample rate per session: https://duc.avid.com/home/forum/pro-tools-post-production/post-surround-video/194243-weird-aaf-import-problem
- **Media handling.** Choose "Copy from source media" in the import dialog: https://cloud.wikis.utexas.edu/wiki/spaces/comm/pages/33425508/Pro+Tools+-+Export+.omf+and+AVID+-+Importing+ProTools+OMF+files
- **Edit rate** [U]. Using the audio sample rate (48000/1) as the slot edit rate is what audio-only writers do; this is untested in Pro Tools.

**DAWproject in Pro Tools:** not supported, with nothing announced as of mid-2026 [R]: https://doseedo.com/guides/dawproject-logic-ableton ; https://www.production-expert.com/production-expert-1/steinberg-joins-dawproject-support-can-avid-ignore-it

**BWF stems in Pro Tools:**
- [R] Import the files, then in Spot mode choose "Original Time Stamp" for each clip: https://gearspace.com/threads/how-to-import-audio-in-pro-tools-to-original-time-stamp.755712
- Pro Tools sessions may start at 01:00:00:00, so a timestamp of 0 can land in the wrong place: https://rockscience.net/collaborating-with-multiple-daws
- Importing at **Session Start** needs no timestamp at all if every stem starts at bar 1.

## 3. Open-source converters and libraries

| Project | Licence | Notes for TapeDeck |
|---|---|---|
| **DawVert** (SatyrDiamond) | **GPL-3.0** https://github.com/SatyrDiamond/DawVert | Python; reference only. Outputs: Ableton 11, Amped, **dawproject**, FL, LMMS, MIDI, MusE, Online Sequencer, **Reaper**, Soundation, Waveform Edit. **No Logic, Pro Tools or AAF output** https://github.com/DawVert/DawVert/blob/main/docs/output_plugins.md |
| **dawproject** (Bitwig) | **MIT** https://github.com/bitwig/dawproject | It's a ZIP of XML (project.xml + metadata.xml) plus audio. Opens in Bitwig 5.0.9+, Studio One 6.5+ (**Professional/Studio One+ only**, https://support.presonus.com/hc/en-us/articles/19743606863629-Introducing-DAW-Project), Cubase 14, Cubasis 3.7.1 and VST Live 2.2 https://www.bitwig.com/support/technical_support/dawproject-file-format-faqs-62/ ; https://www.bitwig.com/stories/cubase-14-now-supports-dawproject-341/ |
| **OpenTimelineIO** + **otio-aaf-adapter** | **Apache-2.0** https://github.com/OpenTimelineIO/otio-aaf-adapter | Python; the adapter is built on pyaaf2. Has the Pro Tools bug #55 above |
| **pyaaf2** | **MIT** https://github.com/markreidvfx/pyaaf2 | Pure Python, with low-level read/write of Compound File Binary (CFB) and `link_external_wav` (https://pyaaf.readthedocs.io/en/latest/api/aaf2.content.html). **Yes, it can be ported to C++**: MIT allows translation with a notice. The work is CFB plus AAF's object/property serialisation (meta-dictionary, strong-ref sets). Roughly 1.5–3k LOC [U] |
| **AAF SDK** (AMWA, C++) | AAF SDK Public Source License v2 https://aaf.sourceforge.net/docs/AAFSDKPSL.html | §2.1.2 allows combining it into a "Larger Work", which is fine for closed source. §3.1: **you must deliver your *modifications* to the Standards Body within 60 days**. Using it unmodified is OK [V for the text, U legal reading]. It's very heavy: COM-style, a large build, and its own CFB implementation |
| **LibAAF** (agfline) | **GPL-2.0**, **read-only** https://github.com/agfline/LibAAF | Reference only (Ardour uses it to import) |
| **Aspose.Email FOSS for C++** | **MIT** CFB reader/writer https://products.aspose.org/email/cpp | Could supply the CFB layer [U: maturity untested] |
| **AATranslator** | Commercial | Reference only |
| **Reaper .rpp** | Plain-text chunk format, documented by the community https://github.com/ReaTeam/Doc/blob/master/State%20Chunk%20Definitions | Easy to write directly |
| **Cubase / Studio One** | Proprietary native formats | Reach them through DAWproject |

## 4. Recommendation

| Option | Effort | Risk | Reaches |
|---|---|---|---|
| **(d) Stems: one WAV per track, all starting at bar 1, same length, BWF `bext` TimeReference = 0, plus a README with BPM and time signature** | **Low** (≈1 day; reuses `ClipRender`) | **Very low** | Every DAW, including Pro Tools Artist/Intro and Logic |
| **(c) DAWproject** (MIT spec; XML + ZIP, very similar to the existing .als writer) | Low–medium (2–4 days) | Low; Bitwig provides test files and an XSD | Bitwig, Studio One Pro, Cubase 14 |
| (+) Reaper .rpp | Low (1–2 days) | Low (Reaper has a free trial, so it's testable) | Reaper |
| **(a) AAF with external split-mono WAVs, written by an in-app C++ port of pyaaf2's CFB/AAF writer** | **High** (2–4 weeks) | **Medium–high**: there's no Pro Tools Studio or Logic to test with, PT is "finicky", Logic's import is buggy, and Artist/Intro can't import it | Pro Tools Studio/Ultimate, Logic (partly), Nuendo, Resolve |
| (b) FCPXML for Logic | Medium (plain XML, but an unfamiliar timeline model) | **Medium–high**: audio-only FCPXML import into Logic is undocumented and untestable here | Logic only |

**Recommended path:**
1. **"Export for Logic / Pro Tools / any DAW" = stems (d).**
   - Render each track with `ClipRender` from time 0 to the project end.
   - Write a mono or stereo 24-bit (or 32-bit float) WAV at the project rate.
   - Include a `bext` chunk with TimeReference 0, which costs nothing.
   - Bake in clip edits, clip gain and fades. **Leave fader and pan unapplied**, but write them into a `TapeDeck_mix.txt`.
   - Name the files `NN_TrackName.wav`.
   - The user then:
     - **Logic:** creates a project, sets tempo and time signature, drags all the files onto the timeline at bar 1 (or uses File > Import > Audio), sets volume/pan/mute from the txt, and uses Edit > Move > To Recorded Position if a file lands somewhere else.
     - **Pro Tools:** creates a session at the same sample rate, sets tempo and meter, imports the audio as new tracks with Location = Session Start, and sets the mix by hand.
2. **Add DAWproject (c)** as a second "Export for Bitwig / Studio One / Cubase" option. It carries tempo, time signature, volume, pan, mute and clip positions natively.
3. **Defer AAF (a).**
   - Only build it if users with Pro Tools Studio/Ultimate ask for it, and only with a tester who has PT.
   - If you build it:
     - write exactly one CompositionMob with UsageCode Usage_TopLevel;
     - use one TimelineMobSlot per channel, with split-mono external WAVs (MasterMob → SourceMob → WAVEDescriptor/NetworkLocator);
     - set the edit rate to the sample rate;
     - store fader level as a constant volume, with pan as optional [U].
   - Tempo still won't transfer.
4. **Skip FCPXML**: it reaches Logic only and can't be tested here.

**What the user must always do by hand:** set tempo and time signature (no AAF or stem route carries them [R]), match the sample rate, and, for stems, recreate fader, pan and mute.

**Not verified here:** Logic's AAF handling of pan, mute and clip names; which FCPXML versions Logic accepts; whether Usage_TopLevel is strictly required; Avid's official AAF row on the comparison page (403); Cubase edition limits for DAWproject.
