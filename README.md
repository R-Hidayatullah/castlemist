<img src="docs/assets/logo.png" width="120" align="right" alt="">

# castlemist

[![GitHub Discussions](https://img.shields.io/badge/Discussions-Join%20the%20community-238636?logo=github)](https://github.com/R-Hidayatullah/castlemist/discussions)

An explorer for the Guild Wars 2 `.dat` archive: browse the MFT, decode the
formats inside it, and preview textures, models, maps, audio and video without
launching the game.

Win32 + Direct3D 11, C++20, built with MinGW-w64.

![castlemist previewing a model from Gw2.dat](docs/assets/screenshot-model.png)

A MODL entry with its materials resolved: submesh texture strip on the right
(diffuse, normal and the rest, each with its format, mip count and the fileId it
came from), LOD and full/reduced texture selectors, and the transform gizmo.

In the Preview toolbar, **Variant** lists the distinct combinations of
visible parts defined by the model's animation clips. Labels combine the
model's joint names for the parts that change. If those names are missing,
the preview uses a matching clip name or numbers the variant.

Choose **Parts** to show or hide individual groups, even on models without
presets. Meshes that share a visibility group switch together. Ungrouped
meshes get their own checkboxes. Manual choices carry across preview modes.
**Reset parts** restores the current clip's visibility. Choosing another
variant, animation or model also clears manual changes.

### Checking model playback

Choose **Game 1:1** to use the archive's AMAT shaders. Select a clip to
play its skeletal, material, UV and particle tracks together. The
[rendering notes](docs/research/bgfx-character.md) describe the offline
lighting, unsupported effects and optional Direct3D frame tests.

With the bgfx tools built, audit the archive against its current index
and template from PowerShell. Adjust the game path for your installation.

```powershell
.\build\release\bin\gw2bgfx_audit.exe "C:\Games\Guild Wars 2\Gw2.dat" dumps/index/gw2_index.db dumps/packfile/gw2_packfile.json | Out-File -Encoding ascii build/model-audit.csv
```

See the [checked-in audit and follow-up list](docs/research/audit/).
Each row includes the one-based base ID and up to two file IDs in archive
browser order. An empty file ID field means no alias exists for that slot.
Version `-1` means the
chunk is absent. The audit checks decoded clips and vector curves, direct
material and bank references, and three forward shader variants per AMAT.
Exit code 1 indicates a failed check and 2 indicates a setup error.
The `unmatched_*` columns flag tracks without a local target in the
default material permutation or emitter list. Those columns and
`mesh_emitters` are review items. A clean scan cannot establish visual parity.

## What it previews

| | |
| --- | --- |
| ![](docs/assets/screenshot-texture.png) | ![](docs/assets/screenshot-pimg.png) |
| **Textures** — ATEX/ATEP/ATEU/ATET and standalone DDS decoded to RGBA, with the alpha channel toggleable. | **PIMG atlases** — zoom and pan streamed pages, choose a layer and inspect each channel. |
| ![](docs/assets/screenshot-strs.png) | ![](docs/assets/screenshot-content.png) |
| **String tables** — raw UTF-16 records decode directly; packed ones are RC4-encrypted per stringId and are marked as such rather than shown as wrong text. | **Content datastores** — cntc records browsed by type, with each entry's assets and fields. |

**3D maps** open in Fly mode. Use WASD to move, Q/E to change altitude,
drag to look around and scroll to change speed. The terrain appears first
with neutral shading while visible PIMG pages and material textures load.
Fly uses shaded, instanced props. Choose Full to see textured props in orbit.
Choose **Map shaders** to load the game DXBC prop materials where supported;
terrain and unsupported materials use the reconstructed renderer. The separate
**Game 1:1** bgfx surface is only for individual archive models and characters,
not mapc scenes.
The Terrain switch controls the ground and water together. See the
[terrain notes](docs/research/gw2-terrain-heightmap.md) for supported layouts,
measurements and visual approximations.

### Homestead templates

Choose **File > Load Homestead template...** and select a full-map GW2 XML
export. The viewer opens the map from the template's `mapId`,
frames the decorations and provides **Homestead** and **Frame layout**
controls. Use **Full** for textured models. You can also launch it directly.

```cmd
castlemist.exe "%DAT%" --homestead "Rivendell.xml"
```

XML requires the matching archive index with the public maps and
homestead/decorations data imported, or a matching `gw2_names.db` beside
the index. The packfile JSON is required for map decoding. Version 1,
type 0 layouts are supported. Signs and mannequins show the decoration model
without custom text or character data. The static map renderer skips
particle-only decorations such as the Djinn Launching Device. See the
[layout notes](docs/research/homestead-layout.md) for details and the older
`.scene` workflow.

### More archive and loose-file previews

Open an archive entry or choose **File > Open File** for an exported asset.
The packfile previews below use the exact chunk version in `gw2_packfile.json`.
Verified layouts for specific versions are built in for use without a template.

| Filter | What you can inspect |
| --- | --- |
| Container `hvkC` | Orbit the combined collision meshes. The info panel lists states and blocker counts. Blocker-only files list vertex coordinates. |
| Container `mpsd` | A grayscale map shadow overview. White means lit. Detailed tiles show the midpoint of their range because their per-pixel encoding is unknown. |
| Containers `cmaC`, `prlt`, `mMet` | Model paths and collision file IDs, portal start points and exits, or map IDs and types. Large listings stop at about one million characters. |
| Content **Anim only** | A standalone MODL clip's name, duration, frame rate and track groups, or the counts in an animation bank. |
| Containers `anic`, `emoc` | Animation variants, step and trigger counts, durations, emote model IDs and timing. |
| Container `AFNT` and type `glyphs` | Bitmap font dimensions and glyph file IDs by range. Open a glyph file to see its atlas. Large atlases are reduced to fit 4096 pixels per side. |
| Types `ttf`, `woff`, `eot`, `swf` | TrueType and WOFF table names and sizes, Embedded OpenType names, or Flash version, compression and declared size. |
| Types `pak`, `icu`, `v8` | Chromium resource IDs, sizes and aliases, ICU package names and sizes, or V8 snapshot headers. PAK resources stay compressed. |

Choose **File > Build Index DB from .dat** and select the existing database
to refresh the **Type** filter. It now distinguishes WebP, Bink, MP3, Ogg,
DLLs and common web text formats such as HTML, JavaScript, CSS and JSON.
Text labels are based on the first 4 KiB. Glyph files have no signature,
so detection requires a complete run-length stream with a known range size.

**Export Decompressed (After)** suggests the base ID and an extension
from the file contents. It preserves the original asset bytes. **Export
Compressed (Before)** keeps the archive framing and uses `.bin`.
To check a loose asset from the command line, run
`gw2dat_cli sniff --data path/to/file.bin`. The JSON result includes the
detected type, the suggested extension and the container for PF files.

### Refresh packfile layouts after a game update

Generate the template from the updated game executable with the bundled CLI.

```powershell
.\gw2dat_cli.exe gen-template --exe "C:\Games\Guild Wars 2\Gw2-64.exe" --out gw2_packfile.json
```

Use your installation path. Choose **File > Load Struct JSON** to apply the
new file and refresh the current preview. Castlemist also finds
`gw2_packfile.json` beside its executable or in `dumps/packfile/` on startup.

The standalone collision, shadow, map metadata, collision manifest, portal,
sequence, emote and animation previews read named fields from the dump.
They follow changes in field order and record size, including older layouts
described by the client. The PF header selects 32-bit or 64-bit pointers.
An unknown version needs a matching schema. Changed field meanings and
embedded formats such as Granny animation data can require decoder changes.
The current client dump omits bitmap fonts, so `AFNT` uses its built-in v0 layout.

File layouts and detection cues were checked against
[webfussel/gw2rustbrowser](https://github.com/webfussel/gw2rustbrowser/tree/9177c93cdcc5b127c84f67dd0bbef10240f943de/crates/gw2dat/src).

Every panel is driven by what the extractor detected, so an unrecognised entry
falls back to a hex view rather than an error. The right-hand pane always shows
the archive header, the raw MFT record, and -- when an index has been built --
what `gw2index` recorded for that entry, including whether its compression flag
told the truth.

Use **Background...** in the texture toolbar to choose a checkerboard,
black, white or a custom color. **Composite** shows the background through
transparent pixels. **RGB** and **Alpha mask** display the raw channels.
The preview keeps the background and custom swatches until you close the app.

## Find models by name

Open the current Gw2.dat index. Choose **File > Import GW2 API dump** and
select the scraper's folder or its **gw2_data** child. Wait for the status
bar counts. After a game patch, update the index and import again.

Select **API models - named meshes**, search for **Astralaria** or **Snow
Garden Sword**, then select a row to preview it. An empty search with this
filter lists all matched meshes. Numbers still search base IDs or file IDs.
Shared models can match several names. The table prefers the skin name.
The details panel lists all **API references** with endpoint, public ID and
file ID. Reimport older dumps to include professions. Search for **Dueling**
to see **Dueling [Mesmer] [icon]** and **Dueling [Mesmer] [background]**.
Both **Dueling background** and **Mesmer background** narrow the results.

The importer scans the dump's JSON files for GW2 render URLs, including
nested fields. It matches public IDs to cntc references only for endpoints
with known content types. Items also inherit their default skin's models.
Files without a verified link stay unnamed. Importing replaces the API
tables in one transaction.

For files the API misses, [gw2names](docs/research/asset-names.md) builds
`gw2_names.db` beside the index. Reopen the index to load it. **API name**
prefers the API label, then a content name marked **[cntc]**, then a hint
marked **[mesh]** or **[material]**. Search includes all of these, even
without an API import. The details panel lists the matching sources.

Include **skins/all_skins.json** (or **data/skins.json**),
**data/mounts__skins.json** and **data/colors.json** for default dyes.
Reimport older dumps once to load mount palettes and equipment types.
Armor uses the skin's dye masks and race overrides. Mounts use the
material's dye channels in **Shader** and **Game 1:1**. Missing color
data leaves the original texture or material settings in place.

With Python 3 and a release build, run the first command to import an existing
dump or the second to download and import fresh data under `dumps/gw2_data`.

```powershell
python tools/gw2_api.py --dump ..\gw2-api-dump
python tools/gw2_api.py --refresh
```

Filter by **cntc** to browse individual records and select their assets.
Meshes take preview priority. **STAR** shows a sky chart with the zenith
at the centre. It plots sprite positions and sizes without sampling the
atlas. The info panel lists the atlas file ID and star count.

Format references from [spjinx/castlemist](https://github.com/spjinx/castlemist/tree/da867242f35c70522271b5973bb9dc6be37de4f6)
include `parseStars`, `content_kind` and the PackContent root file ID.

## Browse asset manifests

Open **Gw2.dat** and its index, then choose **Tools > MFST Browser**.
The browser uses previously imported manifests if available. **Open Local.dat**
reads a directory and individual groups on demand while keeping Gw2.dat open
for previews. You can also open an exported `.armf` or `.mfst` as a loose file.

1. Find a group such as **MapCanthaKaineng**, **Global** or **ClientContent64**.
2. Enter a number to search all three ID columns, or use `asset:81639`,
   `file:2892432` or `base:402651` to search one. These examples select the
   same portal file in Global on the tested build. Filter by file type,
   click a column header to sort and select a row to preview it.
3. Select **Parent** or **Stream** below the records to inspect a linked texture.
   Missing files stay in the list. **Archive list** returns to normal browsing.

The opening summary shows language coverage in the active archive.
**Not installed** marks a whole language pack that appears absent.
**Missing** marks unresolved files that lack that evidence.
See [ID lookup and language coverage](docs/research/gw2-manifest-coverage.md).

In the archive list, `file:` searches the archive directory including aliases,
and `base:` selects a physical row. To enable `asset:81639`, `mfst:Kaineng`
and manifest IDs in the info panel, import manifests into the Gw2.dat
index once. Skip this step if the index already has the current manifests.

```powershell
.\build\release\bin\gw2index.exe --out dumps\index\gw2_index.db --local-dat "$env:APPDATA\Guild Wars 2\Local.dat"
```

The separate **prlt** portal files use a lowercase `mfst` chunk. Select a map,
then a start and a model in the CNTC-style preview. See the
[client traces and file layouts](docs/research/gw2-asset-manifests.md).

## Model sound and emotes

On the **Preview** toolbar, open **Sound off** and choose a file ID to loop
that sample. Use **Volume** or select **Sound off** again to stop. This
control works independently of **Effects**. Try model **file ID 24071**
with sound **24042**. **No sound script** means the model and its resolved
rig have no direct link. **No resolved cues** means the linked script
produced no available files. The viewer follows samples and shared scripts
using the AMSP chunk version. It does not execute sound handlers for
footsteps, attacks or emote events.

On a rigged model choose **Emotes** to play a matching clip. For a created
character, use **Editor tools > Emotes**. The menu matches the archive's
`emoc` table with decoded clips on that rig. It prefers a loop when
available. Use the full clip list to inspect other phases individually.
**Play** pauses or resumes playback. Choose **Bind pose** to return to rest.
A prop, weapon or armor piece may have no emotes of its own. Equip it on a
playable character to see it move with the character.

## Load an equipped GW2 character

1. Open your archive and index. If necessary, use **File > Build Index DB
   from .dat**. Import the public data under [Find models by name](#find-models-by-name).
   Include items, skins and colors. The public dump contains no player characters.
2. Use a [GW2 API key](https://account.arena.net/applications) with **account**,
   **characters** and **inventories** permissions. Run these commands from the
   repository root and enter the key at the hidden prompt, or set
   `GW2_API_KEY` in your local environment. Keep the key private.

   ```powershell
   python tools/gw2_api.py --list-characters
   python tools/gw2_api.py --character "Your Character Name"
   ```

3. Choose **Tools > Character Creation > Editor tools > API file...** and
   open `dumps/character.json`. Each export replaces that file by default.
   Use `--output` to save separate characters. A single full
   [character JSON object](https://wiki.guildwars2.com/wiki/API%3A2/characters)
   also works. Loading a character replaces the current preview.

The helper exports the name, race, gender and appearance fields from the
[active equipment tab](https://wiki.guildwars2.com/wiki/API%3A2/characters/%3Aid/equipmenttabs).
It does not save the key. The preview uses land armor, back and weapon set A
(or B if A is empty). A transmuted skin takes priority over the item's
default skin. Each dye ID uses that rig's skin channel and material. Null
channels preserve their positions. Missing pieces or dye data are reported
in the editor. Resetting a custom swatch restores the imported shade.

The first supported cosmetic infusion on active land equipment, including
trinkets, is selected automatically. Re-export older files to include
`infusions`. The rig uses the editor's default face and body. Exact facial
sliders, hairstyles, outfit visibility and separate fashion templates are
outside this import. Only appearances with a matching local model and
supported dye masks can be reproduced.

## Character creator

Choose **Tools > Character Creation...**. Open your `Gw2.dat` if prompted.
The editor starts with a HumanFemale character in chain armor. Pick another
rig and press **Build / reset** to switch. To equip an existing rigged model,
open its MODL and click **Character...** in the Preview toolbar.
The editor uses the **Game 1:1**
bgfx surface and the archive's original AMAT shader binaries. It requires
the pinned bgfx dependencies, a local archive and the packfile template.

Choose a slot and type part of a name in **Wardrobe**. Check **All slots**
to search across equipment types. Select a row or use **<** and **>** to
preview the filtered results. Icons come from the local archive. Pieces
without a public name keep their component name and model ID. Open
**Advanced** to adjust attachment bones or override texture atlases.

Choose **Whole piece** or a dye channel, then a swatch or **Custom...**.
**Reset** restores the selected channel or the entire piece. A different
skin starts with its own defaults. Skin tone has a separate color row.
In **Editor tools**, choose **Skin infusion** for a preview of 14 cosmetic
effects including both Celestial variants. You can also pick **Item**, enter
an infusion ID such as `81761` and click **Find**. **None** restores the chosen tone.
These are static color and texture approximations on exposed skin in textured
views. Particle auras, armor effects and infusion stacking are unsupported.
For mounts, select the model in **Game 1:1** and click **Mount dyes...**.
Choose **All channels** or an individual channel. Changes are preview-only.

Try **Main hand** with model file `2596928` and press **Apply**. With the index
open, paste a skin chat link such as `[&CqErAAA=]` into the ID field.
The source switches to **Skin**. Click **Find** and use **<** and **>** to
preview the Snow Garden Sword variants. Numeric skin IDs also work.
The dialog's clip list controls a new character. The toolbar
controls an existing model. Changing archive entries clears the assembly.

The default character editor opens the
[textured Hero Equipment panel](docs/research/gw2-hero-panel-rendering.md);
the original controls remain available under Editor tools.

See [Character rendering](docs/research/bgfx-character.md) for the rig and
texture lookup, frame tests and differences from in-game equipment preview.

## Themes

Dark by default, light, or a custom accent -- **View > Theme**. The custom mode
picks its base palette from the accent's luminance, so a bright accent lands on
a light base and a dark one on a dark base rather than leaving you to work out
which is readable.

> Two controls -- the search box and the tab strip -- still render light in dark
> mode. They are common controls that ignore the brush from `WM_CTLCOLOR*` and
> are not covered by Windows' `DarkMode_*` themes; fixing them properly means
> owner-drawing both.

## Running it

```bash
castlemist.exe
```

Or open an archive, and optionally an entry, straight away:

```bash
castlemist.exe "C:/Program Files (x86)/Steam/steamapps/common/Guild Wars 2/Gw2.dat" 2871
```

The second argument is a **baseId** -- the ids in
[`docs/research/curated-test-ids.txt`](docs/research/curated-test-ids.txt) are
baseIds, and mixing them up with fileIds is the usual reason a known-good id
resolves to something unexpected.

## Layout

| directory   | what lives there                                                    |
| ----------- | ------------------------------------------------------------------- |
| `src/`      | the application, one directory per layer -- see below                |
| `include/`  | public headers, always included as `castlemist/<layer>/<file>.h`      |
| `tests/`    | unit tests, one file per layer, run with `ctest`                     |
| `tools/`    | standalone dump / convert / probe utilities (indexer, dat CLI, shader and strs extractors, in-process hooks) |
| `mcp/`      | Model Context Protocol servers exposing the dat, the index and RenderDoc captures to an agent |
| `docs/`     | architecture, build and testing guides plus the reverse-engineering notes |
| `dumps/`    | where the tools write their output -- untracked, generate your own    |
| `external/` | third-party libraries -- untracked, see `external/README.md`          |

## The stack

Dependencies point downward only. Nothing below `ui` may include a ui header,
and nothing below `render` may touch Direct3D.

```
app       WinMain, the process entry point                    (castlemist.exe)
 +-- ui       Win32 shell: window procs, widgets, layout, content browser
      +-- render   Direct3D 11 image / model / scene renderers
      |    +-- sim      the reverse-engineered GW2 cloth solver
      +-- extract  MFT entry -> previewable payload (the format dispatcher)
      |    +-- media    audio (dr_mp3 / stb_vorbis) and Bink video playback
      |    +-- format   single-format decoders (dds, strs, chat links, ...)
      +-- db       SQLite reader for the index that tools/gw2index builds
           +-- core     byte readers and other dependency-free helpers
                +-- native  GW2 dat/MFT, method-0 codec, ATEX, MODL, granny
```

Each layer builds as its own DLL in the development presets, so editing one
file relinks one DLL rather than the whole program. The release presets archive
everything into a single self-contained executable.

## Building

Needs MinGW-w64 (GCC 13+), CMake 3.21+, Ninja, and the libraries listed in
[`external/README.md`](external/README.md).

```bash
cmake --preset debug
```

```bash
cmake --build --preset debug
```

```bash
ctest --preset debug
```

Presets: `debug`, `relwithdebinfo` (both DLL layers), `release`, `minsizerel`
(both a single static exe), and `ci`. Full details, including the MinGW runtime
pitfall that shows up as `0xC0000139` at startup, are in
[`docs/building.md`](docs/building.md).

## Where the knowledge is

castlemist is the readable form of a long reverse-engineering effort: the
formats it parses were recovered from the client binary, not from documentation.
[`docs/research/`](docs/research) holds those notes -- the dat's Huffman codec,
the ATEX container, MODL geometry and skinning, the map heightmap tiling, the
particle and cloth solvers, the string-table RC4, the shader cache layout. Each
one explains what the code does and, more usefully, why it looks the way it does.

## Community

[GitHub Discussions](https://github.com/R-Hidayatullah/castlemist/discussions)
is the main place for questions, ideas, reverse-engineering findings and
general discussion about castlemist.

There is currently no official Discord server or dedicated social media
community.

English is not my first language. Both English and Bahasa Indonesia are
welcome.

Technical feedback, corrections, research and contributions are appreciated.
For reproducible bugs and specific feature requests, use
[GitHub Issues](https://github.com/R-Hidayatullah/castlemist/issues).

## Licence

MIT -- see [LICENSE](LICENSE).

Not affiliated with or endorsed by ArenaNet or NCSOFT. Guild Wars 2 and its
assets are their property; castlemist ships none of them and reads only files
you already have.
