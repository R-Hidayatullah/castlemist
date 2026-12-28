# Homestead XML layout v1

## Evidence

Three user-supplied exports (Beach House WIP, Moonvale Cove, Rivendell) contain
705, 2000 and 2000 props respectively, all for map 1596 (Comosus Isle),
version 1, type 0. There are 449 distinct decoration IDs across the three
files and consistent names. All 4705 transforms match the grids below within
float32 conversion and six-decimal output rounding. These are observations,
not a claim about accepted import limits or the network bit layout.

```text
position = integer / 256
rotation[0,1] = integer * 2*pi/256 radians
rotation[2]   = integer * 2*pi/1024 radians
scale = (54 + 11*q)/252, q in [0,63]
```

The axis handedness, Euler composition order and conversion to renderer/world
coordinates still require native transform research. Do not infer these from
angle values alone. All 64 scale levels were observed. The count of 2000 in two
samples does not independently establish the maximum allowed by the game.

The December 25 executable `Gw2-64(4).exe`, SHA-256
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`,
contains these XML reader/writer references (image base `0x140000000`):

| VA | Evidence |
|---|---|
| 0x141494C74 | writer root Decorations |
| 0x141494C8F | version attribute, value 1 |
| 0x141494CAD | mapId |
| 0x141494CD8 | mapName |
| 0x141494CF3 | type |
| 0x141494D43 | prop |
| 0x141494D8D | id |
| 0x141494ED8 | name, when available |
| 0x141494F66 | pos, formatted with `%f %f %f` |
| 0x141494FD0 | rot, formatted with `%f %f %f` |
| 0x14149500F | scl, formatted with `%f` |
| 0x14149502C | optional payload element |
| 0x1414947A3 | reader id |
| 0x1414947B9 | reader pos |
| 0x1414947D6 | reader rot |
| 0x1414947F3 | reader scl; missing value defaults to float 1.0 |
| 0x141494856 | decoration lookup by ID and layout type |
| 0x1414948A3 | decoded in-memory record stride 0xF8 |
| 0x1414948EB | position at decoded record +0x08 |
| 0x1414948FB | rotation at +0x14 |
| 0x141494908 | scale at +0x20 |
| 0x141494910 | reads optional payload |
| 0x141494938 | reads payload pt |
| 0x141494965 | reads payload v |
| 0x141494989 | payload text decoding call, capacity argument 0xC8 |

The in-memory stride is not the serialized wire size. XML does not store
server-side ownership or a model file ID. The writer resolves names optionally.

## Decoration payloads

There are 22 nested payloads in the samples: 9 type 1 (custom sign or grave
marker text), 13 type 2 (armor display cases and mannequins), all version 1.
Every type 2 sample has four semicolon-separated fields. The first three are
Base64 blocks of 45, 28 and 56 bytes. The last is an animation token (12
`statuerelax`, one `statueattack`). The 28-byte block can be viewed as seven
little-endian uint32s and the 56-byte block as seven groups of four little-
endian uint16s. They are strong skin-ID/dye-ID candidates, not yet verified
against the game's field decoder or API catalog. The 45-byte appearance
block remains opaque. Do not substitute a guessed wardrobe template format.

## Offline tool

Requires Python 3.10+; standard library only. No API key needed.

```cmd
python tools\gw2_homestead.py inspect "Rivendell.xml"
python tools\gw2_homestead.py decode "Rivendell.xml" --out rivendell.json
python tools\gw2_homestead.py encode rivendell.json --out rivendell-roundtrip.xml
python tools\gw2_homestead.py payloads "Rivendell.xml" --out rivendell-payloads.json
python tools\gw2_homestead.py resolve "Rivendell.xml" --index dumps\index\gw2_index.db --out rivendell-models.json
python tools\gw2_homestead.py translate "Beach House Wip.xml" --delta 128 0 0 --snap-position --out moved.xml
python tests\test_homestead_layout.py
```

The JSON preserves root attributes, placement order, IDs, names, native
numeric text, optional attributes and nested element data, including all
observed payload content. XML formatting/comments are not preserved byte for
byte. Translation is restricted to payload-free layouts until payload
transform dependencies are established. Snapping is optional and uses the
observed position grid; no automatic claim of in-game placement validity.
Original inputs are never overwritten. Exports must still be validated by a
player with access to the homestead importer.

The first retail Rivendell resolver run returned zero candidates for all 183
IDs. The original API importer downloaded homestead decorations, but did not
register their numeric CNTC type 30 in the endpoint whitelist. Consequently
its CNTC join could not create numeric type-30 asset links. This revision
adds the missing mapping. The existing API dump can be reimported without
redownloading it or rebuilding the full archive index (provided the DAT and
index still agree).

```cmd
cmake --build build/debug --target gw2index gw2names --parallel
build\debug\bin\gw2index.exe --out dumps\index\gw2_index.db --api-dir dumps\gw2_data
```

Alternatively, use the existing archive-only names catalog or generate a
fresh one without scanning every model:

```cmd
build\debug\bin\gw2names.exe dumps\index\gw2_index.db dumps\index\gw2_homestead_names.db --no-models
python tools\gw2_homestead.py resolve "Rivendell.xml" --index dumps\index\gw2_index.db --names dumps\index\gw2_homestead_names.db --out rivendell-models-v2.json
```

The resolver reads both databases in read-only mode. With `--names`, it
requires the same dat_path, dat_size and mft_entries metadata and checks
file-ID/base-ID mappings against the primary index. It accepts API-only or
archive-only indexing. It reports numeric vs legacy text endpoint row
counts, all direct references (including non-MODL containers), their source,
CNTC pack/UID/text ID when available, and the reason for each unresolved
record. It restricts model candidates to MODL with a GEOM chunk, deduplicates
candidates by file ID/base ID, and preserves ambiguity. A unique candidate
is not proof of native variant selection. Intermediate references may need
further investigation; the tool does not guess a model by name or assume a
decoration ID is itself a File ID. The native serialized CNTC decoration
record type is 30 (see src/core/content_pack.cpp, name offset +144 for the
currently researched layout).

## Tests and limitations

Standalone regression tests cover round-trip, optional scale, opaque
payload preservation, character payload block inspection, malformed data,
translation, candidate ambiguity, legacy endpoint diagnostics, catalog provenance and stale-catalog rejection, and output protection. The CLI asset-names fixture also exercises importing an icon-less homestead decoration and resolving its CNTC reference. All three real
layouts passed semantic XML -> JSON -> XML round-trip, including all 22
payloads. In-game import remains unverified.

## Direct XML preview

Open **File > Load Homestead template...** with the archive and its index
loaded. Select a GW2 `Decorations` XML file to open its map and frame the
imported layer. The same path is available at startup.

```cmd
castlemist.exe "%DAT%" --homestead "Rivendell.xml"
castlemist.exe "%DAT%" 215852 --homestead "Rivendell.xml"
```

The optional base ID must match the map in the template. TinyXML-2 reads
version 1 full-map exports (type 0) up to 16 MiB and 10,000 placements.
Missing scale defaults to 1. These bounds are local viewer limits.

The viewer queries the open index for public map IDs (type 45, `mapc`)
and decoration IDs (type 30, `MODL` with `GEOM`). Import the `maps` and
`homestead/decorations` endpoints or place a matching archive catalog named
`gw2_names.db` next to the index. The resolver combines both sources when
available. Missing or ambiguous references stop the import. Each resolved
file ID is checked against the open DAT before placing models.

To test a local XML export, set `GW2_TEST_HOMESTEAD` to its path and
`GW2_TEST_API_INDEX` to the index, then run
`build\debug\bin\cm_test_dat.exe homestead`. This checks every native
placement and decodes one textured decoration.

## Offline scene manifest (optional)

After `resolve` returns a unique base candidate for every decoration, build a
Castlemist-only scene manifest using the native map File ID and Base ID. For
Comosus Isle (map 1596), the tested archive maps File ID 3718508 to Base ID
215852:

```cmd
python tools\gw2_homestead.py scene Rivendell.xml --models rivendell-models-v2.json --map-file-id 3718508 --map-base-id 215852 --out rivendell-preview.scene
castlemist.exe "%DAT%" 215852 --homestead rivendell-preview.scene
```

The `scene` command preserves placement order and the original numeric
strings. It rejects missing or ambiguous decoration mappings, mismatched
counts, nonpositive scale and non-full-map layouts. The internal ASCII
manifest (`CMHOMESTEAD1`) is *not* a game XML import format. The XML remains the
source of truth, including the nested payload data. The manifest only marks
whether a placement has a payload; it does not render it. The GUI validates all
File ID/Base ID pairs against the open archive before appending placements.
Rebuild the manifest if the archive mapping changes. Use the current client
packfile JSON and an up-to-date index.

Both paths reuse already loaded prop models and load missing decoration
models independently of the 600-static-model cap. Geometry load failures are
reflected in the displayed homestead placement counts. The static base map
retains its cap and vegetation toggle. [Native map](gw2-map-scene.md#static-and-progressive-rendering)
schedules the imported layer alongside other placements under shared resource limits. The overlay has a separate layer and
shares the map transform helper. The transform convention is provisional
for homesteads. Reselecting the map or switching archives reloads the normal
map without the overlay. This read-only preview does not upload data to
the game or modify Gw2.dat. The native mannequin and text payloads are not
reconstructed. Visual parity must be tested on Windows with the real archive.

### Viewing the imported layout

The Homestead layer can be toggled independently of static map Props. Frame
layout focuses both cameras on imported GPU instances. Full shows reconstructed
textures; Fly uses simplified prop shading. When the instanced Fly path is
unavailable the UI selects Full instead. Map preview diagnostics report CPU
heightfield, GPU terrain upload, source block size, material binding coverage
and imported CPU/GPU placement counts separately. The Fly HUD refreshes after
the draw, including the first stationary frame. These diagnostics do not
certify rotation or material fidelity against the live game.
