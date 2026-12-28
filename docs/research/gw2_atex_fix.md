# GW2 ATEX inflate (from Gw2-64.exe, MD5 c8dd1daa0ba5ce19700dabd5a789fcca)

Functions: `ImgAtex_Decode` 0x140B86B70, `ImgAtexCommon_DecodeRleBlocks` 0x140C213F0,
`ImgDxt_MakeConstantColorBlock` 0x140BFAFC0, `ImgAtex_MirrorTerrainBorders` 0x140B86620.

Input is the MFT entry *after* the Gw2.dat decompression (that layer is separate).

## Container
    u32 magic   ATEX ATTX ATEC ATEP ATEU ATET   (no effect on pixels)
    u32 fourcc  DXT1-5 DXTA DXTL DXTN 3DCX BC5X BC7X, or NNCU (uncompressed)
    u16 width, u16 height
    per mip:  u32 size (only checked >= 8), u32 flags, payload

Mips are read back to back; `size` is not used to seek. Block formats stop when
width or height drops below 4.

## Block layout
A block is one or two 8-byte halves. BC1/DXTA: 8 bytes. DXT2-5, DXTN, 3DCX, BC5,
BC7, DXTL: 16 bytes (first half, second half).

## Normal mips (flag 0x200 clear)
If flags == 0, only step 3 runs.

1. **Bit stream**: little-endian dwords, consumed MSB first, refilled only when needed.
2. **Constant fills**, in this order, each a run-length pass over blocks not yet taken.
   Run token: `1` = 1 block, `01` = 18, `00xxxx` = `17 - xxxx` (2 through 17). Then 1 bit "fill this run?". Passes 0x2/0x4 add, if set, 1 bit
   choosing the value or zero.

| flag | formats | prefix | writes |
|---|---|---|---|
| 0x1 | has colour, no alpha half, not DXTL | - | `FE FF FF FF FF FF FF FF` |
| 0x2 | DXT2, DXT3 | 4-bit alpha | nibble repeated over 8 bytes |
| 0x4 | DXT4, DXT5, DXTA, DXTL | 8-bit alpha | `a a 0 0 0 0 0 0` |
| 0x8 | has colour, **including BC7** | 24-bit RGB | constant BC1 block |

3. **Raw planes**: byte-align (give back an unread whole dword, drop other bits), then
   all first halves (8 bytes each), then all colour dword 0, then all colour dword 1,
   skipping blocks already filled. For BC7/BC5 the second half is split this way too.
4. **Flag 0x10** (256x256 DXT2/DXT3 only): border blocks are skipped above and then
   mirrored from interior blocks. "Border" tests bit (i mod 32) of 0xC0000003.

## Flag 0x200 mips (separate codec, no bit stream)
Every 4 input bytes are consumed in reverse order. First a dictionary of 4 x 8 bytes
per half (one half for DXT1/DXTA, else two). Then codes until each half is complete:

    bits 0-2 n, bit 3 big:  length = big ? 1 << (n+3) : n+1
    bits 4-5 dictionary index, bit 6 which half
    bit 7 literal: length x 8 raw bytes follow (bits 4-5 must be 0)

Leftover bytes in the last dword are discarded.

## Uncompressed (NNCU)
width x height x bytes-per-pixel, copied as is.

## Corrections in the current decoder

The [inflater](../../include/castlemist/native/gw2_atex_inflate.hpp) handles
`0x200` as a separate dictionary codec, uses `FE FF FF FF FF FF FF FF`
for the `0x01` fill and includes BC7 in the `0x08` pass.
The [BC7 exclusion proposal](atex-bc7-fix-spec.md) and the
[run-table hypothesis](atex-debug-notes.md) were both rejected.
See [native tests](../../tests/test_native_atex.cpp) and
[optional sample checks](../testing.md#decoder-regression-fixtures-optional).
