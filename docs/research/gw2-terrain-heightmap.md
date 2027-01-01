---
name: gw2-terrain-heightmap
description: GW2 MAPC heightfields, per-chunk materials and PIMG texture splatting
metadata: 
  node_type: memory
  type: project
  originSessionId: 2f6f1674-8f99-4cd3-88f9-9dd7abdb5770
---

# MAPC terrain

## Verified layouts

The `trn` v14 and v15 roots reference `PackMapTerrainMaterialsV14`. The
pointer width comes from the PF header. BaseId 355223 uses 32-bit pointers,
and 135797 uses 64-bit pointers. The v15 root has one additional trailing
field. The dimensions count tiles. The `parm` rectangle covers XY and
negative Z points toward the sky.

TRN row zero is the **maximum world Y** edge. The height and material
arrays retain their file order. The D3D terrain steps toward decreasing
world Y. CPU sampling, bgfx and the topography exporter reverse the row
lookup so that objects and ground agree. Exported images and float grids
start at the minimum XY corner and their row numbers increase with Y.

This orientation was checked against `havk.zoneModels` translations.
Using the last TRN row at minimum Y reduced the median absolute height
error on Queensdale from 687 to 0.44 world units. The same check on
base IDs 135797 and 355223 gave 0.14 and 0.82 units respectively.

The height array stores row-major chunks. The original 32-tile maps use
35 by 35 blocks; Comosus Isle (fileId 3718508 / baseId 215852) reports
832 x 704 tiles, verticesPerChunkSide=64 and 641927 heights, exactly
13 x 11 x 67 x 67. Decode source blocks using the declared tile count,
divisibility of map dimensions and exact sample count. A block with N tiles
uses N+1 to N+3 samples per axis. The two observed layouts repeat three
rows or columns between neighbours.
The preview treats one sample on each side as padding and retains the 33 or
65 vertices per axis that cover the source chunk. Both layouts feed the same
32-tile GPU LOD patches. Adjacent patches
use the same height texel at every edge. Zone scatter samples that same
grid. A 40 by 20 chunk map yields a 1281 by 641 heightfield. Comosus Isle yields an 833 x 705 shared heightfield and 572 GPU patches.
An unrecognised square array retains the flat-grid fallback.

The material table on the original maps contains one record per chunk.
For larger height blocks the preview accepts a table with one record per
GPU patch or one record per native chunk if the dimensions and count agree.
In the latter case it divides control UV rectangles and detail repeat counts
among the GPU patches, retaining texture phase across their edges. This
material mapping is a preview assumption pending a Comosus Isle capture;
unknown record counts leave neutral ground rather than hiding the heightfield.
Each high material
references texture table indices. The preview also accepts a low material
when the high reference is absent. Slots are identified by texture token.
The color and normal slots name archive files. The two control slots
supply a layer and a pair of coordinates in the paged image.

| MAPC baseId | Chunk grid | PIMG fileId | Resolved chunks |
| --- | --- | --- | --- |
| 355223 | 40 x 20 | 2687871 | 800 |
| 135797 | 17 x 26 | 195276 | 442 |
| 181141 | 10 x 10 | 1956285 | 100 |
| 182587 | 4 x 6 | 1513589 | 24 |
| 179283 | 2 x 2 | 2257414 | 4 |
| 119196 | 2 x 2 | 184791 | 4 |

On 355223, fileId 2687871 resolves to PIMG baseId 284127. Its two layers
each cover a 10 by 5 grid of 512-pixel pages. The preview uses 128 pixels
per chunk. Divide the binding coordinates by four to locate the page and
use the remainder for the subrectangle. For example, chunk 420 at (20,10)
uses page (5,2), fileIds 2687821 and 2687822. Solid PGTB entries use their
stored color. Missing entries use neutral controls.

## Surface reconstruction

The supplied terrain shader research identifies AMATs 184988 and 908243,
their low aliases 184989 and 908244, and the PS81 surface operations.
The implementation is in `src/render/detail/terrain_shader.h`.

- Blend R, G, B and A select detail layers D, C, B and A respectively.
  An empty control selects A. Multiply each weight by its texture alpha
  plus 0.01, then normalize. Use those weights for both color and normal.
- Standard materials use twice modx red for brightness and twice blue for
  saturation around the weighted RGB luminance (0.30, 0.59, 0.11).
  Green supplies the reflection mask.
