"""Interop test: TapeDeck's C++ sync engine against TrainLog's GDScript engine (the reference).

  A. TrainLog's SyncClient (Godot, headless) pairs with TapeDeck's host (--ui-sync-host), syncs
     "take_remote", edits a file, syncs again.
  B. TapeDeck's client (--ui-sync-client) pairs with TrainLog's SyncHost, syncs "take_remote",
     edits a file, syncs again.
After each run both libraries are compared file by file (sha256, same excludes as the engine).

Everything lives under %LOCALAPPDATA%\\Temp\\tdsync\\interop; the GDScript files are COPIED from
the logbook repo (read-only) into a throwaway Godot project with a minimal TapeDeck adapter.
Usage: python tools/sync_interop_test.py [--godot <console exe>] [--logbook <repo>] [--exe <TapeDeck.exe>]
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
TMP = os.path.join(os.environ["LOCALAPPDATA"], "Temp", "tdsync", "interop")
GODOT_DEFAULT = os.path.join(os.environ["LOCALAPPDATA"], r"Microsoft\WinGet\Packages\GodotEngine.GodotEngine_Microsoft.Winget.Source_8wekyb3d8bbwe\Godot_v4.7.2-stable_win64_console.exe")
EXCLUDE_DIRS = {".backups", ".sync", ".history", ".pocketlog-inbox"}

ADAPTER = '''extends RefCounted
## Minimal TapeDeck adapter for TrainLog's GDScript engine (interop test only).
const APP := "tapedeck"
const APP_TITLE := "TapeDeck"
func excludes() -> Array: return [".bleedref*"]
func has_view(_rel: String) -> bool: return false
func view(_rel: String, bytes: PackedByteArray) -> PackedByteArray: return bytes
func apply_incoming(_rel: String, incoming: PackedByteArray, _current: PackedByteArray) -> PackedByteArray: return incoming
func is_mergeable(rel: String) -> bool: return rel.get_file() == "book.json"
func merge(_rel: String, _b: PackedByteArray, _l: PackedByteArray, _r: PackedByteArray, _ctx: Dictionary = {}) -> Dictionary: return {"ok": false}
func conflict_copy_bytes(_rel: String, bytes: PackedByteArray) -> PackedByteArray: return bytes
func register_conflict_copy(_root: String, _copy: String, _orig: String) -> Array: return []
func is_starter_library(_root: String) -> bool: return true
func combine_probe_paths(_m: Dictionary) -> Array: return []
func prepare_combine(_root: String, _books: Dictionary) -> Array: return []
func conflict_notice(n: int) -> String: return "" if n == 0 else "%d conflicts" % n
'''

DRIVER = '''extends SceneTree
## client <phone_root> <state_dir> <port> <code> <result_file> <edit_rel> <stop_file>
## host <pc_root> <state_dir> <port> <code> <ready_file> <stop_file>
var Adapter = preload("res://adapter_tapedeck.gd")

func _initialize() -> void:
\tcall_deferred("_run")

func _run() -> void:
\tvar a := OS.get_cmdline_user_args()
\tif a.size() > 0 and a[0] == "client":
\t\tawait _client(a)
\telif a.size() > 0 and a[0] == "host":
\t\tawait _host(a)
\tquit()

func _brief(r: Dictionary) -> Dictionary:
\treturn {"ok": r.ok, "up": r.up, "down": r.down, "deleted": r.deleted, "merged": r.merged, "conflicts": r.conflicts, "error": r.error, "message": r.message}

func _client(a: Array) -> void:
\tvar root: String = a[1]
\tvar state: String = a[2]
\tvar port := int(a[3])
\tvar pairing := SyncPairing.new(state.path_join("sync_pairs.json"), state.path_join("sync_device.json"), "GDScript Phone")
\tvar client := SyncClient.new()
\tget_root().add_child(client)
\tclient.setup(root, Adapter.new(), pairing)
\tclient.timeout_ms = 30000
\tvar lines: Array = []
\tvar p: Dictionary = await client.pair("127.0.0.1", port, a[4])
\tlines.append(JSON.stringify({"step": "pair", "ok": p.ok, "error": p.error, "peer": p.get("peer_id", ""), "name": p.get("name", "")}))
\tif p.ok:
\t\tvar r: Dictionary = await client.sync("127.0.0.1", port, p.peer_id, "take_remote")
\t\tlines.append(JSON.stringify({"step": "sync1", "result": _brief(r)}))
\t\tif r.ok:
\t\t\tvar f := FileAccess.open(root.path_join(a[6]), FileAccess.READ_WRITE)
\t\t\tf.seek_end()
\t\t\tf.store_string("\\nedited on the GDScript client\\n")
\t\t\tf.close()
\t\t\tr = await client.sync("127.0.0.1", port, p.peer_id)
\t\t\tlines.append(JSON.stringify({"step": "sync2", "result": _brief(r)}))
\tvar out := FileAccess.open(a[5], FileAccess.WRITE)
\tout.store_string("\\n".join(lines) + "\\n")
\tout.close()
\tFileAccess.open(a[7], FileAccess.WRITE).close()

func _host(a: Array) -> void:
\tvar pairing := SyncPairing.new(a[2].path_join("sync_pairs.json"), a[2].path_join("sync_device.json"), "GDScript PC")
\tvar host := SyncHost.new()
\tget_root().add_child(host)
\thost.setup(a[1], Adapter.new(), pairing)
\thost.discovery_port = -1
\thost.request_done.connect(func(m, t, s): print("GODOT HOST %s %s -> %d" % [m, t, s]))
\tvar err := host.start(int(a[3]), "127.0.0.1")
\tpairing.code = a[4]
\tpairing.attempts_left = 5
\tvar f := FileAccess.open(a[5], FileAccess.WRITE)
\tf.store_string("%d %d" % [err, host.port])
\tf.close()
\tvar t0 := Time.get_ticks_msec()
\twhile not FileAccess.file_exists(a[6]) and Time.get_ticks_msec() - t0 < 300000:
\t\tawait process_frame
\thost.stop()
'''


def tree(root):
    out = {}
    for d, dirs, files in os.walk(root):
        rel_dir = os.path.relpath(d, root).replace("\\", "/")
        if rel_dir == ".":
            rel_dir = ""
        dirs[:] = [x for x in dirs if x not in EXCLUDE_DIRS]
        for f in files:
            if f.endswith((".sync-tmp", ".sync-bak", ".tmp", ".bak")) or f.startswith(".bleedref") or f in ("desktop.ini", ".DS_Store", "Thumbs.db"):
                continue
            p = os.path.join(d, f)
            out[(rel_dir + "/" + f).lstrip("/")] = hashlib.sha256(open(p, "rb").read()).hexdigest()
    return out


def make_library(root, wav_mb):
    for title, songs in (("First Light", 1), ("Night EP", 2)):
        book = os.path.join(root, title)
        os.makedirs(os.path.join(book, "Song 01", "audio"), exist_ok=True)
        json.dump({"format": 1, "id": "id-" + title.replace(" ", "-").lower(), "title": title, "kind": "single" if songs == 1 else "ep",
                   "colour": 0, "tempo": 120.0, "beatsPerMeasure": 4, "beatUnit": 4,
                   "songs": [{"id": f"s{i}", "title": f"Song {i}", "folder": f"Song {i:02d}"} for i in range(1, songs + 1)]},
                  open(os.path.join(book, "book.json"), "w"), indent=2)
        open(os.path.join(book, "Song 01", "song.dawproj"), "w").write('{"version": 2, "sources": ["audio/take 1.wav"]}\n')
        with open(os.path.join(book, "Song 01", "audio", "take 1.wav"), "wb") as f:
            f.write(os.urandom(wav_mb * 1024 * 1024 if title == "Night EP" else 50000))
    open(os.path.join(root, "desktop.ini"), "w").write("x")


def compare(name, a, b, results):
    ta, tb = tree(a), tree(b)
    same = ta == tb and len(ta) > 0
    results.append((name + ": libraries identical (%d files)" % len(ta), same,
                    "" if same else "only A %s, only B %s, differ %s" % (sorted(set(ta) - set(tb)), sorted(set(tb) - set(ta)),
                                                                        sorted(k for k in ta if k in tb and ta[k] != tb[k]))))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--godot", default=GODOT_DEFAULT)
    ap.add_argument("--logbook", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logbook"))   # (the TrainLog repo next to this one)
    ap.add_argument("--exe", default=os.path.join(REPO, "build", "TapeDeck_artefacts", "Release", "TapeDeck.exe"))
    ap.add_argument("--wav-mb", type=int, default=8)
    args = ap.parse_args()
    shutil.rmtree(TMP, ignore_errors=True)
    proj = os.path.join(TMP, "godot")
    os.makedirs(os.path.join(proj, "sync"))
    for f in ("sync_manifest.gd", "sync_plan.gd", "sync_merge.gd", "sync_pairing.gd", "sync_host.gd", "sync_client.gd"):
        shutil.copy(os.path.join(args.logbook, "scripts", "sync", f), os.path.join(proj, "sync", f))
    open(os.path.join(proj, "project.godot"), "w").write('config_version=5\n\n[application]\nconfig/name="tdsync interop"\n')
    open(os.path.join(proj, "adapter_tapedeck.gd"), "w").write(ADAPTER)
    open(os.path.join(proj, "interop.gd"), "w").write(DRIVER)
    subprocess.run([args.godot, "--headless", "--path", proj, "--import"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=180)
    results = []

    # ---- A: GDScript client -> TapeDeck host
    a = os.path.join(TMP, "A")
    pc, phone = os.path.join(a, "pc", "TapeDeck Library"), os.path.join(a, "phone", "TapeDeck Library")
    make_library(pc, args.wav_mb)
    os.makedirs(phone)
    stop = os.path.join(a, "stop")
    host = subprocess.Popen([args.exe, "--ui-sync-host=%s|%s|135790|47931|%s" % (pc, os.path.join(a, "pc_state"), stop)],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, text=True)
    port = None
    t0 = time.time()
    while time.time() - t0 < 30:
        line = host.stdout.readline() if host.stdout else ""
        if line.startswith("SYNC_HOST_READY"):
            port = int(line.split()[1])
            break
    results.append(("A: TapeDeck host listening", port is not None, str(port)))
    if port:
        res_file = os.path.join(a, "client_result.txt")
        g = subprocess.run([args.godot, "--headless", "--path", proj, "--script", "res://interop.gd", "--", "client", phone,
                            os.path.join(a, "phone_state"), str(port), "135790", res_file, "Night EP/Song 01/song.dawproj", stop],
                           capture_output=True, text=True, timeout=300)
        open(stop, "w").close()
        host_log = host.communicate(timeout=30)[0]
        open(os.path.join(a, "host_log.txt"), "w").write(host_log)
        open(os.path.join(a, "godot_log.txt"), "w").write(g.stdout + g.stderr)
        steps = [json.loads(l) for l in open(res_file).read().splitlines() if l.strip()] if os.path.exists(res_file) else []
        by = {s["step"]: s for s in steps}
        results.append(("A: GDScript client pairs with TapeDeck host (RSA secret decrypts in mbedtls)", by.get("pair", {}).get("ok", False), json.dumps(by.get("pair"))))
        s1 = by.get("sync1", {}).get("result", {})
        results.append(("A: first sync take_remote", s1.get("ok", False) and s1.get("down") == 6, json.dumps(s1)))
        s2 = by.get("sync2", {}).get("result", {})
        results.append(("A: edit on the GDScript side goes up", s2.get("ok", False) and s2.get("up") == 1, json.dumps(s2)))
        compare("A", pc, phone, results)
    else:
        host.kill()

    # ---- B: TapeDeck client -> GDScript host
    b = os.path.join(TMP, "B")
    pc, phone = os.path.join(b, "pc", "TapeDeck Library"), os.path.join(b, "phone", "TapeDeck Library")
    make_library(pc, args.wav_mb)
    os.makedirs(phone)
    ready, stop = os.path.join(b, "ready"), os.path.join(b, "stop")
    # (Godot's output goes to a file: with a pipe the headless Godot host stalls before its first frame)
    glog_file = open(os.path.join(b, "godot_host_log.txt"), "w")
    gh = subprocess.Popen([args.godot, "--headless", "--path", proj, "--script", "res://interop.gd", "--", "host", pc,
                           os.path.join(b, "pc_state"), "47932", "246802", ready, stop],
                          stdout=glog_file, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    t0 = time.time()
    while not os.path.exists(ready) and time.time() - t0 < 120:
        time.sleep(0.2)
    time.sleep(0.3)
    info = open(ready).read().split() if os.path.exists(ready) else ["-1", "0"]
    gport = int(info[1])
    results.append(("B: GDScript host listening", info[0] == "0" and gport > 0, " ".join(info)))
    res_file = os.path.join(b, "client_result.txt")
    c = subprocess.run([args.exe, "--ui-sync-client=%s|%s|127.0.0.1|%d|246802|take_remote|%s|Night EP/Song 01/song.dawproj"
                        % (phone, os.path.join(b, "phone_state"), gport, res_file)],
                       capture_output=True, text=True, timeout=300, stdin=subprocess.DEVNULL)
    open(stop, "w").close()
    try:
        gh.wait(timeout=30)
    except subprocess.TimeoutExpired:
        gh.kill()
    glog_file.close()
    open(os.path.join(b, "client_log.txt"), "w").write(c.stdout + c.stderr)
    steps = [json.loads(l) for l in open(res_file).read().splitlines() if l.strip()] if os.path.exists(res_file) else []
    by = {s["step"]: s for s in steps}
    results.append(("B: TapeDeck client pairs with GDScript host (mbedtls secret decrypts here; SPKI PEM parsed by mbedtls)",
                    by.get("pair", {}).get("ok", False), json.dumps(by.get("pair"))))
    s1 = by.get("sync1", {}).get("result", {})
    results.append(("B: first sync take_remote", s1.get("ok", False) and s1.get("down") == 6, json.dumps(s1)))
    s2 = by.get("sync2", {}).get("result", {})
    results.append(("B: edit on the TapeDeck side goes up", s2.get("ok", False) and s2.get("up") == 1, json.dumps(s2)))
    compare("B", pc, phone, results)

    fails = 0
    for name, ok, detail in results:
        fails += 0 if ok else 1
        print(("PASS " if ok else "FAIL ") + name + ("  [" + detail + "]" if detail and not ok else ""))
    print("INTEROP PASS %d FAIL %d" % (len(results) - fails, fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
