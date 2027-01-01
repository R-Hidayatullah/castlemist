# Research notes

These notes record file layouts, experiments, measurements and open
questions. For current commands, start with the [user guide](../../README.md),
[build instructions](../building.md) or [tools](../../tools/README.md).

Treat addresses and counts as observations from the stated build. Most
addresses refer to `Gw2-64.exe` with image base `0x140000000`. Earlier
notes use paths from before the repository was reorganized. The
[architecture guide](../architecture.md) maps the current implementation.

## The archive

| note | what it settles |
| ---- | --------------- |
| [filetypes.md](filetypes.md) | the file types in the dat and which ones castlemist handles |
| [gw2-asset-manifests.md](gw2-asset-manifests.md) | ARMF groups, MFST records, texture streams and prlt portal manifests |
| [gw2-manifest-coverage.md](gw2-manifest-coverage.md) | Logical IDs, archive aliases and why 109,278 language records were unavailable in build 211934 |
| [gw2-archive-packfile-runtime.md](gw2-archive-packfile-runtime.md) | Historical field names, wire layout, stream chains and CLI examples |
| [gw2-fixed-container-audit.md](gw2-fixed-container-audit.md) | December checks of Archive3 directory entries and packfile headers |
| [gw2-archive-extra-codec.md](gw2-archive-extra-codec.md) | Auxiliary records, stored payloads, Method 0 and validation |
| [gw2-method0-degenerate-huff.md](gw2-method0-degenerate-huff.md) | an all-zero code-length table decodes to one symbol in **zero bits** -- this fixed 462 entries that had failed to decompress |
| [gw2index-tool.md](gw2index-tool.md) | Index generation, decoder changes and SQLite fields |
| [gw2mcp-server.md](gw2mcp-server.md) | the CLI/MCP split over the dat tooling |
| [curated-test-ids.txt](curated-test-ids.txt) | known-good baseIds per format, the fixtures the `dat` test suite asserts against |
| [gw2-ida-naming-coverage.md](gw2-ida-naming-coverage.md) | how far the IDB naming pass got, what was deliberately left, and the prioritised worklist. Read before starting more RE |
| [gw2-cmp-img-symbol-map.md](gw2-cmp-img-symbol-map.md) | named IDA symbols for the Compress and image-decode clusters, recovered from the binary's embedded Perforce source paths. **The addresses in the older notes are from a previous build and no longer resolve** |
| [gw2-decode-walkthrough.md](gw2-decode-walkthrough.md) | plain-English tour of both stages, dat entry to pixels. Start here if you are not a reverse engineer |
| [gw2-chatlink-token-hash-map.md](gw2-chatlink-token-hash-map.md) | named symbols for chat links (the full 17-entry decoder table), Base64, CRC-32/32C and Murmur2A. **Token has two schemes, not one** — 32-bit base-23 and a 64-bit 5-bit-per-char packing |
| [gw2-strs-crypt-symbol-map.md](gw2-strs-crypt-symbol-map.md) | named symbols for the strs text pipeline: RC4, the 8→20 key expansion, the bit-unpack decoder, the runtime key map. RC4 is symmetric, so there is no separate encrypt function — and both retail hook signatures still match |

## Textures and images

| note | what it settles |
| ---- | --------------- |
| [gw2-atex-atep-decode.md](gw2-atex-atep-decode.md) | the ATEX family. The container magic flag turns out to be write-only, so ATEP decodes identically to ATEX |
| [atex-debug-notes.md](atex-debug-notes.md) | Early sample tests and the rejected run-table change |
| [atex-bc7-fix-spec.md](atex-bc7-fix-spec.md) | Rejected BC7 exclusion proposal and corrected decoding rules |
| [gw2_atex_fix.md](gw2_atex_fix.md) | Verified fill passes, BC7 behavior and the 0x200 dictionary codec |
| [gw2-afnt.md](gw2-afnt.md) | Bitmap font ranges, glyph decoding and sample text |

