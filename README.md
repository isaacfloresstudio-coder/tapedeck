# TapeDeck

Standalone, native audio recorder. No MIDI, no VST/AU/plugin hosting — all
EQ/compressor/reverb/mixing DSP is built in. Built for fast, low-friction
multitrack recording rather than full arrangement/production work.

## Stack

- C++20, JUCE 8.0.6 (fetched via CMake `FetchContent`)
- CMake build system

## Features

- **Multi-track recording**: 4 tracks by default (add/remove more), each with
  independent arm/mute/solo, input selection (IN 1, IN 2, or IN 1+2 for
  stereo), and a live waveform. Recording only captures the armed track's own
  selected input, never the audio being played out. Captures are 24-bit WAV.
- **Metronome**: woodblock-style click (volume in Settings) with an optional 1- or 2-bar count-in before
  recording actually starts (the click plays through the count-in regardless
  of the manual Click toggle). Tap tempo — tap a button in time and it derives
  the BPM from the average interval between recent taps.
- **Musical time**: tempo (BPM), time signature (single editable `4/4`-style
  field), and song length (measures) drive a Measure.Beat.Tick position
  readout centered above the timeline. Playhead, clip moves/trims, and Left/
  Right arrow-key nudges all snap to the beat grid.
- **Timeline**: drag to move/trim clips, click-drag across the ruler to
  select a time range. Right-click a track row for Copy / Paste / Loop Fill
  (to any track) plus a Measure/Beat paste-snap toggle. Placing a clip over
  existing audio trims/splits/removes what's underneath, so overlaps always
  resolve predictably.
- **Split** (`S`): cuts every clip under the playhead, on the nearest beat. Right-click a
  clip for **Split here** (grid-snapped), **Clip gain** (+/-3 dB steps, shown on the clip)
  and its takes. Split a take-mode clip and each half switches takes on its own - simple
  comping.
- **Clip edges crossfade**: every clip start/end gets a 10 ms crossfade into the real audio
  just outside it (recording handles, or the neighbouring part of the file), so cuts never
  click and the two halves of a split play back bit-identical to the unsplit clip.
