# Architecture

castlemist is a stack of small libraries, one per layer. Dependencies point
downward only, and CMake enforces it: a layer can only include what its
`target_link_libraries` gives it.

```
app       WinMain                                              (executable)
 +-- ui         window procs, layout, widgets, content browser, dialogs
      +-- render     Direct3D 11: image, model, map scene, gizmo, particles
      |    +-- sim        the GW2 cloth solver and its mesh bridge
      +-- extract    MFT entry -> previewable payload (the format dispatcher)
      |    +-- media      audio (dr_mp3 / stb_vorbis) and Bink video
      |    +-- format     single-format decoders
      +-- db         SQLite index, imports and archive comparisons
           +-- core       byte readers, packfile traversal, text, env hooks
                +-- native  dat/MFT, method-0 codec, ATEX, MODL, granny
```

Each layer is one DLL in the development presets and one archive in the release
presets; `CASTLEMIST_SHARED_LAYERS` picks. Nothing in the code depends on which,
because symbols are exported wholesale rather than annotated.

`sim` is the one edge that does not read like the picture: it sits beside
`render` but depends on `extract`, because the solver is fed a `ModelMeshCPU`
straight out of model extraction.

## The rule that shapes everything

**Extraction runs on a worker thread; rendering runs on the UI thread.**

That is why `extract` produces plain `std::vector` payloads — `ModelPreview`,
`AudioClipCPU`, `MapScene` — and never a Direct3D object. The renderer uploads
them later. It is also why `extract_entry` has two overloads: one that borrows
an open `Gw2Dat`, and one that takes a path and opens its own handle, touching
no shared mutable state.

Concretely: nothing below `ui` may include a ui header, and nothing below
`render` may mention Direct3D.

## The layers

### native

The file-format primitives recovered from the client: the dat/MFT index, the
method-0 Huffman+LZ77 codec and its encoder, the ATEX container family, MODL
geometry and materials, granny skeletons and animation, and the packfile
struct-template parser. `tools/gw2index`, `tools/gw2dat_cli` and both prototype
viewers link this same layer, so there is exactly one implementation of each
format in the repository.

### core

Shared byte readers, content records, bitmap glyphs, NPC data and packfile helpers.

- `castlemist::core::Bytes` — bounds-checked little-endian reads that saturate to zero
  instead of faulting. GW2 blobs are truncated, mis-flagged and full of
  self-relative pointers that land outside their chunk often enough that a
  reader which *cannot* fault is worth more than one that reports errors nobody
  checks.
- `castlemist::core::PackfileReader` — `PF` header, chunk walk, `array_ptr`, UTF-16
  strings, filename references. The pointer width is not a property of a struct:
  the same `ModelFileData` is 4-byte-pointered in an old MODL and 8-byte in a
  new one, and reading a 64-bit blob as 32-bit yields *zero-length arrays rather
  than an error*. That bug produced 0.0-second animation clips for months.
