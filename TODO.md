# TODO

## Goal

Browse, decode and preview what is inside `Gw2.dat` without launching the game,
and document how each format works so others can learn from it and correct it.

Items are not promises and have no deadline. Help is welcome in
[Discussions](https://github.com/R-Hidayatullah/castlemist/discussions)
(English or Bahasa Indonesia).

## Shipped in v0.6.0

- [x] Browse [MFST groups](README.md#browse-asset-manifests), distinguish asset,
      file and base IDs, follow texture streams and report language coverage.
- [x] Compare [archive snapshots](docs/game-update-tracker.md) and copy basic
      item, skin and outfit links.
- [x] Resolve localized species names and look up a text ID through the text
      manifest in [NPC Browser](docs/research/gw2-npc-browser.md). Find and play
      supported inline voice clips.
- [x] Import [equipped characters](README.md#load-an-equipped-gw2-character),
      browse Hero Equipment, play emotes and preview one supported skin infusion.
- [x] Preview [Homestead XML](docs/research/homestead-layout.md) and isolate
      the imported decorations from base map props.
- [x] Stream PIMG pages, default to RGB for zero-alpha data such as base ID
      284127, blend terrain materials and batch visible terrain by detail level.
- [x] Stream props beyond the static preview's 600-model cap in **Native map**.
- [x] Read Archive3 stream chains and auxiliary headers, verify directory CRCs
      and expose [decoder controls](docs/testing.md#selectable-dat-decoders).
- [x] Update the [file type](docs/research/filetypes.md) and
      [external skeleton](docs/research/gw2-skeleton.md) notes.

## Open question: where do the `strs` passwords come from?

Packed `strs` records are RC4-encrypted with an 8-byte key per `textId`.

**Known so far** ([notes](docs/research/gw2-strs-decrypt.md))

- Keys can be captured from a running client, and castlemist can load them.
- The client appears to only receive or read keys. No generator was found.
- 773 captured keys showed no link to `textId` or to the common hashes tried.
- No `txtp` (password) chunk was found in `Gw2.dat`.

**Not known**

- [ ] How the keys are created (random, or derived with a secret on ArenaNet's side?)
- [ ] Which sources deliver which keys (server message, parent string, other)
- [ ] Whether any keys can be recovered from the `.dat` alone
- [ ] Whether captured keys stay the same across game patches (the notes say yes; recheck)

## Known bugs and reproduction gaps

For a failing entry, record the game build, base ID, file ID if available,
preview mode and steps to reproduce. Base IDs can change across patches.

- [ ] **Crashes on open.** Identify the first failing entry and isolate the
      failing decoder or preview. No reproducible ID recorded yet.
- [ ] **Cloth.** Compare a failing model with the simulated proxy. The solver
      runs, but the visible mesh can deform incorrectly.
- [ ] **Lighting.** Check dark props on map base ID 182587 in **Map shaders**.
- [ ] **Missing effects.** Reproduce failures from the [model audit](docs/research/audit/).
- [ ] **Names.** Collect models with no label after a current API import and
      [offline catalog](docs/research/asset-names.md) scan.
- [ ] **PIMG.** Collect a failing base ID, layer, page and channel for
      remaining preview issues.
- [ ] **Character editor.** Reproduce background misalignment with the window
      dimensions and Windows display scale.
- [ ] **Cinematics.** Identify a 3D scene for end-to-end playback. The viewer
      can read scene metadata and play supported referenced Bink movies.

## Model playback research

Start with the [193 flagged files](docs/research/audit/model-followup.csv).
Use [the full audit](docs/research/audit/model-audit.csv) to find both file IDs
and compare other models using the same chunk versions.

- [ ] Trace the blank MODL 67 impact cone at base 746778 (file 3374113).
      Check visibility during `ImpactS` and resolve texture file 2478052.
      This was a frame test finding outside the 193 flagged files.
- [ ] Trace 2,709 cloud tracks across 20 files to emitter bones or shared
      banks. Start with bases 556049 and 600314.
- [ ] Check other material permutations and imported banks for 845 UV tracks
      in 56 files and 25 material tracks in four files. Start with bases
      85305 and 209893.
- [ ] Implement and test mesh particles for 1,096 emitters across 113 files.
      Start with base 318023. Check streaks and lightning separately.
- [ ] Compare matched client and preview frames across MODL 65–70, ANIM
      24–25 and AMAT BGFX 1–3. Check UV rotation, emission timing, glow,
      reflections, depth and shadows with the same camera and clip time.

## UI/UX still to decode

- [ ] Character lobby
- [ ] Verify the [Hero panel](docs/research/gw2-hero-panel-rendering.md) layout,
      provisional armor art, masks and blending against the game.
- [ ] Chat
- [ ] Other game screens (list them as they come up)

## Near term

Small or well-defined work.

**Strings**
- [ ] Tell users in the UI how to load keys when a record is locked
- [ ] Document and add a build target for the signature-scanning key hook (`tools/hook`)

**Decoding checks**
- [ ] Test `ATEC` and `ATET` with real samples
- [ ] Recheck `ATEP` premultiplied alpha and the per-mip flag bits
- [ ] Check whether method-1 delta still needs support

**Chat links**
- [ ] PvP game link format
- [ ] Check generated chat links in the game after an update, including skin
      IDs matched to the API. Record unavailable or unpublished IDs separately.

**UI**
- [x] Dark mode for the tab strip.
- [ ] Check search text, selection and placeholder contrast on supported Windows versions.

**Audio**
- [x] Load AMSP sounds on selection to remove the 512-sample limit in the script preview.

**Docs**

- [ ] Label remaining historical observations, working hypotheses and unknowns
      in individual research notes. Keep the build and evidence with each claim.

**Project**
- [ ] GitHub Actions build and test using the `ci` preset
- [ ] Check the build instructions on a clean machine

## Future

Larger work that needs more reverse engineering.

**Maps**
- [ ] Verify terrain UV transforms, reflections and specular response against
      the game. See the [terrain notes](docs/research/gw2-terrain-heightmap.md).
- [ ] Handle Native map resource limits with eviction and higher-resolution
      mip streaming. Track skipped models on large maps.
- [ ] Verify Homestead placement rotations against the game. Preview custom
      sign text, mannequins and decorations that rely entirely on particles.

**Particles**
- [ ] Verify cloud blends against in-game captures and render streaks and lightning

**Rendering**
- [ ] Get closer to in-game lighting, environment maps, glow and effects
- [ ] Extend the single skin infusion preview to armor, auras and stacking.
      Check remaining dye masks and palettes.
- [ ] Match [Aurene’s Fang](docs/research/aurenes-fang-rendering.md) against the game.
- [ ] Cloth: confirm how a coarse proxy drives the visible mesh

**Content**
- [x] Map [`cntc` record fields by type](docs/research/asset-names.md#direct-cntc-fields)
      on build 211934. The 45 types include 38 with name text IDs, 23 with
      icons and 10 with primary models. Skin records also expose additional models.
- [x] Follow [Explore references](docs/research/character-movement.md#explorer-catalogs)
      across packs, including minipet species at +48 and items at +72.
- [ ] Resolve the remaining [unlisted records](docs/research/explorer/README.md)
      without preview models and identify the object types behind the model
      fields on types 146, 183, 199 and 256.

**Sound and cinematics**
- [x] Synchronize supported AMSP cues and ANIM foot contacts with model playback.
- [ ] Extend [AMSP handler coverage](docs/research/filetypes.md#audio) to
      conditional branches, sustained sounds, stop markers and material-specific mixes.
- [ ] Localized subtitles for in-engine cinematics with no inline text
- [ ] Match an inline voice clip to the correct speaker and playback time in a scene.

## Reverse-engineering backlog

For learning how the client works. The app does not necessarily need these.

- [ ] Name the `MODL` chunk parsing functions (`Model.cpp`, `GrModel.cpp`)
- [ ] Dump the packfile chunk version-upgrade (filter) table
- [ ] Name the async archive read path
- [ ] Trace mip selection and the texture pool
- [ ] Improve `ImgDds_Decode` and `ImgAtex_Decode` readability in IDA
- [ ] Study the cinematic script VM and chatter line type 7
