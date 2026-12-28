# MFST IDs and language pack coverage

Start with the [browser walkthrough](../../README.md#browse-asset-manifests).
For the on-disk records and stream relationships, see
[asset manifests](gw2-asset-manifests.md).

In the installation checked for build **211934**, 304 of 307 manifest
groups resolved completely. All **109,278** unresolved records came from
three full language groups. The archive contained every English sound
bank in the English group and the minimal string tables for all four
languages. The installed files can differ between players and builds.

## What was present

| Group | Group ID | Flags | Records | Resolved | Unresolved |
| --- | ---: | ---: | ---: | ---: | ---: |
| English | 296040 | 0x09 | 37,672 | 37,672 | 0 |
| French | 296042 | 0x09 | 36,816 | 0 | 36,816 |
| German | 296043 | 0x09 | 36,559 | 0 | 36,559 |
| ChineseSimplified | 1051220 | 0x09 | 35,903 | 0 | 35,903 |
| MinimalEnglish | 970571 | 0x89 | 1,178 | 1,178 | 0 |
| MinimalFrench | 970573 | 0x89 | 1,178 | 1,178 | 0 |
| MinimalGerman | 970574 | 0x89 | 1,178 | 1,178 | 0 |
| MinimalChineseSimplified | 1051212 | 0x89 | 1,178 | 1,178 | 0 |

The English group contained `ABNK` files. Each minimal group contained
`strs` files. The absent groups have metadata only, so their individual
payload types could not be inspected. Their declared sizes add up to
29,217,116,616 bytes before archive compression.

## What the IDs mean

The [client's group loader](gw2-asset-manifests.md) associates a logical
asset with a particular versioned file. The archive directory maps file IDs
to one-based MFT rows. The same number can appear in different columns.
These two records in **Global** illustrate the difference.

| Search in MFST Browser | Asset ID | File ID | Archive Base ID |
| --- | ---: | ---: | ---: |
| `asset:81639` or `file:2892432` | 81639 | 2892432 | 402651 |
| `base:81639` | 71554 | 71554 | 81639 |

Entering `81639` alone in the MFST record filter returns both. In the
archive list, `asset:` searches imported manifests across all groups and
resolves each match through its versioned file ID. The archive list's
`file:` search accepts any directory alias. In the MFST record filter
`file:` matches the versioned ID column exactly.

## How the counts were verified

1. Read the file ID directory directly from Gw2.dat. All 1,129,294 active
   ID mappings agreed with the SQLite `file_ids` table.
2. Check every MFST record against that directory using its versioned file
   ID. There were 2,537,235 memberships across 932,918 distinct file IDs.
   Groups can share an asset.
3. Repeat the lookup with the logical asset ID. All 2,427,957 resolved
   memberships mapped to the same row through both IDs. For the remaining
   109,278 records neither ID appeared in the directory. Each of those
   records had a distinct file ID. Trying logical IDs as a fallback would
   recover zero files in this archive.

The MFST Browser checks language groups marked by flag `0x08` against
the open DAT. It infers **Not installed** only for a nonempty group with
no matching file IDs or logical aliases when a different group with exactly
the same flags resolves completely. A minimal group therefore cannot
establish that a full language pack is present. Partial groups, unresolved
versions and unconfirmed cases retain **Missing** for unavailable rows.
This inference describes the archive contents, independent of launcher settings.

## Reproduce the check

Run this read-only query on an index containing both the archive directory
and the matching Local.dat import. The last column counts records whose
logical alias exists despite the requested version being unavailable.

```sql
SELECT m.name, m.flags, count(*) AS records,
       count(v.base_id) AS resolved,
       count(*) - count(v.base_id) AS unresolved,
       sum(v.base_id IS NULL AND a.base_id IS NOT NULL) AS alias_only
FROM asset_manifests AS m
JOIN manifest_records AS r ON r.manifest_id = m.manifest_id
LEFT JOIN file_ids AS v ON v.file_id = r.file_id
LEFT JOIN file_ids AS a ON a.file_id = r.asset_id
GROUP BY m.manifest_id, m.name, m.flags
HAVING (m.flags & 8) <> 0 OR count(v.base_id) <> count(*)
ORDER BY m.flags, m.manifest_id;
```
