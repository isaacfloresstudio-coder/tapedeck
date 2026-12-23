# Suite sync: PC <-> phone over Wi-Fi (shared spec, v1)

One protocol for TrainLog, InkWell and TapeDeck. No cloud, no account, no third-party app. The PC app is the
host; the phone app is the client. Built first in TrainLog (Godot), copied to InkWell (Godot), then
re-implemented in TapeDeck (JUCE, C++) against the same wire format and the same test vectors.

## 1. What syncs
The **library folder**, file by file, as relative paths with `/` separators:
- TrainLog: `Documents/Logbook/...` (pages `.md`, `book.json`, `.logbook/state.json`); InkWell: `Documents/InkWell/...`;
  TapeDeck: `Documents/TapeDeck Library/...` (`book.json`, `Song NN/song.dawproj`, `Song NN/audio/*.wav`).
- **Never synced:** `.backups/`, `.sync/`, `.history/` and page-history folders (history is per device), `.pocketlog-inbox/`,
  `*.tmp`, `*.bak`, hidden OS files (`desktop.ini`, `.DS_Store`, `Thumbs.db`). Each app lists its own extra excludes
  in one constant (`SYNC_EXCLUDE`). Device-only settings (window size, UI scale, last open page) stay in `user://`
  or are excluded by key (see 5).

