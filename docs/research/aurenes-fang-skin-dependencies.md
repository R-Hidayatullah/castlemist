# Aurene's Fang skin dependencies and sound cues

See the [rendering comparison](aurenes-fang-rendering.md) for the blade
and translucent meshes. The [audio controls](../../README.md#model-sound-and-emotes)
can play resolved cues individually. With **Anim sound** enabled, the
`DrawingA` and `StowingA` clips trigger their groups at time zero.

The skin record links the weapon model and its sound package independently.
Preview the weapon through the skin record, or open its model with a cached
content map that links it to this skin. The MODL alone has no sound link.

## From chat link to archive entries

Verified against the local Guild Wars 2 archive on 2026-12-17. Decode `[&Cs4pAAA=]` as skin ID **10702**. In this archive the matching `cntc` pack has base ID **354147**. The type 66 object is 672 bytes long and starts at offset 871240 in the content array. Its public ID at +40 is 10702. The internal ID at +20 is 13077.

Find the file relocations in this object's range using `fileIndices`. Resolve each stored index through the shared `fileRefs` table, then look up the resulting file ID in the archive index. Offsets below are decimal bytes from the object start. Repeat the lookup after a game update because the mapping can change.

| Offset | File ID | Base ID | Format | Observed role |
| ---: | ---: | ---: | --- | --- |
| +48 | 2596928 | 653912 | MODL | Main sword model |
| +72 | 2596929 | 545366 | AMSP | Draw and stow sound package |
| +88 | 2596930 | 77925 | ATEU | Skin icon, [matched to the API](asset-names.md#direct-cntc-fields) |
| +224 | 2596931 | 653909 | MODL | Additional model |
| +256 | 2596932 | 653918 | MODL | Additional model |
| +288 | 2596933 | 653917 | MODL | Additional model |
| +320 | 2596934 | 653929 | MODL | Additional model |
| +352 | 2596935 | 653920 | MODL | Additional model |

## Main model

File 2596928 contains MODL, SKEL, PRPS, ANIM, GEOM and ROOT chunks. Its parsed filename fields yielded **39 distinct file IDs** across 9 AMAT packages, 27 indexed textures and 3 DDS files. No direct AMSP or ASND reference appeared in those fields. These counts cover the model's declared references, including materials that a particular draw may skip.

The five additional models need individual inspection. Their presence alone does not establish which ones are visible together or which produce the weapon's effects.

## Sound package

File 2596929 has two meta-sounds. Each trigger marker's cue matches a meta-sound name. Decoding the 64-bit tokens gives the following groups. All ten file IDs resolve to ASND entries.

| Action | Cue | Decimal token | ASND file IDs, inclusive |
| --- | --- | ---: | --- |
| Draw | `lgnddraw` | 791956044012 | 2593566 through 2593570 |
| Stow | `lgndstow` | 807071267052 | 2593571 through 2593575 |

Both groups use category `foley` (26391014), a 0.5-second fade-out, `channelMax = 1` and `fileIterateMode = 2`. The archive establishes the grouping. The client's variation selection algorithm and exact playback timing remain unverified.

## Reproduce in Castlemist

From the repository root in PowerShell, use the release CLI and generated packfile template to inspect the two branches.

```powershell
$dat = 'C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2\Gw2.dat'
$cli = '.\build\release\bin\gw2dat_cli.exe'
foreach ($id in 2596928, 2596929) {
    $json = & $cli parse --dat $dat --file-id $id --template dumps/packfile/gw2_packfile.json --max-depth 16
    if ($LASTEXITCODE -ne 0) { throw "Could not parse file $id" }
    $json | Set-Content -Encoding UTF8 -LiteralPath (Join-Path $env:TEMP "aurene-$id.json")
}
```

Inspect the model's `filename` fields and the sound package's `metaSound`, `fileName` and `triggerMarker` arrays. For a skin preview, preserve all eight skin references and group audio choices by cue. A useful regression test is to resolve skin 10702 and verify that both cues expose five clips each in this archive.