- Alternate materials use blue for coverage and discard pixels below 0.5.
  The alpha channel in a control image is data, so the standalone PIMG
  preview starts in RGB mode. Use Alpha to inspect the fourth layer.

## Preview choices and unknowns

The page layout agrees with the six maps above. Exact runtime UV transforms,
animated UV data, sampler settings, normal tangent frame, specular response
and the game's reflection resources remain unverified. The preview uses
the second tiling byte for repeats, with a fallback of eight per chunk.
It projects the same detail textures onto steep walls to reduce stretching.
PIMG coordinates remain fixed. A missing material leaves neutral ground.

The GPU reads a single R32 heightfield. Four shared index ranges use strides
1, 2, 4 and 8 and all retain the full perimeter. A visible LOD costs one
instanced draw. A separate draw handles water. Frustum and distance tests
run before scheduling textures. Up to four workers decode the requested
archive rows, with at most eight streamed uploads per frame. The renderer
caches slices for the scene lifetime and scales their dimensions to stay
within 112 MiB for controls and 64 MiB for detail maps before mipmaps.

At 960 by 560 on the D3D11 software renderer, the 355223 overview submitted
134,400 ground triangles in one draw versus 1,638,400 at full density.
A close view submitted 36,616 triangles across 42 visible chunks in three
draws. These are geometry counts for two camera positions, independent of
prop and water draws. They do not predict hardware frame rates.

With props enabled at the initial Fly camera on 355223, adding the distant
prop meshes reduced submitted triangles from 23.51 million to 4.19 million.
The separate detail groups increased draws from 608 to 674. Both runs used
chunked terrain, reduced texture mips and the former 600-model limit. Sharing
decoded images and dropping unused masks reduced retained RGBA data for
those props from 916 MiB to 175 MiB. This measures the images in the
initial preview, excluding the GPU copies and temporary decoding buffers.

At 1920 by 1080 on AMD Radeon(TM) Graphics, three offscreen runs of the
same Fly view averaged 4.93 to 5.03 ms per frame for the terrain alone
and 16.73 to 19.11 ms with props. Each run measured 40 stationary frames
after streaming and warmup, including a final readback. Interactive camera
movement, window presentation and loading time are outside these timings.

The `terrain` tests cover grid boundaries, malformed references, both pointer
widths, LOD edges, PIMG bindings and a minified color check on D3D11 WARP.
Run `cm_test_dat.exe terrain` with the archive and packfile template available
to check the terrain layouts and the **Map shaders** switch on 182587.

## Texture-free topography

The [exporter](../../README.md#export-map-topography) reads the fixed
`parm` v0 rectangle and `trn` v10–15 height array. It shares the preview's
block stitching and requires a grid matching the declared dimensions.
Native mode retains the samples at both edges. Custom sizes interpolate
between them in XY. Slope and hillshade use the actual distance between
samples on each axis, with one-sided differences beside missing data.

For stacked heights, [topography_collision.cpp](../../src/extract/topography_collision.cpp)
walks `havk` v14–16 separately from the preview's local collision mesh.
Each obstacle, prop or zone placement selects a geometry. Its animation
indices select states, and each state's collision indices select local hulls.
The exporter uses the prop sequence token where it matches and otherwise
takes the first state. The manifest reports unmatched prop sequences as
`sequenceFallbacks`. Obstacles and zones have no sequence token.

The working conversion from a local hull to local model coordinates is
`(32*x, 32*y, -32*z)`. On base ID 179283 the resulting XY extents agree
with the bounds of models including file IDs 2257422, 2257423 and 2257424.
Placement scale, rotation and translation then use the preview's world
transform. For each upward-facing triangle the exporter interpolates
elevation at grid points inside its projected footprint. It repeats the
search below the last hit minus the chosen gap, so triangle order has no
effect. A sample without an upper hit cannot have a lower one.

The ranks can switch between objects at neighbouring pixels. A large
slope or a contour may mark that change. A band restricted to the relevant
elevations can help distinguish it from a cliff. Geometry that uses a
material to cut a hole, invisible barriers, animation states and small
features between sample points can all disagree with in-game traversal.

The optional `--models` pass uses the same [zone placements](gw2-map-scene.md#static-and-progressive-rendering)
and prop transforms as the static preview.
It reads each referenced GEOM once and retains positions and triangle
indices for reuse across ranks. Both windings count so thin foliage cards
can contribute. Neither texture alpha nor runtime animation is applied.
For analysis of possible walking surfaces, export the collision layers
separately for comparison.