## 2. Identity and pairing
- `<library>/.sync/library.json`: `{"library_id": <uuid>, "device_id": <uuid>, "device_name": "PC" | "Phone"}`. Created
  on first use. `device_id` is per install (stored in `user://sync_device.json`, NOT in the library, so a copied
  folder doesn't clone a device).
- **Pairing (once):** on the PC, SETTINGS > SYNC WITH PHONE starts the host and shows a 6-digit code and the PC's
  name. On the phone, SYNC opens a screen that finds hosts on the Wi-Fi by UDP broadcast (port 47810, message
  `SUITE-SYNC?<app>`; the PC answers `SUITE-SYNC!<app>|<name>|<tcp port>|<library_id>`) and lists them; the user taps
  the PC and types the code. The phone sends `HMAC-SHA256(code, phone_nonce|pc_nonce)`; on success the PC issues a
  random 32-byte `pair_secret` stored on both sides in `user://sync_pairs.json` keyed by peer `device_id`. Later
  syncs authenticate every request with `X-Sync-Auth: HMAC-SHA256(pair_secret, method|path|body_sha256|ts)` and
  `X-Sync-Ts` (rejected if more than 5 min off). Code attempts: 5 then a new code.
- An app only pairs with the **same app** (`<app>` = `trainlog` | `inkwell` | `tapedeck`).
- **First sync of a pair** (no shared base yet) asks once, on the phone:
  - `USE THE PC'S LIBRARY ON THIS PHONE` (default when the phone library is empty or only starter books),
  - `USE THIS PHONE'S LIBRARY ON THE PC`,
  - `COMBINE BOTH` (every file is a three-way merge with an empty base, so differing files become conflicts and
    app-level merges (4) apply; TrainLog singleton books are matched by kind).
  The side that is replaced is first copied to `<library>/.backups/before-first-sync <timestamp>/`. Afterwards both
  sides adopt one `library_id`.

## 3. The sync (three-way, per file)
Each side keeps, per paired peer, the **base**: `<library>/.sync/base-<peer_device_id>.json` =
`{path: sha256}` as of the last successful sync with that peer.
1. Phone requests the PC's manifest `GET /manifest` -> `{path: {sha256, size, mtime}}` (sha cached by size+mtime in
   `.sync/hashcache.json` so audio isn't re-hashed).
2. Phone computes its own manifest and, for every path in local ∪ remote ∪ base:
   | local vs base | remote vs base | action |
   |---|---|---|
   | same | same | nothing |
   | same | changed | take remote (download) |
   | changed | same | give local (upload) |
   | changed | changed, equal to local | nothing (record base) |
   | changed | changed, different | **conflict** (4) |
   | deleted (in base, not local) | same | delete remote |
   | same | deleted | delete local |
   | deleted | changed | take remote (an edit beats a delete) |
   | changed | deleted | give local (an edit beats a delete) |
   | deleted | deleted | nothing |
3. Transfers: `GET /file?p=<path>` and `PUT /file?p=<path>` (body = bytes, header `X-Sha256`), `DELETE /file?p=<path>`.
   Every write lands in `<path>.sync-tmp` then renames over the target (atomic on both OSes). A deleted file goes to
   `<library>/.backups/sync-deleted <date>/<path>`, never straight to nothing.
4. Both sides write the new base only after every transfer succeeded (`POST /commit` with the new base map).
   An interrupted sync leaves the old base, so the next sync simply redoes it.
5. The PC app applies changes while it is open: after a sync it reloads changed books (not just the open page) and
   reopens the open page if it changed and isn't being edited. If the open page has unsaved edits, the incoming
   version is written as a conflict copy instead of overwriting.

## 4. Conflicts and app-level merges
- Default conflict rule: keep the local file and write the remote one next to it as
  `<name> (conflict <PeerName> <yyyy-mm-dd>).<ext>`; register it in the book like any page so it is visible, and show
  a notice: `2 pages changed on both. Both versions are kept: compare and delete the one you don't want.`
- **Index/metadata files are merged, not conflicted** (each app implements `merge_json(path, base, local, remote)`):
  - `book.json`: page list = union by page `id`, order from the side whose `book.json` changed (local if both),
    a page in base but missing on one side = deleted there; other fields last-changed-wins by side.
  - TrainLog `.logbook/state.json`: per top-level key three-way; device-only keys (`last_page`, `window`, UI scale)
    never synced.
  - TapeDeck `book.json`: songs union by `id`.
- **TrainLog day pages** (`Training/yyyy-mm-dd.md`) changed on both sides: line-level three-way merge (diff3). Clean
  merges are applied silently; overlapping hunks fall back to the conflict copy. This fixes the duplicated-sets bug
  (the same page is matched by path because both sides share one Training book after first sync).
- Audio files (`.wav`) are write-once and never conflict-merged; a different file at the same path is a conflict copy.

## 5. Phone UI (all apps)
- Shelf top bar on the phone: **SYNC** (shows `last synced 2 min ago` under it in the shelf footer). One tap: finds
  the paired PC (broadcast, then last known IP), syncs, shows `SYNCED: 3 up, 5 down` or the error in plain words
  (`Can't find your PC. Is TrainLog open on it and on the same Wi-Fi?`). Progress bar for big transfers (TapeDeck).
- PC: SETTINGS > SYNC WITH PHONE shows the code, paired phones (FORGET), and `Keep sync on while TrainLog is open`
  (default ON after pairing; the host listens only while the app is open). The PC library footer shows
  `phone synced 2 min ago`.
- Windows asks once to allow the app on private networks (firewall); say so on the pairing screen.

## 6. Packs stay
`.logbook` / `.inkbook` / `.tdbook` remain for backups and sharing with other people, under one word: **SEND** (shelf
top bar, next to IMPORT, sends the selected book). Pack import uses the same app-level merges (4) and conflict copies
instead of silently dropping the older text; TrainLog matches Training/Notes by kind.

## 7. Tests (shared vectors)
`tests/sync/vectors.json`: cases of (base, local, remote) manifests -> expected action list, including every row of
the table, rename = delete + add, both-deleted, edit-vs-delete, first sync in each mode. Every implementation runs
them. Plus a loopback test that runs host and client in one process on 127.0.0.1 with two temp libraries and checks
the final folders byte for byte, an interrupted-sync test, an auth-failure test, and (TrainLog) the reproduced
double-set case.

## Implementation notes (TrainLog engine, `scripts/sync/`)
Layout: generic `sync_manifest.gd` (walk, excludes, hash cache, atomic writes, sync-deleted), `sync_plan.gd`
(table + first-sync modes, pure), `sync_merge.gd` (diff3, JSON three-way helpers), `sync_pairing.gd` (identity,
pair store, code, handshake, signing, UDP discovery), `sync_host.gd`, `sync_client.gd`; the only app-specific file is
`sync_adapter_trainlog.gd` (InkWell copies it; TapeDeck implements the same hooks: `APP`, `APP_TITLE`, `excludes`,
`has_view`/`view`, `apply_incoming`, `is_mergeable`/`merge`, `conflict_copy_bytes`, `register_conflict_copy`,
`is_starter_library`, `combine_probe_paths`/`prepare_combine`, `conflict_notice`). Where the build differs from or
adds to the text above:
- **Request signing** adds a nonce: `X-Sync-Nonce` and `X-Sync-Auth = HMAC(secret, method|target|body_sha256|ts|nonce)`,
  `target` = the request target exactly as sent (path + URI-encoded query). Without it two identical requests in
  the same second sign the same and the host's replay guard (a signature is accepted once) would refuse the second.
  Responses are signed too: `X-Sync-Auth = HMAC(secret, "resp"|status|request_auth|body_sha256)`; the client accepts
  only signed 200s.
- **Pairing never sends the secret in clear.** `/pair/start` carries the phone's RSA-2048 public key; the proof binds
  it: `HMAC(code, phone_nonce|pc_nonce|sha256(public_key))`. The PC answers with the 32-byte secret RSA-encrypted
  plus its own proof `HMAC(code, "pc"|pc_nonce|phone_nonce|sha256(public_key))`. Limit: a 6-digit code can be
  brute-forced offline from a captured proof, so an active attacker on the Wi-Fi *during pairing* could still sit in
  the middle (Godot has no PAKE); a passive listener can't get the secret. Pairing closes after one success.
- **Endpoints added:** `GET /hello` (unsigned: app, device id/name, library id; used to match a discovered or
  last-known address to the paired PC), `POST /pair/start`, `POST /pair/finish`, `POST /backup` (PC-side
  before-first-sync copy). `PUT`/`DELETE /file` take `X-If-Sha256` (what the phone saw, `-` = nothing): 409 when the
  PC's file changed during the sync, and the phone re-plans that path. Default TCP port 47811 (any free port if
  taken; the UDP answer carries it). One request per connection, `Content-Length` only (no chunked).
