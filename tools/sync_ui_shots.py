"""Fixtures + snapshots for the sync UI (desktop and touch-preview builds). Never touches real data:
libraries and pair files live under the Hermes scratch dir; every run is a --ui-* run (127.0.0.1 only)."""
import json, os, shutil, subprocess, sys, tempfile, time, uuid

WT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repo
S = os.path.join(tempfile.gettempdir(), "tapedeck_sync_shots")      # fixtures + PNGs (never real data)
OUT = os.path.join(S, "shots")
DESK = os.path.join(WT, r"build\TapeDeck_artefacts\Release\TapeDeck.exe")
TOUCH = os.path.join(WT, r"build\touch\TapeDeck_artefacts\Release\TapeDeck.exe")

def write(p, text):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write(text)

def book(root, title, kind, bid, songs, modified):
    d = os.path.join(root, title)
    b = {"format": 1, "id": bid, "title": title, "kind": kind, "colour": 1 if kind == "ep" else 3, "tempo": 120.0,
         "beatsPerMeasure": 4, "beatUnit": 4, "created": "2026-12-01T12:00:00", "modified": modified,
         "songs": [{"id": f"{bid}-s{i+1}", "title": t, "folder": f"Song {i+1:02d}"} for i, t in enumerate(songs)]}
    write(os.path.join(d, "book.json"), json.dumps(b, indent=2))
    for i in range(len(songs)):
        write(os.path.join(d, f"Song {i+1:02d}", "song.dawproj"), json.dumps({"version": 2, "tempo": 120.0, "sources": []}))
    return d

def fixtures():
    lib = os.path.join(S, "fix_lib")
    shutil.rmtree(lib, ignore_errors=True)
    ep = book(lib, "Night EP", "ep", "book-ep", ["Night Bus", "Lantern"], "2026-12-22T18:00:00")
    book(lib, "Phone Ideas", "single", "book-phone", ["Hum in G"], "2026-12-20T18:00:00")
    write(os.path.join(ep, "Song 01", "song (conflict Phone 2026-12-22).dawproj"), "{}")
    # pair files: a PC with one phone, a phone with one PC
    now = time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(time.time() - 12 * 60))
    pc_state = os.path.join(S, "fix_state_pc")
    ph_state = os.path.join(S, "fix_state_phone")
    for d in (pc_state, ph_state):
        shutil.rmtree(d, ignore_errors=True)
    write(os.path.join(pc_state, "sync_device.json"), json.dumps({"device_id": str(uuid.uuid4()), "device_name": "Isaac's PC"}))
    write(os.path.join(pc_state, "sync_pairs.json"), json.dumps({str(uuid.uuid4()): {"secret": "00" * 32, "name": "Galaxy S25", "app": "tapedeck",
        "role": "client", "paired_at": "2026-12-22T10:00:00", "last_sync": now}}))
    write(os.path.join(ph_state, "sync_device.json"), json.dumps({"device_id": str(uuid.uuid4()), "device_name": "Phone"}))
    write(os.path.join(ph_state, "sync_pairs.json"), json.dumps({str(uuid.uuid4()): {"secret": "00" * 32, "name": "Isaac's PC", "app": "tapedeck",
        "role": "host", "paired_at": "2026-12-22T10:00:00", "last_sync": now, "last_ip": "192.168.0.4", "port": 47811}}))
    empty = os.path.join(S, "fix_state_empty")
    shutil.rmtree(empty, ignore_errors=True)
    os.makedirs(empty)
    return lib, pc_state, ph_state, empty

def run(exe, args, name, timeout=40):
    png = os.path.join(OUT, name + ".png")
    if os.path.exists(png):
        os.remove(png)
    a = [exe] + [x.replace("{png}", png) for x in args]
    try:
        subprocess.run(a, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout)
    except subprocess.TimeoutExpired:
        pass
    print(("OK   " if os.path.exists(png) else "MISS ") + png)

def main(which):
    os.makedirs(OUT, exist_ok=True)
    lib, pc_state, ph_state, empty = fixtures()
    if which in ("desktop", "all"):
        run(DESK, ["--ui-settings-snapshot={png}", "--ui-sync-state=" + empty, "--ui-library-root=" + lib], "pc_settings_unpaired")
        run(DESK, ["--ui-settings-snapshot={png}", "--ui-sync-state=" + empty, "--ui-sync-pairing", "--ui-library-root=" + lib], "pc_settings_code")
        run(DESK, ["--ui-settings-snapshot={png}", "--ui-sync-state=" + pc_state, "--ui-library-root=" + lib], "pc_settings_paired")
        run(DESK, ["--ui-settings-snapshot={png}", "--ui-sync-state=" + pc_state, "--ui-sync-busy", "--ui-library-root=" + lib], "pc_settings_busy")
        run(DESK, ["--ui-library", "--ui-library-root=" + lib, "--ui-sync-state=" + pc_state, "--ui-size=1366x768", "--ui-offscreen", "--ui-snapshot={png}"], "pc_library_footer_conflict")
        run(DESK, ["--ui-library", "--ui-library-root=" + lib, "--ui-sync-state=" + pc_state, "--ui-size=1366x768", "--ui-offscreen",
                   "--ui-sync-flash=Synced with Galaxy S25.", "--ui-snapshot={png}"], "pc_library_toast")
    if which in ("touch", "all"):
        base = ["--ui-library", "--ui-library-root=" + lib, "--ui-size=1170x540", "--ui-offscreen", "--ui-snapshot={png}"]
        run(TOUCH, base + ["--ui-sync-state=" + empty], "phone_library_unpaired")
        run(TOUCH, base + ["--ui-sync-state=" + ph_state], "phone_library_synced_conflict")
        run(TOUCH, base + ["--ui-sync-state=" + ph_state, "--ui-sync-busy"], "phone_library_sync_disabled")
        run(TOUCH, ["--ui-library", "--ui-library-root=" + lib, "--ui-size=540x1170", "--ui-offscreen", "--ui-snapshot={png}", "--ui-sync-state=" + ph_state], "phone_library_portrait")
        for page in ["pair", "code", "codewrong", "first", "progress", "result", "busy", "error"]:
            run(TOUCH, base + ["--ui-sync-state=" + ph_state, "--ui-sync-page=" + page], "phone_sheet_" + page)
        run(TOUCH, base + ["--ui-sync-state=" + ph_state, "--ui-sync-flash=SYNCED: 3 up, 5 down"], "phone_toast_synced")
        run(TOUCH, ["--ui-library", "--ui-library-root=" + lib, "--ui-size=1170x540", "--ui-offscreen", "--ui-snapshot={png}", "--ui-sync-state=" + ph_state, "--ui-settings"], "phone_settings_sync")
        run(TOUCH, ["--ui-library", "--ui-library-root=" + lib, "--ui-size=900x2000", "--ui-offscreen", "--ui-snapshot={png}", "--ui-sync-state=" + ph_state, "--ui-settings"], "phone_settings_sync_tall")

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "all")