## Models, animation and physics

| note | what it settles |
| ---- | --------------- |
| [gw2-render-asset-pipeline.md](gw2-render-asset-pipeline.md) | how shaders, models and animation load. **58 shader packages are baked into the exe; shaderId 58 loads an AMAT from the dat** — both paths traced to the branch. Also the definitive GrFvf → bgfx::VertexLayout builder, and the 28-entry granny-attribute → fvf table |
| [gw2-texture-upload.md](gw2-texture-upload.md) | decoded pixels → GPU texture, the half [gw2-cmp-img-symbol-map](gw2-cmp-img-symbol-map.md) stops short of. **DdiTexture carries two format fields four bytes apart** — GR_FORMAT at +0x0C, bgfx::TextureFormat at +0x10 — and confusing them breaks every pitch calculation. Also: **atex mip chains stop at 4x4**, so a mipped bgfx texture samples two levels the file never shipped |
| [vertex-fvf.md](vertex-fvf.md) | GrFvf, the flexible vertex format, and how a vertex declaration is read |
| [gw2-skeleton.md](gw2-skeleton.md) | bind pose from SKEL (inverse of the inverse-world), embedded animation, GPU skinning |
| [gw2-animation-banks.md](gw2-animation-banks.md) | Imported animation clips, the bank chain and rigid attachments. A model can also have embedded motion. |
| [gw2-granny-64bit.md](gw2-granny-64bit.md) | granny blobs are 32- **or** 64-bit. Read a 64-bit one as 32-bit and you get zero-length arrays, not an error -- animations silently came out 0.0 s long |
| [gw2-cloth-system.md](gw2-cloth-system.md) | the Verlet/PBD cloth solver, reconstructed |
| [gw2-particle-system.md](gw2-particle-system.md) | baked emitters in MODL cloudData/lightData |
| [bgfx-character.md](bgfx-character.md) | Character assembly, wardrobe, skin infusions and frame tests |
| [character-movement.md](character-movement.md) | Client movement states, decoded swim and riding clips, and the offline Explore scene |
| [gw2-face-morphs.md](gw2-face-morphs.md) | Face selection, slider bytes and ranges for all ten playable rigs, mesh deltas and bone adjustments |
| [aurenes-fang-skin-dependencies.md](aurenes-fang-skin-dependencies.md) | Asset references for Aurene’s Fang |
| [aurenes-fang-rendering.md](aurenes-fang-rendering.md) | Comparison checklist for the weapon preview |

See the [model playback audit](audit/README.md) for the archive snapshot,
the CSV column definitions and outstanding visual checks.

## Maps

| note | what it settles |
| ---- | --------------- |
| [gw2-map-scene.md](gw2-map-scene.md) | Prop placement, camera controls and progressive Native map rendering |
| [gw2-world-map.md](gw2-world-map.md) | 2D world map tiles, labels, waypoints and heart coverage |
| [gw2-terrain-heightmap.md](gw2-terrain-heightmap.md) | 32- and 64-tile source blocks, PIMG blending, streaming and terrain detail levels |
| [gw2-map-lighting.md](gw2-map-lighting.md) | the per-map env sun and fill rig, and the tone mapping that stopped props blowing out to white |
| [homestead-layout.md](homestead-layout.md) | XML format, placement data, model resolution and preview limits |

## Shaders and the frame

