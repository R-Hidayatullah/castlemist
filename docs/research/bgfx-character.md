# Character assembly in Game 1:1

## Using the editor

Open **Tools > Character Creation...**. Choose the local `Gw2.dat` if prompted.
The preview starts with HumanFemale. Pick one of the ten playable rigs under
**Character and animation** and use **Build / reset** to change it. This
loads the skeleton, face and a matching set of chain armor. Select an
slot and type part of a name in **Wardrobe**. **All slots** searches the
whole wardrobe. Click a result to equip it in the indicated slot, or use
**<** and **>** to step through matches. Switching skins loads the new
skin's defaults. Remove the helmet to see a hairstyle. Use the clip list
at the top and **Play**. The preview
accepts drag to orbit and the wheel to zoom.

To use a rigged model as the starting point, open its MODL and click
**Character...** on the Preview toolbar. File ID 16120 is a working example.
Its clips stay on the main
toolbar. The **Base model** list hides original draws so that an existing
weapon or outfit can be replaced. Some models have baked-in props with
no binding token. Hide the corresponding draw if it stays behind in a pose.

- The color controls offer a swatch row for the selected piece and one
  for exposed skin. Select a dye channel to change only its masked area.
  **Custom...** opens the RGB picker. **Reset** restores the selected
  channel, whole piece or skin tone to its default. The piece row is
  disabled on empty slots or pieces without a supported diffuse texture.
- **Model file** takes an archive file ID. A direct file ID keeps the model
  you selected, including its original proportions.
- **Skin**, **Outfit** and **Item** take public IDs. **Find** uses the index
  and shared content map. It lists direct MODL references. Choose a model
  from the list before applying. An object can link sound, icons and several
  models. Some records have no direct model. A matching component token in
  the active race's wardrobe selects that race's version. For example,
  skin 1 links file 35659 and resolves to 34235 on HumanFemale.
- To look up a skin chat link, choose the equipment slot and paste the
  link into the ID field. The source switches to **Skin**. Click **Find**
  and use **<** and **>** to browse distinct models. This uses the same
  local index and content map as a numeric skin ID.
- For weapons try **Main hand** or **Off hand** with model file 2596928
  (skin 10702). The automatic attachment uses the hand and grip. Select
  an explicit character bone for nonstandard rigs. After applying, the item
  bone list allows a different grip to be selected. An item with no grip
  uses its own origin. **Shield** and **Back** have their own socket rules.
- **Advanced** shows the bone selectors and the **Base atlas file ID**
  and **Normal atlas file ID** fields. The file IDs override composite
  inputs for pieces with empty texture filenames. Leave both blank for
  automatic assembly. The inputs are complete texture sheets.
- **Done** closes the editor. Reopening it retains the current assembly.
  **Back to archive**, choosing another entry or rebuilding the rig clears it. The
  editor does not save characters or write to the game archive.

| Slot | Skin | Chat link | Skin ID |
| --- | --- | --- | --- |
| Main hand | Seven-Branched Sword | `[&CmgqAAA=]` | 10856 |
| Main hand | Snow Garden Sword | `[&CqErAAA=]` | 11169 |
| Shield | Amethyst Shield | `[&ChcbAAA=]` | 6935 |
| Shield | Abyssal Fractal Shield | `[&CoslAAA=]` | 9611 |
| Shield | Assaulter's Spirit Ward | `[&CogZAAA=]` | 6536 |

## From archive to pixel

The renderer reads the body table by file ID 154681. Its physical MFT
position can change after an update. The supported layout is the 64-bit
`cmpc` packfile's `comp` chunk version 19, mapped to `PackCompositeV20` in
the packfile template. The parser checks the version and array bounds.
Unsupported tables leave direct model attachment available.

| Record | Data used |
| --- | --- |
| `PackCompositeV20` | Blit layouts at +12, race array at +36 |
| `PackCompositeRaceDataV20` (224 bytes) | Name, token, component array at +104, skeleton filename at +140, skin patterns at +148, inherited race token at +192 |
| `PackCompositeFileDataV20` (103 bytes) | Token, type, base and overlap meshes at +18 and +26, color and normal filenames at +74 and +82, layout byte at +102 |
| `PackCompositeBlitRectSetV20` (40 bytes) | A 17-entry offset array divides the rectangle list into 16 groups |

