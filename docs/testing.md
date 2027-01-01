# Testing

## Run the suites

From a configured [Debug build](building.md), use CTest for the suite or
run individual executables to see skipped cases and filter by test name.

```powershell
cmake --build --preset debug
ctest --preset debug
.\build\debug\bin\cm_test_core.exe packfile
.\build\debug\bin\cm_test_db.exe npc
.\build\debug\bin\cm_test_extract.exe pimg
python tests/test_homestead_layout.py
```

The last command runs the standalone XML round-trip and resolver tests.
CTest runs the layer executables and registers additional CLI checks when
the tools and Python interpreter are available. To test optimized static
builds, follow the [Release instructions](building.md#configure-and-build).

| Suite | Covers |
| --- | --- |
| `native` | Archive3 metadata and streams, CRC framing, Method 0 decoders, ATEX, AMAT, poses and variants |
| `core` | Byte bounds, packfiles, text, glyphs, NPC data and environment hooks |
| `format` | DDS, chat links, STRS framing and structure template generation |
| `db` | Index queries, update snapshots and NPC lookup |
| `extract` | Classification, versioned layouts, summaries, PIMG pages, terrain and Homestead |
| `render` | Pose math, characters, terrain and Native map loading priorities |
| `sim` | Cloth pinning and constraints |
| `media` | Audio formats and rejection paths |
| `ui` | Layout, Hero Equipment, preview routing and manifest lookup |
| `dat` | End-to-end extraction with a real archive |
| `cli_web` | Embedded assets, loopback routing, private links, pagination, ID aliases, index filters, model request validation, texture previews, STRS search, audio clips, byte ranges and decoded downloads using a synthetic archive |
| `cli_*` | Template generation, character export, decoder options, texture and manifest indexing, asset types, names and Hero artwork IDs |
| `gw2bgfx_selftest` | Shader selection and drawing checks when bgfx and tools are enabled |

### The framework

`tests/framework/test_framework.h` -- about 200 lines, no dependencies beyond
the standard library. GoogleTest or Catch2 would mean one more checkout under
`external/` for very little.

```cpp
CM_TEST(bytes, u32_is_little_endian) {
    const uint8_t raw[] = {0x78, 0x56, 0x34, 0x12};
    castlemist::core::Bytes b(raw, sizeof raw);
    CHECK_EQ(b.u32(0), 0x12345678u);
}
```

`CHECK`, `CHECK_FALSE`, `CHECK_EQ`, `CHECK_NE`, `CHECK_NEAR`, and `SKIP(reason)`
for a missing fixture. A skipped test is not a failure.

### Tests that need real data

Several suites skip individual cases when local files are unavailable.
Run `ctest --preset debug -V` to review those skips. Paths below assume a
standard checkout. Use absolute paths for a separate build directory.

| Variable | Default |
|----------|---------|
| `GW2_TEST_DAT` | `C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat` |
| `GW2_TEST_INDEX_DB` | `dumps/index/gw2_index.db` |
| `GW2_TEST_TEMPLATE` | `dumps/packfile/gw2_packfile.json` |

The index and template are searched at relative paths. Some schema checks
require `GW2_TEST_TEMPLATE` explicitly. The static build also enables the
D3D11 WARP terrain check.

Additional fixtures are opt-in.

| Variable | What it enables |
|----------|-----------------|
| `GW2_TEST_EXE` | `template_generator.client_exe`: generate from the installed `Gw2-64.exe` and load the result |
| `GW2_TEST_ORACLE_EXE`, `GW2_TEST_ORACLE_TEMPLATE` | `template_generator.ghidra_oracle`: an exe and the `gen_gw2_json_ghidra.py` output made from it must match |
| `GW2_TEST_HOMESTEAD` and `GW2_TEST_API_INDEX` | [Homestead placement test](research/homestead-layout.md#direct-xml-preview) with an exported XML and matching index |
| `GW2_TEST_BGFX_DAT` | Optional [rendering checks](research/bgfx-character.md) against your archive. Some also need `GW2_TEST_API_INDEX`. |
| `GW2_TEST_FRAME_PREFIX` | Output prefix for optional frame captures |

Run `build\debug\bin\cm_test_render.exe path_trace` for the model renderer.
The synthetic tests cover light occlusion, cancellation, progress and PNG
export. With `GW2_TEST_BGFX_DAT` set, the Direct3D test resolves file ID
1875296 and compares coverage at two camera angles. Setting
`GW2_TEST_FRAME_PREFIX` also writes `game.png` and `traced.png` with that
prefix. The `model_renderer` group in `cm_test_ui` checks ID resolution.

With `GW2_TEST_BGFX_DAT` set, `cli_web` also requests Game 1:1 frames from
the private loopback URL for file ID 1875296. It checks PNG dimensions,
camera changes, reset after a resize, and two poses from the same clip.
Set `GW2_TEST_TEMPLATE` for a nonstandard data pack location.

The archive tests use [curated entry IDs](research/curated-test-ids.txt). They are
**baseIds** (MFT index + 1), not fileIds — mixing the two up is the most common
reason a "known good" id suddenly resolves to something else.

### Decoder regression fixtures (optional)

Set `GW2_TEST_DECODER_SAMPLES` to a directory with the eight raw `compbaseid*.bin`
fixtures (IDs 16, 311, 2864, 2907, 19950, 120117, 167074, 281146) and
`decompbaseid16.txt`. No game assets are checked into the repository.

Run `cm_test_native.exe native_samples` to compare the full decompressed files,
25 BC mip surfaces and six RGBA top levels with the pinned pre-change output
checksums. ID 16 is compared byte-for-byte to the supplied plaintext. These
regressions establish output stability, not independently verified client
texture accuracy. Without the environment variable this test is skipped.

### Selectable DAT decoders

In Castlemist, use **Tools > DAT Decoder (new reads)**. The choice is independent
of the **Verify CRC32C** checkbox:

| Method 0 decoder | Implementation |
|---|---|
| Fast lookup (default) | 11-bit Huffman lookup table, direct output buffer |
| Streaming lookup | Same lookup table, sliding history window and chunked output |
| Reference Huffman | Sorted canonical codes, bit-by-bit matching, sliding window |
| Compare fast and reference | Decode with both paths; reject any differing output byte |

The initial configuration is Fast lookup + Verify CRC32C. Choices are session-only
and apply to subsequent archive reads, including assets referenced by a preview.
Re-select the asset after changing settings; existing previews and caches are
not retroactively validated. Restart Castlemist to compare from a clean cache.
Each read snapshots the current settings, so a read already underway is unaffected.
Skipping CRC32C is only for benchmarking or recovery of damaged checksum words.
It never disables CRC framing removal, bitstream bounds or back-reference checks.
All modes reject a bad checksum even in an unread tail when Verify is selected
for a whole-entry/prefix read. Compare checks output agreement, not independent
client accuracy; it also uses more memory. The streaming mode in the GUI still
starts with a memory-resident raw entry and collects the output into a vector.

Index/database building, persistent content-map creation and encoder self-tests
keep their verified defaults. Raw exports bypass both decoder and CRC policy.
ATEX image inflation is a separate stage and is not replaced by this switch.

The CLI accepts the same settings on archive reads and `decompress`:

```cmd
gw2dat_cli.exe extract --dat "%DAT%" --file-id 96178 --out fast.bin --decoder fast --crc skip
gw2dat_cli.exe extract --dat "%DAT%" --file-id 96178 --out checked.bin --decoder compare --crc verify
fc /b fast.bin checked.bin
```

`--decoder fast|stream|reference|compare` defaults to `fast`;
`--crc verify|skip` defaults to `verify`. For archive extraction,
`--codec native` uses the auxiliary header. The explicit alternatives are
`legacy`, `raw`, `stored` and `method0`. See the [codec audit](research/gw2-archive-extra-codec.md)
for loose dumps and variable headers.

For native tests, run `cm_test_native.exe method0`. The selectable-decoder tests
exercise clean data, CRC-only damage, long codes, collapsed alphabets, CRC block
boundaries, prefix reads and truncated streams. Header-only callers retain their
verified defaults; recovery tools can explicitly pass `cmp::CrcPolicy::Ignore`.

`atex::parse(data, size, true)` explicitly retains valid earlier mips and exposes `complete`/`error` if a later mip fails.
The current index fingerprint is `decode-v3`. Rebuild against the same
database to refresh metadata from earlier decoders.

## Headless hooks

Anything needing a device, a window or a sound card is verified by running the
application with an environment variable set, then reading the dump it writes.
See [env.h](../include/castlemist/core/env.h) and the
[application hooks](../src/ui/application.cpp). Set `GW2_DUMP_DIR` to an
existing directory for test outputs. The default is the Windows temporary
directory. `GW2_AUTOLOAD` takes a zero-based MFT index, while
`GW2_PARSETEST` takes a comma-separated list of one-based base IDs.

```bash
GW2_AUTOLOAD=291977 ./build/debug/bin/castlemist.exe
```

Others, same shape: `GW2_GIZMOTEST=1` exercises gizmo hit-testing,
`GW2_CLOTHTEST=1` dumps rest/draped/wind BMPs, `GW2_SCENE=181140
GW2_SCENEGAME=1` loads a map with the game's own shaders, `GW2_AUDIOTEST=2861`
probes and plays an entry into `audiotest.txt`, and
`GW2_PARSETEST=118599,119671` runs the summary parsers into `parsetest.txt`.

Lighting and tone-mapping knobs (`GW2_LIGHT`, `GW2_POSTEXP`, `GW2_POSTGAMMA`,
`GW2_AUTOEXP`, ...) are for eyeballing a change, not for assertions.

## Adding a test

1. Put it in the suite for the layer that owns the behaviour.
2. If it needs a layer's internal header (`internal.h`, `detail/state.h`,
   `detail/app_state.h`), add the layer to that test's `PRIVATE_HEADERS` in
   `tests/CMakeLists.txt` -- it is already set up for `extract`, `render` and `ui`.
3. Prefer a synthetic fixture built in the test to a captured blob: the
   interesting cases (a 64-bit-pointer packfile, a truncated array, a chunk
   whose declared size runs past the buffer) are hard to find in real data and
   trivial to write by hand.
4. Say **why** in a comment when the assertion encodes a fact about GW2 rather
   than about the code. "Reading a 64-bit blob as 32-bit yields zero-length
   arrays instead of an error" is the reason that test exists.

## Interactive PIMG (PGTB v3) tiles

Open a PIMG from Gw2.dat. The interactive path parses metadata only, uses the
already-loaded MFT, and streams separate page textures into the preview. The
layer button lists stripped and raw page tables separately. A page with bit
zero set in its flags is a solid fill. Missing references otherwise leave a gap.

* In the desktop **Tools > World maps** menu or web **World maps** sidebar,
  open Tyria. At Fit the painted continent should appear once with Crystal
  Desert over the mainland. Go to Queensdale and zoom over Scaver Waypoint.
  The artwork should change while the waypoint stays anchored. Hover or tap
  Lexi Price's heart to highlight just its task area. Test **All heart areas**
  and **Sector borders** independently. Rotate on desktop, resize and pan.
  Switch to The Mists and go to Eternal Battlegrounds. Verify the objective
  at Stonemist Castle and toggle **WvW objectives**.
* Select `file:96106` directly. It should show only the stored page table,
  including the repeated areas, with no map picker or labels. Repeat for
  `file:97460` and a terrain control image such as base ID 284127.
* The `cli_web` test uses a local archive with a cropped PIMG, solid color,
  texture reference and truncated table. It checks batch decoding, invalid
  pages and the indexed atlas filter without an API or game installation.

* File ID 96178 (MFT 498676 in the reported build): at Fit expect a 20x28 grid
  and 560 visible pages once ready, without the old every-other-column holes.
* Zoom with the wheel around the pointer; pan by dragging; Fit and Rotate still
  work. The status label reports visible pages at the requested pixel bucket,
  including failed/missing pages. Native mip selection is automatic; an asset
  that contains no suitable mip is downfiltered from its available texture.
* Test the DXT5 PIMG at MFT vector index 527253 in the reported archive: select
  each layer/page list, use Composite or Alpha mask. A transparent overlay
  is valid; do not replace its alpha with opaque white. Compare equivalent
  layers with the reference browser before diagnosing data corruption.
* Select a different archive/asset while pages are loading. Old results must
  not appear in the new view. Change Tools > DAT Decoder and re-select the
  entry to clear the tile cache and apply the selected archive validation policy
  to every new read.
* The renderer uses up to four background readers, a 48-job pending queue and
  a 128 MiB target for cached GPU RGBA pixel data (not a total process/VRAM cap).
  Visible fallback tiles may exceed this target briefly during zoom changes.
  No atlas-sized image is allocated by the interactive viewer. The legacy
  bitmap path used by non-interactive consumers remains bounded to 2048 pixels.
  Native ATEX inflation still walks its encoded mip chain; selecting a mip
  reduces RGBA decode/upload work but is not random-access ATEX inflation.

`cm_test_extract.exe pimg` exercises signed 32/64-bit relative pointers, raw and
stripped lists, solid colors, malformed input, native mip selection, alpha-aware
resizing, tile geometry, viewport culling and generation cancellation. A real
Windows/D3D11 smoke test is still needed to check shader drawing and timings.

## Browser checks

Use the [NPC smoke test](research/gw2-npc-browser.md#limits-and-tests) to
check language switching. For the [update tracker](game-update-tracker.md#tests),
compare a saved capture with the unchanged archive before testing a game patch.

## Archive3 auxiliary-header verification

`python tools/inspect_archive_codecs.py --dat "%DAT%"` reports the MFT extraBytes
histogram and actual record/method samples. `--all` reads all nonzero-extra
headers, and `--base-id N` selects a specific ordinary entry. This is read-only
and does not decompress or CRC-check assets. The native tests cover the
0x8001/0x8002 records, variable headers, method selection, CRC framing, and
malformed headers.
