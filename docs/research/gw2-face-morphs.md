# How Guild Wars 2 shapes a character's face

The makeover preview combines **a face model, sparse vertex offsets and changes
to the skeleton**. The face selector chooses the model. Each shape slider then
drives either a named mesh target or a named bone region. A single mesh target
can move vertices on several meshes. Ear and horn sliders can affect a separate
component.

For example, on HumanFemale face 0, byte 6 moves the eyes on two meshes, byte
18 scales the jaw bone and byte 35 moves the lower jaw through a mesh target.
On AsuraFemale, byte 18 instead drives the `jawwidth` mesh target. Read the
[slider tables](#slider-tables) for the selected rig before interpreting the
bytes.

This is a static trace of the installed Steam `Gw2-64.exe` and a check against
its local `Gw2.dat` on 2026-12-28. All code addresses below are **hexadecimal
RVAs**. Add `0x140000000` for the preferred virtual address. Function
descriptions are inferred from instructions, source paths and assertions.
The numeric examples are offline calculations. I did not run the game or
compare a rendered frame.

| Evidence | Identifier |
| --- | --- |
| Client | 43,203,976 bytes, PE timestamp field `1797545871` |
| Client SHA-256 | `15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540` |
| Slider definitions | File ID `1282849`, `cntc/Main`, content type `137` (`0x89`) |
| Component and bone tables | File ID `154681`, `cmpc/comp` chunk version 19, `PackCompositeV20` |
| Worked model | File ID `35396`, `MODL/GEOM` version 1, `ModelMeshDataV66` |

## From appearance bytes to weights

The clearest caller is `CaPaperDoll.cpp` in the change-appearance UI. At
`0x40B319` it calls `0x11CFBD0` to build the composite appearance. If the
existing composite has the same race token, `0x40B34C` calls its virtual method
at `+0xB8` (`0x12E8500`). Otherwise `0x40B3CD` creates one through `0x12EA020`
with flags `0x205`. The constructor at `0x12E3210` and the update path both
reach `0x12E45E0` in this preview.

The offsets in `A` below are **zero-based bytes** in the appearance array
passed to `CharConst.cpp`. They are independent of the order of controls on
screen. I found a 45-value `appearanceV0` example in local string 504 of file
`1282849`. Its race, sex and face bytes are 2, 1 and 1.

| Input | Meaning and evidence |
| --- | --- |
| `A[27]`, `A[29]` | Race and sex. `0x11CFBFA` reads them. `3 * race + sex` indexes the race names at `0x25DDF30` and config keys at `0x217D4B8`. Races 0–4 are Asura, Charr, Human, Norn and Sylvari. Sex 0 is male and 1 is female. |
| `A[2]` | Body choice. `0x11D0026` matches it to a config row and copies its body name into the composite appearance at `+0x08`. |
| `A[12]`, `A[13]` | Face index and suffix. `0x11CFEFD` and `0x11CFF75` widen them to fields `+0x48` and `+0x4A`. |
| `A[4]`, `A[5]` | Ear component index and suffix. See `0x12E85B6`, `0x12EBE90` and the race's `ears` array. |
| Slider bytes | `0x11D0960` maps an adjustment type to a byte via the 40-entry jump table at `0x11D0B2C`. For example, type 13 reads byte 6. |

`0x11D00F0` resolves the race/sex config. `0x11D00B4` calls `0x11CEC50`
for each option group. The latter descends through child groups and processes
options whose control type is 2. `CharAppearanceSlider.cpp` at `0x4198CA`
sets the UI range from zero to the slider's first dword. The instructions at
`0x11CED69–0x11CEDA4` perform this conversion in single precision.

```text
byteIndex = adjustmentToByte(option.adjustmentType)
v = low + (high - low) * (float(A[byteIndex]) / float(sliderMax))

if regionToken != 0:
    regions[regionToken] = v
else if targetA != 0:
    if targetB == 0:
        weights[targetA] = v
    else if v > 0:
        weights[targetB] = v
    else:
        weights[targetA] = -v
```

The region write is at `0x11CEE2B`. The two-target sign split is at
`0x11CEE60–0x11CEF44`. The single-target case preserves the sign at
`0x11CEF46–0x11CEFC2`. Each evaluation starts with fresh output lists.
For an incremental implementation, clear the previous side of a paired
slider when it crosses zero.

* All 213 target-bearing slider entries in these ten configs have
  `sliderMax = 255`. There are 157 single-target, 28 paired and 28 region
  entries. The remaining 12 controls have no such tokens. Byte 28 has a
  maximum of 15 and writes a separate scalar at `+0xA0`. Two Sylvari
  controls map to byte 0 and fall through without a shape write.
* A symmetric `[-1, 1]` slider gives `-1/255` at byte 127 and `+1/255` at
  byte 128. Neither value is exactly zero. HumanFemale `eyessize` instead
  spans `[-0.75, 1]`. The example's byte 10 is 107, giving about `-0.015686`.
* Asura `chindown` / `chinup` spans `[-0.5, 1]`. Byte 0 gives `chindown`
  weight 0.5, 85 gives zero and 255 gives `chinup` weight 1. Some other
  sliders reach 1.25. A blanket clamp to `[0, 1]` loses valid values.

## Face selection and the composite

`0x12EC140` finds the race record by its 64-bit `nameToken`. It asserts
`raceData.faceCount` and returns zero for an empty list. For a populated
record the construction and update paths use the following calculation
(`0x12E344E–0x12E347D` and `0x12E855E–0x12E85A6`).

```text
i = A[12] % race.faces.count
faceToken = (race.faces[i] & 0x0FFFFFFFFFFFFFFF) | (uint64(A[13] & 15) << 60)
```

In the archive, join that token to the same race's `fileData` entries of
type 5 and follow `meshBase`. For HumanFemale, `i = 0` and suffix 0 give
`katjafa` (`0x4C15502B`), file 35396. Index 1 gives `meganfa`, file 35400.
The suffix changes the component token. The bone lookup uses `i` alone.

The 64-bit `comp` chunk has tightly packed records. The offsets in this
table are **hexadecimal**. An array is a 32-bit count followed by a
self-relative pointer on disk. The base for the delta is the pointer field
itself. In the loaded client these pointers have already been resolved.

| Record | Relevant fields |
| --- | --- |
| `PackCompositeV20` | `+0x18` global `boneScales`, `+0x24` `raceSexData` |
| Race, stride `0xE0` | `+0x08` name token, `+0x24` body scales, `+0x30` body filenames, `+0x3C` ears, `+0x50` face scales, `+0x5C` faces, `+0x68` file data |
| File data, stride `0x67` | `+0x00` token, `+0x08` type, `+0x12` mesh base file reference |
| Bone scale, stride `0x18` | `+0x00` `BodyRegion` array, `+0x0C` `MorphWeight` array |
| Region, stride `0x18` | `+0x00` token, `+0x08` default float, `+0x0C` bone array |
| Bone parameter, stride `0x35` | `+0x00` token, `+0x08` flags, `+0x09` max, `+0x0D` min, `+0x11` rotate, `+0x1D` scale, `+0x29` translate. The last three are float3. |

### Two sources of deformation data

**Player appearance.** `0x12E45E0` first calls `0x12EB7E0` to match the
body name against `bodyBoneScaleFiles`. Failure returns `-1` and skips this
whole application step. With a match, `0x12EB210` appends body regions,
then `0x12EB6B0` appends `faceBoneScales[i]` if the array pointer exists.
The division at `0x12EB7A9` uses the **face count**. HumanFemale has 63
faces and 169 face-scale records. Validate both bounds in a reader.

Both calls pass a null morph-output pointer to `0x12EB320`. It looks up
each region token in the sorted overrides at appearance `+0x10`, falling
back to the region's default when absent (`0x12EB4C0–0x12EB4FF`). A
separate loop at `0x12E46A4–0x12E476B` copies the slider weights from
appearance `+0x78`. These maps have 16-byte entries with a 64-bit token at
0 and a float at 8.

**Predefined composite variants.** At `0x12E7B24` a variant with a valid
`boneScaleIndex` other than `0xFFFFFFFF` goes through `0x12ECE70`. This
indexes the global `boneScales` and supplies both outputs to `0x12EB320`.
Here the `MorphWeight` records are copied. This distinction matters for
HumanFemale face 42 (`eaaliyahfa`), whose face-scale record contains six
weights. Adding them unconditionally to player slider values would
disagree with the traced player path.

Both paths use the model stored at composite `+0xAF0`. Its vtable at
`0x1EF5C80` is installed at `0xCEB1AD`.

| Input | Call in `0x12E45E0` | Model vtable offset | Destination |
| --- | --- | --- | --- |
| Bone regions | `0x12E4782` | `+0x5C0` | `0xD36D80` |
| Mesh weights | `0x12E479B` | `+0x210` | `0xD00140` |

## How a mesh changes

On a same-rig makeover edit, `0x12E8842` checks composite flag `0x4`
before reapplying both lists. The preview's `0x205` includes it.
`0x12E7678` maps that flag to model creation bit 11, then `0xCFADB6`
maps it to bit 22 of model flags at `+0x90`. This explains the branch at
`0xCE2769` that selects the editable model path.

1. **Replace weights.** `0xD00140` clears the old list, retains entries
   whose `abs(weight) > 1e-6` and sets bit 36 at `+0x90`. The list data
   pointer is at model `+0x3D8` and its count is at `+0x3E4`.
2. **Resolve each mesh independently.** `0xD3AC10` checks model flags
   and the geometry, then walks eligible submodels. It resolves the source
   mesh via `submodel.fileMeshIndex`. At `0xD3AFA6–0xD3AFE3` each target
   starts at weight zero. The first matching 64-bit token supplies its
   weight. The field called `mesh` in `ModelMeshMorphTargetV66` is this
   lookup key. Matching by the target's ordinal would mix up different
   meshes.
3. **Rebuild from the source.** `0xD3B08B` calls `0xD3B1A0`. It copies
   the base position and available normal or frame attributes into the
   output stream before adding deltas. It advances the target pointer by
   `0x20` and the weight pointer by 4. The caller clears bit 36 at
   `0xD3B103` after the pass.

```text
for each mesh with targets:
    start with this mesh's original positions and normals or frames
    for target in mesh.morphTargets:
        w = weights.get(target.mesh, 0)
        if abs(w) < 1e-6: continue
        for (i, delta) in target.positions:
            position[i] += w * delta
            expand bounds to include position[i]
        for (i, delta) in target.normals:
            if float3 normals: normal[i] += w * delta
            else if tangent frames: applyFrameDelta(frame[i], w * delta)
```

`0xD3B4D0` loads a 16-bit vertex index and checks it against the vertex
count. `0xD3B511–0xD3B543` multiplies and adds the three components.
`0xD3B610–0xD3B685` does the same for float3 normals. That loop has no
normalization step. The alternate frame path calls `0xD5C630` at
`0xD3B76B`. Its exact frame math is outside this trace. Position and
normal lists have independent indices and lengths.

**Animation uses a different weight source.** The other branch at
`0xCE2778` calls `0xD3B870`. It consumes an array on the submodel built
by `0xCE5ED0` in `ModelAnimation.cpp`. At `0xCE6058–0xCE60A2` it divides
the first accumulated float by the second when the latter is positive
and marks changes of at least 0.001. It reaches the same delta routine
at `0xD3BA45`. The 0.001 change threshold belongs to that animation path.
For a separate model assembly path, `0xCFBDA8–0xCFBDD0` also passes the
model weight list to `0xD08690`. I did not trace every assembly or caching
case.

### Reading GEOM and checking a vertex

Use the pointer width from **each** PF header. `GEOM` v1 starts with an
array of mesh pointers. Within the mesh, `morphTargets` begins at `+8`.
Each target has two packed arrays followed by a token. Each sparse entry
is exactly 14 bytes in both layouts, with `u16 index` at 0 and three
unaligned floats at 2, 6 and 10.

| PF pointer width | Target stride | Positions | Normals | Token | Geometry pointer in mesh |
| --- | ---: | ---: | ---: | ---: | ---: |
| 4 bytes | 24 | 0 | 8 | 16 | 84 |
| 8 bytes | 32 | 0 | 12 | 24 | 104 |

File 35396 uses 4-byte pointers. Its three meshes have 1,123, 130 and
74 vertices. The first two both have `eyesup` (`0x21599725`), with 230 and
108 position entries respectively. The third has `eyessize` with **24
positions and 48 normals**. Its normal indices cannot be inferred from the
positions.

To isolate one contribution, set only `eyesup` to 1 (byte 6 = 255).
For mesh 0, vertex 12, the first `eyesup` entry gives this result in model
coordinates, before skinning. Values below are rounded.

```text
base         (-0.824800, -2.102750, -71.692093)
delta        (+0.029399,  0.000000,  +0.015175)
base + delta (-0.795401, -2.102750, -71.676918)
```

The same weight also moves vertex 0 of mesh 1 by
`(0.025972, 0, -0.067799)`. Keep original vertex indices until all sparse
updates have been applied. Reapplying to last frame's result would cause
drift.

## How a bone region changes the pose

`0x12EB570–0x12EB605` copies the parameter token, the low two flags and
the three float3 vectors. It stores each bone's limits in a parallel array
as `(min, max)`. `0xD36D80` combines contributions by bone token. With
the limits supplied by this path, the arithmetic at `0xD37030–0xD37369`
is equivalent to the following for active components. Operations on vectors
are component-wise.

```text
rotation = (0, 0, 0)
scale = translationFactor = (1, 1, 1)
for each contribution to this bone:
    t = regionValue * (abs(param.min) if regionValue < 0 else param.max)
    if abs(t) < 1e-6: continue
    rotation = clamp(rotation + t * param.rotate, -180, 180)
    scale = max(0.1, scale * (1 + t * param.scale))
    translationFactor = max(0.1, translationFactor * (1 + t * param.translate))
```

The min and max above scale the two sides of the slider. For example,
HumanFemale face 0 has a `jaw` region whose bone has min `-0.35`, max `1`
and scale vector `(0, 0.17, 0)`. At byte 18 = 0 the Y scale is
`1 - 0.35 * 0.17 = 0.9405`. At 255 it is `1.17`. The `head size` and
`head width` regions both target `head`. At their positive endpoints
the Y factors multiply to `1.03 * 1.05 = 1.0815`.

`0xD36600` resolves bone tokens to indices. Flag `0x02` tries the opposite
final `l` or `r` as well (`0xD36876`). Rotations are converted from degrees
to radians before `0x9CD280` builds the four-component value. `0xD36220`
applies changes to the local pose. Scale multiplies three groups in the
scale/shear matrix at `0xD3631E`. At `0xD363D4` the translation factors
multiply the existing local position. A zero local coordinate stays zero.
Flag `0x01` selects an extra scale compensation pass. At `0xD36474` the
client computes reciprocal factors and at `0xD36531` it walks a list of
affected bone indices. Exact rotation composition and the choice of bones
to compensate still need a pose comparison.

## Archive checks

I matched each type-137 record to a rig by requiring **all** its distinct
face tokens to occur in that rig's type-5 component records. Each record
matched exactly one of the ten playable rigs. The two counts in the middle
are the lengths of `faces` and `faceBoneScales` in `cmpc`. The last column
counts sparse position and normal entries across all meshes of face 0,
suffix 0.

| Rig | Config UID | Faces | Face scales | Face 0 file ID | Sparse entries |
| --- | ---: | ---: | ---: | ---: | ---: |
| AsuraMale | 7 | 23 | 38 | 32514 | 2,619 |
| AsuraFemale | 6 | 25 | 36 | 31376 | 2,604 |
| CharrMale | 2 | 20 | 26 | 33989 | 1,868 |
| CharrFemale | 10 | 18 | 23 | 32716 | 1,255 |
| HumanMale | 3 | 64 | 154 | 37057 | 1,607 |
| HumanFemale | 5 | 63 | 169 | 35396 | 1,958 |
| NornMale | 4 | 19 | 30 | 39852 | 1,235 |
| NornFemale | 8 | 20 | 43 | 38178 | 1,143 |
| SylvariMale | 1 | 19 | 22 | 42551 | 1,824 |
| SylvariFemale | 9 | 21 | 25 | 41363 | 1,200 |

All 17,313 entries had in-range indices and finite deltas. File 33989
used 8-byte pointers. The other nine used 4-byte pointers. These counts
cover only the first face of each rig.

I also checked type-7 components from `race.ears`. AsuraFemale file 31366
contains the six ear targets missing from face 31376. CharrMale file 33975
contains both `hornshort` and `hornlong` along with the four ear shape
targets. SylvariMale file 42512 contains `earlong`, `eartipdown` and
`eartipup`. Skip absent targets per mesh. A config can mention a target
absent from a particular face, and a model can carry extra targets.

## Slider tables

Byte and type are decimal. Type is the adjustment type passed to
`0x11D0960`. Each cell is the range `[low, high]` for that rig, with
`-` for an absent slider. Paired targets list the negative side first and
the positive side second. `bone` marks a region key. Other names are
mesh target keys. Names are readable renderings of 64-bit tokens using
[Castlemist's component naming convention](../../include/castlemist/extract/composite.h).
Compare raw tokens in code. For example, `head size` (`0x5D2660204A8`)
and `headsize` (`0x2E933204A8`) are distinct.

### Human and Norn

| Byte | Type | Target | Human F | Human M | Norn F | Norn M |
| ---: | ---: | --- | --- | --- | --- | --- |
| 3 | 2 | bone `chin` | [-0.5, 0.5] | [-0.5, 0.5] | [-0.5, 0.5] | [-0.5, 0.5] |
| 6 | 13 | `eyesup` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 7 | 10 | `browangle` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 8 | 11 | `browup` | [-1, 1] | [-1, 1] | [-1, 1] | [-0.75, 1] |
| 9 | 12 | `brow` | [-1, 1] | [-0.3, 1] | [-1, 1] | [-1, 1] |
| 10 | 14 | `eyessize` | [-0.75, 1] | [-0.75, 1] | [-1, 1] | [-0.75, 1] |
| 11 | 15 | `eyesopen` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 18 | 9 | bone `jaw` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 19 | 16 | `lipslofull` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 20 | 17 | `lipshifull` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 21 | 18 | `lipswidth` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 22 | 21 | `noseloh` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 23 | 22 | `nosehih` | [-1, 1] | [-0.75, 1] | [-1, 1] | [-0.75, 1] |
| 24 | 23 | `noselength` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 25 | 19 | `noselow` | [-0.5, 1.25] | [-0.5, 1.25] | [-0.5, 1.25] | [-0.5, 1.25] |
| 26 | 20 | `nosehiw` | [-0.5, 1.25] | [-0.75, 1] | [-0.5, 1.25] | [-0.5, 1.25] |
| 33 | 28 | `eyeswidth` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 34 | 29 | `cheeks` | [-1, 1] | - | [-1, 1] | - |
| 35 | 30 | `lowjaw` | [-1, 1] | - | [-1, 1] | - |
| 36 | 31 | bone `head size` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |
| 37 | 32 | bone `head width` | [-1, 1] | [-1, 1] | [-1, 1] | [-1, 1] |

### Asura

| Byte | Type | Target | Asura F | Asura M |
| ---: | ---: | --- | --- | --- |
| 3 | 2 | `chindown` / `chinup` | [-0.5, 1] | [-0.5, 1] |
| 6 | 13 | `eyesup` | [-1, 1] | [-1, 1] |
| 7 | 10 | `browangle` | [-1, 1] | [-1, 1] |
| 8 | 11 | `browup` | [-1, 1] | [-1, 1] |
| 9 | 12 | `brow` | [-1, 1] | [-1, 1] |
| 10 | 14 | `eyessize` | [-1, 1] | [-1, 1] |
| 11 | 15 | bone `headsize` | [-1, 0.2] | [-1, 0.2] |
| 18 | 9 | `jawwidth` | [0, 1] | [0, 1] |
| 19 | 16 | `lipslothin` / `lipslofull` | [-1, 1] | [-1, 1] |
| 20 | 17 | `lipshithin` / `lipshifull` | [-1, 1] | [-1, 1] |
| 21 | 18 | `lipswidth` | [-0.5, 1] | [-0.5, 1] |
| 22 | 21 | `noseloh` | [-0.2, 1] | [-0.2, 1] |
| 23 | 22 | `nosehih` | [-0.8, 1] | [-0.9, 1] |
| 24 | 23 | `noselength` | [-0.8, 1] | [-0.8, 1] |
| 25 | 19 | `noselow` | [-0.5, 0.8] | [-0.5, 0.8] |
| 26 | 20 | `nosehiw` | [-0.8, 1] | [-0.8, 1] |
| 33 | 28 | `eyesbig` | [-1, 1] | [-1, 1] |
| 34 | 29 | `cheeksup` / `cheeksout` | [-0.5, 1] | [-0.5, 1] |
| 35 | 30 | `jawheight` | [0, 1] | [0, 1] |
| 36 | 31 | `earshort` / `earlong` | [-0.5, 0.5] | [-0.5, 0.5] |
| 37 | 32 | `earthin` / `earfat` | [-0.5, 1] | [-0.5, 1] |
| 38 | 33 | `chinwidthin` / `chinwidthout` | [-1, 0.5] | [-1, 0.5] |
| 40 | 35 | `eyesopen` / `eyesclose` | [-1, 1] | [-1, 1] |
| 41 | 36 | `eardowntip` / `earuptip` | [-0.5, 1] | [-0.5, 1] |
| 42 | 37 | `eyeswidth` | [-1, 1] | [-1, 1] |
| 43 | 38 | `lowerliddown` / `lowerlidup` | [-0.5, 0.5] | [-0.5, 0.5] |

### Charr

| Byte | Type | Target | Charr F | Charr M |
| ---: | ---: | --- | --- | --- |
| 6 | 13 | `eyesup` | [-1, 1] | [-1, 1] |
| 7 | 10 | `browangle` | [-1, 1] | [-1, 1] |
| 8 | 11 | `browup` | [0, 1] | [-1, 1] |
| 9 | 12 | `browwidth` | [-0.5, 1] | [-1, 1] |
| 10 | 14 | `eyessize` | [-1, 1] | [-1, 1] |
| 11 | 15 | `eyesopen` | [-1, 1] | [-1, 1] |
| 18 | 9 | `earshort` / `earlong` | [-0.5, 0.5] | [-0.5, 0.5] |
| 19 | 16 | `teethsize` | [-1, 1] | [-1, 1] |
| 20 | 17 | `muzzletilt` | [-1, 1] | [-1, 1] |
| 21 | 18 | `jawtilt` | [-1, 1] | [-1, 1] |
| 23 | 22 | `nosehih` | [-1, 1] | [-1, 1] |
| 25 | 19 | `noselow` | [-1, 1] | [-1, 1] |
| 26 | 20 | `nosehiw` | [-1, 1] | [-1, 1] |
| 33 | 28 | `eyesscale` | [-1, 1] | [-1, 1] |
| 34 | 29 | `earthin` / `earfat` | [-0.5, 0.5] | [-0.5, 0.5] |
| 35 | 30 | bone `headsize` | [-1, 0.2] | [-1, 0.2] |
| 36 | 31 | `hornshort` / `hornlong` | [-1, 1] | [-1, 1] |
| 42 | 37 | `eyeswidth` | [-1, 1] | [-1, 1] |

### Sylvari

| Byte | Type | Target | Sylvari F | Sylvari M |
| ---: | ---: | --- | --- | --- |
| 3 | 2 | bone `chin` | [-1, 1] | [-1, 1] |
| 7 | 10 | `browangle` | [-1, 1] | [-1, 1] |
| 8 | 11 | `browup` | [-1, 1] | [-1, 1] |
| 9 | 12 | `brow` | [-1, 1] | [-1, 1] |
| 10 | 14 | `eyessize` | [-1, 1] | [-1, 1] |
| 11 | 15 | `eyesup` | [-1, 1] | [-1, 1] |
| 18 | 9 | bone `jaw` | [-0.5, 0.5] | [-0.5, 0.5] |
| 19 | 16 | `lipslofull` | [-1, 1] | [-1, 1] |
| 20 | 17 | `lipshifull` | [-1, 1] | [-1, 1] |
| 21 | 18 | `lipswidth` | [-0.5, 0.8] | [-0.5, 0.8] |
| 22 | 21 | `noseloh` | [-0.5, 1] | [-0.5, 1] |
| 23 | 22 | `nosehih` | [-1, 1] | [-1, 1] |
| 24 | 23 | `noselength` | [-1, 1] | [-1, 1] |
| 25 | 19 | `noselow` | [-1, 1] | [-1, 1] |
| 26 | 20 | `nosehiw` | [-0.5, 1] | [-0.5, 1] |
| 33 | 28 | `eyesscale` | [-0.5, 0.8] | [-0.5, 0.8] |
| 34 | 29 | `cheeks` | [-1, 1] | - |
| 35 | 30 | bone `headsize` | [-1, 0.2] | [-1, 0.2] |
| 36 | 31 | `earlong` | [-0.5, 0.5] | [-0.5, 0.5] |
| 39 | 34 | bone `headwidth` | [-1, 0.2] | [-1, 0.2] |
| 40 | 35 | `eyesopen` | [-0.5, 1] | [-0.5, 1] |
| 41 | 36 | `eartipdown` / `eartipup` | [-1, 1] | [-1, 1] |
| 42 | 37 | `eyeswidth` | [-0.5, 0.5] | [-0.5, 0.5] |

## Rechecking another build

From the repository root, with the CLI built, set `$game` to the local
install directory. These commands write separate temporary extracts.

```powershell
$game = 'C:\Program Files (x86)\Steam\steamapps\common\Guild Wars 2'
$cli = '.\build\release\bin\gw2dat_cli.exe'
$client = Join-Path $game 'Gw2-64.exe'
$dat = Join-Path $game 'Gw2.dat'
$out = Join-Path $env:TEMP ("gw2-face-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $out | Out-Null
Get-FileHash -LiteralPath $client -Algorithm SHA256
& $cli gen-template --exe $client --out "$out\template.json"
if ($LASTEXITCODE -ne 0) { throw "Template generation failed" }
foreach ($id in 1282849,154681,35396,31366,33975,42512) {
    & $cli extract --dat $dat --file-id $id --out "$out\$id.bin"
    if ($LASTEXITCODE -ne 0) { throw "Extraction failed for $id" }
}
Get-FileHash -Path "$out\*.bin" -Algorithm SHA256
```

The following hashes identify the decompressed files used here.

| File ID | SHA-256 |
| --- | --- |
| 1282849 | `5115e458c27820d966f648fcc390574f425cd6c770567715a11a02bb8d4826d3` |
| 154681 | `a38762afd6f444d85925a00d75ce435439be7b5033c1e71de2045eca4814c6a2` |
| 35396 | `5dda0526a990079ee90200f80d6a056394d4217ef9ef0d6290462dc46b988dd6` |

### Finding the slider records again

Use the `Main` array layout in
[content_pack.cpp](../../src/core/content_pack.cpp). Array 3 holds the
16-byte object index and array 10 holds the content data. Filter index
entries on `u32(+0) == 137`, then add `u32(+4)` to the data base. On
this build the base is file offset `0x187A04` and UID 5 starts 137088
bytes into it. The offsets inside these serialized objects are relative to
the **data base**. Only the outer PF arrays use field-relative pointers.

| Relative to | Offsets in the observed 64-bit records |
| --- | --- |
| Config object | `+0x14` UID, `+0x38/+0x40` face options offset/count (32-byte records, token at `+8`), `+0x68/+0x70` root groups offset/count |
| Group, 48 bytes | `+8/+0x10` options offset/count, `+0x18` optional child-list offset. A child list stores group offset/count at `+8/+0x10`. |
| Option, 24 bytes | `+0` adjustment type, `+8` control type, `+0x10` payload offset |
| Slider payload | `+0` max step, `+0x0C/+0x10` low/high floats, `+0x18` region token, `+0x20` target A, `+0x28` target B |

For a quick check, UID 5 object offset `+0x1C28` contains step limit 255
and endpoints -1 and 1. Its `+0x1C48` contains the `eyesup` token. Data
shards and UIDs can move. If the shard changes, search the `cntc` object
indices again and check the rig by matching its face tokens.

For the executable, relocate the `CharConst.cpp` argument checks for
`slider`, the `CpsData.cpp` checks for `raceData.faceCount` and
`boneScaleRegions`, and the `ModelMorphs.cpp` check for
`idx < vertexCount`. Check their callers and the model vtable before
reusing any address above.

### Where this fits in Castlemist

[readCatalog](../../include/castlemist/extract/composite.h) already reads
the race and component tables. The [GEOM reader](../../include/castlemist/native/gw2model.hpp)
keeps `sourceIndex`, which can preserve the association between a filtered
render mesh and its source target list. The
[character renderer](../../src/render/gw2bgfx_view.cpp) assembles face and
ear components separately. An implementation should apply the same target
map to both, keep the base geometry immutable and apply bone factors to the
shared local pose before computing skinning matrices. See also
[character assembly](bgfx-character.md) and [skeleton playback](gw2-skeleton.md).

The tables describe how to interpret appearance data when available.
They do not establish a way to recover a player's actual slider bytes
from an equipment list.
