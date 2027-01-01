---
name: gw2-map-scene
description: GW2 map (mapc/area) prop-placement parsing + coordinated multi-model scene rendering in castlemist
metadata: 
  node_type: memory
  type: project
  originSessionId: 47e51c6f-31f3-480e-a546-008fa6fc0b77
---

# Map scenes and prop placement

castlemist renders a map as a terrain heightfield with placed models, optional collision geometry and zone layers. The original prop placement sample is fileId 2257438/2962409 at index 179282.

The orbit camera frames the prop bounds when available. Fly uses the combined bounds of the props and terrain. Collision and zone overlays do not affect either camera. The map rectangle can be rectangular, as on baseId 355223 (1280 by 640 tiles).

**Map file format:** a **`mapc`** (or `area`) PF packfile holds many chunks (`trn`=terrain, `havk`=collision, `zon2`, `env`, `prp2`=props, …). Prop placement is the **`prp2` chunk** → `PackMapPropV21` (fileTypes key resolves via the `area` container map; the `mapc` container reuses the same chunk types — Extractor's `chunkType` falls back to the global `chunks` table so it resolves for `mapc` too). `prp2.propArray[]` = `PackMapPropObjV21`, and `prp2.propInstanceArray[]` = `PackMapPropObjInstanceV21` (a base prop + a `transforms[]` list of extra `PackMapPropTransformV21{position,rotation,scale}` reusing the same model). Each prop obj: **`filename`→model fileId**, `position` float3, `rotation` float3 **Euler radians**, `scale` float, `bounds` float4.

**Coordinates.** Props sit on the XY ground plane with negative Z toward the sky. The dominant rotation is yaw around Z, stored in `rot[2]`.

**Code:**
- `gw2model.hpp`: `Extractor::parseMapProps()` → `vector<MapProp{fileId,pos[3],rot[3],scale,bounds[4]}}`. CLI **`gw2dat_cli map --index N --template ...`** dumps propCount/uniqueModels/bounds/sample. Validated on idx 179282 = **14 props / 11 unique models**.
- `src/extract/map_scene.cpp` resolves every distinct prop and zone file ID together. The static preview shares decoded textures, prefers reduced mips and skips external animation banks. The terrain has a separate heightfield in `MapScene`.
- `src/render/geometry.cpp` uploads the models and terrain. Orbit rendering shares visibility across the depth, opaque and translucent passes. `clear_scene()` releases the map, including its texture workers.
- `src/ui/preview.cpp` hands the map to `set_scene()` and selects Fly. The info panel reports the prop count, terrain dimensions, chunk count and PIMG file ID.

## Static and progressive rendering

**Fly**, **Full** and **Map shaders** use the Direct3D scene. Props and
zones start visible. The static preview loads each unique model once and
uses a maximum texture edge of 128 pixels above 1,024 unique models.
**Map shaders** loads DXBC materials for supported props. The terrain stays
reconstructed.

**Native map** uses the bgfx surface and shares the static preview's placement
list. The [load plan](../../src/render/detail/native_map_plan.h)
groups placements by file ID across layers and prioritizes nearby models
in enabled layers. Zone jobs follow the other layers. Disabling a layer
prevents scheduling pending jobs that only appear there.

On Queensdale (base ID 137059), the archive contains 11,687 prop placements
using 2,181 different file IDs. The old first-600 cutoff excluded models
before the camera could see them. Of the 248 `zon2` grids, 243 use
`(length, flag)` pairs and five store one byte per cell. Every nonzero run
fills its full length. Expanding both formats yields 247,804 placements.
The high nibble identifies the one-based layer. Bits 1–3 select the
zero-based model within that layer, matching layers with one to eight variants.

The 4,381 `havk.zoneModels` positions round to occupied cells on the
48-unit grid. Of these, 4,370 match exactly one zone instance. The preview
and mesh export use the stored translation, rotation and scale for these
instances. Ambiguous and unpaired instances use the cell centre, terrain
height, zero rotation and unit scale. These approximations can affect the
outline of a canopy.

The Native map preview budgets 384 MiB for textures and 192 MiB for geometry, with
texture edges capped at 256 pixels. Other limits apply to programs, draws
and buffers. Check the viewport counters for resources skipped during a
load. These are preview limits. The [Homestead overlay](homestead-layout.md)
has its own layer and can be framed independently.

## Observations from the Direct3D scene

**Verified render (idx 179282):** screenshot shows 11 distinct models placed at world coords — palm tree, structures, teal platform, striped cylinders, marker rows, coral — a real coordinated scene. See [castlemist-app](castlemist-app.md), [gw2-skeleton](gw2-skeleton.md).

**Terrain.** See [the heightfield and PIMG notes](gw2-terrain-heightmap.md) for the trn v14/v15 layout and the terrain pass shared by Fly, Full and Map shaders.

**Map loading.** Workers share a read-only archive index and open independent file handles for asset bytes. A cache per load uses one initialization per texture file ID. Each prop keeps only the diffuse and normal maps it uses. Selecting Shader rebuilds the materials with all referenced samplers, using the same cache policy. Texture edges are limited to 512 pixels for up to 128 models, 256 through 1,024 models, and 128 for larger sets. The render thread shares GPU texture views by baseId within each upload batch.

**Fly detail.** The renderer batches visible props by model and detail level. At small projected sizes it uses simplified index buffers built from the authored mesh. This reduces distant vertex processing at the cost of some silhouette detail and extra draw calls when multiple levels of a model are visible.

**DDS uncompressed preview FIXED (2026-07):** `dds.cpp parse_dds` only handled BC1–BC7 → GW2's plain **uncompressed** DDS (e.g. fileId 2590159 = 32-bit BGRA, masks B=0xFF/R=0xFF0000, no FourCC) were rejected → blank preview. Added `uncompressed_from_pixel_format` (32bpp BGRA→`B8G8R8A8_UNORM`/RGBA→`R8G8B8A8_UNORM`, 16bpp 565/1555/4444, 8bpp→R8) + `uncompressed_bpp_from_dxgi` for DX10-header uncompressed formats; pitch = width·bpp. `set_texture` (d3d_renderer) uses the DXGI format directly so the GPU does the B/R swizzle — no CPU conversion. `dxgi_short_name` labels the new formats.

**Water.** A single instanced pass draws the Havok water level over potentially submerged chunks. The depth buffer clips the shoreline. Maps without a water level omit this pass.

**PROP ROTATION ORDER IS Y·X·Z -- verified against the client, 2026-08 (was an assumption).** The early XYZ assumption misoriented props with pitch or roll. Gw2-64.exe builds a prop's world transform in one leaf helper (`sub_1409C8920` in the IDB), called from `PrContext_LoadPropModel` as `(out, scale, &prop->position, &prop->rotation)` -- `PrProp` holds position at +32 and rotation at +44, both float3, matching `PackMapPropObjV3{position:float3, rotation:float3}`. It takes cos/sin of `rotation[0..2]` and writes a **float3x4** (3 rows of 4 floats, translation in the 4th column) whose 3x3 part is, with `cx=cos(rot[0]) sx=sin(rot[0]) cy=cos(rot[1]) sy=sin(rot[1]) cz=cos(rot[2]) sz=sin(rot[2])`:

```
[ cz*cy - sy*sx*sz   cz*sx*sy + sz*cy   -cx*sy ]
[ -cx*sz             cz*cx               sx    ]
[ cy*sx*sz + cz*sy   sz*sy - cz*cy*sx    cy*cx ]
```

Checked numerically against all six orderings in `math.h`'s row-vector basis: **only `rotY * rotX * rotZ` matches**. With `rot[0]`/`rot[1]` zero it collapses to a plain yaw about Z, consistent with "rot[2] is the yaw, GW2 is Z-up". Fixed in `sceneWorld()` (`src/render/detail/math.h`), which every map path shares, so the orbit views got the correction too.

**Fly view.** `RenderMode::MapFly` uses the same textured terrain as the orbit camera. Static props use compact geometry with ambient occlusion. At very small projected sizes the renderer can cluster vertices into a simpler mesh.

- `src/render/detail/map_fly.h` -- 16-byte `MapVtx` (pos + normal/AO packed R8G8B8A8_UNORM) vs GVertex's 144; 64-byte `MapInstGPU` (world matrix as 3 columns + per-layer tint).
- `src/render/map_fly.cpp` -- flattens every submesh of a model into ONE vb/ib (legal only because there are no materials to rebind), bakes AO, culls, draws. **Roughly one draw call per visible model per LOD** for a whole map.
- **AO is baked per model at load, in model space**, so it is shared by every instance and costs nothing at runtime: voxelize the model into a 32/48^3 occupancy grid, then march 16 cosine-weighted hemisphere rays x 8 voxels per vertex. Cannot see between objects (a prop does not darken the terrain under it) -- that needs a screen-space pass.
- `src/render/flycam.cpp` -- free camera carrying an explicit orthonormal basis, NOT yaw/pitch. Euler angles need a clamp short of vertical; rotating the basis about its own axes has no pole, so pitch is unclamped and the camera can fly inverted. Roll accumulates by design; `fly_level()` re-levels.
- Framing uses the FULL scene box (`g_scene_lo/g_scene_hi`), not `g_scene_center/g_scene_radius` -- those track the prop-only box on purpose, and using them started the camera *under* the terrain on maps whose props cluster inside a big ground plane.
- Shading: hemisphere ambient + one directional light from the map's `env` rig, x baked AO, x per-layer albedo, then **gamma-encoded** (the swap chain is non-sRGB; writing linear radiance straight out is what made the first pass read as dark and muddy).
- A map and a single model now coexist: `clear_model()` no longer tears the scene down, and `g_scene_shown` picks which owns the surface ("Map" toggle). Layer toggles are Props / Terrain / Zones / Collision (Terrain was previously forced on with no toggle).
