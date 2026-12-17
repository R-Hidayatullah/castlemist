# ArenaNet texture indexing

Run **File > Build Index DB** against the existing database or run gw2index with
the same archive and output paths. The first incremental run backfills missing
texture records. Subsequent runs skip matching entries, including recorded
decode failures. Use --full to retry after a decoder change.

Join entries and texture_metadata on base_id. The container signature stays in
entries.magic. format_id is the ArenaNet format enum. mip_count counts decoded
levels starting at level zero. surface_bytes sums reconstructed block or raw
surface sizes before RGBA conversion. No pixel or block data is stored.
The indexer limits each texture to 67,108,864 pixels to bound allocations.

complete = 1 means the inflater finished and produced at least one mip. The
decoder stops at sub-block dimensions. This check does not validate pixel
colors. A failed texture keeps completed levels and a separate error string.
Archive read and compression errors stay in entries.error. The gw2index MCP
idx_lookup result includes texture.mips when available.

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
