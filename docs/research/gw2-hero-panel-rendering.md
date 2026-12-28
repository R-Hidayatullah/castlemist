# Hero Equipment: textured reconstruction (phase 2)

The [character editor](../../README.md#character-creator) opens in a
custom-painted Hero window. It previews local assets and keeps the
original dialog under **Editor tools** for race, animation, dye, atlas
and attachment controls.

## Install and use

Use the Windows release with its data pack, or a build with the
[bgfx dependencies](../../external/README.md#optional-bgfx-renderer).
Open the archive, import the API equipment metadata if needed and choose
**Tools > Character Creation**. For an existing rigged model, use
**Character...** on the Preview toolbar. The left-hand icon grid is
initially set to all available wardrobe rows. Click an equipment slot to filter
for it. Click an item icon to preview it, or drag it to the matching slot.
Scroll the icon grid or click its paging buttons/scroll track. The filter menu
also offers direct model-file, skin, outfit and item lookup. Type a name or ID
and click Find or press Enter in the search field. Orbit/zoom in the central
character surface using the existing controls. Reset camera restores its view.

Right-click a slot or use **Slot artwork...** to choose any recovered slot
texture or remove the selected piece. Right-click the background or click the
page-art file ID to choose the page-art candidate. The footer displays the
selected or hovered item's name and file ID, or the slot's art file and actual
base ID and whether decoding succeeded. The footer and page-art menu make it
possible to adjust the unverified asset assignments without recompiling.

**Editor tools** brings up the original dialog with the same underlying state.
Its Done button hides that dialog; the Hero window's X closes both and returns
the existing bgfx child window to the archive preview. Mount dyes retain their
original separate editor. No executable patching or game-process injection is
involved.

## Rendering architecture

- `hero_texture.h` reads the exact file ID -> base ID -> zero-based MFT index.
  It converts supported DDS (BC1/2/3/4/5/7, uncompressed supported DDS), ATEX,
  PIMG and other RGBA8 previews to CPU RGBA8. BGRA and padded rows are handled.
  Failed/missing references remain usable via fallback, with no guessed
  neighboring mip lookup. The page cache retains image aspect and resolution
  (up to 2048 pixels); the icon cache retains 128-pixel thumbnails.
- `hero_surface.h` owns logical widget rectangles, hit testing, viewport
  cropping, straight-alpha blending, and authored slot-image anchor geometry.
  `hero_panel.inl` paints the composite via a top-down Win32 DIB, with native
  text input only where needed. Inventory rows are virtualized; no new list of
  item models or second equipment state is constructed.
- The real bgfx child window is temporarily reparented into the Hero layout.
  The main application's layout skips moving it while hosted. A crop of the
  same background is uploaded as RGBA8 and drawn as an opaque fullscreen quad
  before the model in the existing sequential bgfx view, without depth writes.
  The shader uses the same D3D11 v11 container approach as CharacterPreview.
  A shader failure falls back to a matching solid clear color. On exit the
  texture is released and the original clear color is restored.

## Provenance and limits

The original executable constructs Hero from native widgets and materials, not
one runnable PIMG file. The uploaded executable verifies the references in
`tools/hero_ui/hero_ui_assets.json`; see the phase-1 research document for their
addresses. No original art is bundled. All displayed texture data is read from
the user's archive.

The 1120x800 logical layout is a reconstruction based on the provided reference
screenshot, NOT a decompiled 1:1 native frame hierarchy. `784279` is an
EqpPage artwork candidate used for the right page; its native authored rectangle
is `(0,341,685,1023)` on a 1024-square reference. Its *actual role and pixels*
have not been visually verified. The three navigation IDs and default slot
assignments are also provisional cosmetic choices, not proven enum semantics.
The user can override these art choices. Slots still use CastleMist's own
model and slot semantics. The original game inventory, live attributes, equipment
sets, trinkets, authentic window chrome, exact shader blend modes and other Hero
pages are not emulated. The offline editor cannot reconstruct those data and
behaviors from an artwork manifest. The panel uses a simple painted fallback
frame and text rather than falsely claiming the original assets for them.

## Validation

Portable compositor and geometry unit tests cover straight-alpha compositing,
source clipping, slot anchor and scissor, viewport crop, slot separation and
virtual grid bounds. The actual Windows UI, bgfx shader initialization,
reparenting lifecycle and archive image appearance require a Windows build with
a compatible DAT; the source-only test environment did not include those.
Use `ctest --preset debug -R "ui|cli_hero_ui_ids"` after building. Check each
slot's footer for decoded artwork, the page's textured/fallback indicator,
select/drag/remove, camera orbit, Editor tools and closing/reopening the panel.
For missing art, use the existing resolver in `tools/hero_ui` to inspect files.

## Phase 3: viewport synchronization and Equipment-only controls

The first real-DAT screenshots showed a squeezed character and stale slate
background until orbit, plus flicker during inventory scroll. This patch
addresses the presentation paths: the renderer checks the actual HWND client
size before computing projection/reset, a host transition and background upload
queue a follow-up present, and the first visible paint is requested explicitly.
The child client edge is removed while hosted and restored on exit. A Hero-only
camera reset uses distance multiplier 2.15 (a chosen approximation, NOT a
recovered GW2 camera constant); generic archive framing remains 3.0.

The Win32 compositor paints both artwork and text into an offscreen bitmap
before copying the dirty region. Wheel and hover invalidations avoid the
paper-doll child; cached icons are evicted individually instead of flushing
all entries. Icon decoding still occurs on the UI thread; a cold archive cache
may cause latency and the Windows presentation must be tested on the target.

The Hero page exposes six armor slots, back, main hand, and one offhand tile.
The shield retains its own backend socket, but shares the offhand UI/filter;
equipping one through Hero removes the other only on successful equip. Hair,
face, ears/horns and outfits remain accessible in Editor tools and are not
listed as Hero Equipment wardrobe entries. This is NOT character creation or
an emulation of a second weapon set. Real trinket/attribute/template state is
still not implemented. Misidentified navigation arrows and speculative weapon,
back and appearance silhouettes are no longer assigned as defaults. Armor art
remains provisional and the existing art picker is available. The next step
for native visual parity is to export the actual archive assets with
`tools/hero_ui/resolve_hero_ui.py --dat ... --cli ... --out hero_ui_export` and
verify the atlas roles, native widget layout, masks and blend states against
real textures and in-game references.
