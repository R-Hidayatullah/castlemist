# Archive3 extraBytes and native codec selection

Reference: `Gw2-64(4).exe`, SHA-256
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`,
preferred image base `0x140000000`. Static x64 disassembly. Baseline is
`castlemist-master(6).zip` plus fixed archive/PF and directory-slot patches.
Dynamic packfile JSON is out of scope.

## Wire data and read path

MFT row +0x0C is a uint16 extraBytes, the length of the auxiliary prefix
inside the stored allocation. The Archive3 lookup reads size, offset and
extraBytes separately at `0x14157D084`–`0x14157D0B5`. The FileArchive read
request carries extraBytes at +0x48; `0x140DCADB0`–`0x140DCADD3` enforces
`m_extraBytes == 0 || !m_partialRead`. This is about client request ranges,
not Castlemist's output-prefix API (which can decode a full input allocation
and return the first N output bytes).

For ordinary decoded reads, each physical block of up to 0x10000 bytes ends
in a four-byte CRC32C. `0x140DCBABA`–`0x140DCBAD2` verifies the first/each
block before processing it. The first block's auxiliary parser begins at
`0x140DCBB55`, and resets declared decoded size to zero. It processes the
first extraBytes bytes, not an arbitrary fixed eight-byte header.

```
u16 totalRecordSize; // includes the 4-byte record prefix
u16 type;
// record data follows
```

* `0x8001`: size 8 required; read u32 decoded size at +4
  (`0x140DCBBBE`–`0x140DCBBCB`). Multiple records are not explicitly
  rejected in this read path; the last 0x8001 wins.
* `0x8002`: size 8 required, value ignored here (`0x140DCBBB1`). Other
  semantics outside this read path have not been established.
* `type < 0x8000`: the code advances by the size **twice**, once at
  `0x140DCBBAD` and again at `0x140DCBBD6`. This unusual branch is preserved
  with positive-progress and bounds guards; no retail examples available.
* Other critical types: reject.
* The final consumed extra count must equal the MFT extraBytes
  (`0x140DCBBDD`–`0x140DCBBE8`).

The codec input starts after extraBytes (`0x140DCBBF4`–`0x140DCBBFE`).
Nonzero decoded size triggers streaming decoder setup (`0x140DCBC05`–
`0x140DCBC0F`) and the decode branch at `0x140DCBCC2`–`0x140DCBCFC`.
Otherwise the read path copies stored content after the prefix. Therefore
`extraBytes != 0` is not a compression decision. `extraBytes == 0` selects
stored for this ordinary archive read path.

For valid framed allocations:

```
strippedSize = storedSize - 4 * ceil(storedSize / 65536)
payloadSize = strippedSize - extraBytes
decodedSize = declaredDecodedSize != 0 ? declaredDecodedSize : payloadSize
```

No checksum or auxiliary-header bytes are included in the returned payload.
Reserved archive metadata regions are not ordinary FileArchive payloads.

## Writer and actual codec

At `0x140DCECF0`, the writer attempts generic compression with its normal
Method 0 settings (`0x140DCEDD9`), then compares compressed length plus
framing/overhead against original length (`0x140DCEE04`–`0x140DCEE1E`),
falling back to the original data when the savings are insufficient. The
comparison uses 16 bytes of headroom in the observed expression; this
patch does not claim to reproduce the writer's compressor or selection
threshold byte-for-byte. When compressed, the writer emits LE
`0x80010008` followed by original byte length (`0x140DCEE89`–`0x140DCEE97`),
moves codec input by eight bytes and sends extraBytes=8 onward. There is an
alternate byte-swapped writing branch, not ported by this little-endian DAT
patch. Forced Castlemist Method 0 encoding uses the corrected record type;
it is not a full client writer and does not automatically choose stored.

Generic CmpDecompress (`0x140DB3200`): equal input/output sizes copy bytes;
otherwise method is high nibble of first LE dword (`0x140DB334A`), 0 calls
`0x140DB7FF0`, 1 calls `0x140DB5E10`, others fail. Generic Method 1 is a delta
codec, not proven in ordinary FileArchive allocations. FileArchive invokes
streaming state machine at `0x141589850` which skips the first nibble and
uses the second nibble plus one for minimum match length (around
`0x141589954`–`0x141589968`). Castlemist deliberately requires Method 0
rather than ignoring or misdecoding nonzero method nibbles; it reports
unsupported methods. No delta decoder is added.

## Compatibility and testing

* Default archive extraction is native; `--codec legacy`, `stored`, `method0`,
  `raw` remain explicit recovery options. Standalone `decompress` accepts
  `--extra-bytes N` for native selection or defaults to fixed-eight Method 0
  for legacy loose dumps. GUI loose-file guesses only 8 and 0; other extra
  lengths need MFT metadata or explicit CLI selection.
* Fixed `compression_flag` C++ and `comp_flag` database names remain raw
  extraBytes for compatibility; actual codec is derived from the auxiliary
  header. Index fingerprint `decode-v3` forces a refresh of old derived data.
* Four existing selectable decoders are preserved. Standard eight-byte
  compressed entries keep the fast path; variable headers use a stripped
  buffer and streaming Huffman tables, with Compare checking both tables.
* Bounds guards reject malformed records, invalid CRC framing and nonzero
  methods. All CRCs checked before output, including prefix requests.
* No eager reading of hundreds of thousands of entry headers on DAT open;
  `MftData::uncompressed_size` remains unknown for nonzero extraBytes until
  payload inspection/indexing. The index stores actual decoded size.
* The initial focused Linux run passed 27 tests, including the native
  DAT and Method 0 suites.

## Windows archive check for v0.6.0

On the 90,016,236,040-byte archive (MFT sequence 14368), `gw2dat_cli info`
reported matching header, MFT and directory CRCs. The directory had
1,129,295 slots, including one unused slot. The Release test run with
the generated structure template passed all 34 archive integration cases.

`tools/inspect_archive_codecs.py` counted 823,642 used ordinary rows.
Of those, 5,088 had no auxiliary header and 818,554 had an eight-byte
header. The default sample of 2,048 nonzero headers contained only
`0x8001` records and Method 0 streams. Two compressed payloads were at
least as large as the decoded result. Size alone cannot select a codec.

The census reads prefixes. It cannot establish payload integrity, rule
out uncommon codecs in unsampled rows or establish parity with other
game builds. Run `--all` for a complete header survey.
