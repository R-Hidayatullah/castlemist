# Explore records absent from the API snapshot

On December 30, 2026, the local archive for build **211934** contained
**536** mount skin, minipet and novelty records with no corresponding ID in
the imported public API snapshot. The CSVs include every such record, even
when the name or model could not be resolved.

| Content type | Archive IDs | API IDs matched | Absent from API | With a readable name | With a model |
| --- | ---: | ---: | ---: | ---: | ---: |
| [302 · Mount skins](unlisted-mounts.csv) | 869 | 489 | 380 | 306 | 379 |
| [48 · Minis](unlisted-minis.csv) | 1,043 | 995 | 48 | 3 | 44 |
| [410 · Novelties](unlisted-novelties.csv) | 389 | 281 | 108 | 8 | 107 |

The last two columns count only the records absent from the API snapshot.
An absent ID does **not** prove that an item is unreleased. Type 302 also
contains chair variants, skiffs and alternate models. Several IDs share a
name or a model. Some type 410 records look like individual results of
random tonics. The snapshot may also predate an API change. These lists
make no claim about account unlocks, availability or future releases.

## Looking up a row

In **Character Creation → Explore**, enter `#` followed by the CSV's
`data_id` in the corresponding search box. For example, novelty `#389`
is Music Box Chair in this archive. Mount skin `#866` also references its
model file `3833059`. The two content IDs remain distinct.

- `archive_name` is the readable English text for `name_text_id`, with
  optional plural suffixes removed. Blank fields mean missing, locked or
  unsuitable text. Mount skin 160 points to an unlock reminder.
- `default_skin_id` follows the mount definition to its default type 302
  skin. `slot` is the type 410 category.
- `icon_file_id` and `model_file_ids` are archive file IDs. A blank model
  field means the tested links did not yield a standalone model.
- `same_model_api_ids` lists public IDs in the same category that resolve to
  any of the same model files. This is evidence of shared geometry only.
- `mesh_hint` gives up to three mesh tokens from the offline model scan
  for unnamed records. The tokens can be generic, truncated or misleading.
  Multiple values in a field are separated by a vertical bar.

## How the comparison was made

1. Read the 32 PF64 `cntc` packs at file IDs 1282830 through 1282861 with
   [read_explorer_catalog](../../../src/core/content_pack.cpp). The reader
   checks each object's type and follows local and external reference
   fixups. Only file-index fixups select entries from the root file table.
2. Compare the +40 ID **within its type** to `api_objects.data_id` for
   `mounts/skins`, `minis` or `novelties` in the local index. All 1,765
   matching IDs also matched their API icon file. Keep the set difference
   for each type, sorted by ID. No ID was inferred from a name or icon.
3. Resolve the text IDs through the matching [offline names database](../asset-names.md).
   For missing names, look up mesh tokens by model file ID through
   `file_ids` and `hints`. All listed model files in this build resolved
   to a MODL containing GEOM. That check does not verify animations, seat
   sockets or effects.

The CSVs are a dated reference. The viewer builds its own lists from the
open archive. See the [preview and reference notes](../character-movement.md).
