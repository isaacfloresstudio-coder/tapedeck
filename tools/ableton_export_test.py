"""End-to-end check for File > Export Ableton Live Set (Source/AbletonExport.h).

Builds a TapeDeck project with a take-mode clip (non-default take active, trimmed, +3 dB clip gain),
two touching clips that crossfade, a muted stereo track, -6 dB / pan, 3/4 at 97 bpm. Then:
  1. TapeDeck --ui-export-ableton=<dir> writes the Live set.
  2. TapeDeck renders each track alone with a flat mixer (--ui-export) as the reference.
  3. Every exported clip is placed at its .als position and summed per track: it must equal the
     reference sample for sample (the export bakes takes/trims/gain/fades, and nothing else).
  4. The .als carries tempo, time signature, names, volume, pan, mute; clips never overlap.

Usage: python tools/ableton_export_test.py [path/to/TapeDeck.exe]      (stdlib only)
"""
import array, gzip, json, math, os, random, shutil, struct, subprocess, sys, tempfile, wave
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "TapeDeck_artefacts", "Release", "TapeDeck.exe")
SR = 48000  # replaced by engine_rate() at the start of each test run
BPM, NUM, DEN = 97.0, 3, 4


def write_wav(path, channels, sr=None):
    sr = sr or SR
    with wave.open(path, "wb") as w:
        w.setnchannels(len(channels)); w.setsampwidth(3); w.setframerate(sr)
        out = bytearray()
        for frame in zip(*channels):
            for v in frame:
                out += struct.pack("<i", int(max(-1, min(1, v)) * 8388607))[:3]
        w.writeframes(bytes(out))


