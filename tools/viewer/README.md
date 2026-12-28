# gw2viewer — Direct3D 11 GW2 model viewer

Loads a `.modl` straight out of `Gw2.dat` and renders it textured:

```
Gw2.dat → Method0 decompress → parse MODL (GEOM geometry + FVF, MODL materials)
        → decode ATEX diffuse → D3D11 vertex/index/texture → orbit-cam render
```

This prototype uses the [native readers](../../include/castlemist/native/)
and HLSL compiled at runtime. See the [vertex format notes](../../docs/research/vertex-fvf.md)
for material heuristics. For archive shaders, use `gw2gsviewer` or the
[main application's renderer](../../README.md#checking-model-playback).

## Material-driven rendering (§6)

The extractor reads the full material (`materialId`, `materialFlags`,
`sortLayer`, per-texture `token`/`flags`/`uvIndex`, and float4 `constants`).
Because these legacy materials leave `materialId`/tokens at 0, texture **roles**
are resolved by the format heuristic the notes recommend (§6.3):

- **3DC/BC5/ATI2 → normal map** → tangent-space normal mapping (TBN built from
  the FVF tangent-frame; X,Y sampled, Z reconstructed).
- **largest DXT/BC7 → diffuse** → tinted by the first material constant.
- **grayscale diffuse → effect** → treated as an unlit mask: luminance drives
  alpha, tinted, alpha-blended with depth-write off (the ethereal look).

Surface models get normal-mapped lambert + hemispheric ambient; effect models
(e.g. base-id 291978) render as blended glows instead of flat grey.

## Build and run

From the repository root with the [build prerequisites](../../docs/building.md)
and [structure template](../../docs/struct-template.md) in place, run

```powershell
cmake --preset debug
cmake --build --preset debug --target gw2viewer
$dat = "C:\Games\Guild Wars 2\Gw2.dat"
$schema = ".\dumps\packfile\gw2_packfile.json"
.\build\debug\bin\gw2viewer.exe --dat $dat --template $schema --index 291830
```

Drag with the left mouse button to orbit. Use the wheel to zoom.
Append `--shot out.png` for a single frame. The sample indices 291830
and 291982 showed a cliff and a painted billboard in the original archive.

**Selector detail.** This prototype passes both `--base-id` and `--index`
directly to the zero-based MFT vector. Subtract one from a base ID shown
in the main browser, or use `--file-id` with an archive alias.

## Known limits

- Roles come from the **format heuristic**, not the actual Amat shader, so a
  material whose slots don't follow the usual format convention can mis-assign
  (e.g. a spec map read as diffuse). Faithful per-slot roles need the AMATGRMT
  sampler-token binding (§6.1–6.4), which these legacy materials don't carry.
- One diffuse + one normal per mesh; no specular/emissive maps, UV animation,
  skinning, or LOD selection yet.
- FVF coverage: bits 0–23 (position/normal/tangent-frame/UV F32+F16). The rare
  compressed-position variants (bits 24–29) aren't unpacked.
- Effect blending is single-pass alpha (no per-object sort), so overlapping
  transparent triangles can show ordering artifacts.
