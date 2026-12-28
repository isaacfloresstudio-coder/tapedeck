# TapeDeck recording and mix pass

Local work on feature/recording-mix from 2a8055c. Test on copies before editing older songs. There is no release or upload.

## Recording and edits

- Space, Play/Pause, Stop or Esc during capture use the stop path. A stop during count-in should leave no clip. Take mode retains the existing take-length rules. The live display uses a rolling 15 minutes of 10 ms peaks. The WAV duration is independent of that display buffer.
- Select a clip and drag its gold line up or down. Alt-drag works anywhere in the body. Hold Shift while dragging for 0.1 dB per pixel. Double-click the line for unity. Use a ruler selection first to affect only the overlap with that clip. A click on the ruler clears a previous range. Each gain gesture uses one undo snapshot. The 10 ms edge guard prevents tiny slivers.
- For syllables, right-click a clip and enable Free editing. On touch, long-press the clip. Drag the ruler across the phrase and select the clip. The Clip gain submenu also offers Isolate ruler selection. S still splits every track at the playhead. Split here affects one track.
- Clip gain spans -60 to +24 dB. Normalize targets a -1 dBFS source peak within those limits, before fades and channel processing. A take stack shares clip gain. Choose the desired take first. Fades are separate at each end, up to two seconds. Keep the default short safety crossfades.
- Track volume spans -60 to +18 dB. Master stays at +6 dB maximum. Adjusted waveform peaks estimate clip gain, fades and track level. Red tips indicate potential overs, not measured output clipping. Raw waveforms and Free editing are session preferences.

## FX and mixdowns

- Open FX from a track or mixer strip. COMP sets compression strength and makeup. ATTACK ranges from 1 to 100 ms. Try 25 ms on guitar or 10 ms on vocals. GR shows reduction before makeup. New mixes use adaptive release. Pre FX retains the legacy 120 ms release and original fader and pan positions.
- MIX sets wet/dry balance. SPACE overrides the global room and adjusts damping. Reset FX restores room inheritance and resets EQ, low cut, compression and reverb. The two bypass controls preserve knob settings.
- New channels use post-FX volume. Projects without the routing flag open with pre-FX gain. Older app versions can drop new fields on save. Keep a backup.
- The WAV dialog defaults to 24-bit and exact length. Choose 16-bit when needed. Add 2, 5 or 10 seconds of silence through the effects for tails. Later clips must stay out of the tail. The renderer copies room, damping, per-channel settings and routing. DAW interchange stems stay dry.

## Verification handoff

Build locally with build.bat nopause. Run the resulting TapeDeck.exe with --ui-mix-selftest=<new absolute disposable directory>. The test enters before device startup and skips user settings. It creates a test WAV, an FX screenshot and renders of both bit depths. Expect MIX_SELFTEST PASS and exit 0. Check fx.png for label overlap.

Then check a disposable take stack, undo/redo of a gain edit, switching between projects, legacy session playback, low-buffer playback, real hardware input and touch layouts. Compare a non-default reverb setting by ear against its WAV. No physical device or listening checks are claimed here.

Track freezing, clip reversal, full breakpoint automation and a spectrum analyzer are follow-up ideas outside this recording and mix pass.

## Verification on 28 December 2026

Tested source a9ea850. Windows Release and Debug passed --ui-mix-selftest without hardware. Debug and Release 24-bit renders matched sample for sample on this fixture. Tested 16-bit output differed by at most one 16-bit step. Offscreen FX and levels screenshots are in C:/workspace/td-test28. The four rows use the same signal at -12, 0, +6 and +18 dB.

Both interchange suites initially found a one-frame difference at sample 220720 on a 44.1 kHz guitar crossfade. Using absolute frame boundaries in ClipRender fixed it. Ableton Live, stems and DAWproject passed at 44.1 kHz with original tolerances. The Debug stems and DAWproject run also passed at 48 kHz. No external DAW or schema validator was used.

The parallel batch build stalled in this environment. Use CMake with the TapeDeck target, /m:1 /nr:false and _CL_=/MP2 /Z7 for the local fallback. Release EXE SHA-256 86be5deba747e988622d59663eab4a75bcd3efd4eaa668c37efd3b3e7c804b21.

Android offline Gradle packaging and lintVitalRelease_Release passed separately. Lint required a temporary build directory because Java reported no write access to the usual report path. Verified APK v2 signature, previous signer match, app identity, launch activity, arm64-v8a and x86_64. This is a debug-key-signed local release variant. APK SHA-256 70c5d796c415d009484bb7d97a71dc551e1fa28a745ae4a0ef90af76abbf624e.

Still open: hardware recording, touch testing, real listening, and the Samsung launch check. Windows listed the Samsung ADB interface but denied the sandbox USB access. C:/workspace/td-test28/Install-TapeDeck.ps1 is a host-side install and launch check. It checks the hash and requires one authorized Samsung device. Close TapeDeck on the phone first. Nothing uploaded.
