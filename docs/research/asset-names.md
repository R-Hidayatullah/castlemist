# Looking up assets without an API match

Build a current Gw2.dat index first. Run these commands from the repository
root with a fresh output path. An API import is optional. From the
extracted tools ZIP, skip the build step and use `.\gw2names.exe`.

```powershell
cmake --build build/release --target gw2names
build/release/bin/gw2names.exe dumps/index/gw2_index.db dumps/index/gw2_names.db
```

The tool opens the index read-only, checks it against the archive MFT and
creates a separate SQLite database. Add `--no-models` to skip the large MODL
scan. The catalog is a snapshot. Regenerate it after a game patch. Its
standalone API columns reflect the API import at the time of the scan.

## In Castlemist

Keep `gw2_names.db` next to `gw2_index.db` and open the **index** in
Castlemist. The browser checks the archive path, size and MFT entry count.
It uses the current index's API names first. Gaps in the **API name** column
show a **[cntc]** name, then a **[mesh]** or **[material]** hint if available.
Search and **API models - named meshes** include these labels. Select a file
to see all its sources under **Archive names and hints**. The browser can
use the catalog without an API dump.

## Find a file

Open the output in a SQLite browser. The `names` view has one row per base
ID, even for entries without a file ID. Any file ID alias works.

```sql
SELECT * FROM names WHERE base_id = 727870;
SELECT * FROM names WHERE base_id = (SELECT base_id FROM file_ids WHERE file_id = 2759096);

-- Search names reported by game records, excluding anything already labeled by the API.
SELECT DISTINCT r.base_id, r.file_id, l.name, r.type, r.data_id,
       r.pack_base, r.uid, l.text_id, l.strs_file_id, l.slot
FROM refs r JOIN localized l USING(text_id)
WHERE l.name LIKE '%Conqueror%'
  AND NOT EXISTS (SELECT 1 FROM api a WHERE a.base_id=r.base_id);

-- Search authoring clues on models with no known content or API name.
SELECT base_id, file_ids, mesh_tokens, material_names FROM names
WHERE api_names IS NULL AND content_names IS NULL AND mesh_tokens LIKE '%mudskale%';

-- See which models use a texture, material or skeleton, including shared assets.
SELECT u.role, u.model_base, n.api_names, n.content_names, n.mesh_tokens
FROM model_uses u JOIN names n ON n.base_id=u.model_base
WHERE u.base_id=36474;
```

A content name identifies an object that references the file. An object
can point to several models, icons and effects. Several objects can use
one file. Query `refs` for the evidence behind a summary, including records
with no available text. `pack_base`, `type` and `uid` identify the source.
Treat `data_id` at +40 as a public ID only for types with verified mappings.

## How the lookup works

1. Read the root cntc pack (file ID 1282830). Each shard's file fixups
   address that shared table, including slot zero. Resolve its file IDs to
   base IDs through the archive MFT.
2. Read the name text ID at the byte offset for that record type, relative
   to the start of the object. The local `stringIndices` fixups usually point
   to internal identifiers or field labels. They cannot supply this ID.
3. Read the English file list from language zero of `txtm`. Divide the
   global text ID by `stringsPerFile` for the file index and use the remainder
   for the zero-based `strs` slot. Keep readable UTF-16 text verbatim.
   Missing or locked slots stay unresolved. Tokens like `[s]` and `%str1%`
   are game formatting.
4. Independently read GEOM v1 mesh tokens and material strings. A mesh
   token encodes at most 12 letters plus a suffix. Generic names such as
   `polysurface` and `AmatShader1` are common. In a sample of 5,747 MODL
   files the inline Granny model name was empty or `(merged)`. No GR2S
   chunks were indexed on this build. For dependencies, follow MODL v65–70
   material permutations and SKEL v1 external rigs.

For example, skin 11120 references file 2759096 (base 727870). The dword
at +104 is 1045964. With 1024 strings per file, English file index 1021
resolves to file ID 2678770 and slot 460 reads **Divine Conqueror Outfit**.

## Evidence and limits

To locate the fields, compare public IDs at +40 with same-type English API
objects and look for a repeated offset whose dword resolves to the matching
name. Thousands of distinct records agreed at +104 for skins and +128 for
items. This also verified types omitted from the importer, including guild
upgrades (+48), homestead decorations (+144) and traits (+100). See
[`name_offset`](../../src/core/content_pack.cpp) for the mappings. The
[NPC browser](gw2-npc-browser.md) also verifies species names at +404
using readable STRS records and their adjacent descriptions.
Offsets are empirical for this build's 64-bit cntc layout. Recheck them
after schema changes. Other integers in a record often happen to resolve
to unrelated text.

The local 823,658-entry index gave the following coverage on 2026-12-23.
Counts use distinct base IDs and the API snapshot available at scan time.

| Source | Entries | Models with GEOM |
| --- | ---: | ---: |
| Existing API labels | 45,165 | 15,060 |
| Additional readable content names | 5,137 | 1,768 |
| Further mesh or material hints only | 68,814 | 68,814 |
| GEOM with none of the above | | 100,251 |

A missing reference cannot establish that a file was retired. Other game
systems and earlier builds may still reference it. For older content, keep
snapshots from earlier archives and compare matching file IDs and file
contents. A base ID alone is local to its index. If no descriptive metadata
survives, keep the numeric ID and any manual label separate from recovered
names. Original source paths cannot be reconstructed from IDs alone.
