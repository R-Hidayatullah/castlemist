# Testing

Two complementary layers: a unit suite that runs anywhere in under ten seconds,
and headless `GW2_*` hooks in the application itself for the parts that need a
GPU and a window.

## The unit suite

```bash
ctest --preset debug
```

```bash
./build/debug/bin/cm_test_core.exe            # one suite directly
```

```bash
./build/debug/bin/cm_test_core.exe packfile   # filter by "group.name" substring
```

One executable per layer, so a failure names the layer immediately and a
`core` failure can never be caused by a Direct3D device that would not create.

| Suite | Covers |
|-------|--------|
| `native` | Method 0 round trips, long Huffman codes, CRC framing/corruption, archive bounds, ATEX dimensions/planes, masked magic, partial mips and dictionary blocks |
| `core` | `Bytes` bounds behaviour, packfile traversal, pointer width, text conversion, env hooks |
| `format` | DDS header and pitch, chat-link decoding, strs framing |
| `db` | The index SQL, on a fixture DB **and** on the real index |
| `extract` | Signature sniffing, content classification, summary parsers, `parallel_for` |
| `render` | Row-vector matrix convention, projection, quaternion pose maths |
| `sim` | Cloth pinning, clamping, and that anchors never drift |
| `media` | Audio/video probe and reject paths |
| `ui` | Control-id uniqueness, timer and message ids, theme brush caching |
| `dat` | End-to-end extraction against a real `Gw2.dat` |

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

The `dat` suite and two `db` tests open real files and **skip** when they are
absent, so the suite stays green on a machine without a game install.

| Variable | Default |
|----------|---------|
| `GW2_TEST_DAT` | `C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat` |
| `GW2_TEST_INDEX_DB` | `dumps/index/gw2_index.db` |
| `GW2_TEST_TEMPLATE` | `dumps/packfile/gw2_packfile.json` |

Both defaults are found by climbing from `build/<preset>/bin/` to the
repository root, so a normal `ctest --preset debug` picks them up with no setup.

The struct template generator's tests against a real executable are opt-in and
have no default:

| Variable | What it enables |
|----------|-----------------|
| `GW2_TEST_EXE` | `template_generator.client_exe`: generate from the installed `Gw2-64.exe` and load the result |
| `GW2_TEST_ORACLE_EXE`, `GW2_TEST_ORACLE_TEMPLATE` | `template_generator.ghidra_oracle`: an exe and the `gen_gw2_json_ghidra.py` output made from it must match |

The curated entry ids they assert against are in
`docs/research/curated-test-ids.txt`. They are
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
`--crc verify|skip` defaults to `verify`. These are separate from `--codec`,
which selects raw/stored/Method0 interpretation of the archive row.

For native tests, run `cm_test_native.exe method0`. The selectable-decoder tests
exercise clean data, CRC-only damage, long codes, collapsed alphabets, CRC block
boundaries, prefix reads and truncated streams. Header-only callers retain their
verified defaults; recovery tools can explicitly pass `cmp::CrcPolicy::Ignore`.

`atex::parse(data, size, true)` explicitly retains valid earlier mips and exposes `complete`/`error` if a later mip fails.
The index fingerprint changes to `decode-v2`, so the next index build will
refresh entries rather than retain metadata from the previous decoder.

## Headless hooks

Anything needing a device, a window or a sound card is verified by running the
application with an environment variable set, then reading the dump it writes.
The full table is on `castlemist::core::env` in `include/castlemist/core/env.h`; the ones
used most:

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

### Interactive PIMG (PGTB v3) tiles

Open a PIMG from Gw2.dat. The interactive path parses metadata only, uses the
already-loaded MFT, and streams separate page textures into the preview. The
layer button lists each layer and, where present, raw/stripped/all-page views.
The all-page view uses stripped page dimensions and stripped entries replace
raw entries at duplicate coordinates, matching the reference browser's page
order. Individual raw/stripped views remain available for inspection; page flags
are retained, not interpreted as unknown game-specific blending instructions.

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

NPC browser regression groups: `build/debug/bin/cm_test_core.exe npc` and `build/debug/bin/cm_test_db.exe npc`. See [NPC browser research and smoke-test workflow](research/gw2-npc-browser.md).

### Archive3 auxiliary-header verification

`python tools/inspect_archive_codecs.py --dat "%DAT%"` reports the MFT extraBytes
histogram and actual record/method samples. `--all` reads all nonzero-extra
headers, and `--base-id N` selects a specific ordinary entry. This is read-only
and does not decompress or CRC-check assets. The native tests cover the
0x8001/0x8002 records, variable headers, method selection, CRC framing, and
malformed headers. The index fingerprint is `decode-v3`, so refresh derived
index data after updating.