Standalone models and equipped pieces share the [component lookup and
atlas assembly](../../src/extract/composite.cpp). A standalone model can
have several file IDs. The lookup checks each alias against the body table.
Positions are in a 1024-square atlas. Region order was inferred from mesh UVs
and the padded source sheets. For example, chain legs use group 1. The heavy
armor layout places that rectangle at (512, 0) through (1024, 256).
The piece's color and normal source files populate those regions. Exposed
skin uses additional regions. The two MODL `blitId` tokens are `base`
(0x2cc22) and `normalmap` (0x100b5816c9ee). A Sylvari `glowmask` uses the first
skin pattern as an approximation. The preview sets `TimeOfDay.x` to 1
for daylight. AMAT 808176 PS 96 weights glow by saturate(1 - x).

[gw2bgfx_view.cpp](../../src/render/gw2bgfx_view.cpp) resolves the rig inline
or through SKEL, loads animation banks, and samples Granny tracks by name.
Fitted pieces map bone-binding tokens to the shared pose. For an indexed
mesh, each slot of `grbones` holds the mesh inverse bind times the animated
character bone times the model transform. Rigid parts use the surface
world matrix. Socket attachments align the inverse item grip with the
animated body socket, including a weapon's own Drawn or Stowed clip when
present. A component's extra overlap mesh uses the same atlas and rig.

