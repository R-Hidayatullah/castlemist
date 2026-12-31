# Generating the data files

castlemist starts without these files. The v0.8.0 data pack supplies a
structure template. Extract it beside the app or generate your own below.
Keep your archive and generated databases together across updates.

| File relative to the application folder | Source | Enables |
| --- | --- | --- |
| `dumps/packfile/gw2_packfile.json` | Data pack or `gw2dat_cli gen-template` | Model, map and material layouts |
| `dumps/index/gw2_index.db` | **File > Build Index DB from .dat** or `gw2index` | Type filters, fast searches, NPC Browser and update snapshots |
| `dumps/index/gw2_names.db` | [gw2names](research/asset-names.md) | Additional names, model hints and Homestead references |
| `dumps/gw2_data/` | [Public API import](../README.md#find-models-by-name) | Named assets, equipment types, palettes and map references |
| `dumps/character.json` | [Character export](../README.md#load-an-equipped-gw2-character) | A local equipment preview |
| `dumps/strs/textkeys.csv` and `dumps/strs/strs_textbase.csv` | Optional local data | Readable packed strings where data is available |
| `dumps/binaries/bink2w64.dll` | Your local installation | Bink movie playback |

Examples use PowerShell from a source checkout. If you extracted the tools
ZIP, skip the build commands and replace `.\build\release\bin\` with `.\`.
Use your installed game path in place of `C:\Games\Guild Wars 2`.

## 1. The struct template — `gw2_packfile.json`

### What it is

GW2 packfiles are tightly packed structs with no field names on disk. The
client carries a **reflection table** describing every chunk version:
`chunk_info` records pointing at descriptor arrays that name each field and its
kind. `gw2_packfile.json` is that table, dumped.

Without it the extractor can still tell that an entry *is* a MODL — the `PF`
header and the `GEOM` chunk are structural — but it cannot walk the geometry.

### Schema

```json
{
  "format": "gw2packfile",
  "pointerSize": 64,
  "chunks": { "MODL": { "70": "ModelFileDataV70" } },
  "types":  { "ModelFileDataV70": { "fields": [ { "name": "...", "kind": "..." } ] } }
}
```

Field kinds:

| Group | Kinds |
|-------|-------|
| Fixed-size primitives | `byte byte3 byte4 byte16 word word3 dword dword2 dword4 qword float float2 float3 float4 double fileref token32 token64` |
| Pointer-width data | `filename wchar_ptr char_ptr` |
| Composite | `struct` (+`type`), `array` (+`element`,`count`), `array_ptr` (+`element`), `ptr_array_ptr` (+`element`), `ptr` (+`target`), `variant` (+`alternatives`) |

`array_ptr` is `{u32 count, ptr rel}` where `rel` is relative to **itself**
(field + 4), not to the chunk.

`variant` (reflection field id 0x1C) is `{u32 index, ptr rel}`, laid out like
`array_ptr`: `rel` points at one instance of the struct named
`alternatives[index]`, or is 0 for none. `alternatives` is an array of type
names.

### How to regenerate it

The CLI reads the reflection table from your installed game executable.
Back up custom schemas before replacing them.

```powershell
New-Item -ItemType Directory -Force .\dumps\packfile | Out-Null
.\build\release\bin\gw2dat_cli.exe gen-template --exe "C:\Games\Guild Wars 2\Gw2-64.exe" --out .\dumps\packfile\gw2_packfile.json
```

See the [template guide](struct-template.md) for alternatives. The CLI and
Ghidra script preserve `variant` fields. The IDA script writes them as `dword`.

With IDA Pro and a Guild Wars 2 x64 IDB (ASLR disabled makes the addresses
stable):

```
IDA  ->  File  ->  Script file...  ->  tools/structs/gen_gw2_json.py
```

It writes `gw2_packfile.json` next to the IDB. Move it to
`dumps/packfile/gw2_packfile.json`.

The companion `tools/structs/dump_gw2_structs.py` writes the same reflection
data as readable text, for building the 010 Editor templates in
`tools/templates/` -- useful when checking a field layout by hand.

### When to regenerate

After a game patch that changes a chunk version. Symptoms: models that used to
load now come up empty, or a chunk shows a version number with no struct
variant in `gw2index`'s output.

### Loading it

Automatic at startup, or **File → Load Struct JSON…**. Reloading is safe while
a background extraction is in flight: `gw2tpl` hands out a `shared_ptr`
snapshot, so an in-progress read keeps the template it started with.

---

## 2. The index database — `gw2_index.db`

### What it is

The SQLite index describes the archive you scanned. Refresh it after a game
patch and before comparing updates or resolving assets. Allow the first
refresh from v0.5.0 to finish, as `decode-v3` invalidates older fingerprints.

### Building the indexer

```powershell
cmake --preset release
cmake --build --preset release --target gw2index gw2dat_cli gw2names
```

### Indexing an archive

In the app, choose **File > Build Index DB from .dat** and select the existing
database to update it. The equivalent commands for a typical setup are below.

```powershell
New-Item -ItemType Directory -Force .\dumps\index | Out-Null
.\build\release\bin\gw2index.exe --dat "C:\Games\Guild Wars 2\Gw2.dat" --out .\dumps\index\gw2_index.db --template .\dumps\packfile\gw2_packfile.json
```

Use `--threads N` to set the worker count. Unchanged rows are normally
skipped. Use `--full` to rescan everything, for example after changing
the template without changing the archive.

### Optional imports

After indexing, import the current manifest groups from your own `Local.dat`
for [asset ID searches](../README.md#browse-asset-manifests). The second
command imports an existing public API dump. Run each independently.

```powershell
.\build\release\bin\gw2index.exe --out .\dumps\index\gw2_index.db --local-dat "$env:APPDATA\Guild Wars 2\Local.dat"
.\build\release\bin\gw2index.exe --out .\dumps\index\gw2_index.db --api-dir .\dumps\gw2_data
```

For [Homestead XML](research/homestead-layout.md), include `maps` and
`homestead/decorations` or build a matching `gw2_names.db`. The catalog
builder needs a fresh output path. Keep a backup of the previous file.

### Schema

The main tables include the following columns.

```text
entries(base_id PK, offset, size, comp_flag, crc, mft_usize, fingerprint,
        actually_compressed, size_stripped, size_final, uncompressed_size,
        magic, type, container, error)
file_ids(file_id PK, base_id)
chunks(base_id, seq, fourcc, version, struct_variant, chunk_size)
meta(key, value)              -- 'dat_path' is the archive it was built from
```

`comp_flag` holds the length of the auxiliary header. Check `error` before
using `actually_compressed` or `uncompressed_size`. The [index notes](research/gw2index-tool.md)
explain how to read these fields. See also the [texture tables](texture-index.md).

`uncompressed_size` was added later. `castlemist::db` falls back to
`size_final` when a database predates it, so old indexes keep working.

### Loading it

**File → Open Index DB…**, or automatically at startup. Opening an index also
opens the archive recorded in `meta.dat_path`, so previews work immediately.

### Querying it outside the browser

`mcp/gw2index/` is an MCP server over the same database: `idx_stats`,
`idx_lookup`, `idx_query`, `idx_find_chunk`, `idx_chunk_variants`. See
[`mcp/README.md`](../mcp/README.md).

---

## 3. String keys — `textkeys.csv` and `strs_textbase.csv`

### What they are

`strs` string tables hold two kinds of record. Raw UTF-16 records
(`baseChar == 0`, `rangeBits == 16`) decode byte-exactly. **Packed** records are
bit-packed and RC4-encrypted with a per-`textId` 8-byte key that exists only in
the running client's memory — no key, no text.

- `textkeys.csv` — `textId,key8_hex`, captured from a live client.
- `strs_textbase.csv` — `fileId,baseTextId`, derived from the TextPackManifest
  for all five languages. A record's global `textId` is
  `baseTextId + recordIndex`, which is how a record finds its key.

### How to regenerate them

Attach to a running client to capture the keys:

```bash
python tools/strs/gw2_capture_textkeys.py
```

Then walk the txtm manifests for the base ids:

```bash
python tools/strs/strs_decode.py
```

Both write into `dumps/strs/`.

### Loading them

Automatic at startup, or **File -> Load String Keys...**. Records whose key was
never captured stay flagged `<no key>` in the string table rather than showing
wrong text.

---

## 4. The Bink runtime -- `bink2w64.dll`

It lives *inside* the dat: BINARIES `MZx`, baseId 140117 / fileId 1247272.
Extract it with `gw2dat_cli` (or copy it out of the game directory) into
`dumps/binaries/`. `GW2_BINK_DLL` overrides the location.

Every entry point is resolved with `GetProcAddress`, so its absence only
disables playback.

The shipped DLL is **2.7p** and castlemist builds against the **2.7d** headers
in `external/bink2-2.7d/`, because that is the ABI it matches. Do not swap in
the newer SDK headers -- see `external/bink2-2.7d/README.md`.