def read_wav(path):
    """-> list of channels (floats). Handles 16/24-bit PCM and 32-bit float (WAVE_FORMAT_EXTENSIBLE too)."""
    data = open(path, "rb").read()
    pos, fmt, raw = 12, None, None
    while pos < len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        body = data[pos + 8:pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, sr, bits)
        elif cid == b"data":
            raw = body
        pos += 8 + size + (size & 1)
    tag, ch, sr, bits = fmt
    if tag == 3:
        vals = array.array("f"); vals.frombytes(raw[: len(raw) // 4 * 4])
    elif bits == 24:
        vals = [struct.unpack("<i", raw[i:i + 3] + (b"\xff" if raw[i + 2] & 0x80 else b"\x00"))[0] / 8388608.0 for i in range(0, len(raw) - 2, 3)]
    else:
        vals = array.array("h"); vals.frombytes(raw[: len(raw) // 2 * 2]); vals = [v / 32768.0 for v in vals]
    return [list(vals[c::ch]) for c in range(ch)], sr


def run(args):
    r = subprocess.run([EXE] + args, capture_output=True, text=True, timeout=120)
    return r.stdout + r.stderr


def engine_rate(tmp):
    """The sample rate TapeDeck renders at on this machine (it follows the audio device: often
    44100 under Windows Audio). Exports are written at this rate, so test sources use it too."""
    probe = os.path.join(tmp, "rate_probe.wav")
    write_wav(probe, [[0.0] * 4800], 48000)
    proj = os.path.join(tmp, "rate_probe.dawproj")
    json.dump({"version": 2, "trackCounter": 1, "projectName": "rate",
               "musicalTime": {"tempoBpm": 120.0, "beatsPerMeasure": 4, "beatUnit": 4, "ticksPerBeat": 4, "songLengthMeasures": 1},
               "sources": [probe], "tracks": [{"name": "t", "mixer": {"gainDb": 0.0, "pan": 0.0}, "muted": False,
               "clips": [{"source": 0, "startTime": 0.0, "sourceOffset": 0.0, "length": -1.0}]}]}, open(proj, "w"))
    out = os.path.join(tmp, "rate_probe_out.wav")
    run(["--ui-recordings=" + os.path.join(tmp, "rec"), "--ui-load=" + proj, f"--ui-export={out}:1", "--ui-quit"])
    return read_wav(out)[1]


def main():
    tmp = tempfile.mkdtemp(prefix="td_ableton_", dir=os.environ.get("LOCALAPPDATA", None) and os.path.join(os.environ["LOCALAPPDATA"], "Temp"))
    global SR
    SR = engine_rate(tmp)
    print(f"  TapeDeck renders at {SR} Hz")
    rnd = random.Random(7)
    a = os.path.join(tmp, "a.wav"); b = os.path.join(tmp, "b.wav")
    write_wav(a, [[0.2 * rnd.uniform(-1, 1) for _ in range(10 * SR)]])
    write_wav(b, [[0.15 * rnd.uniform(-1, 1) for _ in range(3 * SR)] for _ in range(2)])

    tracks = [
        {"name": "Guitar", "mixer": {"gainDb": -6.0, "pan": -0.5}, "muted": False, "clips": [
            {"source": 0, "startTime": 1.0, "sourceOffset": 2.0, "length": 1.5, "gainDb": 3.0, "takes": [0.5, 2.0, 4.0], "activeTake": 1},
            {"source": 0, "startTime": 4.0, "sourceOffset": 6.0, "length": 1.0},
            {"source": 0, "startTime": 5.0, "sourceOffset": 7.0, "length": 1.0}]},
        {"name": "Vox", "mixer": {"gainDb": 0.0, "pan": 0.0}, "muted": True, "clips": [
            {"source": 1, "startTime": 0.25, "sourceOffset": 0.0, "length": -1.0}]},
    ]

    def project(trs, name):
        return {"version": 2, "trackCounter": len(trs), "projectName": name,
                "musicalTime": {"tempoBpm": BPM, "beatsPerMeasure": NUM, "beatUnit": DEN, "ticksPerBeat": 4, "songLengthMeasures": 20},
                "sources": [a, b], "tracks": trs}

    full = os.path.join(tmp, "full.dawproj")
    json.dump(project(tracks, "Export Test"), open(full, "w"))
    out_dir = os.path.join(tmp, "out"); os.makedirs(out_dir)
    log = run(["--ui-recordings=" + os.path.join(tmp, "rec"), "--ui-load=" + full, "--ui-export-ableton=" + out_dir, "--ui-quit"])
    ok_line = [l for l in log.splitlines() if l.startswith("ABLETON_EXPORT_")]
    assert ok_line and ok_line[0].startswith("ABLETON_EXPORT_OK"), log[-2000:]
    als = ok_line[0].split(" -> ")[-1].strip()
    print(ok_line[0])

    root = ET.fromstring(gzip.open(als).read())
    ls = root.find("LiveSet")
    fails = []
    def check(cond, what):
        if not cond:
            fails.append(what)

    mixer = ls.find("MainTrack/DeviceChain/Mixer")
    check(abs(float(mixer.find("Tempo/Manual").get("Value")) - BPM) < 1e-6, "tempo")
    check(mixer.find("TimeSignature/Manual").get("Value") == str(2 * 99 + NUM - 1), "time signature")
    audio = [t for t in ls.find("Tracks") if t.tag == "AudioTrack"]
    check([t.find("Name/EffectiveName").get("Value") for t in audio] == ["Guitar", "Vox"], "track names/order")
    ids = [e.get("Id") for e in root.iter() if e.get("Id") is not None and (e.tag.endswith("Target") or e.tag == "Pointee")]
    check(len(ids) == len(set(ids)), "automation target ids unique")
    check(int(ls.find("NextPointeeId").get("Value")) > max(int(i) for i in ids), "NextPointeeId")

    folder = os.path.dirname(als)
    for k, (t, spec) in enumerate(zip(audio, tracks)):
        m = t.find("DeviceChain/Mixer")
        vol = float(m.find("Volume/Manual").get("Value"))
        check(abs(20 * math.log10(vol) - spec["mixer"]["gainDb"]) < 0.01, f"{spec['name']} volume")
        check(abs(float(m.find("Pan/Manual").get("Value")) - spec["mixer"]["pan"]) < 1e-6, f"{spec['name']} pan")
        check(m.find("Speaker/Manual").get("Value") == ("false" if spec["muted"] else "true"), f"{spec['name']} mute")

        # Reference: TapeDeck renders this track alone, flat mixer, unmuted.
        solo = dict(spec, mixer={"gainDb": 0.0, "pan": 0.0}, muted=False)
        ref_proj = os.path.join(tmp, f"ref{k}.dawproj"); ref_wav = os.path.join(tmp, f"ref{k}.wav")
        json.dump(project([solo], "ref"), open(ref_proj, "w"))
        run(["--ui-recordings=" + os.path.join(tmp, "rec"), "--ui-load=" + ref_proj, f"--ui-export={ref_wav}:8", "--ui-quit"])
        ref, _ = read_wav(ref_wav)

        recon = [[0.0] * len(ref[0]) for _ in range(2)]
        clips = list(t.iter("AudioClip"))
        spans = []
        for c in clips:
            start_beat = float(c.get("Time")); end_beat = float(c.find("CurrentEnd").get("Value"))
            check(c.find("IsWarped").get("Value") == "false", "clip unwarped")
            rel = c.find("SampleRef/FileRef/RelativePath").get("Value")
            chans, sr = read_wav(os.path.join(folder, rel))
            check(sr == SR, "sample rate")
            s0 = round(start_beat * 60.0 / BPM * SR)
            n = len(chans[0])
            check(abs((end_beat - start_beat) * 60.0 / BPM * SR - n) < 1.0, "clip length matches file")
            spans.append((s0, s0 + n))
            for ch in range(2):
                src = chans[min(ch, len(chans) - 1)]
                for i in range(n):
                    if s0 + i < len(recon[ch]):
                        recon[ch][s0 + i] += src[i]
        spans.sort()
        check(all(spans[i][1] <= spans[i + 1][0] for i in range(len(spans) - 1)), f"{spec['name']} clips don't overlap")
        err = max(abs(recon[ch][i] - ref[ch][i]) for ch in range(2) for i in range(len(ref[0])))
        peak = max(abs(v) for v in ref[0])
        print(f"  {spec['name']}: {len(clips)} clips, max |export - TapeDeck| = {err:.2e} (peak {peak:.2f})")
        check(err < 1e-4, f"{spec['name']} audio matches TapeDeck ({err:.2e})")
        check(peak > 0.05, f"{spec['name']} reference not silent")

    # The active take (offset 2.0) went over, not take 0 or 2: compare clip 1's flat middle with the source.
    first = sorted(audio[0].iter("AudioClip"), key=lambda c: float(c.get("Time")))[0]
    chans, _ = read_wav(os.path.join(folder, first.find("SampleRef/FileRef/RelativePath").get("Value")))
    src, _ = read_wav(a)
    lead = round((1.0 - float(first.get("Time")) * 60.0 / BPM) * SR)
    g = 10 ** (3 / 20)
    for offset, name in [(2.0, "active take"), (0.5, "take 1"), (4.0, "take 3")]:
        i0 = round(offset * SR)
        d = max(abs(chans[0][lead + 1000 + i] - g * src[0][i0 + 1000 + i]) for i in range(2000))
        print(f"  clip 1 vs {name}: max diff {d:.2e}")
        check((d < 1e-4) == (name == "active take"), f"only the active take is exported ({name})")

    shutil.rmtree(tmp, ignore_errors=True) if not fails else print("kept", tmp)
    print("ABLETON_EXPORT_TEST", "PASS" if not fails else "FAIL: " + "; ".join(fails))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
