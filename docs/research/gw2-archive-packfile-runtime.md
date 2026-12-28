---
name: gw2-archive-packfile-runtime
description: "The client's own view of Gw2.dat — Archive3's 24-byte MFT row (which is not what our on-disk MftData names it), and the PF packfile container every asset ships in"
metadata:
  node_type: memory
  type: project
  modified: 2026-08-16
---

# Archive3 and Packfile, from the client side

Our dat reader was written from the file format outward. This note is the other
direction: the names, field meanings and invariants the *client* uses, recovered
from the asserts in `Arena\Services\Archive3\Archive.cpp` (43 functions) and
`Arena\Services\Packfile\Packfile.cpp` (44 functions).

The interesting part is where the two disagree.

The addresses in this historical note refer to the August annotation build.
See [the fixed-container audit](gw2-fixed-container-audit.md) for the December
executable recheck, corrected wire definitions, and current parser behavior.

## The 24-byte MFT row is not what we call it

`ArchiveAllocEntry` is 24 bytes, the same row `MftData` in
`include/castlemist/native/gw2dat.h` describes. Three of our field names are
wrong about what the field *is*:

| our `MftData` | client `ArchiveAllocEntry` | what it actually holds |
| --- | --- | --- |
| `offset` | `offset` | same |
| `size` | `size` | same |
| `compression_flag` (u16) | `extraBytes` (u16) | auxiliary-header byte count; see [codec audit](gw2-archive-extra-codec.md) |
| `entry_flag` (u16) | `flags` (u8) + `stream` (u8) | **two** fields, not one |
| `counter` | `nextStream` | next mftIndex in a singly-linked stream chain, 0 = end |
| `crc` | `crc` | same |

Evidence: `Archive_ReallocEntry` (`0x14156BF40`) writes offset/size/extraBytes/crc
at `+0`/`+8`/`+0xC`/`+0x14`. `Archive_AllocStreamEntry` (`0x141566E90`) tests
`flags` at `+0x0E`, compares `stream` at `+0x0F` against a byte argument, and
walks `nextStream` at `+0x10` as a chain terminator.

That last one matters most: **an entry can be one link of a multi-entry chain.**
`FLAG_FIRST_STREAM` (`0x02`) marks the head; `FLAG_ENTRY_USED` is `0x01`. A reader
that treats every used MFT row as a standalone file will silently mis-handle
chained entries.

Reserved indices, all read off literals in the asserts:

```
INDEX_DESCRIPTOR  = 0
INDEX_FIXED       = 1   IsFixedLocation() -- asserted to keep offset 0
INDEX_DIRECTORY   = 2
INDEX_MFT         = 3
INDEX_FIRST_FILE  = 16
```

## The MFT CRC skips its own slot

`Archive_WriteMftAndDescriptor` (`0x14156C3A0`) does this, in order:

1. assert `descriptor.signature == SIGNATURE`, which is `0x1A74664D`
2. `Crc32C` over the **72-byte region** (24-byte descriptor in slot 0 plus allocation slots 1 and 2)
3. continue that CRC over entries `[4 .. count)` — **skipping index 3**, because
   index 3 is `INDEX_MFT`, the slot the finished CRC gets written into
4. bump `descriptor.sequence`, skipping zero on wraparound (rechecked in the December build)

If you ever verify the MFT CRC yourself, step 3 is the one that will not be
obvious from the file alone.

## Packfile: the signature is a uint16, not a fourcc

`Packfile_Init` (`0x140DE3980`) asserts `hdr->signature == PACKFILE_SIGNATURE`,
and the constant is `18000` = `0x4650` = **`"PF"` as a little-endian uint16**.
The 12-byte header is:

| off | field |
| --- | --- |
| `+0x00` | `u16 signature` (`0x4650`) |
| `+0x02` | `u16 flags` |
| `+0x04` | `u16` unknown |
| `+0x06` | `u16 headerSize` — offset of the first chunk header |
| `+0x08` | `u32 type` — asset fourcc (`MODL`, `mapc`, …) |

Chunk lengths are measured **from `+8`**, not from the start of the chunk:

```c
next   = (byte*)&chunk.version + chunk.nextChunkOffset;
dataSz = chunk.nextChunkOffset - chunk.headerSize + 8;
```

`descriptorOffset` at `+0x0C` only exists when `headerSize > 12`. Zero-length
chunks are dropped with a warning, not an error:
*"PackFile: Discarding zero byte chunk %u"*.

### 32-bit authoring, 64-bit client

Header flag bit 2 says the chunk's pointer fields are 8 bytes. When it is clear,
`Packfile_ConvertPointerSize` (`0x140DE2990`) rewrites every pointer field 4 → 8
on load; it asserts `sizeFrom` and `sizeTo` are each 4 or 8. This is the same
32/64 split [gw2-granny-64bit](gw2-granny-64bit.md) describes for granny blobs, handled here at the
container level — which is why `Packfile_MatchTypes32`/`64`,
`ConvertField32`/`64` and `MarkOffsets32`/`64` all exist in pairs.

## Named functions

`/Arena/Services/Archive3` (34) and `/Arena/Services/Packfile` (30) in the
Functions window. Highlights:

