# Sync interop: TapeDeck (C++) against TrainLog's GDScript engine

`python tools/sync_interop_test.py` runs TapeDeck's sync engine against the reference engine
(TrainLog `scripts/sync/*.gd`, Godot 4.7 headless) over real sockets on 127.0.0.1, both ways:

| run | phone (client) | PC (host) | checks |
|---|---|---|---|
| A | TrainLog `SyncClient` (GDScript) | TapeDeck `--ui-sync-host` | pair, first sync `take_remote` (6 files down incl. an 8 MB WAV), an edit goes up, both libraries identical |
| B | TapeDeck `--ui-sync-client` | TrainLog `SyncHost` (GDScript) | the same, the other way round |

Result (Dec 22 2026, feature/sync-core): **INTEROP PASS 10 FAIL 0**. So the byte formats match the
reference: manifest JSON, `X-Sync-*` request signing with the nonce, response signing, `X-If-Sha256`,
`/commit` base, the pairing handshake proofs, and the RSA wrapping of the pair secret
(TapeDeck's SPKI PEM is parsed by mbedtls, mbedtls PKCS#1 v1.5 ciphertext decrypts in TapeDeck, and the
reverse).

How it works:
- The GDScript files are **copied** from the logbook repo (read-only) into a throwaway Godot project
  under `%LOCALAPPDATA%\Temp\tdsync\interop\godot`, with a minimal duck-typed TapeDeck adapter
  (`APP = "tapedeck"`, `.bleedref*` excluded, no views, no merges) and a SceneTree driver. Godot needs
  one `--import` pass first so the `class_name`s register.
- `--ui-sync-host=<library>|<state dir>|<code>|<port>|<stop file>` runs TapeDeck's host on 127.0.0.1
  with a known code until the stop file exists (prints `SYNC_HOST_READY <port>`).
- `--ui-sync-client=<library>|<state dir>|<host>|<port>|<code>|<mode>|<result file>[|<edit rel>]`
  pairs, syncs with `<mode>`, optionally edits a file and syncs again; one JSON line per step.
- Options: `--godot <console exe>`, `--logbook <repo>`, `--exe <TapeDeck.exe>`, `--wav-mb N`.

Pitfall found: start the headless Godot **host** with stdout going to a file, not a pipe. With
`stdout=PIPE` it stalled before its first frame (nothing listened until the pipe was closed); the
client run with a pipe was fine.

Protocol notes (no mismatch found, but worth knowing when wiring the UI):
- Godot's `uri_encode` and TapeDeck's both encode `/` and space (`%2F`, `%20`); the host verifies the
  signature over the target exactly as sent, so the two encoders never need to agree byte for byte.
- TapeDeck has no "sync view" files, so a manifest sha256 is always the raw file hash.
- GDScript's client reads a whole file into memory to upload it; TapeDeck's streams (a 50 MB WAV
  added ~1 MB of private memory in `--ui-sync-selftest`).
