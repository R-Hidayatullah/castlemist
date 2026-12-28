# AFNT bitmap font preview

## Static client evidence

Inspected `Gw2-64(4).exe`, MD5 `9386702d531c813ca99fceb5463286a5`, PE image base
`0x140000000`. These are virtual addresses in that build, not stable runtime
entry points. The preview never calls or loads the executable.

| VA | Observation |
|---|---|
| `0x140A69EC0` | AFNT load routine; checks container FourCC at `0x140A69F33`, requests AFNT chunk at `0x140A69F7C`. |
| `0x140A69FEB` | Loads the character-range table at `0x141C0FA40`. |
| `0x140A6A006` | Iterates relocated font records of stride `0x78`; thirteen 8-byte filename pointers start at `+0x10`. The byte extents at `+0x0E/+0x0F` and count `0xD` are passed to `0x140A6A180`. |
| `0x140A6A43F` | Copies an 8-byte character-range pair per filename slot. |
| `0x140A6A7CB` | Reads the two range values and passes them to `0x140AD7140`. |
| `0x140AD726F` | Computes `end - start + 1` for runtime range capacity. |
| `0x140C2D8C0` | Reads glyph top, width minus one, height minus one, then mode. |
| `0x140C2D930` | Modes 0/255 alternate coverage runs; mode 1 reads literal coverage. Values 0/255 use length `1 + sum(run bytes)`, with 255 continuing the count. |
| `0x140C1048D` | Calls the per-pixel decoder and takes max with destination coverage. |
| `0x140C104E0` | Decodes a glyph at an offset and returns the consumed compressed length. |

The relocated font layout agrees with the existing AFNT v0 built-in layout
when pointer size is 8. The existing checked packfile reader handles the
on-disk relative pointers and 4-byte pointer variant. Do not use runtime
pointers directly to parse DAT bytes.

The raw table at `0x141C0FA40` consists of 26 little-endian dwords:

| Slot | First | Raw upper boundary | Existing standalone count (difference) |
|---:|---:|---:|---:|
| 0 | 0021 | 007F | 94 |
| 1 | 00A1 | 00FF | 94 |
| 2 | 0100 | 0180 | 128 |
| 3 | 0391 | 0460 | 207 |
| 4 | 2010 | 266B | 1627 |
| 5 | 3000 | 3020 | 32 |
| 6 | 3041 | 3100 | 191 |
| 7 | 3105 | 312A | 37 |
| 8 | 3131 | 318F | 94 |
| 9 | AC00 | D7A4 | 11172 |
| 10 | 4E00 | 9FA6 | 20902 |
| 11 | F900 | FA6B | 363 |
| 12 | FF01 | FFE7 | 230 |

The standalone sniffer's pre-existing counts equal the differences, whereas
client runtime range capacity includes both endpoints. Without the current
DAT samples, the exact file-end convention is not independently established.
The referenced-file path therefore validates either difference or difference
plus one, uses the slot's first codepoint as the sequential origin, and only
maps glyph indices that actually exist. The unreferenced sniffer is unchanged.
Three ranges have the same 94 count, so do not guess their identity by count.

## Preview

Open Gw2.dat, select an AFNT container (the existing DAT test uses **Base ID
18453**), open Preview, and click **Font preview...**. Select a font variant
and range; pages contain up to 96 glyphs in codepoint order. Enter up to 256
UTF-16 code units in the sample box and click **Render text**. It decodes the
selected font's actual referenced glyph pixels, not installed system fonts.
Missing glyphs use an outlined placeholder; spaces and tabs use estimated
advances. The bitmap preview uses grayscale coverage on black, with bounded
fit-to-window scaling. A loose AFNT descriptor needs the associated DAT open
in order to resolve references. Standalone glyph entries still show the
existing static atlas.

The dialog caches only requested files for the selected variant, caps decoded
range bytes at 64 MiB and total cached range bytes at 128 MiB, indexes record
boundaries before decoding selected glyphs, and caps rasters at 4096 pixels per
side. Reads/rendering run synchronously on demand in this modal dialog.

This is an asset diagnostic viewer, not the full GW2 text renderer. Original
kerning, exact advance and baseline policy, font-family/style selection,
shaping, bidirectional layout, and GPU compositing have not been recovered.
The v0.6.0 archive test verified nonempty Basic Latin output for base ID
18453. Wider Unicode coverage and file-end mapping still need validation.

## Test

```
cmake --preset debug
cmake --build --preset debug
build/debug/bin/cm_test_core.exe afnt
build/debug/bin/cm_test_extract.exe afnt
build/debug/bin/cm_test_dat.exe afnt
```

Set `GW2_TEST_DAT` to the retail archive for the final test. Verify the glyph
atlas visually against the game and compare Latin, accented, and CJK text;
the real-DAT test checks decoding and nonzero coverage, not visual parity.