| addr | name |
| --- | --- |
| `0x14156B590` | `Archive_Open` |
| `0x14156C3A0` | `Archive_WriteMftAndDescriptor` |
| `0x14156BF40` | `Archive_ReallocEntry` |
| `0x141566E90` | `Archive_AllocStreamEntry` |
| `0x14156A170` | `Archive_ScanAndRepair` |
| `0x14156AE30` | `Archive_ValidateDirectoryVsMft` |
| `0x141568470` | `Archive_CoalesceFreeSpace` |
| `0x140DE3980` | `Packfile_Init` |
| `0x140DE5AD0` | `Packfile_LoadById` |
| `0x140DE9100` | `Packfile_FixupPointers` |
| `0x140DE2990` | `Packfile_ConvertPointerSize` |
| `0x140DE4070` | `Packfile_ApplyFilters` |

Structs in `tools/structs/gw2_ida_types_subsystems.h`.

## Not done

- `FileArchive.cpp` (43 funcs) and `ArchiveAsyncStreaming.cpp` (23) are
  enumerated but unnamed — that is the async read path above `Archive3`.
- `MultiManifest.cpp` / `AssetDownloader*` (the patcher side) untouched.
- The chunk *filter* registry — `Packfile_ApplyFilters` runs per-chunk version
  upgrade functions, and the table of those was not dumped. That table is what
  maps a chunk fourcc + version to its reader, so it is the obvious next target
  for anyone extending `tools/structs/dump_gw2_structs.py`.

See also: [filetypes](filetypes.md), [gw2index-tool](gw2index-tool.md), [gw2-granny-64bit](gw2-granny-64bit.md),
[gw2-ida-naming-coverage](gw2-ida-naming-coverage.md).

## Stream-chain reader and retail verification

`gw2dat.h` now exposes the Archive3 view of each row through `extra_bytes()`,
`flags()`, `stream_id()`, and `next_stream()`. The old field names stay in place for source/database compatibility.
The later [codec audit](gw2-archive-extra-codec.md) traces extraBytes to the
auxiliary-record parser and replaces the old boolean compression convention.

Native Archive3 index 0 is the MFT header row. Castlemist consumes that row
separately, so native index N corresponds to `mft_data_list[N - 1]` (and the
current CLI's `--base-id N`). The new reader accepts zero-based vector indices
and performs that conversion for every `nextStream` link. Native index 0 ends
the chain; native indices below 16 are reserved. It checks used/head flags,
file bounds, cycles, duplicate stream IDs and `extraBytes <= size`. A linked
head must have FIRST_STREAM; an ordinary unlinked used row is also accepted.

The stream reader selects the actual byte-valued stream ID, not a position in
the chain. `read_archive_stream()` returns the selected physical row index and
its payload, with an explicit read mode. Each decoded row uses its own CRC
framing; no streams are silently concatenated or assumed to be successive
pieces of one compressed stream. The existing GUI, indexer and unqualified
entry extraction still read individual physical rows. This is a read-only
implementation; it does not repack or modify an archive.

### Test against a real Gw2.dat

Run these commands from the repository root (Windows CMD; adjust the path):

```bat
set "DAT=C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat"
build\debug\bin\gw2dat_cli.exe scanstreams --dat "%DAT%" --limit 20 > archive-streams.json
```

`scanstreams` reads only metadata, never the asset contents. It reports
linked heads, structurally valid and invalid chains, longest chain, linked
rows not claimed by a valid head, and rows shared by multiple chains. A chain
may be individually valid but share a row with another chain; `sharedRows`
reports that separately. The `--limit` caps examples and errors (up to 10000),
not the total scan. A zero result is useful evidence too. Unexpected flags or
links should be investigated rather than treating the scan as proof of client
compatibility. The JSON includes each example's headBaseId, fileIds, stream IDs,
native indices, offsets, sizes, raw extraBytes and CRCs.

On the v0.6.0 test archive (MFT sequence 14368), `scanstreams` found
823,642 used rows, one nonzero stream ID and zero linked heads.
The chain tests therefore still rely on synthetic fixtures. MFST texture
relationships are [separate manifest records](gw2-asset-manifests.md).

If a scan finds linked heads, substitute a head base ID and stream ID
from the JSON for HEAD and STREAM below.

```bat
build\debug\bin\gw2dat_cli.exe streams --dat "%DAT%" --base-id HEAD
build\debug\bin\gw2dat_cli.exe extract --dat "%DAT%" --base-id HEAD --stream STREAM --codec raw --out stream.raw.bin
build\debug\bin\gw2dat_cli.exe extract --dat "%DAT%" --base-id HEAD --stream STREAM --codec native --out stream.dec.bin
```

The default `native` mode interprets the auxiliary header. Other modes are
`stored` (verify and strip CRC32C framing without inflation)
and `method0` (verify framing and inflate using Method 0). `legacy` follows the
old `compression_flag != 0` choice. `raw` returns exact on-disk bytes including
any checksums, without CRC validation. If the chain layout is rejected, `list`
can inspect a physical row, and `extract --index N --codec raw` can dump that
row directly without interpreting any links. For a successful selection,
`sniff`, `texture` and `parse` also accept `--stream` / `--codec` through their
shared DAT extraction helper. The `index` in extraction results identifies the
selected row, not necessarily the head.

For regression testing:

```bat
cmake --build --preset debug
build\debug\bin\cm_test_native.exe native_dat
set "GW2_TEST_DECODER_SAMPLES=C:\path\to\samples"
build\debug\bin\cm_test_native.exe native_samples
```

Synthetic fixtures exercise non-contiguous chains, arbitrary stream IDs,
stored/Method 0 streams, independent CRC validation, invalid/cyclic references,
and bounded metadata scans. They do not prove that retail secondary streams
use the same CRC framing, or that the client loads their bytes in the same way.
The next verification step is to collect a real linked head and raw payloads
for each of its streams, then compare the higher-level client read path.