- **Mixer**: per-track and master channel strips — gain fader (hardware-style
  cap, not a default slider), 3-band EQ (80 Hz low shelf / 1 kHz mid peak /
  12 kHz high shelf), a LOW CUT switch (100 Hz high-pass, in the FX popover), a
  single-knob compressor (threshold + ratio + automatic makeup gain, so more
  compression never means quieter), pan (L16..C..R16), and a reverb send. The
  master has an always-on safety limiter (-0.3 dBFS ceiling, transparent below
  it), so playback and exports never clip. Global reverb character (room size/damping)
  is set once in Settings (ADVANCED) and shared by every channel; each channel keeps its
  own wet/dry mix. All parameter changes are ramped (block-rate
  `SmoothedValue`, or `dsp::Gain`'s own ramp for the fader) so knob turns
  don't click, and the EQ coefficient recomputation is allocation-free on the
  audio thread.
- **Project save/load**: JSON project files (`*.dawproj`, format v2; v1 files
  still load) storing clips, mixer settings, arm/mute/solo/input state, and the
  master channel. See *How audio is stored* below.
- **Autosave + recovery**: every 30 s (when anything changed, mixer moves
  included) and on quitting with unsaved changes, the session is autosaved to
  `%APPDATA%\TapeDeck\Autosave`; the next launch offers Recover / Discard.
- **Settings are remembered**: audio device, recording offset, click volume,
  click on/off, count-in, take mode and its bar counts.
- **Export**: offline WAV mixdown of a Start/End measure range, sample-
  accurate (live playback is accurate to one audio block, a few ms — export
  is not real-time constrained so it doesn't have that limit). Runs on a
  background thread so the UI doesn't block.
- **Undo/redo**: full-project JSON snapshots pushed before discrete edits
  (add/delete track, clip move/trim/paste/loop-fill, starting a recording).
  Continuous mixer knob drags are deliberately not covered.
- **Metering**: lock-free peak meters on every track header and mixer strip
  (post-fader), plus master L/R in the deck. Armed tracks meter their input
  even while stopped, so you can set levels before recording.
- **Take mode** (`T`, or TAKES in the bar above the status bar): set REC BARS and
  REST (e.g. 2 and 1), arm a track and press `R`. TapeDeck snaps to the nearest bar,
  counts in, then loops - record 2 bars, rest 1 (the rest bar is the lead-in to the next
  pass, click still going) - until you press Stop. Every pass becomes a take of the same
  clip; the last complete one is active. Switch takes with the `< 2/5 >` badge on the
  clip; right-click for the take list, delete a take, or keep only one. A pass cut short
  by Stop keeps what was played and is silent for the rest; stopping during a rest adds
  nothing. All takes are saved with the project.
- **Loop playback** (`L`, or LOOP): loops the range dragged on the ruler (or 4 bars from
  the playhead if nothing is selected), sample-accurately.
- **Recording keeps the rest of the track**: a new recording is placed over just the
  region it covers, instead of replacing the whole track. Every recording also keeps one
  beat of audio before its start (a *handle*), and in take mode each take has the rest
  bars before it and the next pass's lead-in after it, so trims and crossfades always
  have real audio to work with.
- **Input monitoring** (`I` / MONITOR button, off by default - use
  headphones): armed tracks' live input is heard through the track's channel
  and the master, playing or stopped.
- **Latency compensation**: every finished take is shifted earlier by the
  device's reported input + output latency plus a manual trim (Settings ->
  Recording offset), so overdubs land on the beat. Only the clip's source
  offset changes; the WAV on disk keeps every sample.
- **Look**: 8-bit, matching PocketLog (same palette tokens, Press Start 2P
  display font, square ink-outlined widgets with hard bevels) - see
  `docs/mockup/` for the approved design. The UI scale is snapped to a whole
  number so pixel art stays crisp on fractional Windows scaling.
- **Layout**: deck (transport, tape-counter LCD, tempo/time/length, click,
  count-in, monitor, master meter) / track headers (arm, mute, input, pan,
  volume, meter, FX popover) + timeline / mixer drawer (`Tab`) / status bar
  with key prompts. Export lives under File -> Export Mixdown (or the
  drawer-bar button).

## Marker and transport keys
The **marker** (dark-gold flag on the ruler) is where playback starts. It stays put while you play.
- **Space** plays from the marker; Space again (or **Esc**) stops and jumps back to the marker, so you can replay the same spot over and over.
- **Enter** (or Home, or the |< button) puts the marker back on bar 1.
- **Left / Right** move the marker one beat; **Ctrl+Left / Ctrl+Right** one bar. Clicking the ruler or an empty lane puts it there too. While playing, any of these jumps playback to the new spot.
- Clicking a button or fader doesn't steal these keys: Enter never re-presses the last button you clicked.
- Zoomed far out, the ruler numbers every 2nd, 4th, 8th... bar (1, 3, 5... then 1, 5, 9...) so long songs stay readable, and you can zoom out until a 10-minute song fits on screen.

## Library (start screen)

TapeDeck opens on a bookshelf of your releases. A thin book is a **single** (1 song), a medium one an **EP** (2-6 songs), a thick one an **LP** (7-20 songs), each in a track colour with its title on the spine.

- **New book: click the dashed + after the last book** (or Ctrl+N / File > New Book) - one-screen quick setup: KIND (SINGLE / EP / LP, remembers your last pick), title, number of songs, tempo (type or TAP), meter (4/4, 3/4, 6/8, 5/4) and colour. A single opens straight in the deck. The shelf, card and footer match InkWell's shelf.
- **Tap a book** to see its songs; tap a song to open it in the deck. Long-press (right-click on desktop) a song to rename, send or remove it. The book's card has **OPEN** (gold), **EDIT**, **+ SONG** and, set apart in red, **DELETE** (deleting moves it to a backup).
- **EDIT** (or **F2**) opens **EDIT BOOK**: the title and the colour. Song folders never move when the title changes. Deleting is only on the card, the Delete key and the right-click menu, never inside EDIT BOOK.
- **Open a book fast:** **OPEN**, **Enter**, or **double-click** the book opens its first song (a single opens straight away). Keys **1-9** open that song of the selected book; **Left/Right** pick the previous/next book; **F2** edits; **Delete** deletes (asks first). Right-click (long-press) a book for the same actions plus Send.
- Songs in the library **save themselves** when you go back to the library, open another song, or the app goes to the background (phone). **File > Library** (Ctrl+L) or the phone's Back gesture returns to the shelf; **< BACK TO <song>** returns to the open song.
- Projects saved before the library existed show as the grey **OLDER** book and open as before.

On disk: `Documents/TapeDeck Library/<Book>/book.json` plus `Song 01/song.dawproj` and `Song 01/audio/` per song - the same layout on Windows and Android.

### Moving work between phone and PC

- **SEND** (top bar, next to IMPORT; in the deck: File > Send Book) packs the selected book (or, from a song's long-press menu, one song) into a single `.tdbook` file in `Documents/TapeDeck Exports`, containing the projects plus only the audio they use. On a phone it opens the share sheet (Quick Share, Drive, email...); on Windows it opens the folder. Sending the same book again replaces the old file, and TapeDeck says so ("Replaced Night Drive.tdbook (the one from 22 Dec 10:18)").
- **IMPORT** (library top bar, or File > Import Book) adds the book to the shelf. The file picker opens in **Downloads** (where Quick Share, browsers and email put files), or Documents if there's no Downloads folder; on Android it only lists book-like files.
- **Open a .tdbook directly:**
  - **Windows:** turn on Settings > LIBRARY > **Open .tdbook files with TapeDeck** once; then double-clicking a `.tdbook` imports it. It's per user (no installer, no admin rights) and off until you turn it on; turning it off removes it again.
  - **Android:** tap a `.tdbook` in Files / Downloads / Quick Share and pick TapeDeck, or share it to TapeDeck from another app.
  - Only one TapeDeck runs at a time: opening a `.tdbook` (or starting TapeDeck again) while it's open brings the running window forward and imports the book there.
- Importing a book that is **already on the shelf** asks first, then updates it: songs in the file replace the same songs, songs only on this device are kept, and the old book is backed up to `TapeDeck Library/.backups` (the last 5 backups per book are kept). If songs on this device are **newer than the file**, each one gets a **Keep mine** tick (on by default); untick a song to take the file's copy instead.

### Sync with your phone (Wi-Fi)

Keeps the library on the PC and the one on your phone the same, over your own Wi-Fi: no cloud, no account, no other app. Same protocol and words as TrainLog and InkWell (`docs/SYNC.md`).
- **Pair once.** On the PC: **SETTINGS > SYNC WITH PHONE > PAIR A PHONE** shows a 6-digit code and this PC's address (home Wi-Fi `192.168...` first). On the phone: tap **SYNC** in the library; it lists the PCs running TapeDeck on the Wi-Fi (or type the PC's address), tap yours and type the code. The first time, Windows may ask to allow TapeDeck on private networks: allow it. The code works once and stops when you close Settings.
- **First sync** asks once which library to keep: **USE THE PC'S LIBRARY ON THIS PHONE**, **USE THIS PHONE'S LIBRARY ON THE PC**, or **COMBINE BOTH** (the suggested one is marked: the PC's library for a phone with no songs yet, otherwise COMBINE BOTH). Whatever is replaced is copied to `.backups/before-first-sync <time>` first (COMBINE BOTH backs up both).
- **After that, one tap:** SYNC copies what changed, both ways, with a progress bar (megabytes for takes) and **CANCEL** (nothing is lost; the next sync finishes the rest), then says `SYNCED: 3 up, 5 down`. Errors are in plain words with **TRY AGAIN** ("Can't find your PC. Is TapeDeck open on it and on the same Wi-Fi?").
- **The PC only needs TapeDeck open** (with **Keep sync on while TapeDeck is open**, on once a phone is paired; it's a PC setting, not synced). The library footer shows `phone synced 2 min ago` on the PC and `last synced ...` on the phone. **FORGET** (Settings, either side) unpairs; nothing is deleted.
- **Never while recording or playing:** SYNC is greyed out on the phone during playback/recording, and a PC that is recording or playing answers "busy" (the phone says so and offers TRY AGAIN). Nothing changes on either side.
- **The open song on the PC** is saved before the phone looks, and reloads by itself when the phone changed it. A take of the open song that the phone replaces is let go of first and the song reopens after the sync.
- **Changed on both:** books are merged song by song. A song (or take) changed on both is kept twice: the other side's copy sits next to it as `song (conflict <PC/Phone> <date>).dawproj` (or `take1 (conflict ...).wav`), and the song gets a red **CONFLICT** tag in the library. Tap the tag (or right-click / long-press the song) and pick **KEEP MINE** or **USE <PC>'S VERSION**; the one you don't keep goes to `.backups/conflict-resolved <time>`, and the next sync takes your choice to the other side.
- Deleted files travel too (the other side keeps them in `.backups/sync-deleted <date>`). The pair files (`sync_pairs.json`, `sync_device.json`) live in `%APPDATA%\TapeDeck` on the PC (`~/Library/Application Support/TapeDeck` on a Mac) and in the app's own storage on the phone, and never sync.
- Tests: `TapeDeck.exe --ui-sync-selftest=<dir>` (the engine) and `--ui-sync-ui-selftest=<dir>` (the screens: a PC and a phone in one process on 127.0.0.1 with temp libraries and pair files; PNGs of every screen in `<dir>/shots`). Screenshots: `--ui-sync-state=<dir>` (pair files; any `--ui-*` run otherwise uses a temp folder and 127.0.0.1 only), `--ui-sync-pairing`, `--ui-sync-busy`, `--ui-sync-flash=<text>`, and in the touch preview build `--ui-sync-page=pair|code|codewrong|first|progress|result|busy|error`. `python tools/sync_ui_shots.py` renders every screen (desktop + touch preview builds) from fixtures; `python tools/sync_ui_integration_test.py` runs a real TapeDeck window as the PC against a second TapeDeck as the phone on 127.0.0.1 (open song saved first, reloaded after, busy while playing).

## Where your work is saved

The bottom of the library shows it: **SAVED IN ...**
- **PC:** `Documents\TapeDeck Library` by default. **OPEN FOLDER** shows it in Explorer; **CHANGE...** picks another folder (another drive, a synced folder...) and offers to move your releases there. Each release is one folder (`book.json`, `Song 01\song.dawproj`, `Song 01\audio\*.wav`).
- **Mac:** `~/Documents/TapeDeck Library` the same way; OPEN FOLDER shows it in Finder. Settings and the autosave are in `~/Library/Application Support/TapeDeck`.
- **Phone:** Phone storage > Documents > TapeDeck Library (visible in the Files app). Use SEND to move a release to the PC.
- Older projects from before the library (grey OLDER book, `Documents\TapeDeck Projects`): right-click / long-press one > Delete project (to the Recycle Bin).

## Tempo per song

- A new EP/LP's tempo and meter are the starting point for every song in it.
- Each song row shows a tag like `92  6/8`: **gold** = this song differs from the book, **lock** = it has recordings. Tap the tag (or long-press the song) to change just that song; BOOK DEFAULT puts it back. Inside a song, TEMPO / TIME on the deck change that song only.
- Recordings keep their speed, so once a song has audio TapeDeck asks once before changing its tempo or meter.

## Loading screen art

The loading screen matches TrainLog's and InkWell's boot splash: the TapeDeck book centred above its name plate on dark wood (`#38272a`), shown while the audio device opens. Click to close it early once ready.

| File | Size | What |
|---|---|---|
| `Resources/splash/splash_book.png` | 64x64 | the app icon (`Resources/icon.png` downsampled to its pixel grid) |
| `Resources/splash/splash_logo.png` | 150x20 | the name plate |

Both are drawn at whole-number scales, nearest-neighbour: the book at 4x and the plate at 3x on desktop (the same pixels as the Godot apps' 1280x800 `splash.png`), smaller pairs on phones and bigger ones on very large windows.

Android's own launch screen (before the app starts) is the icon on dark wood (`android/res`).

## The deck bar and switching songs

- **The cassette logo** (top left) goes back to the library, like Ctrl+L.
- **The song title** (right end of the menu bar; above the transport on a phone) is a drop-down of the book's songs, the current one ticked: pick one to switch. **Ctrl+PgUp / Ctrl+PgDn** (or File > Previous / Next Song) step through the book. The song you leave saves itself, the same as going back to the library. A single shows just its title.
- On windows narrower than 1200 px the TAPE DECK lettering steps aside so the counter never runs under TEMPO / TIME (TapeDeck's smallest window is 1100x640).
- **TAKES** (T): the REC BARS and REST steppers appear only while take mode is on.

## Settings

File > Settings (or SETTINGS in the library) opens one page in TapeDeck's own look:

| Section | What's there |
|---|---|
| **AUDIO** | the interface, driver type, inputs / outputs, sample rate and buffer. With ASIO selected, Steinberg's ASIO logo and trademark line sit right under it. |
| **RECORDING** | latency offset (if takes land early or late), count-in (OFF / 1 BAR / 2 BARS, kept for next time), input monitoring, click volume |
| **LIBRARY** | where songs are saved, OPEN FOLDER / CHANGE..., and (Windows) **Open .tdbook files with TapeDeck** |
| **UPDATES** | the opt-in "check for updates when TapeDeck starts" and CHECK NOW (desktop). Help > About links here. |
| **ADVANCED** | folded away: ticks per beat (counter display only) and the reverb's room size / damping for all tracks |

## Copy, paste, delete

- **Click a clip** (gold outline) and **Ctrl+C** copies it - with all its takes. Click a track's empty lane where it should go (moves the playhead there) and **Ctrl+V**. The playhead jumps to the end of the paste, so pressing Ctrl+V again lays copies back to back. Each copy keeps its own take arrows: pick a different take per copy.
- **Loop Fill - vary takes** (Edit menu or right-click a lane) fills to the song end and cycles the takes: copy 1 plays take 2, copy 2 take 3... the same section, different performances.
- **Del** removes the shown take of the selected clip (or the clip, if it has one take) - for a quick retake. Ctrl+Z brings it back.
- On a phone: long-press a clip for Copy / Paste / Delete, tap a lane to choose where Paste goes.

## Phone layout

- **Landscape = record and arrange.** Every control you tap is at least 44 px (about 48 dp, Android's finger size). Each track row has three lines - name and input, ARM / M / S / FX, then a full-width volume bar - so a phone shows two tracks at a time (tablets more). Swipe the track headers up/down to scroll; sliders and the input box don't scroll. Pan is in the mixer drawer and on the track page.
- **FEEL** (deck, right) holds tempo (type, - / + or TAP), time signature, length, click and count-in on one sheet with big controls; the button shows the current tempo, meter, click and count-in. **MONITOR** sits next to it.
- ZOOM - / + are in the bottom bar with LOOP, TAKES and the take steppers. The song title above the transport (or MENU > Songs in this book) switches songs.
- **Portrait = track page.** Turn the phone upright (auto-rotate on) for the selected track's page: big EQ bars with low cut, compressor, reverb, pan, volume with a level meter, ARM / M / S / input, and the transport at the bottom. Swipe sideways or use < > for the next track. Turn it back for the deck - both edit the same settings.
- The library works both ways up; the phone's Back gesture closes whatever is open, then goes to the library.
- **All files access (Android).** The phone library lives in Documents/TapeDeck Library so you can find it in the Files app and sync it, and Android only lets an app change files there that it made itself in this install: after an uninstall/reinstall, older songs could no longer be saved or synced. So, like TrainLog and InkWell, TapeDeck asks once for **All files access** (an ALL FILES ACCESS page at start: **ALLOW** opens Android's page, switch TapeDeck on and come back; **NOT NOW** keeps going without it and isn't asked again in this install). **SETTINGS > LIBRARY** shows `ALL FILES ACCESS  ON/OFF` with **ALLOW** while it's off. When it comes on, the library is read again. If it's off and the library has files TapeDeck can't change, SYNC stops before it starts with "TapeDeck can't change some older files on this phone. Turn on All files access in Settings, then sync again." and a **SETTINGS** button. Desktop is unchanged (tests: `--ui-fake-no-all-files`, `--ui-all-files-allow`, `--ui-all-files-grant-on-open`, and the checks in `--ui-sync-ui-selftest`).

## How audio is stored

TapeDeck records on a rigid grid, so its storage is built around that:

- **One WAV per recording, written once, never rewritten.** Recording streams straight to
  the song's own folder, `TapeDeck Library/<Book>/Song NN/audio/<track>_take_<time>.wav`
  (24-bit, at the device rate); a loose session outside the library records to
  `Documents/TapeDeck Recordings`. Stopping just closes the file. Imports are copied there once
  (converted once to a WAV at the device rate if needed).
- **Clips are references.** A clip is *(source file, offset, length, gain)*; a take-mode
  clip holds one offset per take into the same file. Copy, paste, loop-fill and split only
  add references - they never copy audio, so they cost no disk space and no time.
- **Projects are small JSON files** with a `sources` list (paths relative to the project
  file) and clips that point into it.
- **Playback reads memory-mapped files** whose pages are loaded when the file is first
  used, so the audio thread never waits on the disk.

## Export to another DAW (desktop)
File > **Export to Another DAW** has three options. Each asks for a folder to put the export in.
All three carry the audio exactly as the timeline plays it: the chosen take, trims, clip gain and the 10 ms crossfades. Unused takes stay behind, and EQ, compressor and reverb are not carried over.

| Option | For | What carries over |
|---|---|---|
| **Ableton Live Set (.als)** | Ableton Live 12 | `<Song> Project\<Song>.als` + `Samples\Imported`: tracks, clips at their bars, volume, pan, mute, tempo, time signature |
| **Logic / Pro Tools / any DAW (stems)** | Logic, Pro Tools (every edition), anything else | `<Song> Stems\`: one WAV per track, all starting at 0:00 and the same length, plus `Read Me.txt` with tempo, time signature, sample rate, each track's volume / pan / mute (with the Logic and Pro Tools pan values), and import steps for Logic and Pro Tools. The stems are dry: set volume, pan and mute in the other DAW from the table |
| **Bitwig / Studio One / Cubase (.dawproject)** | Bitwig 5+, Studio One 6.5+ Professional, Cubase 14+ | `<Song>.dawproject` (open DAWproject format): tracks, clips at their bars, volume, pan, mute, tempo, time signature |

**Logic and Pro Tools have no direct project export.** Their project files are closed formats, Pro Tools Artist and Intro can't import AAF, and Logic's AAF import is unreliable. Stems work in every edition. Background and sources: `docs/daw-export-research.md`.

**Checks:**
- `python tools/ableton_export_test.py` and `python tools/daw_export_test.py` compare every export with TapeDeck's own render.
- `daw_export_test.py --xsd=<dawproject repo>` also validates against the official DAWproject schema; this needs `pip install xmlschema`.

## Lyrics from InkWell (desktop)
View > **Lyrics from InkWell** (Ctrl+Shift+L) shows the open song's lyrics beside the tracks, read-only.
- **Which page:** the InkWell page linked to the song (in InkWell, TAPEDECK on the page), else a page titled like the song.
- **Live updates:** it reloads within a second when you save in InkWell, and writes out repeated choruses.
- **Test flags:** `--ui-inkwell-root=<dir> --ui-open-song=<book>:<n> --ui-lyrics --ui-lyrics-dump=<txt>`.

## Known limitations

- Audio files that no clip uses any more (deleted takes, undone recordings) stay in the
  recordings folder - they're what makes undo always work. There's no "clean up unused
  audio" command yet.
- Changing the audio device's sample rate mid-session: files already loaded keep playing
  at the rate they were loaded at until the project is reopened.
- A recording in progress when the app crashes isn't recovered (the autosave covers
  everything up to the last stop).

- **No MP3 export** — JUCE's bundled formats can *read* MP3 but don't include
  an encoder (that needs a separate library, e.g. LAME); only WAV export is
  implemented.
- If the app is quit while a long export is still running, `~MainComponent()`
  waits up to 10 seconds for it to finish and then proceeds regardless,
  which could leave a truncated output file in the rare case an export is
  still running after 10 seconds.

## Build

```
cmake -B build
cmake --build build --config Debug
```

The `TapeDeck` executable will be under `build/TapeDeck_artefacts/Debug/`.

### Release builds (for sharing)

```
cmake --build build --config Release
```

Output lands in `build/TapeDeck_artefacts/Release/`. The MSVC runtime is
linked statically (`CMAKE_MSVC_RUNTIME_LIBRARY` in `CMakeLists.txt`), so the
Release exe has no dependency on the Visual C++ Redistributable being
installed — it can be zipped up and shared as-is.

### macOS

**Download:** `TapeDeck-<version>-macOS-universal-adhoc.zip` runs on macOS 11 Big Sur or later, on
Apple Silicon and Intel Macs alike (one universal app). It holds `TapeDeck.app`, `README.txt`,
`LICENSE.txt` and `THIRD_PARTY_NOTICES.txt`.

**First start:** TapeDeck isn't signed with an Apple Developer ID or notarized (it's ad-hoc signed),
so macOS blocks the first double-click:
1. Unzip, drag `TapeDeck.app` into Applications and double-click it once. macOS says it can't check
   the app: click **Done**.
2. Open **System Settings > Privacy & Security**, scroll to Security and click **Open Anyway** next
   to TapeDeck, confirm with your password, then **Open**. (macOS 14 and earlier: right-click >
   Open also works.) Once per version.
3. **Allow the microphone** when TapeDeck asks. This covers audio interfaces too; without it macOS
   hands TapeDeck silence and takes come out empty. Changed your mind? System Settings > Privacy &
   Security > Microphone > TapeDeck on, then restart TapeDeck. Also allow Documents (the library)
   and, for Wi-Fi sync, the local network.

Double-clicking a `.tdbook` in Finder imports it (the Windows-only "open .tdbook files" setting
isn't shown on a Mac). ASIO is Windows-only; on a Mac TapeDeck uses Core Audio.

**Building:** there's no Mac here, so `.github/workflows/build-macos.yml` builds on GitHub's macOS
runners (pushes to master and `feature/macos-release`, `v*` tags, or by hand):
- one universal build (`CMAKE_OSX_ARCHITECTURES=arm64;x86_64`, deployment target 11.0, both
  defaults in `CMakeLists.txt`) with the microphone, Documents and local-network usage text and the
  `.tdbook` document type in `Info.plist` (bundle id `com.isaac.tapedeck`, as on Android);
- ad-hoc signs it (`codesign --force --deep --sign -`, then `--verify --deep --strict`) and checks
  both CPU slices (`lipo`, `vtool`);
- zips it with `ditto -c -k --sequesterRsrc` (a plain zip loses the executable bit and breaks the
  signature) together with the macOS `packaging/macos/README.txt`, and uploads that zip as the
  **TapeDeck-macOS** artifact;
- then downloads the zip on `macos-15` (Apple Silicon) and `macos-15-intel`, unzips it with
  `ditto -x -k` and runs the packaged app's `--ui-library-selftest`, `--ui-sync-selftest` and
  `--ui-sync-ui-selftest` against temp folders (`tools/mac_ci.py launch`; results and a library
  screenshot in the **launch-reports-*** artifacts).

Hardened runtime is off: only notarization needs it, and with it on the microphone would also need
the `com.apple.security.device.audio-input` entitlement.

## Android

Same app, same source. JUCE's CMake API doesn't support Android, so the Android build
goes through JUCE's Projucer: `android/TapeDeck.jucer` lists the shared `Source/` files and
generates an Android Studio/Gradle project (gitignored, regenerated every build).

**Build:** run `build.bat` once (downloads JUCE), then double-click `android\build_android.bat`.
It builds the Release APK, copies it to **`android\TapeDeck.apk`**, and:
- if a phone/tablet is plugged in with USB debugging on, installs and launches it;
- otherwise prints how to get it on the device and shows the APK in Explorer.

| Command | Result |
|---|---|
| `android\build_android.bat` | Release APK (installs if a device is connected) |
| `android\build_android.bat debug` | Debug APK instead |
| `android\build_android.bat noinstall` | Build only |

Needs Android Studio installed (its JDK, SDK, NDK 27 and the CMake it bundles). The first
run also builds Projucer (a few minutes). Full Gradle output: `android\gradle_build.log`.

**Installing on your phone/tablet** (no store needed): Settings > About phone > tap "Build
number" 7 times, then Developer options > USB debugging on; plug in and run the script. Or
copy `TapeDeck.apk` to the device and open it (allow "install unknown apps"). APKs are
signed with this PC's Android debug key - fine for your own devices, not for a store.

**Differences from desktop:**
- Full-screen landscape, 2x UI on tablets and phones alike; asks for microphone permission on
  first launch (playback works without it).
- No menu bar: big **MENU / UNDO / REDO** buttons replace the logo; MENU opens a sheet with every
  menu item on finger-sized rows (built from the same menus as desktop). Popup menus get taller rows;
  see "Phone layout" for the 44 px controls and the FEEL sheet.
- Long-press stands in for right-click (take menu on clips, track menus).
- Songs live in the library (`Documents/TapeDeck Library`, visible in the Files app) and save
  themselves; there's no save dialog. SEND / IMPORT move books between phone and PC (IMPORT's
  picker opens in Download). Export Mixdown renders to `Documents/TapeDeck Exports/` and opens the
  share sheet (Drive, Gmail, Quick Share, ...). A loose session outside the library saves to
  `Documents/TapeDeck Projects/` and records to `Documents/TapeDeck Recordings/`.
- No keyboard-shortcut hints in the status bar or menus.

**Known limits:** Android audio latency varies by device; check the Settings recording offset if
takes land late.

## Licence

TapeDeck is free and open source under the [GNU Affero General Public License v3](LICENSE.txt), copyright (c) 2026 Isaac Flores. You can use, study, change and share it; if you share a changed version, it has to stay under the AGPLv3 with its source available. Recordings and songs you make with TapeDeck are yours.

It is built with [JUCE 8](https://juce.com) under JUCE's AGPLv3 option, and uses Steinberg's ASIO SDK under its GPLv3 option (section 13 of both licences allows the combination). Every bundled library and font is listed in `Resources/legal/THIRD_PARTY_NOTICES.txt`; that file and the licence (`Resources/legal/LICENSE.txt`) are embedded in the app (Help > About, or the ? button in the Library).

**Privacy:** TapeDeck has no accounts, and the only network request is the opt-in update check (Settings > UPDATES), which asks GitHub for the latest version number. Your projects and recordings stay in the library folder you choose.

## Checking your audio interface (Windows)
`TapeDeck.exe --ui-audio-probe=<report.txt>` (optionally `"--ui-audio-probe=<report.txt>|<name>"`, default name "SSL") opens the interface in every Windows driver mode at several buffer sizes, plays silence, and writes a report: buffer actually used, late callbacks (dropouts), driver xruns and the reported round-trip latency. It doesn't change your settings. Close other audio apps first: Exclusive Mode needs the device to itself.

## ASIO (Windows)
TapeDeck supports ASIO® drivers (Settings > Audio device type > ASIO; CONTROL PANEL opens the interface's own driver panel). ASIO is a trademark of Steinberg Media Technologies GmbH, registered in Europe and other countries.
- Building with ASIO needs Steinberg's ASIO SDK unpacked at `%USERPROFILE%\sdk\asiosdk` (or pass `-DTAPEDECK_ASIO_SDK=<folder>` to CMake; re-run CMake after adding it). Without it TapeDeck builds as before, without ASIO. The SDK isn't committed here; download it from Steinberg (https://www.steinberg.net/developers/). TapeDeck uses it under its GPLv3 option.
- Distributing ASIO builds: TapeDeck is open source (AGPLv3), so the SDK's GPLv3 option covers it; no signed agreement is needed. The ASIO name and logo still follow Steinberg's trademark rules: the exact notice above, and the unaltered "ASIO compatible" logo next to the ASIO setting and on the download page.
- Measured with an SSL 2+ (`--ui-audio-probe`): ASIO 64 samples = 6.3 ms reported round trip with no dropouts under load; 128 = 9.7 ms, rock solid. Windows Audio Exclusive's best was 12 ms.