| note | what it settles |
| ---- | --------------- |
| [gw2-bgfx-vendored-version.md](gw2-bgfx-vendored-version.md) | Client version banner and the layout fingerprints used to check compatibility |
| [gw2-bgfx-reference-checkout.md](gw2-bgfx-reference-checkout.md) | Reference checkout and dependency revisions |
| [gw2-shaders-dxbc.md](gw2-shaders-dxbc.md) | the game's DXBC shaders live in AMAT entries and load in D3D11 |
| [gw2-exe-shaders.md](gw2-exe-shaders.md) | ~2275 more bgfx blobs are embedded in the exe; how they are ordered |
| [gw2-amat-shader-roles.md](gw2-amat-shader-roles.md) | an AMAT holds *every* frame-pass shader. Picking the normal pre-pass is what renders models flat green, and `shaderPassFlags` cannot tell you which is which |
| [gw2-amat-effect-selection.md](gw2-amat-effect-selection.md) | technique = quality level, effect keyed by token64, and blend state comes only from `effect.renderState` |
| [gw2-amat-draw-state.md](gw2-amat-draw-state.md) | Render state composition and corrections to earlier pass selection notes |
| [gw2-preview-render.md](gw2-preview-render.md) | How the game renders previews |
| [gw2-frame-pass-order.md](gw2-frame-pass-order.md) | each model is drawn **twice**, linked by a screen-space light buffer. Opaque materials are alpha-cutout at 0.25 and the output alpha is a stencil id |
| [gw2-engine-uniform-values.md](gw2-engine-uniform-values.md) | measured values of the engine-global uniforms. Component order matters; wrong order renders dark and flat |
| [gw2-uniform-hash.md](gw2-uniform-hash.md) | the uniform-name hash is Murmur2A seed 0. The AMAT constant token is *not* that hash -- still open |
| [transparency-bug.md](transparency-bug.md) | two distinct causes of the same see-through look |
| [renderdoc-python-access.md](renderdoc-python-access.md) | why replay scripting has to go through `qrenderdoc.exe --python` |

## Text, audio and video

| note | what it settles |
| ---- | --------------- |
| [gw2-strs-decrypt.md](gw2-strs-decrypt.md) | Packed string records and the limits of archive-only text lookup |
| [gw2-text-pack.md](gw2-text-pack.md) | how cntc content names and voice lines resolve through txtm/txtv/txtV |
| [asset-names.md](asset-names.md) | Offline asset lookup, verified cntc name fields and model hints |
| [gw2-npc-browser.md](gw2-npc-browser.md) | Species, localized names, cinematic matches and voice clips |
| [gw2-chat-links.md](gw2-chat-links.md) | Classic `[&...]` links and message-pack templates |
| [gw2-bink-video.md](gw2-bink-video.md) | KB2i/KB2j playback through the game's own DLL, and why seeks are expensive |
| [gw2-scene-video-subtitles.md](gw2-scene-video-subtitles.md) | **subtitles are called "chatter lines"** — searching for `subtitle` or `caption` finds nothing. 201 line types, each with a near/far duration picked by whether you are targeting the speaker. Also: Bink movies stream through the asset system, not off disk |

## The client itself

Not used by castlemist. Kept because the questions recur and the answers cost
real time to establish.

| note | what it settles |
| ---- | --------------- |
| [gw2-login-flow.md](gw2-login-flow.md) | the three-gate STS / Portal / AuthSrv login and where credentials are actually validated |
| [gw2-map-loader-gates.md](gw2-map-loader-gates.md) | the 13-state map loader, and which two states are genuinely server-gated |
| [gw2-net-crypto.md](gw2-net-crypto.md) | per-connection RC4 over MsgConn, keyed through the TLS/RSA handshake |
| [gw2-param-system.md](gw2-param-system.md) | the 194-entry command-line table. `-map` exists but is never read |

## About this program

| note | what it settles |
| ---- | --------------- |
| [castlemist-app.md](castlemist-app.md) | Historical playback experiments and rendering fixes |
| [castlemist-dependency-version-baseline.md](castlemist-dependency-version-baseline.md) | Library revisions and compatibility checks |
| [gw2-hero-equipment-ui.md](gw2-hero-equipment-ui.md) | Equipment slots and archive artwork |
| [gw2-hero-panel-rendering.md](gw2-hero-panel-rendering.md) | Hero panel compositor, controls and provisional artwork |