The renderer selects the highest permitted AMAT technique with the
[client's selection rules](gw2-amat-effect-selection.md), forward pass 0
and render-mode token 0x914C6A8A883B1EE. It submits the original version
11 VSH and FSH binaries to bgfx on D3D11 with the original FVF data.
Variant 1 consumes the skinning palette. Reflected texture registers
receive the AMAT sampler state for that use. Opaque draws precede blended
draws, with stable material layer and order within each group.

The character pixel shaders use `CharLightCurve.xyz` as the output levels
at input 0, 0.5 and 1. AMAT 156199 PS 37 interpolates the first two or last
two values in cb0[10] depending on the input. The offline identity curve
keeps skin lit. Other defaults use the [studio rig](gw2-preview-render.md).

## Fidelity and verification

Preview colors tint diffuse RGB before the original shaders sample the texture.
Skin uses the face and exposed-body regions of each generated sheet. Changing
the tone regenerates the mip chain from the untinted skin pixels. Equipment
uses the component color sheet or a supported diffuse texture at pixel slot 0.
Alpha, normal maps and glow masks retain their original values. Imported
skin defaults use the material-specific color transforms and the rig's
override array. The character table's four `maskDye` references identify
the individual tint regions. Without a matched skin, the original sheet
remains visible. Full outfits hide the underlying body armor until removed.

Mount materials expose four RGB transforms as twelve float4 uniforms.
The names `hsmnta` through `hsmnti` and `hsmntl` through `hsmntn` identify
the rows even when the registers change order. The archive's pixel shaders
apply their own masks. Both Shader and Game 1:1 use the imported defaults.
**Mount dyes...** edits the current Game 1:1 preview. Custom RGB values
use the intensity of the red base texture to preserve detail.

**Full-res tex** checks the next file ID for a matching single top level
with twice the width and height of the referenced ATEX texture. Its archive
row can occur anywhere. The referenced texture remains usable when the
extra level is absent. Composite blits always use full-size source pixels.

The detail view omits flagged distance meshes when the model also
contains regular meshes. The distance label can be on the mesh, visibility
bone or material. For example, file 1634390 has a generic `pasted` mesh
with material `LODshader1`. Its 256-square baked image otherwise covers
the detailed roof even with **Full-res tex** selected.

**Effects** transforms new particles by the emitter and its current joint.
Uniform joint scale applies to plane size and growth as well as position.
Nonuniform scale shapes the spawn volume. Plane shaders
receive a facing normal, colour and up to four texture coordinates. Some
shaders interpolate between sprite frames. ANIM cloud tracks control
lifetime, color, opacity, flipbook rate, emission rate, spawn radius and
scale. An idle preview simulates up to one lifetime, capped at two seconds.
Selecting a clip clears the idle particles. Plane motion and dimensions
are simulated on the CPU. Mesh particles, streaks and lightning still
need separate drawing paths.

ANIM visibility keys are toggle times in seconds. A group starts visible,
so a zero key hides it immediately. The bind pose holds the final visibility
of an authored `On` transition when available. Selecting a clip restores
its timed changes for both parts and emitters.

ANIM material tracks address the MODL material ID or its index, depending
on the schema. The AMAT constant list pairs with the non-sampler uniforms
in shader order. At each frame a matching track overrides the static MODL
value. UV tracks use the texture's `uvAnimId` and `uvPSInputIndex`.
Constant MODL `texTransforms.scroll` values use the effect clock, including
in bind pose. Periodic transforms and material flipbooks remain unsupported.
The preview assumes rotation around the tile center and frequency in Hz.
These conventions still need comparison with the client.

The following file IDs exercise the standalone preview in **Game 1:1**.

| File ID | What to check |
| --- | --- |
| 712103, 729753 | Orbit behind the folded paper or below the stairs. Middle-click to compare the original culling. |
| 91494 | The brazier's `cageHalf` is a separate fire dome. Its two texture layers scroll at different rates. The `Off` clip stops fire emission around 0.67 seconds and hides the dome around 2.97 seconds. |
| 527448 | The glass in the Clean variant samples the scene through a scrolling distortion map. |
| 1377640 | The splash joints shrink the fountain's spray to about 8% and 20% of its local size. |
| 2212721 | Royal Flame Sword opens upright. Fire spreads along the blade. `StowedA` hides it. |
| 1601555 | Shooshadoo uses stowed visibility at rest. Play `stoweda02` to see the quaggan peek over the rim around 0.8 s. `DrawnA` enables the combat splash. |
| 17797 | Check skin detail at the default light level, then adjust **Light**. Standalone props omit the character backlight and keep the material's original gain. |
| 17582, 17576 | Look down at the tray during `ugmidle` and `ugmfidget`. Both snack meshes have a null joint binding. A rigid detail can inherit a unique enclosing prop's joint when the material matches and the prop name is a prefix of the detail name. |

The shader binaries are original. The host supplies an offline scene.
The preview uses a neutral reflection cube and shadow map. In standalone
Game 1:1, refraction samples opaque colour at slot 14. Glass and soft
particles read opaque depth converted to the AMAT clip-space encoding
at slot 12, with a far-plane fallback. Middle-click toggles two-sided
inspection. It starts enabled on static opaque props. Characters and
blended materials keep the AMAT culling flags by default.
Runtime dye transforms, cut masks, automatic equipment hiding, face and
body morphs, cloth, particles and full scene compositing are incomplete.
Mesh overlaps and skin patterns can differ from the client. Some wardrobe
files have no standalone geometry, and arbitrary rigs can lack matching
bones. Use the draw counts and trace to identify missing inputs. No matching
in-game capture was available for a pixel comparison.

To run the optional D3D11 frame test from the repository root in PowerShell,
use a [Release build with tests enabled](../building.md#configure-and-build).
Set the paths to your own files. Omit `GW2_TEST_FRAME_PREFIX` and
`CASTLEMIST_BGFX_TRACE` to run the assertions without saving frame dumps
or a trace.

```powershell
$env:GW2_TEST_BGFX_DAT = 'D:\Guild Wars 2\Gw2.dat'
$env:GW2_TEST_TEMPLATE = 'dumps/packfile/gw2_packfile.json'
$env:GW2_TEST_API_INDEX = 'dumps/index/gw2_index.db'
$env:GW2_TEST_FRAME_PREFIX = 'build/check-'
$env:CASTLEMIST_BGFX_TRACE = 'build/check.log'
build/release/bin/cm_test_render.exe character
build/release/bin/cm_test_render.exe model_textures
```

The last two variables are optional. The dye tests use an index with
the skins, mount skins and colors imported. Readbacks are 640 by 640 BGRA.
The test checks pixel changes for weapon attachment, animation, removal,
skin maps, independent piece and skin color resets and each playable rig.
The second group covers the furnace with effects on and off, three
standalone pieces that use composite textures and the five models above.
It compares the starter armor, Spooky Springer, Branded Springer and Noble
Aurochs before and after applying defaults, custom colors and resets.
The tray checks compare the screen positions of the isolated food and
plate at two times in both clips on each model.
The trace records selected VS and PS
indices, state, sampler flags, composite sources and uniform values.
Use [the probe](../../tools/viewer/gw2bgfx/probe.cpp) with `--fileid`
and `--skinned` to inspect a model without creating a device.
