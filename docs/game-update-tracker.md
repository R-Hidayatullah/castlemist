# Game Update Tracker

**Tools > Game Update Tracker...** compares two saved observations of the game
archive. It works offline, does not run or modify GW2, and does not alter the
archive index or the existing chat-link decoder cache. Close the game and
launcher before capturing, so neither is writing `Gw2.dat`.

## First capture (before a game update)

1. Open the main `Gw2.dat` and its **completed** current `gw2index` database.
   Build or refresh it via **File > Build Index DB from .dat...** if necessary.
2. Open the tracker. Leave **Baseline file** blank. Enter an optional build
   label (e.g. the local client's build number), then **Capture / Compare**.
3. Use **Save current...** to create a `.cmupd` file. Keep this outside the
   build tree, for example `Documents/GW2 snapshots/build-<number>.cmupd`.
   Each file is a versioned, checksummed metadata snapshot, not a copy of DAT.
   Existing snapshot files are never intentionally overwritten.

## After GW2 updates

1. Close GW2 and its launcher; refresh the index using the updated archive.
   Wait for indexing to finish and reopen the DAT/index in Castlemist.
2. In the tracker, browse to the previous `.cmupd` in **Baseline file**.
   Enter the updated local build label and press **Capture / Compare**.
3. Choose `Content: chat-link types`, `Content: all types`, or `Assets: File IDs`.
   Filter Added / Modified / Removed. Search by numeric ID, type (e.g. `MODL`,
   `texture`, `skin`), cached content name, or paste a basic `[&...]` link.
   A chat-link search in the asset view filters to the changed File IDs with
   that direct owner. Item links with optional skin/upgrade fields search the
   base item, not the override. The list groups statuses, not release dates.
4. In the content view, select an object to see its direct old/current asset
   references. Select a File ID and click **Open asset** (or double-click the
   reference) to preview it in the main browser. In the asset view, select a
   File ID to see its direct content owners. Select an owner to copy its link;
   without a selected owner, **Copy chat link(s)** copies all supported owner
   links separated by newlines. Historical links may not resolve in game.
5. Save the current capture as another `.cmupd` for the next update. Keep older
   snapshots to compare any two observations. No previous snapshot means no
   historical delta; the first capture is not marked as a new-content release.

Build labels are user supplied, not inferred from numeric File IDs or the
public API. The title also shows the actual UTC capture time. The public build
endpoint describes the live service and need not match a locally installed DAT.
Cached names, if available from the loaded index/catalog, are hints only; this
feature does not make any live API requests or claim public availability.

## Comparison rules and coverage

- Assets: fresh File ID table + used MFT rows (including linked streams). The
  stable key is File ID, not Base ID. Each stream contributes its ID, stored
  size, CRC and auxiliary header length (`extraBytes`). Physical offset and Base ID changes
  alone do not count. Two aliases for the same Base ID remain two File IDs.
  Metadata differences are **potential** payload changes: recompression can
  change metadata without altering decompressed bytes, CRC collisions are
  possible, and metadata may not describe every change. This is deliberately
  not a full payload-hashing pass over tens of GB of archive data.
- The index is read-only and every current MFT row's offset, size, CRC and
  auxiliary header length must match its indexed row before its `cntc` classification
  is used. A mismatch/incomplete index fails capture instead of silently using
  stale rows. Trailing rows from an older, larger MFT are ignored. The File ID
  map is always read from the archive, not the index. Read/decode errors on used
  indexed entries are counted as unclassified coverage; an unclassified entry
  could hide a `cntc` pack.
- Objects: decode the root `cntc` (File ID 1282830) and each indexed current
  `cntc` pack. Use the shared file table to resolve zero-based file indices.
  Include records without asset references. Item (35), outfit (51), and skin
  (66) use their public `data_id` (+40); other types use the parser's `uid`.
  Multiple serialized records with the same key are combined deterministically.
  Fingerprint the serialized record bytes (zero file-index fixups, then hash
  resolved file IDs in slot order), and compare the set of resolved File IDs.
  This is not a normalized semantic diff of every fixup/string/localization:
  other serialized layout changes can cause false positives. Missing/invalid
  IDs, skipped records, unresolved references and unclassified index entries
  are reported; apparent removals can reflect coverage changes. Invalid known
  packs abort the capture. DAT size/mtime are checked before accepting it.
- Content is marked modified when its record fingerprint, direct references,
  or any directly referenced File ID's metadata changed. This is an association,
  not proof that a particular appearance or text changed. Transitive model,
  material, texture, sound and localization dependency traversal is not yet
  implemented; a raw asset with no direct `cntc` owner has no generated link.
- Basic quantity-one item (0x02), skin (0x0A), and outfit (0x0B) links use a
  verified 24-bit public ID and reserved zero byte. Other types are visible
  with their internal UID but do not receive guessed chat links. A syntactically
  valid link may be unpublished, removed, or otherwise unusable in the client.
- `CMUPD001` snapshots store the label/time, archive size, coverage counters,
  sorted File-ID metadata, and sorted content fingerprints/references. The
  noncryptographic FNV checksum detects ordinary corruption/truncation. Save
  uses a temporary `.part` then renames; cancellation removes the partial file.
  A worker owns each capture/load/save/compare and cooperatively checks cancel.

## Tests

```cmd
cmake --preset debug
cmake --build --preset debug
build\debug\bin\cm_test_db.exe update_tracker
build\debug\bin\cm_test_format.exe encodes_plain_item_skin_and_outfit_links
build\debug\bin\cm_test_core.exe packfile
```

The synthetic archive tests include index mismatch, File ID/base relocation,
root-table index reordering, a secondary stream change, an unreferenced item,
a direct skin owner, added/removed references and records, save/load round trip,
checksum/truncation rejection, and cancellation. Live retail DAT and Windows UI
smoke tests are still needed: capture/save a baseline, compare against itself
(expect zero changes), then compare after a game patch and paste a generated
item or skin link into the game chat input to check its resolution.
