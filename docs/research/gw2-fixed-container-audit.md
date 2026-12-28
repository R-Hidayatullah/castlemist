# Fixed DAT / MFT / PF wire audit

Baseline: `castlemist-master(6).zip`. Reference: the supplied `Gw2-64(4).exe`,
43,203,976 bytes, SHA-256
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`.
Static x86-64 disassembly and assertion-string cross-references; virtual
addresses below use the preferred image base `0x140000000`. The supplied August
IDA annotation hash is different; do not apply its addresses directly to this
binary. This audit covers the fixed little-endian archive/container envelope,
not the patch-dependent, executable-dumped chunk schemas.

## DAT header: modern 40-byte prefix

| Offset | Size | Field / evidence |
|---|---:|---|
| 0x00 | 1 | Archive version/variant byte; exact set of accepted values not established |
| 0x01 | 3 | `AN 1A` signature |
| 0x04 | 4 | headerSize, at least 40 |
| 0x08 | 4 | unknown, creation path writes `0xCABA0001` |
| 0x0C | 4 | allocation block size, power of two, <= 65536; creation path writes 512 |
| 0x10 | 4 | CRC32C of first 16 bytes |
| 0x14 | 4 | unknown |
| 0x18 | 8 | MFT byte offset |
| 0x20 | 4 | MFT byte length |
| 0x24 | 4 | status flags, bit 1 indicates modification in progress |

Evidence: creation instructions at `0x14157E7B2` onward, CRC call around
`0x14157E7DB`; open-time checks `0x141580FEA` through `0x14158105E`.
Do not conflate the allocation block size with the separate 64 KiB stored-entry
CRC framing used by Castlemist's existing decoder.

## MFT native slot 0 (24 bytes)

| Offset | Type | Field |
|---|---|---|
| 0x00 | u32 | `0x1A74664D` (`Mft 1A`) |
| 0x04 | u32 | sequence, increments and skips zero |
| 0x08 | u32 | reserved, checked zero |
| 0x0C | u32 | native entry count, including slot 0 and reserved slots |
| 0x10 | u32 | unknown |
| 0x14 | u32 | unknown |

Evidence: creation `0x14157E725`, open-time count/reserved/signature checks
around `0x14158117B` and `0x141581235`; sequence and checksum update
`0x141581F76` through `0x14158200C`. `mftSize == 24 * nativeEntryCount`;
modern minimum count 16. MFT CRC32C covers raw slots 0, 1, 2, then slots
4 through count-1 (exclude all 24 bytes of slot 3, not just its CRC field).
The checksum is stored at slot 3 + 0x14. The slot 3 offset and size match the
DAT header's MFT region (checks around `0x1415812CC`–`0x1415812F6`).
CRC routine at `0x140DC0350` uses CRC32C with initial/final inversion.

## Ordinary allocation row and file IDs

| Offset | Type | Field |
|---|---|---|
| 0x00 | u64 | archive byte offset |
| 0x08 | u32 | stored size |
| 0x0C | u16 | extraBytes (not established as a codec enum) |
| 0x0E | u8 | flags: used 1, first stream 2 |
| 0x0F | u8 | stream ID |
| 0x10 | u32 | nextStream, native MFT index, zero terminator |
| 0x14 | u32 | CRC field |

The allocation-chain walker around `0x14157CA84`–`0x14157CB0D` reads flags,
stream and next index independently and uses the 24-byte stride. The check at
`0x141581B49` bounds extraBytes by size. This does not by itself prove that
subtracting extraBytes from size gives a useful compressed payload size.

Native index 0 = descriptor, 1 = fixed-location entry, 2 = ID directory,
3 = MFT self-entry, 4–15 reserved, 16 onward ordinary allocation rows.
Castlemist's existing vector omits native slot 0: `nativeIndex = vectorIndex+1`.
The existing directory reader uses little-endian 8-byte `(fileId, nativeMftIndex)`
records from slot 2. This patch retains that mapping and adds record-size and
index-range diagnostics, rather than treating the directory as normal content.
The directory pair semantics are retained from the existing implementation;
they were not independently re-derived end-to-end in this audit.

## Packfile outer header (12-byte minimum)

| Offset | Type | Field |
|---|---|---|
| 0x00 | u16 | `0x4650` |
| 0x02 | u16 | flags; bit 2 (`0x0004`) selects 8-byte pointers, otherwise 4 |
| 0x04 | u16 | unknown |
| 0x06 | u16 | headerSize / first chunk offset |
| 0x08 | u32 | container FourCC |

Signature check at `0x140DF98A4` and subsequent header initialization. Bit 0
sets a runtime high bit; it is not sufficient evidence of big-endian data.

## Chunk envelope (12-byte prefix, optional extension)

| Offset | Type | Field |
|---|---|---|
| 0x00 | u32 | chunk FourCC |
| 0x04 | u32 | nextChunkOffset, relative to chunk + 8 |
| 0x08 | u16 | chunk version |
| 0x0A | u16 | headerSize |
| 0x0C | u32 | descriptorOffset, only present in extended headers |

Client chunk iteration at `0x140DF9930`–`0x140DF99AD`:

```
next = chunkOffset + 8 + nextChunkOffset
root = chunkOffset + headerSize
payloadSize = next - root
```

A 12-byte header has no descriptor word. A 16-byte or longer header has the
word at +12. The client skips empty chunks. The shared parser also rejects
truncated/out-of-range chunks and header sizes 13–15 (incomplete descriptor
word); it caps iteration at 4096 chunks as a defensive implementation policy.
It exposes the descriptor word without pretending to implement the client's
full descriptor/pointer relocation algorithm. The raw field is not automatically
interpreted as a payload-relative offset. This replaces several inconsistent
hard-coded 16-byte walkers. Schema JSON remains unchanged.

## Compatibility and validation

- The existing `MftData` API and database field names remain compatible. Legacy
  `compression_flag` still holds the raw `extraBytes` field. Explicit stream
  codec overrides are unchanged; no new speculative compression rule.
- `gw2dat_cli info --dat ...` reports computed/stored header and MFT CRCs, block
  size validity, modification flag, count/size agreement, reserved fields,
  self-row and directory bounds. Metadata mismatches are diagnostic rather than
  fatal to preserve older fixtures and allow archive investigation. Existing
  bounds/signature rejection still applies; the client repair path is not ported.
- C++ focused synthetic tests: 17 PF/core tests and 7 native DAT tests passed
  on Linux. Includes variable-sized PF headers, skipped empty chunks, malformed
  envelopes, native MFT CRC ranges and corrupt metadata. The later
  [Windows archive check](gw2-archive-extra-codec.md#windows-archive-check-for-v060)
  verified the metadata CRCs on a retail archive. Full descriptor fixups
  and equivalence to the client remain open.
- The 010 Editor asset-specific examples and generated packfile schemas are
  outside this patch. The corrected IDA type header separates the 12-byte chunk
  prefix from its optional extension; generated IDA annotation JSON is untouched.

## Follow-up: directory free slots and checksums

A retail DAT (version 151, MFT sequence 14368) reported 1,129,295 raw
8-byte directory records including an all-zero record at index 1,021,594
(DAT byte offset 0x14F35868D0). There were no other zero file IDs, zero
or out-of-range targets, or nonzero reserved targets. The earlier reader
counted this as a live mapping and a range error.

Static verification against the same `Gw2-64(4).exe` reference:

- `0x14157C6C6` tests file ID against zero, branching to assertion
  `fileId != FILE_ID_UNUSED` at `0x14157C6D7`.
- `0x14157C7C6` and `0x14157C7CA` write the two DWORDs with stride 8;
  `0x14157C788`–`0x14157C7A1` pop a reusable directory slot.
- `0x14157EA91` stores zero to the entire QWORD at `slot*8` when clearing
  a mapping; interior cleared slots are added to the free list at
  `0x14157EABD`–`0x14157EAC0`.
- `0x141580A70`–`0x141580A9E` recognize zero file IDs and populate that
  free list. `0x141580B40`–`0x141580B50` skip zero file IDs and nonpositive
  targets when constructing live lookup entries.
- `0x1415809F1`–`0x1415809FD` enforce directory size divisible by 8;
  `0x141580A27` checks CRC32C over the full raw directory (including
  empty slots), then `0x141580A40` tries the legacy IEEE CRC32 routine
  (`0x140DC0220`, table `0x1420C80E0`) if CRC32C does not match.

Castlemist now excludes zero file IDs and live mappings with zero or
out-of-range target indices from both lookup indexes, preserving raw
record counts and reporting unused slots separately. Checksum mismatches
remain diagnostic, not fatal; the raw DAT is never modified. Nonzero
reserved targets retain legacy fixture behavior; duplicate live IDs and
allocation validity are not comprehensively audited here. The user's
reported stored directory CRC is 391095477; its computed value has not
been verified against their local DAT in this environment.

## Follow-up: extraBytes and codec selection

The [Archive3 codec audit](gw2-archive-extra-codec.md) resolves the auxiliary
header and ordinary asset decode selection described as pending above. The
original audit is retained as historical evidence.