- `castlemist::core::to_ansi`, `bytes_to_wide`, `looks_like_text`, `format_mmss`, ...
- `castlemist::core::env` — typed `GW2_*` debug hooks. See [testing](testing.md#headless-hooks).

### db

`index_builder.cpp` builds the SQLite index and `index_db.cpp` reads it.
`api_import.cpp` and `manifest_import.cpp` add public labels and asset groups.
`npc_browser.cpp` and `update_tracker.cpp` check the archive against the
index before scanning records on a worker. See [indexing](research/gw2index-tool.md)
and [snapshot comparison](game-update-tracker.md).

### format

One decoder per file format, each independent of the others:
`castlemist::dds`, `castlemist::img` (JPEG via libjpeg-turbo, WebP via libwebp,
PNG via WIC, stb as the last resort), `castlemist::strs`, `castlemist::skeys`
(the RC4 string decryptor), `castlemist::chat` (`[&...]` links),
`castlemist::cmap`, `castlemist::tpl` (the struct template registry).

### extract

The dispatcher plus one file per format family, sharing `src/extract/internal.h`:

| File | Handles |
|------|---------|
| `entry_extractor.cpp` | the dispatcher — sniff, then route |
| `image_preview.cpp` | signature sniffing, DDS and ATEX previews |
| `texture_source.cpp` | reading model textures, full/reduced pair resolution |
| `game_shader.cpp` | the game's own bgfx (DXBC) material shaders |
| `model_preview.cpp` | MODL → `ModelPreview` |
| `map_scene.cpp` | mapc/area → props, terrain, collision, zones |
| `homestead_preview.cpp` | XML and scene placements, validated against map and model references |
| `terrain.cpp` | chunked heightfields, surface controls and material bindings |
| `pimg_atlas.cpp`, `pimg_page.cpp` | atlas metadata, page selection, mip decoding and bitmap fallback |
| `asset_layout.cpp`, `asset_pack.cpp` | versioned packfile layouts and previews |
| `audio_bank.cpp` | AMSP sound scripts → playable clips |
| `content_store.cpp` | the cntc `PackContent` datastore |
| `pf_summary.cpp` | eula, ABIX, text-pack manifests |
| `cinematic.cpp` | CINP/CSCN subtitles and referenced movies |

The dispatcher uses indexed metadata when available. Byte signatures,
packfile structure and text heuristics cover loose files and unindexed entries.

### render

`castlemist::render`, split by pass. The shared Direct3D state lives in
`src/render/detail/state.h` as C++17 `inline` variables — one definition across
the layer, declared next to the comments that explain it.

| File | Handles |
|------|---------|
| `device.cpp` | device, swap chain, targets, pipeline objects |
| `game_material.cpp` | building D3D objects from the game's DXBC blobs |
| `geometry.cpp` | uploading a model or a scene; LOD and texture-size selectors |
| `skeleton.cpp` | bind pose, animation, bone palette, CPU skinning |
| `lighting.cpp` | the deferred light pre-pass and tone mapping |
| `particles.cpp` | the baked emitter system |
| `cloth_bridge.cpp` | driving the cloth solver from the displayed mesh |
| `gizmo.cpp` | the Blender-style transform gizmo and grid |
| `scene.cpp` | map drawing, picking, the inset preview |
| `terrain.cpp`, `map_fly.cpp` | streamed surfaces, terrain detail and instanced props |
| `gw2bgfx_view.cpp` | Game 1:1, character assembly and progressive Native map rendering |
| `model_renderer.cpp` | the single-model entry point and the orbit camera |

`detail/math.h` is row-major with a **row-vector** convention (`v * M`), matching
`tools/viewer/gw2viewer.cpp` exactly so that castlemist's own shaders and the game's DXBC
shaders see byte-identical matrices. Translation lives in the matrix's last row.

The optional bgfx surface uses its own device. `detail/native_map_plan.h`
groups placements by file ID and prioritizes enabled layers as the camera
moves. [Map scenes](research/gw2-map-scene.md) describes how this differs
from the static Direct3D preview.

### ui

`castlemist::ui` shares `src/ui/detail/app_state.h`. The main window routes
previews and file actions. Separate dialogs handle characters, NPCs, AFNT
and update snapshots. `manifest_browser.cpp` connects group records and
texture streams to the active archive.

`AppState` is one struct because the window has one selected entry. The header
also holds the control-id table, which a unit test checks for collisions —
duplicate ids do not fail to compile, they just make one control quietly stop
responding.

## Where the GW2 knowledge lives

Format facts belong in the comment next to the code that depends on them, not
in this file. The ones most likely to bite:

- **fileId is not baseId.** A file reference is a `{u16 lo, u16 hi}` pair folded
  back as `0xFF00 * hi + lo - 0xFF00FF`, with both halves `>= 0x100`. A raw
  dword read of the same bytes gives a plausible but wrong id.
- **Asset IDs** identify logical manifest records. Resolve them through
  [manifest mappings](research/gw2-manifest-coverage.md) before looking up an archive row.
- A map prop's yaw is a rotation about Z. In map coordinates negative Z
  points toward the sky.
- **Textures ship in full/reduced pairs** at consecutive MFT indices, and a
  material may reference *either*. Following the reference literally renders
  armour at half resolution.
- **Game material vertex shaders take already-skinned vertices.** They have no
  blend inputs and no bone-matrix uniform, because the engine skins in a prior
  pass — so the renderer CPU-skins into a dynamic buffer for that path.
