# Model archive audit

The [playback guide](../../../README.md#checking-model-playback) shows how
to reproduce the scan using `gw2bgfx_audit` from the v0.6.0 Windows tools ZIP.

[Full audit](model-audit.csv) · [Earlier FX audit](fxaudit.csv) · [Files to investigate](model-followup.csv) · [Research tasks](../../../TODO.md#model-playback-research)

This snapshot covers the indexed MODL and AMAT containers in a 90,016,236,040-byte
archive with 823,658 MFT entries. Each row represents one container.
The scan checks decoding and references. It cannot establish pixel accuracy.

| Container | One file ID | Two file IDs | Total |
| --- | ---: | ---: | ---: |
| MODL, including animation banks | 28,122 | 173,043 | 201,165 |
| AMAT | 32 | 2,833 | 2,865 |
| Total | 28,154 | 175,876 | 204,030 |

`base_id` is the one-based MFT position. `file_id_1` and `file_id_2` identify
the same entry in ascending file ID order, as in the archive browser.
Empty ID fields indicate missing aliases. Use file IDs to locate an entry
after an update because base IDs can change.

The earlier FX audit preserves its original measurements. Its file IDs
come from matching each `base_id` to the full audit for this snapshot.

| Columns | Meaning |
| --- | --- |
| `modl`, `anim`, `bgfx` | Chunk versions. −1 means absent. A MODL container can hold only animation data. |
| `clips`, `bad_clips` | Local clip count and how many failed decoding. |
| `constants`, `uv`, `cloud_tracks`, `missing_curves` | Material, UV and cloud track counts, plus referenced curves without controls. |
| `materials`, `missing_amat`, `imports`, `missing_bank` | Direct material and bank references and their unresolved counts. |
| `emitters`, `mesh_emitters` | Total emitters and those with a mesh reference. |
| `programs`, `bad_programs` | Forward shader selections checked and failures across variants 0, 1 and 2. |
| `unmatched_*` | Tracks with no matching local emitter, texture UV ID or material in the default permutation. |
| `error` | Read or parsing exception, if any. |

The scan decoded 169,568 clips and checked 8,595 shader selections. All
363,415 direct AMAT references and 34,109 bank references resolved.
The follow-up CSV contains rows with a nonzero `unmatched_*` count or
`mesh_emitters`. See the [research tasks](../../../TODO.md#model-playback-research)
for visual failures that require a separate frame test.

## Refresh

Use the [audit command](../../../README.md#checking-model-playback) with a
matching index and template. Check the exit status and review any errors
before replacing this snapshot. From the repository root, run

```powershell
Copy-Item build/model-audit.csv docs/research/audit/model-audit.csv
Import-Csv build/model-audit.csv | Where-Object {
    [int]$_.unmatched_cloud_tracks -or [int]$_.mesh_emitters -or
    [int]$_.unmatched_uv_tracks -or [int]$_.unmatched_material_tracks
} | ConvertTo-Csv -NoTypeInformation | Set-Content -Encoding ascii docs/research/audit/model-followup.csv
```

Update the counts and archive details above when the snapshot changes.
