<img src="docs/assets/logo.png" width="120" align="right" alt="">

# castlemist

[![GitHub Discussions](https://img.shields.io/badge/Discussions-Join%20the%20community-238636?logo=github)](https://github.com/R-Hidayatullah/castlemist/discussions)

Explore the Guild Wars 2 `.dat` archive without launching the game. Browse
its file table, inspect decoded assets and preview textures, models, maps,
audio and video.

Win32 + Direct3D 11, C++20, built with MinGW-w64.

## Get started on Windows

1. [Download v0.8.0](https://github.com/R-Hidayatullah/castlemist/releases/tag/v0.8.0).
   Choose the standalone `win64.exe` for the browser or extract `win64.zip`
   for the app, command-line tools and Python helpers.
2. For models, maps and the character editor, extract the **data pack** into
   the same folder. Check that `dumps/packfile/gw2_packfile.json` sits under
   the folder containing the executable.
3. Choose **File > Open .dat** and select your own `Gw2.dat`. Use
   **File > Build Index DB from .dat** to create `dumps/index/gw2_index.db`.
   Wait for indexing to finish before using the NPC Browser or Game Update Tracker.

**Upgrading from v0.7.0 or v0.6.0?** Keep your existing data pack and index.

**Upgrading from v0.5.0?** Keep your `dumps` folder. The supplied template
is unchanged, so you can keep the v0.5.0 data pack. Back up any custom
template before replacing it. Select your existing index as the build
destination. The first refresh reprocesses entries using the
new archive decoder. Reimport public data and regenerate any optional
[name catalog](docs/research/asset-names.md) against the refreshed index.

See the [setup guide](docs/generating-data.md), [documentation](docs/README.md)
and [known issues](TODO.md). Command examples with `build\release\bin\`
assume a source checkout. In the extracted ZIP use `.\` in its place.
If you downloaded the standalone app, use its full filename in place of
`castlemist.exe`.

## Offline wiki

Open **Gw2.dat** and choose **File > Open Offline Wiki**. If the web file
browser is already running, choose **Offline wiki** in its header. Both
views share the same read-only server. You can also launch it directly.

```powershell
.\build\release\bin\castlemist.exe --web "D:\Guild Wars 2\Gw2.dat" --wiki --open
```

The default wiki address is **http://127.0.0.1:8080/wiki**. Press **/**
to focus search. Try **Museum of Curiosities**, **Acrobatics**, a chat link
such as `[&BLwNAAA=]`, or an ID. Use `base:402651`, `file:2892432` or
`asset:81639` to distinguish a physical row, a file and a manifest asset.
Select a category to narrow a search. Open a record to see its game text,
references and available previews. Follow a file back to the entries and
manifest groups that use it.

- **Gw2.dat** supplies the game records, readable English strings, images,
  audio and map tiles. The first wiki visit builds an in-memory catalog.
  No index, network connection or API key is required. Restart the server
  after a patch. Record links refer to offsets in that build.
- **Local.dat** adds searchable asset groups. The wiki checks beside the
  archive and then, for Gw2.dat, in `%APPDATA%\Guild Wars 2`. It can also use
  [previously imported manifests](#browse-asset-manifests). Use
  `--local-dat "D:\GW2\Local.dat"` to choose a file or `--no-local-dat` to
  skip both sources. Only manifest data is used from this second archive.
- A matching **index** expands the media categories beyond direct icon,
  model and sound references. Build it once with **File > Build Index DB
  from .dat**. The [world map](#world-maps) uses any available local
  overlay snapshot for labels and markers. A point is highlighted only
  when its name has a unique match on the map.
- **Optional API supplement**. After [importing public data](#find-models-by-name),
  add `--wiki-api` to use the matching index for missing names and icons.
  Game names take priority. The server makes no requests to the API or wiki.

The catalog covers recognized game records and their links. Community
guides, walkthroughs and player screenshots aren't stored in the DATs.
Locked or missing strings leave some entries with just an ID. Map and
media coverage varies with installed files and browser codec support.

## Web file browser

Open your archive and choose **File > Open in Web Browser**.
Castlemist starts a separate read-only server and opens a tab.
Close the server console or press **Ctrl+C** there to stop it. Closing just
the browser tab leaves the server running.

You can also run the server without the desktop window. With a default index
that still points to your archive, use the first command. To choose an archive
directly, use the second.

```powershell
.\build\release\bin\castlemist.exe --web --open
.\build\release\bin\castlemist.exe --web "D:\Guild Wars 2\Gw2.dat" --port 8080
```

The default address is **http://127.0.0.1:8080/**. Use `--port 0` to pick a
free port. The menu shortcut uses a free port automatically. The executable
includes the Bootstrap styles and icons. It works offline with no Node runtime.

- Search by number, `base:562477` or `file:20764`. Select a row to see all
  file IDs, sizes, text or hex, and previews for supported images and textures.
  **Download file** saves the decoded asset. The web limit is 256 MiB per
  stored or decoded file.
- A matching index adds type and container filters. Use `--index "D:\gw2_index.db"`
  for a custom location. If the index has names, search by name or choose
  **Named files**. On a phone, use the menu at the top left for file types.
- Choose **Models** and select a row to open **Game 1:1**. Without an index,
  search for a MODL by ID, for example `file:1875296`. Drag to orbit, pinch
  or scroll to zoom, and use **Expand preview** for a larger view. Select a
  clip to play it, then pause or drag the timeline to inspect a pose.
- Choose **PIMG atlases** or search for `file:96106`. Expand the preview,
  drag to pan and pinch or scroll to zoom. Select a layer and channel to
  inspect the pixels. Choose [World maps](#world-maps) in the sidebar for
  the interactive Tyria and Mists maps.
- Choose **Sounds** and press play in the preview. Use the clip list for
  multi-clip banks or step through samples linked by an AMSP sound script.
  Playback and seeking use your browser's built-in audio controls. Supported
  formats depend on your browser and include MP3, Ogg, WAV and FLAC.
- Choose **Strings** to browse a STRS table. Search by text or record number
  and page through the results. Only readable strings appear by default.
  **Include locked and empty records** shows their positions in the table.
  String previews are limited to tables up to 4 MiB.
- On desktop, press **/** to focus search and use the arrow keys to inspect
  adjacent rows. Enter a page number at the bottom to jump through the archive.

The PC runs the original precompiled AMAT vertex and pixel shaders from
`Gw2.dat` through the desktop Game 1:1 renderer. It needs a bgfx build,
Direct3D 11 and the data pack. For a custom template, pass
`--template "D:\gw2_packfile.json"` or load it in the desktop app before
opening the web browser. Other previews work without a graphics device.

The phone receives lossless PNG frames over the local connection. Frames
are smaller during playback and dragging, then sharpen when you stop.
Only the most recent model stays loaded on the PC. Switching between models
in different tabs can slow playback. The usual [offline lighting and effect
limitations](docs/research/bgfx-character.md) apply. Materials without a
usable shader pair are skipped. Standalone UI effects can be invisible
without their in-game background.

### Open it on a phone

By default only the same PC can connect. On a trusted home network, replace
the example address with your PC's private IPv4 address from `ipconfig`.

```powershell
.\build\release\bin\castlemist.exe --web --bind 192.168.1.20 --port 8080
```

Open the full link printed by the console on a phone on the same network.
Each explicit `--bind` creates a new private link. Anyone who can reach it
and has the link can read and download assets until you stop the server.
Traffic uses plain HTTP. Keep the link private and avoid public networks
or port forwarding.

## Model previews

![Striped Tri-horn in Game 1:1 with its material textures visible](docs/assets/screenshot-model.png)

To try this view, search for `base:562477`, open **Preview** and choose
**Game 1:1**. Enable **Textures** to see the diffuse and normal maps,
their formats, mip counts and source file IDs. Here the selected model
is the Striped Tri-horn. Base IDs can change after a game update.

In the Preview toolbar, **Variant** lists the distinct combinations of
visible parts defined by the model's animation clips. Labels combine the
model's joint names for the parts that change. If those names are missing,
the preview uses a matching clip name or numbers the variant.

Choose **Parts** to show or hide individual groups, even on models without
presets. Meshes that share a visibility group switch together. Ungrouped
meshes get their own checkboxes. Manual choices carry across preview modes.
**Reset parts** restores the current clip's visibility. Choosing another
variant, animation or model also clears manual changes.

### Render a model in a separate window

With an archive open, choose **Tools > Model Renderer** in a Game 1:1 build.
The window starts with the selected archive model when available. Choose
**File ID** or **Base ID**, enter a number and press Enter. You can also
paste `file:1875296` or `base:562477`. An explicit prefix overrides the
dropdown. Base IDs start at one and can change after a game update.

Drag to orbit and scroll to zoom. **Reset view** restores the starting
camera. Turn **Path tracing** off to see the unmodified Game 1:1 preview.
With tracing on, the window shows that preview while you move, then freezes
a frame and refines the lighting at 8, 32 or 128 samples per pixel.
**Save PNG** exports the latest completed pass at the viewport resolution.
The browser remains usable and changing its selection leaves the render alone.

You can also launch the window directly without opening the browser or an index.

```powershell
.\build\release\bin\castlemist.exe --model-renderer "C:\Games\Guild Wars 2\Gw2.dat" file:1875296
```

The archive's AMAT shaders supply the visible colors. A CPU tracer follows
up to three diffuse bounces through opaque bind-pose geometry under a studio
sky. It estimates reflected color from the captured frame and uses neutral
gray for hidden surfaces. Transparent effects, particles and shader-driven
deformation can differ from the traced geometry. A model without traceable
geometry stays in Game 1:1. This mode needs the same data pack as Preview.

### Checking model playback

Choose **Game 1:1** to use the archive's AMAT shaders. Select a clip to
play its skeletal, material, UV and particle tracks together. The
[rendering notes](docs/research/bgfx-character.md) describe the offline
lighting, unsupported effects and optional Direct3D frame tests.

Use `gw2bgfx_audit` from the tools ZIP or a bgfx build to check the archive
against its current index and template. Adjust the game path for your installation.

```powershell
.\build\release\bin\gw2bgfx_audit.exe "C:\Games\Guild Wars 2\Gw2.dat" dumps/index/gw2_index.db dumps/packfile/gw2_packfile.json | Out-File -Encoding ascii build/model-audit.csv
```

See the [checked-in audit and follow-up list](docs/research/audit/).
Each row includes the one-based base ID and up to two file IDs in archive
browser order. An empty file ID field means no alias exists for that slot.
Version `-1` means the chunk is absent. The audit checks decoded clips and vector curves, direct
material and bank references, and three forward shader variants per AMAT.
Exit code 1 indicates a failed check and 2 indicates a setup error.
The `unmatched_*` columns flag tracks without a local target in the
default material permutation or emitter list. Those columns and
`mesh_emitters` are review items. A clean scan cannot establish visual parity.

## What it previews

| Textures | PIMG atlases |
| --- | --- |
| ![Wolf texture with transparent edges on a checkerboard](docs/assets/screenshot-texture.png) | ![Streamed world map pages in the PIMG viewer](docs/assets/screenshot-pimg.png) |
| Switch between **Composite**, **RGB** and **Alpha mask** on a texture such as `base:3253`. | Open `file:96178` to zoom and pan across the map. Choose a layer or inspect a single channel. |
| **String tables** | **Content datastores** |
| ![Decoded and locked records in a string table](docs/assets/screenshot-strs.png) | ![A skin record and its icon in the content browser](docs/assets/screenshot-content.png) |
| Try `base:2930`. Plain UTF-16 records appear directly. Packed records stay locked until a matching key is available for the text ID. | Try `base:354147`. Pick a type, an entry and one of its assets to preview the model or icon. |

### World maps

Open **Tools > World maps** on desktop or **World maps** in the web sidebar.
Choose **Tyria** or **The Mists**. Both use the open archive for artwork.
The map switches between four resolutions as you zoom. The region overview
gives way to map names and levels, then markers and close-up sector names.

On desktop, open **Layers...** and choose **Go to area** or an instance
category. On the web, use the grouped area picker. Choose **Map floor**
to switch levels without changing the camera. Try **Auric Basin** for
ground, underground and upper levels. Dungeons, raids and story missions
are listed under Tyria. Look in The Mists for fractals. Map IDs distinguish
instances with the same name. Reselect the continent to leave an instance.
Pan by dragging and zoom with the wheel or a pinch.
Point at a marker or tap it on the web to see its name. A heart shows its
published task area when available. Turn on **All heart areas** to keep
them visible. **Sector borders** and **WvW objectives** are separate
controls. These maps show static geography without character progress or
live WvW ownership.

Direct PIMG previews keep the channel controls. For known Tyria detail
images they clip away obsolete placements using the archive's floor bounds.
The extracted file still contains the original page table.

After a game update adds new mastery insights or map names, refresh the
local data from the project root. The public API needs no account key.
The viewer reads each insight's region and colored icon from `Gw2.dat`.

```powershell
python tools/gw2_api.py --map-overlays
```

Restart the app or server. Both use `dumps/gw2_data/map_overlays.json`
offline. A copy beside the executable takes priority. Configuring CMake
with the generated file in place embeds a fallback copy in the executable.
See [world map research](docs/research/gw2-world-map.md) for coverage and
coordinate details.

### Map previews

![Terrain and props in Fly mode on map base ID 355223](docs/assets/screenshot-map.png)

Maps open in **Fly** when available. Use WASD to move, Q/E to change
altitude, drag to look around and scroll to change speed. Neutral terrain
fills in as the visible PIMG control pages and material textures arrive.
The **Terrain** switch controls ground and water together. **Props** and
**Zones** both start enabled. Zones include trees, rocks and ground cover.
The info panel compares uploaded placements with the map's placement counts.
The Fly counter shows what survives camera and size culling in the current view.
Large maps can take longer to load because the static preview now attempts
every referenced prop and zone model.

| View | What to look for |
| --- | --- |
| **Fly** | Simplified, shaded props and terrain with distance-based detail |
| **Full** | Textured props with an orbit camera |
| **Map shaders** | Game DXBC materials on supported props, with reconstructed terrain and fallback materials |
| **Native map** | Progressive bgfx rendering with shared resources and game shaders for props. The ground is reconstructed. Check the viewport counters for skipped resources. |

The bgfx button reads **Game 1:1** on models and characters. See
[map loading](docs/research/gw2-map-scene.md) and
[terrain layouts](docs/research/gw2-terrain-heightmap.md) for the differences
between the map views.

### Export map topography

Choose **File > Export map topography**. Enter a map's **archive base ID**
(try `355223`) or **file ID** from the open `Gw2.dat`, or browse to a
decompressed `mapc` or `area` file. The exporter reads geometry directly.
Terrain and collision need no 3D preview, textures, index or data pack. Pick a parent folder
and click **Export**. Each run creates a new subfolder.

Start with **Native grid** and **Terrain only** for the original ground
samples. For a bridge, cave or layered city, try **2048 px** and **Up to 3,
highest first**. The exporter includes upward-facing collision triangles.
At each pixel, surface 1 is the highest hit. Surface 2 is the next hit at
least **Min. gap** below it (64 world units by default), and so on up to
eight. Empty layers are omitted. Set **Min. elevation** or **Max. elevation**
to isolate a vertical band before ranking the hits.

For trees and decorative objects, enable **Include prop and foliage meshes**.
This selects at least one surface. The exporter reads model geometry from
the open `Gw2.dat` with the packfile template, without decoding textures.
Try Queensdale (base ID `137059`). To measure bare ground or collision
without canopies, leave the checkbox off. Visual meshes can include both
sides of a roof and the full rectangles of leaves normally cut out by alpha.
Zone objects use their collision transforms when a cell has a unique match.
Others use approximate placement at ground level. The JSON lists model
files without usable meshes in `models.missingFileIds`. These can include
particle effects.

**Surface numbers describe local height order.** A bridge deck can be
surface 1 with the ground on surface 2 underneath, while the same ground
appears on surface 1 beside the bridge. These numbers are independent of
the floors in **World maps**. Roofs, rocks and buried geometry may appear.
Missing collision, terrain cutouts controlled by textures and changing game
states limit how closely the results match walkable areas.

| Output | Contents |
| --- | --- |
| `height` | 16-bit grayscale PNG. Zero means missing. Values 1–65535 share an elevation scale across the export. |
| `topo` | Color relief with hillshade and contours |
| `contours` | Contour lines with a darker line every fifth interval |
| `hillshade` | Shading with light from the upper left |
| `slope` | Black for flat ground through white for a 90° slope |
| `raw` | Row-major little-endian float32 elevations in a headerless `.f32` file. NaN means missing. |

For a headless export, use the CLI from the ZIP or a source build.

```powershell
build\release\bin\gw2dat_cli.exe topo --dat "D:\Guild Wars 2\Gw2.dat" --base-id 355223 `
    --out .\map-355223 --resolution 2048 --layers 3 --gap 64 --types all
build\release\bin\gw2dat_cli.exe topo --dat "D:\Guild Wars 2\Gw2.dat" --base-id 137059 `
    --out .\queensdale --resolution 2048 --models --types topo,height,raw
```

Use a new output directory. Substitute `--file-id N` or `--index N` for
`--base-id N`, or use `--data map.bin` in place of the archive and ID.
With `--models`, always supply `--dat` for model lookup, even with `--data`.
The CLI finds the data pack automatically or accepts `--template path.json`.
Mesh export defaults to one surface. Set `--layers` to keep more.
The defaults are `--resolution native --layers 0 --types height,topo,raw`.
Choose any long edge from 2 to 8192 pixels. The short edge follows the
world rectangle. Larger sizes interpolate the terrain and sample collision
more densely. The export limit is 134,217,728 pixels across requested
layers. Use `--min` and `--max` for the inclusive elevation window and
`--interval` for contour spacing in world units (0 selects automatically).

Each folder includes `topography.json` with filenames, dimensions, valid
sample counts, scale and placement statistics. Columns follow +X and rows
follow +Y from the first corner of the world rectangle. Both end samples
are included. Elevation is **−Z** in game world units. For the height PNG,
decode any nonzero value `v` as
`minElevation + (v - 1) * (maxElevation - minElevation) / 65534`.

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
| Container `ABIX` | Audio bank file IDs grouped by language. Some small indexes contain only empty slots. |
| Container `AMAT` | Material texture slots, render states, shader variants and Direct3D program sizes. |
| Container `AMSP` | Sample IDs and shared sound scripts. Select a sample to load its clips from the open archive, then press **Play**. |
| Containers `anic`, `emoc` | Animation variants, steps, triggers, state machine bindings, fallbacks and emote timing. |
| Container `CINP` or chunk `CSCN` | Sequence durations, groups, key counts and referenced files. Switch between **Movie** and **Timeline** when a linked Bink movie is playable. In-engine scenes have a timeline only. |
| Container `AFNT` and type `glyphs` | Select **Font preview** to [render sample text](docs/research/gw2-afnt.md) with archive glyphs. Open a glyph file to see its atlas. |
| Types `ttf`, `woff`, `eot`, `swf` | TrueType and WOFF table names and sizes, Embedded OpenType names, or Flash version, compression and declared size. |
| Types `pak`, `icu`, `v8` | Chromium resource IDs, sizes and aliases, ICU package names and sizes, or V8 snapshot headers. PAK resources stay compressed. |

Use **Find in preview** and press Enter to jump to the next match. Select
a numeric file ID in a report and click **Open file ID** to follow it in the
archive. Try `base:121696` for an audio bank index or `base:482659` for a scene.

For a font example, open `base:18453` and choose **Font preview**.
Switch between **Glyph atlas** and **Render text** to compare the bitmap
glyphs with a line of sample text.

| Glyph atlas | Rendered text |
| --- | --- |
| ![Basic Latin glyphs on an AFNT atlas page](docs/assets/screenshot-glyphs.png) | ![Sample lines rendered with the same archive font](docs/assets/screenshot-font.png) |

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
the detected type and decoded size recorded by `gw2index`. The archive's
`extraBytes` field gives the auxiliary header length. The header determines
the codec. See the [decoder controls and checks](docs/testing.md#selectable-dat-decoders).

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

With Python 3.10 or later, run the first command to import an existing
dump or the second to download and import fresh data under `dumps/gw2_data`.
From the tools ZIP, append `--indexer .\gw2index.exe` to either command.
Use `--index` if your index is outside `dumps/index/gw2_index.db`.

```powershell
python tools/gw2_api.py --dump ..\gw2-api-dump
python tools/gw2_api.py --refresh
```

Filter by **cntc** to browse individual records and select their assets.
The browser shows [mapped icons, models and name text IDs](docs/research/asset-names.md#direct-cntc-fields).
It previews the primary model first and keeps other assets selectable.
Rebuild `gw2_names.db` to include names for records without assets.

**STAR** shows a sky chart with the zenith
at the centre. Scroll over a star to zoom in around the pointer. Stars are
drawn at screen resolution from their original positions, with sizes based
on their atlas coordinates. The info panel lists the atlas file ID and star count.

Format references from [spjinx/castlemist](https://github.com/spjinx/castlemist/tree/da867242f35c70522271b5973bb9dc6be37de4f6)
include `parseStars`, `content_kind` and the PackContent root file ID.

## Compare game updates

Before patching, close the game and launcher and open the current archive
and index. Choose **Tools > Game Update Tracker**, leave **Baseline file**
empty, select **Capture / Compare** and save a `.cmupd` snapshot.
After patching, refresh the index, select that snapshot as the baseline
and capture again. Filter added, modified or removed objects, open a
referenced file or copy an item, skin or outfit chat link. The
[comparison guide](docs/game-update-tracker.md) explains what a change means
and which references are included.

## Look up NPCs, text and voices

Open **Tools > NPC Browser** and select **Scan current DAT**. Try
**Mordrem Husk** in the English text slot. Select a species to see its
assets or enable cinematic GUID matches when scanning to list related scenes.
A matching scene can contain lines from several speakers.

![Mordrem species search with references for the selected NPC](docs/assets/screenshot-npc.png)

Switch to **Text / Voice** to search by text ID, NPC text link or readable
text. For a result with a voice ID, choose a bank slot, click **Find voice**
and then **Play clip**. Bank and text slots can differ. See the
[NPC guide](docs/research/gw2-npc-browser.md) for language and coverage limits.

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

![Global manifest filtered to asset 81639 with portal map and start records](docs/assets/screenshot-manifest.png)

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

In **Preview**, choose an animation marked **[S]** and press **Play**.
**Anim sound** starts enabled for models with timed cues. Try **file ID
24071** and `ugaclaw` for a swing, a vocalization and four footfalls.
Each cue plays once at its marker and cycles through available variations
on subsequent triggers. Pause, change clips or switch off **Anim sound**
to stop those sounds. Speed changes when markers fire, preserving sample pitch.

Use **Loop off** to select a file ID for continuous playback, such as
**24042** on that same model. Choose **Loop off** again to stop it.
This loop continues while the animation is paused. **Volume** controls
both types of sound. **Effects** controls visuals independently.

The viewer matches animation tokens to markers in the model's sound
script and its shared scripts. A skin can supply a separate script.
For example, open skin **10702** in the content browser and select
`DrawingA` or `StowingA`. Opening the weapon model on its own also works
when its skin can be identified from the cached content map.
**No sound script** means there is no linked script. **No resolved cues**
means the linked script yielded no available samples.

Some rigs provide foot contacts without a sound script. The preview uses
grass footsteps for those markers. Terrain, creature size and weapon choices
are approximations. Unrecognized handlers and clips with no matching markers
stay silent. See [sound cue resolution](docs/research/filetypes.md#audio).

On a rigged model choose **Emotes** to play a matching clip. For a created
character, use **Editor tools > Emotes**. The menu matches the archive's
`emoc` table with decoded clips on that rig. It prefers a loop when
available. Use the full clip list to inspect other phases individually.
**Play** pauses or resumes playback. Choose **Bind pose** to return to rest.
A prop, weapon or armor piece may have no emotes of its own. Equip it on a
playable character to see it move with the character.

## Explore with a character

Use the three **Randomize** buttons in Hero or the **Randomize...** menu
in Editor tools to change one part of the preview at a time.

- **Equipment** changes fitted armor or the active outfit, plus helmet
  and back item where available.
- **Weapons** picks a main hand and a compatible offhand or a two-handed
  weapon. Import the API equipment catalog for the full selection. Without
  weapon types the preview uses a small set of swords and shields.
- **Character** changes face, hair, ears or horns, facial features and
  skin tone while keeping race, gender and gear.

Open **Tools > Character Creation**, customize the character or load an
equipped character, then choose **Explore** in the Hero window. Click the
scene for keyboard control. **Done** returns to the same equipment and pose.

| Control | Action |
| --- | --- |
| WASD or arrows | Move and strafe. Combine directions for diagonal movement |
| Q, E | Turn left or right. Strafe while steering with the right button |
| Shift, C | Hold Shift to walk or C to run at combat pace. Full forward speed selects sprint automatically |
| R or Num Lock | Toggle auto-run. W or S cancels it |
| Left drag, right drag | Look around independently, steer the character |
| Both mouse buttons, wheel | Move forward while steering, zoom |
| V or double-tap a direction | Dodge on foot. V with no direction rolls backward |
| Space | Jump, rise in water or use the mount controls below |
| G or a second Space press | Open or fold the glider in midair on foot. W accelerates, S brakes and V boosts |
| Ctrl or X | Dive in deep water, descend in flight or drift on the beetle |
| 1, 2, 3, 4 | Sit, laugh, wave, dance |
| 5, 6, 7 | Strike, spin or kick on land or in water. Mounted actions depend on the family |
| Search emotes or skills, Play, Stop | Search for a decoded action. Try `skill`, `cast`, `swing` or `water`. Skills play once. Press 8 to replay the selected skill |
| Sound | Toggle action sounds from the open archive. The model preview volume sets their level |
| Reset position | Return to the start facing the lake |

Try W+D, then release W to continue strafing right. **Clip** shows both
animations during a diagonal blend. **Endurance** shows how many dodges
are ready. Each dodge costs 50 points.

Explore reads mounts, minis and novelties from the open archive. Each list
has its own search box. Try `springer`, `orange tabby` or `instrument`.
Enter `#12` for an exact collectible ID within a category, or search by
model file ID. The [unlisted records](docs/research/explorer/README.md)
include IDs missing from the public API snapshot. Multiple preview models
for one collectible appear as separate choices. **No model** means the
archive links did not yield a standalone preview.

To try a custom **model file ID**, type it directly into the drop-down.
Remove the current model to change it. **Model only** shows the selected
mount or chair beside the player. Instruments, held items, toys and tonics
use this shared preview position automatically.
Try Raptor `1749836`, Springer `1750673`, rabbit `26096` or seat `70005`.
Walking ends a seated pose. Laugh and wave also have chair animations.

### Mount controls

The default skin linked by each collectible identifies its mount family.
Pasting a custom model ID also works when the animation bank has recognizable
family clips. Try standing still and pressing Q or E to see a turn, then
hold W and switch between Shift, C and full speed. **Mount** reports the
actual model clip. A skin without a particular gait uses an available one.

| Family | Example file | Movement and actions |
| --- | --- | --- |
| Raptor | 1749836 | V leaps in the travel direction |
| Springer | 1750673 | Hold Space or V to charge, then release for a high jump |
| Skimmer | 1750290 | Space hovers on land or rises in water. Ctrl dives. V rolls. 6 shoots and 7 twists |
| Jackal | 1768278 | V blinks in the travel direction, including in midair |
| Griffon | 1818803 | Space takes off or flaps. Ctrl dives to gain speed. Hold Space to trade speed for height |
| Roller Beetle | 1996517 | V boosts, Ctrl drifts, Shift brakes. 6 and 7 play tricks |
| Warclaw | 2109104 | Space or V chains leaps. 6 digs and 7 pulls |
| Skyscale | 2135476 | Space climbs, release to hover, Ctrl descends. V rolls. 6 breathes fire |
| Siege Turtle | 2563852 | Hold Space for jets or to rise from the lake bed. 5 slams. 6 and 7 fire the cannons |

**5** previews the engage action and dismounts at the end, except on the
turtle. Only the Skimmer and Siege Turtle stay mounted in deep water.
To dive, face the lake after **Reset position**, move forward until the
ground falls away, release W, then hold Ctrl or X. **Depth** reports the
distance below the surface. Space brings you back up. You can also mount
either aquatic family while swimming, or switch to a flyer in midair.

These are offline previews. The glider sail and skill effects are generated
by Explore. Skill clips come from the current rig and can include individual
phases of a longer animation. The viewer does not simulate damage, targets,
account masteries, passengers or map-specific interactions. Hair, capes
and standalone mount cloth use the model's pinned vertices and constraints
while exploring. Coarse cages that share another visible mesh still need
a separate binding to drive that mesh.

Explore switches the character to **Game 1:1** and draws the generated
ground with the archive's terrain material. The panel reports fallback
terrain if the required shaders or textures are missing. Sky, water, trees,
lighting and terrain controls are preview settings. **Done** restores the
previous rendering mode. Ground speeds follow
the [GW2 movement table](https://wiki.guildwars2.com/wiki/Movement_Speed).
Acceleration, jump physics, camera, water depth and mini size are preview
settings. Mounts need riding clips and a seat socket. Chair novelties
need a seat socket. The viewer does not run novelty scripts. See the
[movement and animation notes](docs/research/character-movement.md).

## Load an equipped GW2 character

1. Open your archive and index. If necessary, use **File > Build Index DB
   from .dat**. Import the public data under [Find models by name](#find-models-by-name).
   Include items, skins and colors. The public dump contains no player characters.
2. Use a [GW2 API key](https://account.arena.net/applications) with **account**,
   **characters** and **inventories** permissions. Run these commands from the
   repository root or the extracted tools ZIP. Enter the key at the hidden
   prompt or set
   `GW2_API_KEY` in your local environment. The helper also accepts `--api-key`,
   which can leave the key in shell history. Keep the key and character file private.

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
The editor uses the **Game 1:1** bgfx surface and the archive's AMAT
shaders. Release binaries include bgfx. Source builds need the
[renderer dependencies](external/README.md#optional-bgfx-renderer).
Both need a local archive and the packfile template.

![Hero Equipment with the wardrobe and default chain armor](docs/assets/screenshot-character.png)

For facial adjustments, choose **Editor tools > Face morph...**. Select a
shape and drag **Weight**. The list shows the mesh targets and bone regions
available for the current face. **Close-up** temporarily hides the helmet.
**Zero** clears one adjustment and **Reset all** clears them together.
**Done** keeps the edits in the current preview. Changing faces or rebuilding
the character clears them. These are individual archive weights. The editor
does not import or save the game's encoded appearance sliders.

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

The editor opens the [Hero Equipment panel](docs/research/gw2-hero-panel-rendering.md)
by default. **Editor tools** opens the original controls.

See [Character rendering](docs/research/bgfx-character.md) for the rig and
texture lookup, frame tests and differences from in-game equipment preview.

## Display settings and startup

**View > Theme** switches between dark (the default), light and a custom
accent. A custom accent selects a light or dark palette based on its brightness.
Use **View > Interface** to change the browser font, style and size (8–16 pt).

**View > Text preview** controls the read-only text pane for files and reports.
Choose a font, style and size (6–72 pt), wrap long lines, change alignment,
set tab width to 2, 4 or 8 characters and choose light, dark or interface
colors. Center and right alignment enable wrapping. Turning wrapping off
restores left alignment and horizontal scrolling. Interface and text settings
are saved separately for your Windows account. Each has its own reset command.

The preview toolbar offers **Wrap**, **A−**, **A+** and a **Text** menu.
With the text pane focused, use **Ctrl+F** to find text, **Enter** to find
the next match and **Ctrl+A** to select all. **Ctrl++** and **Ctrl+-** change
the font size, **Ctrl+0** restores 10 pt, and **Ctrl+mouse wheel** zooms
over the text pane.

The default index and its archive load in the background. The asset list
becomes usable while names and filters finish loading. To launch without
opening either file, clear **View > Interface > Open default index at startup**.
Image and 3D renderers initialize when first needed.

## Running it

```cmd
castlemist.exe
```

Or open an archive, and optionally an entry, straight away:

```cmd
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
| `tests/`    | unit and integration tests grouped by layer, run with `ctest`                     |
| `tools/`    | standalone dump / convert / probe utilities (indexer, dat CLI, shader and strs extractors, in-process hooks) |
| `mcp/`      | Model Context Protocol servers exposing the dat, the index and RenderDoc captures to an agent |
| `docs/`     | architecture, build and testing guides plus the reverse-engineering notes |
| `dumps/`    | where the tools write their output -- untracked, generate your own    |
| `external/` | third-party checkouts and [setup instructions](external/README.md)          |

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

Tested with MinGW-w64 (GCC 14), CMake 3.21+, Ninja and the libraries listed in
[`external/README.md`](external/README.md).

```powershell
cmake --preset debug
cmake --build --preset debug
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
