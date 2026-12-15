"""End-to-end check for File > Export to Another DAW > stems and .dawproject (Source/DawExport.h).

Uses the same test project as ableton_export_test.py (take-mode clip with a non-default take,
trim and +3 dB clip gain, two crossfading clips, a muted stereo track, -6 dB / L8 pan, 3/4 at
97 bpm) plus an empty track. Then:
  Stems:      one WAV per track with audio (empty track skipped), all starting at 0:00 and the
              same length, BWF time reference 0, each equal to TapeDeck's own render of that track
              with a flat mixer (stems are dry); Read Me lists tempo, signature, volume, pan
              (TapeDeck / Logic / Pro Tools) and mute.
  DAWproject: zip with project.xml + metadata.xml + every referenced audio file; validates against
              the official Project.xsd / MetaData.xsd when given; tempo (quarter notes), time
              signature, names, volume, pan, mute; clips placed at their beat positions rebuild each
              track sample for sample; clips never overlap.

Usage: python tools/daw_export_test.py [TapeDeck.exe] [--xsd=<dir with Project.xsd>]
       (stdlib; schema validation needs `pip install xmlschema`)
"""
import json, math, os, struct, sys, tempfile, zipfile, random
import xml.etree.ElementTree as ET

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ableton_export_test as base  # write_wav, read_wav, run, EXE, constants