- **Base content for diff3.** The base is hashes only, but a three-way line merge needs the base text: the phone
  keeps `.sync/objects/<sha256>` for mergeable files (pages, `book.json`, `state.json`), pruned to what some base
  still refers to. A missing object means an empty base (the COMBINE BOTH behaviour).
- **Rounds.** A sync repeats plan -> transfer (at most 5 rounds) until a plan comes back empty, then commits. Conflict
  copies and their `book.json` registration go up in the next round; `.json` files are handled last in a round so
  a `book.json` merge sees the registered copies. A local file that changed since the plan is left for the next round.
- **state.json device keys** use a "sync view": its manifest hash is of the file minus device keys (sorted JSON), and
  an incoming `state.json` keeps the receiving device's own keys. So the two files are equal in their shared keys,
  not byte for byte. Device keys: `last_book`, `last_page`, `recent`, `carets`, `window`, and inside `settings`:
  `ui_scale`, `font`, `size`, `sidebar`, `check_updates`, `rest_auto`. `settings` mixes the person's settings (units,
  bodyweight) with the device's, so it is merged per sub-key, not as one top-level value.
- **Pages merge their front matter first** (per key, `updated` = the later one), else every page edited on both
  sides would conflict on its `updated:` line. The text below is taken whole when only one side changed it;
  only Training day pages get diff3; other pages changed on both become conflict copies. diff3: insertions at the
  same spot are clean only when one is a prefix of the other (takes the longer); changes on adjacent lines conflict
  (as GNU diff3).
- **Conflict copies** get a new page `id` in their front matter (otherwise the library would hold two pages with one
  id) and are listed right after the original in `book.json`. The peer name is made file-name safe.
- **book.json:** when the two book ids differ (COMBINE BOTH) the PC's wins; two page entries for one file keep the
  ordering side's. A page deleted on one side and edited on the other comes back as a file (edit beats delete)
  while `book.json` drops its entry; `LogStore` re-lists an unlisted page file on load.
- **COMBINE BOTH** backs up *both* libraries (nothing is "replaced", but both get merged). Kind matching: the phone's
  Training/Notes/Progress folder is renamed to the PC's folder name (if that name is free) and its Training book
  takes the PC's id (`state.json` references follow), so same-day pages meet at one path. Default first-sync choice:
  USE THE PC'S LIBRARY when the phone has only starter content, else COMBINE BOTH.
- **Library identity:** the phone adopts the PC's `library_id` on every first sync (all modes). A sync where a base
  exists but the ids differ is refused ("The PC has a different library open..."), so a PC that switched library
  (SWITCH LIBRARY) can't make the phone delete everything.
- `.trash/` is a TrainLog `SYNC_EXCLUDE` (per device; sync deletes go to `.backups/sync-deleted <date>/`). `*.sync-tmp`
  and `*.sync-bak` (the Windows rename fallback) are excluded everywhere.
- Hash cache: a file modified in the last 2 s is always re-hashed (mtimes have 1-second resolution).
- The GDScript client reads a whole file into memory to upload it (HTTPClient can't stream a request body);
  downloads and the host's PUT bodies stream to disk. Fine for pages; TapeDeck's C++ client should stream.
- Android: the export preset has no INTERNET permission yet; sync needs it (the app only sends a broadcast and
  receives a unicast answer, so no multicast lock).
