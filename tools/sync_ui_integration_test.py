"""Integration: a real TapeDeck window as the PC (host on 127.0.0.1, an open song with unsaved
edits) and a second TapeDeck process as the phone (--ui-sync-client). Checks the PC saves the open
song before the phone reads it, reloads it after the phone changed it, and answers busy."""
import json, os, shutil, subprocess, sys, tempfile, time

WT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repo
S = os.path.join(tempfile.gettempdir(), "tapedeck_sync_integration")   # never real data
EXE = os.path.join(WT, r"build\TapeDeck_artefacts\Release\TapeDeck.exe")

def write(p, t):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "w", encoding="utf-8").write(t)

def scenario(name, port, busy):
    d = os.path.join(S, name)
    shutil.rmtree(d, ignore_errors=True)
    libA, libB = os.path.join(d, "PC lib"), os.path.join(d, "Phone lib")
    write(os.path.join(libA, "Night EP", "book.json"), json.dumps({"format": 1, "id": "book-ep", "title": "Night EP", "kind": "ep", "colour": 1,
        "tempo": 120.0, "beatsPerMeasure": 4, "beatUnit": 4, "songs": [{"id": "s1", "title": "Night Bus", "folder": "Song 01"},
        {"id": "s2", "title": "Lantern", "folder": "Song 02"}]}))
    os.makedirs(os.path.join(libA, "Night EP", "Song 01"), exist_ok=True)
    log = os.path.join(d, "pc_log.txt")
    pc_args = [EXE, "--ui-offscreen", "--ui-library-root=" + libA, "--ui-open-song=Night EP:1", "--ui-sync-state=" + os.path.join(d, "pc state"),
               "--ui-sync-port=" + str(port), "--ui-sync-pairing", "--ui-sync-code=246810", "--ui-sync-dirty", "--ui-sync-log=" + log,
               "--ui-sync-quit-after=40"]
    if busy:
        pc_args.append("--ui-sync-busy")
    pc = subprocess.Popen(pc_args, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(6)
    res = os.path.join(d, "client.json")
    edit = "Night EP/Song 01/song.dawproj"
    subprocess.run([EXE, "--ui-sync-client=" + "|".join([libB, os.path.join(d, "phone state"), "127.0.0.1", str(port), "246810", "take_remote", res, edit])],
                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=60)
    time.sleep(3)
    pc.kill()
    lines = [json.loads(l) for l in open(res, encoding="utf-8").read().splitlines() if l.strip()]
    pclog = open(log, encoding="utf-8").read() if os.path.exists(log) else ""
    phone_song = os.path.join(libB, "Night EP", "Song 01", "song.dawproj")
    return lines, pclog, (open(phone_song, encoding="utf-8").read() if os.path.exists(phone_song) else "")

ok = True
def check(name, cond, detail=""):
    global ok
    ok = ok and cond
    print(("PASS " if cond else "FAIL ") + name + (f"  [{detail}]" if detail else ""))

lines, pclog, song = scenario("clean", 47951, False)
steps = {l["step"]: l for l in lines}
check("phone pairs with the real PC window", steps.get("pair", {}).get("ok") is True, str(steps.get("pair")))
check("first sync ok", steps.get("sync1", {}).get("result", {}).get("ok") is True, str(steps.get("sync1")))
check("the PC's unsaved song was saved before the phone read it", "Unsaved PC edit" in song, song[:120].replace("\n", " "))
check("phone edit synced up", steps.get("sync2", {}).get("result", {}).get("up") == 1, str(steps.get("sync2")))
check("PC reloaded the open song after the phone changed it", "reloads=1 song=song.dawproj dirty=0" in pclog, pclog.strip().replace("\n", " | "))

lines, pclog, song = scenario("busy", 47952, True)
steps = {l["step"]: l for l in lines}
check("busy PC: pairing still works", steps.get("pair", {}).get("ok") is True, str(steps.get("pair")))
check("busy PC: sync refused as pc_busy", steps.get("sync1", {}).get("result", {}).get("error") == "pc_busy", str(steps.get("sync1")))
check("busy PC: nothing copied", song == "", song[:60])
print("INTEGRATION", "PASS" if ok else "FAIL")
