# Hero Equipment UI reconstruction (phase 1)

> Historical phase-1 notes. The default editor presentation is now replaced by
> [the textured phase-2 Hero panel](gw2-hero-panel-rendering.md).

This is a native, offline CastleMist character editor, not a hook into the GW2
client. The original game constructs the equipment UI through native frames and
layouts rather than storing a complete runnable panel in one PIMG or texture.
The recovered art is only one input to a reconstruction.

## Use the prototype

1. Build CastleMist with its usual bgfx dependencies and open a compatible
   `Gw2.dat`. Open **Character...** and create or select a rigged character.
2. Click one of the 14 slot buttons to select it. The selected slot drives the
   existing wardrobe, model-file lookup, dye and attachment controls. Use
   **Apply** / **Remove** to change the character. The existing 3D viewport
   stays alongside the editor.
3. Use **Slot art (experimental)** to assign one of the 34 recovered slot or
   slot-variant file IDs to the selected slot. The dropdown lists the base ID
   if present. The status line also reports the zero-based MFT index and
   whether an RGBA preview was obtained. The assignment is cosmetic and lasts
   for the lifetime of the editor; it never changes the equipped model ID.
4. Choose **None / item icon** to clear the assignment. Missing or unsupported
   textures fall back to the worn item icon (or a text marker). Imported API
   equipment metadata can supply item names and icons as before.

The controls use a two-column Win32 layout, keyboard focus and the existing
state handlers. This is not the game's precise window geometry, material
compositor, or full Hero interface. It does not model inventory statistics,
trinkets, or wardrobe navigation beyond the existing editor capabilities.

## Resolve and inspect all recovered references

From the repository root (Python 3.8+):

```cmd
python tools/hero_ui/resolve_hero_ui.py --dat "C:\Games\Guild Wars 2\Gw2.dat" --out hero_ui_export
```

To also export the six priority images with the CastleMist texture CLI:

```cmd
python tools/hero_ui/resolve_hero_ui.py --dat "C:\Games\Guild Wars 2\Gw2.dat" --cli build\debug\bin\gw2dat_cli.exe --out hero_ui_export --priority-only
```

Adjust the CLI path to the actual build. Remove `--priority-only` to process
all 69 file references. Open `hero_ui_export/index.html` for the searchable art
inspector. `resolved.json` and `resolved.csv` contain the resolved IDs. The
resolver flags multiple distinct base IDs for a file instead of choosing one.
Only texture formats supported by the CLI can be exported this way.

The archive lookup is read-only. A file ID resolves to a one-based base ID,
and the actual entry is `dat.mft_data_list[baseId - 1]`. The CLI `lookup` and
`resolve` now use the same convention as `texture` and `extract`. In particular,
`lookup` emits a null `mftIndex` for missing or out-of-range IDs; `resolve`
interprets `asBaseId` as a one-based ID, not a raw index. Use `--index` for a
zero-based physical index. Update any consumers that depended on the previous
incorrect index.

## Reverse-engineering provenance

The 69 encoded references in `tools/hero_ui/hero_ui_assets.json` were recovered
from the uploaded `Gw2-64.exe` with SHA-256
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`
and preferred image base `0x140000000`. Native source-path strings and static
cross-references associate these files with equipment widgets; exact appearances
and original slot names are unverified. No `Gw2.dat` was provided during the
analysis. All addresses below are specific to this binary, and names are
proposed labels, not original debug symbols.

| Address | Proposed role |
| --- | --- |
| `0x1411D2B80` | ConstCharEquipSlotGetArt |
| `0x14058C030` | EqpSlot_FrameProc |
| `0x14058D640` | EqpSlot_Initialize |
| `0x1405963A0` | EqpPage_UpdateLayoutAndArt |
| `0x1405969B0` | EqpPage_CreateControls |
| `0x1405DB610` | EqpPage_BuildLayout |
| `0x140312790` | Map artwork anchor to widget rectangle |
| `0x140575610` | HdPaperDoll_Initialize |
| `0x140577B90` | HdPaperDoll_Render |

For the standard slot art, the authored coordinates are 128 x 128, with the
logical anchor `(37,37,91,91)`. The compositor keeps the full artwork rectangle
and places the worn-item icon inside the 54 x 54 anchor, using straight alpha
against the current widget background. This is a first approximation; the
original UI may use material-specific blend modes or multiple texture layers.
The decoder uses the existing exact-entry RGBA8 preview path and caches a small
128 x 128 image per reference. Compressed DDS passthrough and other unsupported
preview formats are not handled by this CPU compositor.

Do not cast the recovered native GW2 slot enums to `gw2bgfxview::Slot`. The
prototype deliberately provides a manual assignment picker because the mapping
has not been established. The page/navigation assets (including file IDs
784279, 156327, 2208340, 733262, and 784278) remain in the manifest for future
layout reconstruction; they are not automatically drawn as panel backgrounds.

## Validation

`cm_test_ui hero_art` tests candidate IDs, row-pitch handling, alpha blending,
anchor geometry, and missing-art fallback without an archive or GPU. The
`cli_hero_ui_ids` CTest creates a synthetic DAT and checks the resolver and CLI
index semantics. A Windows build and actual `Gw2.dat` are required to validate
native resource layout, texture appearance, and the existing renderer end to
end. No original game assets are included in this patch.