args = [a for a in sys.argv[1:] if not a.startswith("--")]
XSD = next((a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--xsd=")), None)
base.EXE = args[0] if args else os.path.join(base.ROOT, "build", "TapeDeck_artefacts", "Release", "TapeDeck.exe")
BPM, NUM, DEN = base.BPM, base.NUM, base.DEN
SR = base.SR  # set from base.engine_rate() in main()


def bext_time_reference(path):
    data = open(path, "rb").read()
    pos = 12
    while pos < len(data):
        cid, size = data[pos:pos + 4], struct.unpack("<I", data[pos + 4:pos + 8])[0]
        if cid == b"bext":
            body = data[pos + 8:pos + 8 + size]
            return struct.unpack("<Q", body[338:346])[0]
        pos += 8 + size + (size & 1)
    return None


def main():
    tmp = tempfile.mkdtemp(prefix="td_dawexport_", dir=os.path.join(os.environ["LOCALAPPDATA"], "Temp"))
    global SR
    SR = base.SR = base.engine_rate(tmp)
    print(f"  TapeDeck renders at {SR} Hz")
    rnd = random.Random(7)
    a = os.path.join(tmp, "a.wav"); b = os.path.join(tmp, "b.wav")
    base.write_wav(a, [[0.2 * rnd.uniform(-1, 1) for _ in range(10 * SR)]])
    base.write_wav(b, [[0.15 * rnd.uniform(-1, 1) for _ in range(3 * SR)] for _ in range(2)])
    tracks = [
        {"name": "Guitar", "mixer": {"gainDb": -6.0, "pan": -0.5}, "muted": False, "clips": [
            {"source": 0, "startTime": 1.0, "sourceOffset": 2.0, "length": 1.5, "gainDb": 3.0, "takes": [0.5, 2.0, 4.0], "activeTake": 1},
            {"source": 0, "startTime": 4.0, "sourceOffset": 6.0, "length": 1.0},
            {"source": 0, "startTime": 5.0, "sourceOffset": 7.0, "length": 1.0}]},
        {"name": "Vox", "mixer": {"gainDb": 0.0, "pan": 0.0}, "muted": True, "clips": [
            {"source": 1, "startTime": 0.25, "sourceOffset": 0.0, "length": -1.0}]},
        {"name": "Empty", "mixer": {"gainDb": 0.0, "pan": 0.0}, "muted": False, "clips": []},
    ]

    def project(trs, name):
        return {"version": 2, "trackCounter": len(trs), "projectName": name,
                "musicalTime": {"tempoBpm": BPM, "beatsPerMeasure": NUM, "beatUnit": DEN, "ticksPerBeat": 4, "songLengthMeasures": 20},
                "sources": [a, b], "tracks": trs}

    full = os.path.join(tmp, "full.dawproj")
    json.dump(project(tracks, "Export Test"), open(full, "w"))
    out_dir = os.path.join(tmp, "out"); os.makedirs(out_dir)
    log = base.run(["--ui-recordings=" + os.path.join(tmp, "rec"), "--ui-load=" + full,
                    "--ui-export-stems=" + out_dir, "--ui-export-dawproject=" + out_dir, "--ui-quit"])
    lines = {l.split("_EXPORT_")[0]: l for l in log.splitlines() if "_EXPORT_" in l}
    for tag in ("STEMS", "DAWPROJECT"):
        assert tag in lines and lines[tag].startswith(tag + "_EXPORT_OK"), log[-2000:]
        print(lines[tag])
    stems_dir = lines["STEMS"].split(" -> ")[-1].strip()
    dawproject = lines["DAWPROJECT"].split(" -> ")[-1].strip()

    fails = []
    def check(cond, what):
        if not cond:
            fails.append(what)

    # References: each track alone, flat mixer, unmuted.
    refs = []
    for k, spec in enumerate(tracks[:2]):
        solo = dict(spec, mixer={"gainDb": 0.0, "pan": 0.0}, muted=False)
        ref_proj = os.path.join(tmp, f"ref{k}.dawproj"); ref_wav = os.path.join(tmp, f"ref{k}.wav")
        json.dump(project([solo], "ref"), open(ref_proj, "w"))
        base.run(["--ui-recordings=" + os.path.join(tmp, "rec"), "--ui-load=" + ref_proj, f"--ui-export={ref_wav}:8", "--ui-quit"])
        refs.append(base.read_wav(ref_wav)[0])

    # ---- Stems ----
    files = sorted(f for f in os.listdir(stems_dir) if f.endswith(".wav"))
    check(files == ["01 Guitar.wav", "02 Vox.wav"], f"stem files {files}")
    lengths = set()
    for k, f in enumerate(files[:2]):
        path = os.path.join(stems_dir, f)
        chans, sr = base.read_wav(path)
        check(sr == SR, "stem sample rate")
        check(bext_time_reference(path) == 0, f"{f} BWF time reference 0")
        lengths.add(len(chans[0]))
        ref = refs[k]
        n = min(len(ref[0]), len(chans[0]))
        err = max(abs(chans[min(ch, len(chans) - 1)][i] - ref[ch][i]) for ch in range(2) for i in range(n))
        tail = max([abs(v) for c in chans for v in c[n:]] or [0.0])
        print(f"  stem {f}: {len(chans)} ch, {len(chans[0]) / SR:.3f} s, max |stem - TapeDeck| = {err:.2e}")
        check(err < 1e-4 and tail < 1e-6, f"{f} matches TapeDeck ({err:.2e}, tail {tail:.2e})")
    check(len(lengths) == 1, f"stems all the same length {lengths}")
    readme = open(os.path.join(stems_dir, "Read Me.txt"), encoding="utf-8").read()
    for needle in ["97 BPM", "3/4", f"{SR} Hz", "01 Guitar", "-6.0 dB", "L8", "-32", "<50", "MUTED", "Empty", "Session Start"]:
        check(needle in readme, f"Read Me mentions {needle!r}")

    # ---- DAWproject ----
    z = zipfile.ZipFile(dawproject)
    names = z.namelist()
    check("project.xml" in names and "metadata.xml" in names, "zip has project.xml + metadata.xml")
    if XSD:
        import xmlschema
        for doc, xsd in (("project.xml", "Project.xsd"), ("metadata.xml", "MetaData.xsd")):
            try:
                xmlschema.XMLSchema(os.path.join(XSD, xsd)).validate(z.read(doc).decode("utf-8"))
                print(f"  {doc} valid against {xsd}")
            except Exception as e:
                check(False, f"{doc} schema: {e}")
    root = ET.fromstring(z.read("project.xml"))
    tempo = float(root.find("Transport/Tempo").get("value"))
    check(abs(tempo - BPM * 4 / DEN) < 1e-6, f"tempo {tempo}")
    sig = root.find("Transport/TimeSignature")
    check((sig.get("numerator"), sig.get("denominator")) == (str(NUM), str(DEN)), "time signature")
    trs = [t for t in root.find("Structure") if t.find("Channel").get("role") == "regular"]
    check([t.get("name") for t in trs] == ["Guitar", "Vox", "Empty"], "track names/order")
    master_id = [t for t in root.find("Structure") if t.find("Channel").get("role") == "master"][0].find("Channel").get("id")
    lanes = {c.get("track"): c for c in root.find("Arrangement/Lanes")}
    extract = os.path.join(tmp, "dp"); z.extractall(extract)
    for k, (t, spec) in enumerate(zip(trs, tracks)):
        ch = t.find("Channel")
        check(ch.get("destination") == master_id, f"{spec['name']} routed to master")
        check(abs(20 * math.log10(float(ch.find("Volume").get("value"))) - spec["mixer"]["gainDb"]) < 0.01, f"{spec['name']} volume")
        check(abs(float(ch.find("Pan").get("value")) - (0.5 + 0.5 * spec["mixer"]["pan"])) < 1e-6, f"{spec['name']} pan")
        check(ch.find("Mute").get("value") == ("true" if spec["muted"] else "false"), f"{spec['name']} mute")
        clips = list(lanes[t.get("id")].iter("Clip"))
        if k == 2:
            check(not clips, "empty track has no clips")
            continue
        ref = refs[k]
        recon = [[0.0] * len(ref[0]) for _ in range(2)]
        spans = []
        for c in clips:
            path = c.find("Audio/File").get("path")
            check(path in names, f"{path} in zip")
            chans, sr = base.read_wav(os.path.join(extract, path))
            s0 = round(float(c.get("time")) * 60.0 / tempo * SR)
            n = len(chans[0])
            check(abs(float(c.get("duration")) * 60.0 / tempo * SR - n) < 1.0, "clip duration matches file")
            check(abs(float(c.get("playStop")) * SR - n) < 1.0, "playStop matches file")
            spans.append((s0, s0 + n))
            for chn in range(2):
                src = chans[min(chn, len(chans) - 1)]
                for i in range(n):
                    if s0 + i < len(recon[chn]):
                        recon[chn][s0 + i] += src[i]
        spans.sort()
        check(all(spans[i][1] <= spans[i + 1][0] for i in range(len(spans) - 1)), f"{spec['name']} clips don't overlap")
        err = max(abs(recon[chn][i] - ref[chn][i]) for chn in range(2) for i in range(len(ref[0])))
        print(f"  dawproject {spec['name']}: {len(clips)} clips, max |export - TapeDeck| = {err:.2e}")
        check(err < 1e-4, f"{spec['name']} dawproject audio ({err:.2e})")

    if fails:
        print("DAW_EXPORT_TEST FAIL:\n  " + "\n  ".join(fails))
        sys.exit(1)
    print("DAW_EXPORT_TEST PASS")


if __name__ == "__main__":
    main()
