# NPC Browser: species, cinematic resources, text and voice

Tools > NPC Browser operates on an open DAT and its completed, matching SQLite index. Close the game while scanning. The browser reopens the archive on its worker, checks the index against current MFT rows, and rejects a changed archive before using results. No cache or game process is modified. Scan cancellation occurs between archive reads. Counts of skipped packs, unresolved references and unsupported scene versions are not proof of absence.

## Workflow

1. Select Scan current DAT. Enable Include cinematic GUID matches to scan supported CINP scenes (this may take substantially longer).
2. **NPC name** shows readable names first, alphabetically. Check **Named only** to hide unresolved rows. Change the text slot to look up names in another language. Filter by name, model hint, UID, serialized GUID, internal label, direct File ID or asset type. Select a species to see its GUID, labels, name text ID, STRS source, direct assets and matching scenes. **Open selected** uses the main asset browser.
3. Scene lines are grouped by scene, not attributed to a character. Select an unassigned scene line with a nonzero Voice ID, select a bank slot and click Find voice. The first 500 scene lines per species are shown; open the scene for its existing cinematic preview.
4. Alternatively switch to Text / Voice, choose a text slot, enter a global text ID, NPC text chat link (header 03) or raw UTF-16 substring and Search / Filter. The NPC text chat link describes text, not a spawn or species. Packed/locked text can be looked up by ID, but is not searched by substring. Open its STRS source to use the existing string/key preview.
5. Select a text result and Find voice, or type `voice:12345` and click Find voice for an exact Voice ID lookup. Choose the raw ABIX bank slot. Select a resolved clip and Play clip. The existing single-clip audio player is shared with the main preview. Stop audio stops that player. Opening a bank uses the ordinary asset browser. Search and voice result lists cap at 500. Species list caps at 10,000 displayed rows (filter to narrow it).

### How the name column works

The species name is a global text ID at byte offset +404 in the tested 64-bit type 67 record. The adjacent +400 field can contain a description. For example, UID 11 has text ID 598630 at +404, which resolves to **Mordrem Husk** in English, while +400 describes its abilities. The browser reads each required STRS page once using the selected manifest slot. It omits plural markup such as `[s]` and `[pl:"Bunnies"]` from the singular name. The text preview retains the original string.

- **[Name locked]** means the packed name could not be read with the currently loaded string keys. If you have keys for these strings, use **File > Load String Keys** and rescan.
- **[No name]** means there is no name text ID. **[Name unavailable]** means the ID has no readable entry in the selected language, or the manifest or file is unavailable.
- **Model hint** comes from the main browser's optional asset catalog. Different NPCs can share that asset. GUIDs and local labels remain searchable even when a name is missing.

The local DAT scan on 2026-12-26 found 23,692 definitions. Of those, 963 had raw English names, 21,676 had packed names and 1,053 had no name ID. Coverage depends on the archive, language and loaded keys.

## Client evidence

Static inspection of `Gw2-64(4).exe`, MD5 `9386702d531c813ca99fceb5463286a5`, preferred image base 0x140000000. Addresses below are image VAs for this build only, not runtime pointers and not dependencies of the implementation.

| VA | Observed evidence |
|---|---|
| 0x1411e40e1 | Character constructor supplies type 0x43 (67) for default species content lookup |
| 0x1411e40eb | Call 0x1412ef9d0, typed content lookup |
| 0x1412efa5c | Reads object type at +0x10 and compares requested type |
| 0x1411e411f | Stores result at character +0xa8 |
| 0x1411e4146 | Alternative content-manager species lookup |
| 0x1411e4168 | `m_speciesDef` assertion path |
| 0x14237fa10 | PackContentTypeInfo descriptor terminator |
| 0x14237fab0 | PackContentIndexEntry descriptor terminator |
| 0x14237fe70 | PackContent descriptor terminator |
| 0x141bf0420 / 0x141bf1980 / 0x141bf2e40 | CSCN species resource descriptors, V34/V35/V36 |
| 0x141bf2820 | CSCN TextResourceDataV36 descriptor |
| 0x14215a870 / 0x14215a810 | TextPackManifest / TextPackLanguage descriptors |
| 0x14215a9d0 / 0x14215a990 | TextPackVoices / TextPackVoice descriptors |
| 0x141bc1b90 / 0x141bc1af0 / 0x141bc15d0 | BIDX / BankLanguageData / BankFileNameData V0 |
| 0x141bc0a70 / 0x141bc0d70 / 0x141bc1130 | AsndFileData V0/V1/V2 descriptors |
| 0x141bc0b70 / 0x141bc0df0 / 0x141bc12b0 | BankFileData V0/V1/V2 descriptors |

`cntc`: reuse existing root file table and serialized fixup parser. Filter index records to type 67, verify +16 type, retain even records with no references, expose UID at +20 and raw first 16 bytes. GUID matching uses byte equality, never Windows byte-order conversion. Local fixup strings are not verified localized display names. The type 67 constructor evidence identifies species definitions, not individual NPC spawns.

`CINP/CSCN`: V34-36 only. ResourceData follows 8-byte sequence token and array_ptr. Species resource is the fifth array, V34 record = GUID16 + model token64 + variant token64, V35/36 add name token64 after GUID. These tokens are not File IDs. Fourth array is scene text resource: token64, index32, voiceId32, textEntry array. TextEntry = pointer to UTF16 + language byte. The scene index is not assumed to be a global text ID. The name token is not assumed to be a localized NPC name. Existing cinematic renderer handles timeline independently.

`txtm` V0: stringsPerFile + language array; manifest table selects exact filename for textId/span; slot = textId%span. Conflicting manifests disable lookup rather than arbitrarily choosing one. `txtv` V0: 8-byte textId/voiceId pairs. Preserve multiple voices for a text. `ABIX/BIDX` V0: bank filenames grouped by raw language slot. Slot ordering not yet verified; don't assume bank slot matches text slot. `ABNK/BKCK` V0/1: two dwords then asndFile array; V2: four dwords then array. AsndFileData voiceId at +0, audioData array_ptr at +24 (V0/1) or +36 (V2); ASND standalone has same record shape. Match voice ID exactly, bound audio data to the chunk. Only inline audio is handled; no guessed voiceId-as-File-ID lookup, signature-scanning or external payload recovery. See also [Bink playback](gw2-bink-video.md) and [text packs](gw2-text-pack.md).

## Limits and tests

The browser lists species definitions. Individual spawn names, appearance, equipment, dyes, composite tokens, speakers, behavior and live state remain unresolved. The species filter searches the displayed names. Text / Voice substring search reads raw UTF-16 only. Unsupported versions and failed banks are counted. Full bank scans can be slow, and DAT timestamps and size are a change guard. No external API is required.

Run `cm_test_core.exe npc` and `cm_test_db.exe npc`. Synthetic fixtures exercise both PF pointer widths, species name offsets and record boundaries, language selection, locked names, shared tables, scene GUID matches and scene lines, text and voice ID resolution, bank slot selection, exact clip payload, corrupt pointers, stale index and cancellation.

For a Windows smoke test on the measured DAT, filter for `Mordrem Husk`, select UID 11 and check that its name row shows text ID 598630. Filter by its GUID, change text slot 0 to slot 2 and check that the same entry displays **Enveloppe mordrem**. Switching back should restore the English name.
