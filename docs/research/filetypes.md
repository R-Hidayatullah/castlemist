# Archive previews and content references

The [preview guide](../../README.md#what-it-previews) lists supported assets
and filters. This note connects audio, image and content previews to the
records they read. IDs below come from the archives used in the experiments.

## 1. Preview paths

### Audio

- `ASND` can embed MP3 data. Raw `asnd` files such as 756508 also carry
  audio. The player supports MP3 and Ogg Vorbis.
- `ABNK` contains a `BKCK` bank. The bank at 159071 yielded ten sounds.
  [NPC Browser](gw2-npc-browser.md) uses voice IDs to locate inline clips.
- `AMSP` scripts reference samples by file ID. [audio_bank.cpp](../../src/extract/audio_bank.cpp)
  follows versioned sample references and shared scripts. Model Preview
  lists up to 512 files for manual looping. Timed markers can reach files
  beyond that menu. The standalone script browser loads samples on selection.

#### Timed model sounds

The model's decoded clip token matches `triggerKey.name`. Each type-zero
`triggerMarker` supplies a time in seconds and a cue token. A cue may
name a `metaSound` group directly or reference a handler. Model-local
groups override shared groups. The viewer cycles through available sample
IDs per group. It does not reproduce the client's randomization or mix.

For model 24071, bank 24020 contains the two-second `ugaclaw` clip.
Script 24062 references 24009, which supplies its six markers. The
`hswoosh03` marker occurs at 0.137 s and `hvoxattacks` at 0.200 s.
The latter assigns a token to `nextguttural`. The local `voxattacks`
group has files 24057 through 24059. Four small footfalls follow.
[model_sounds.cpp](../../src/extract/model_sounds.cpp) maps common movement,
fall and swing handlers to preview groups using the available size and
foot type. Unknown branches, end conditions and delays are not simulated.

ANIM `triggerTimes` and `triggerTokens` also contain normalized foot-down
positions on some rigs. Bank 15941's forward run has contacts at 4/11 and
10/11 of each stride. These provide a fallback for clips without AMSP keys.
In Explore the same positions follow the primary clip's blended stride
clock. The [movement notes](character-movement.md#sound-and-cloth) describe
the remaining action approximations.

### Paged images

`PIMG` stores a grid of references and solid colors in `PGTB` v3.
The interactive preview streams visible pages and selects mips as you zoom.
Raw and stripped page lists may overlap. A zero alpha channel can accompany
useful RGB data, as on terrain control base ID 284127. For test cases and
the bounded bitmap fallback see [PIMG checks](../testing.md#interactive-pimg-pgtb-v3-tiles).

### Content and portals

A `cntc` pack contains a `Main` chunk with type information, index entries,
fixup lists, local strings and the content blob. Select an object to inspect
its associated assets. The [offline catalog](asset-names.md) combines verified
name fields with separately labeled mesh and material hints.

A `prlt` pack uses a lowercase `mfst` chunk for the portal manifest. Its maps,
starts and models are distinct from [ARMF asset groups](gw2-asset-manifests.md).

## 2. From content to text and assets

### 2a. Text tables

- `txtm` maps each language slot to a list of string files and gives the
  number of strings per file.
- `txtv` associates a text ID with voice IDs. `txtV` carries a `vari`
  chunk for text variants.
- The client schema names `txtp`, but the archive survey found no such
  chunk. Unavailable packed records stay marked as locked. See the
  [text pack notes](gw2-text-pack.md).

The historical text-pack vtable was at `0x142a28860`. Its lazy loaders
were `sub_1410CAA40` for `txtm`, `sub_1410CAAF0` for `txtV` and
`sub_1410CABA0` for `txtv`. These addresses are build-specific.

### 2b. Resolving a text ID

```
cntc content object → textId  (a name/description string-ID)
  → txtm manifest: file  = languages[lang].filenames[ textId / stringsPerFile ]
                   index =                            textId % stringsPerFile
  → that data file is a `strs` string table
  → UTF-16 string at [index] = the text
```
Verified with txtm **110865**: stringsPerFile=**1024**, **6 languages** × **1169**
data-file fileIds. Lang0 (English) `filenames[0]` = fileId **2440724** → a `strs` file
(castlemist already decodes strs). Real strings decoded from it:
- "Wildflame Caverns", "Double-click to gain karma.",
  "Double-click to unpack a full set of level 80 armor."
These examples are plaintext records. A valid manifest location alone
does not guarantee readable text.

Lang→fileId bases in 110865: lang0=2440724.., lang2=2441716.., lang3=2442708..,
lang4=2443700.. (each +992 apart, 1169 files each; lang1 empty).

### 2c. Resolving a content asset

The root pack (file ID `1282830`) supplies the shared `fileRefs` table.
At a `fileIndices` relocation offset, read the zero-based **index** in the
content blob, then look up the file ID in that table. Shards can have an
empty local table. Treating the stored integer as a file ID was an early
mistake. It can lead to a real but unrelated texture.

Local `stringIndices` address the pack's own strings. A localized display
name comes from a type-specific text ID. For example, on the tested
64-bit records the name is at +104 for skins, +128 for items and +404 for
species. See [the shared parser](../../src/core/content_pack.cpp) and
[tracker comparison rules](../game-update-tracker.md#comparison-rules-and-coverage).

## 3. Open questions

Which reference supplies an icon, model or other role still needs verification
for many content types. The [roadmap](../../TODO.md) tracks this work and
the remaining audio and localization gaps.

## Key reusable facts

- **GW2 filename→fileId decode** (used everywhere: model/PIMG/AMSP/cntc/txtm filerefs):
  field is a self-relative ptr (32-bit in PF v1, 64-bit in PF v5) → record `{u16 lo,u16
  hi}` → `fileId = 0xFF00*hi + lo - 0xFF00FF`. (= `castlemist::model::decodeFilenameAt`.)
- **PF pointer width** comes from flag `0x0004`. Set means 8-byte
  pointers, clear means 4-byte pointers. Read the chunk's `headerSize`
  to locate its root. See the [wire audit](gw2-fixed-container-audit.md).

- Sniff→mftIndex map used in tests: txtm 110865→58569, txtv 198300→69219, txtV 198298→156893,
  cntc 1282844→790199, AMSP 9235→11470 / 87633→95992.
