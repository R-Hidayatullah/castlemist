# ArenaNet texture indexing

Choose **File > Build Index DB from .dat** and select the existing
database, or [rerun gw2index](generating-data.md#indexing-an-archive).
Missing texture rows are backfilled. Subsequent runs skip matching
entries, including recorded decode failures. Use `--full` to retry them.

Join `entries` and `texture_metadata` on `base_id`. The index stores
metadata only. The indexer limits each texture to 67,108,864 pixels.

| Column | Meaning |
| --- | --- |
| `entries.magic` | Container signature |
| `format_id` | ArenaNet format enum |
| `mip_count` | Number of decoded levels starting at level zero |
| `surface_bytes` | Total block or raw surface bytes before RGBA conversion |
| `complete` | 1 when inflation finished with at least one mip. Pixel colors still need visual verification. |

A failed texture keeps completed levels and a separate error string.
Archive read and decoding errors stay in `entries.error`. The
[gw2index MCP server](../mcp/README.md#gw2index) includes `texture.mips`
in `idx_lookup` when available.

## Find terrain and dictionary levels

```sql
SELECT base_id, fourcc, level, m.width, m.height, printf('0x%X', flags) AS mask
FROM texture_mips AS m JOIN texture_metadata USING (base_id)
WHERE (flags & 0x210) != 0
ORDER BY base_id, level;
```

## Review failures by format

```sql
SELECT fourcc, error, count(*) AS textures
FROM texture_metadata WHERE complete = 0
GROUP BY fourcc, error ORDER BY textures DESC;
```
