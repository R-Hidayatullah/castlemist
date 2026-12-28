---
name: gw2index-tool
description: gw2index — fast resumable multithreaded GW2 .dat indexer (SQLite) + query MCP
metadata: 
  node_type: memory
  type: project
  originSessionId: 13b23349-78bf-4e5b-8435-3d0f28873c5a
  modified: 2026-07-25T15:47:35.216Z
---

# Indexing Gw2.dat with gw2index

The [indexer](../../tools/gw2index/gw2index.cpp) and the GUI use
[index_builder.cpp](../../src/db/index_builder.cpp). Follow the
[setup guide](../generating-data.md#indexing-an-archive) to create or
update the database. The July prototype used a separate build script and
guessed compression from a flag. Both details changed.

## How updates work

Worker threads read and decode entries, classify payloads and record
packfile chunks. A single writer batches SQLite transactions. On a later run
the builder compares the decoder revision, offset, size, CRC and auxiliary
header length. The current fingerprint begins with `decode-v3`. Older entries
are reprocessed, and missing texture metadata is backfilled. Use `--full`
to retry all entries or refresh chunk variants after a template change.

## Reading a row

| Field | Interpretation |
| --- | --- |
| `base_id` | One-based MFT position. A physical row may have multiple aliases in `file_ids`. |
| `comp_flag` | Historical SQL name for `extraBytes`, the auxiliary header length. |
| `actually_compressed` | Codec result after successful header inspection and decoding. |
| `size`, `size_stripped` | Stored size and size after removing CRC framing. |
| `uncompressed_size`, `size_final` | Decoded length. The older column `size_final` is retained for compatibility. |
| `mft_usize` | Size known before decoding. This can be zero for nonempty files. |
| `error` | Read or decoding failure. A failed decode leaves the type as `binary`. |
| `type`, `container` | Detected payload type and, for packfiles, container code. |

The [codec audit](gw2-archive-extra-codec.md) explains why a nonzero
`comp_flag` alone cannot identify compressed data. In the original
808,155-row survey, all 803,112 rows with `comp_flag = 8` had `mft_usize = 0`.
Base ID 3203 produced 10,926,020 bytes on extraction. That historical example
illustrates why the browser displays the decoded length.

## Related tables

- `chunks` stores each chunk's sequence, FourCC, version, size and matching
  template variant. The reader checks the container-specific mapping before
  falling back to the global chunk map.
- [Texture metadata and mips](../texture-index.md) describe each decoded
  surface without storing its pixels.
- [Manifest imports](gw2-manifest-coverage.md) associate logical asset IDs
  with archive file IDs. [API imports and offline names](asset-names.md)
  add labels and references.
- The [index MCP server](../../mcp/README.md#gw2index) exposes read-only
  lookups, filters and chunk queries.
