# TODO

## Goal

Browse, decode and preview what is inside `Gw2.dat` without launching the game,
and document how each format works so others can learn from it and correct it.

Items are not promises and have no deadline. Help is welcome in
[Discussions](https://github.com/R-Hidayatullah/castlemist/discussions)
(English or Bahasa Indonesia).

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

## Known bugs and broken features

Seen while using the app. Add the `baseId` of a failing entry to each item.

**Fix first**
- [ ] Some files crash the app when opened (baseId: )

**Models and rendering**
- [ ] Cloth does not work (data loads, but the result is not working) (baseId: )
- [ ] Some models render too dark in Shader mode. Check the props on map baseId 182587.
- [ ] Investigate missing effects using the [model audit](docs/research/audit/).
- [ ] Some models have no name (baseId: )
- [ ] Trigger model sound handlers in sync with animation events (manual cue playback works)
- [ ] In-engine (3D) cinematics cannot be played (baseId: )
- [x] Show PIMG data in RGB by default so zero alpha leaves the other
      channels visible (terrain control image baseId 284127).
- [ ] Collect a failing baseId for other PIMG preview issues.

**Character creation**
- [ ] UI looks wrong, for example the background image is not aligned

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
- [ ] Hero panel (native layout, compositor, verify provisional art)
- [ ] Chat
- [ ] Other game screens (list them as they come up)

## Near term

Small or well-defined work.

**Strings**
- [ ] Tell users in the UI how to load keys when a record is locked
- [ ] Document and add a build target for the signature-scanning key hook (`tools/hook`)
- [ ] Text browser: look up any `textId` through the TextPackManifest

**Decoding checks**
- [ ] Test `ATEC` and `ATET` with real samples
- [ ] Recheck `ATEP` premultiplied alpha and the per-mip flag bits
- [ ] Check whether method-1 delta still needs support

**Chat links**
- [ ] PvP game link format
- [ ] Verify that `cntc` skin IDs match API skin IDs

**UI**
- [ ] Dark mode for the tab strip (needs owner-drawing)
- [ ] Check the search box in dark mode, then update the README note

**Audio**
- [ ] Load bank sounds on selection, removing the 512-sound limit

**Docs**
- [ ] Clean up research notes: remove finished TODOs and outdated statements
      (for example, `filetypes.md` still points to a `txtp` chunk for keys, and
      `gw2-skeleton.md` still lists external skeletons as TODO)
- [ ] Separate "verified", "guess" and "unknown" in each note

**Project**
- [ ] GitHub Actions build and test using the `ci` preset
- [ ] Check the build instructions on a clean machine

## Future

Larger work that needs more reverse engineering.

**Maps**
- [x] Blend real terrain textures using MAPC materials and PIMG control pages.
- [x] Cull terrain chunks, stream visible textures and batch by LOD.
- [ ] Verify runtime UV transforms, reflection and specular response
      against the game. See [terrain notes](docs/research/gw2-terrain-heightmap.md).
- [ ] Stream the remaining props beyond the 600 unique model limit.

**Particles**
- [ ] Draw the emitter's referenced mesh (particles already spawn on the model surface)
- [ ] Verify cloud blends against in-game captures and render streaks and lightning

**Rendering**
- [ ] Get closer to in-game lighting, environment maps, glow and effects
- [ ] Infusion effects and remaining dye/palette recoloring
- [ ] Match one known weapon against the game (Aurene's Fang checklist)
- [ ] Cloth: confirm how a coarse proxy drives the visible mesh

**Content**
- [ ] Map more `cntc` record fields (icon, model, name) for each content type

**Sound and cinematics**
- [ ] Find where the sound IDs used by AMSP script handlers resolve to
- [ ] Localized subtitles for in-engine cinematics with no inline text
- [ ] Play one cinematic voice line end to end

## Reverse-engineering backlog

For learning how the client works. The app does not necessarily need these.

- [ ] Name the `MODL` chunk parsing functions (`Model.cpp`, `GrModel.cpp`)
- [ ] Dump the packfile chunk version-upgrade (filter) table
- [ ] Name the async archive read path
- [ ] Trace mip selection and the texture pool
- [ ] Improve `ImgDds_Decode` and `ImgAtex_Decode` readability in IDA
- [ ] Study the cinematic script VM and chatter line type 7
