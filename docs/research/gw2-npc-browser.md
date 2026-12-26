# NPC Browser: species, cinematic resources, text and voice

Tools > NPC Browser operates on an open DAT and its completed, matching SQLite index. Close the game while scanning. The browser reopens the archive on its worker, checks the index against current MFT rows, and rejects a changed archive before using results. No cache or game process is modified. Scan cancellation occurs between archive reads. Counts of skipped packs, unresolved references and unsupported scene versions are not proof of absence.

## Workflow

1. Select Scan current DAT. Enable Include cinematic GUID matches to scan supported CINP scenes (this may take substantially longer).
2. Filter species by UID, serialized GUID, local fixup label, direct File ID or asset type. Select a species to list direct asset references and matching cinematic resources. Open selected uses the existing main asset browser/renderer, not a new character renderer.
3. Scene lines are grouped by scene, not attributed to a character. Select an unassigned scene line with a nonzero Voice ID, select a bank slot and click Find voice. The first 500 scene lines per species are shown; open the scene for its existing cinematic preview.
4. Alternatively switch to Text / Voice, choose a text slot, enter a global text ID, NPC text chat link (header 03) or raw UTF-16 substring and Search / Filter. The NPC text chat link describes text, not a spawn or species. Packed/locked text can be looked up by ID, but is not searched by substring. Open its STRS source to use the existing string/key preview.
5. Select a text result and Find voice, or type `voice:12345` and click Find voice for an exact Voice ID lookup. Choose the raw ABIX bank slot. Select a resolved clip and Play clip. The existing single-clip audio player is shared with the main preview. Stop audio stops that player. Opening a bank uses the ordinary asset browser. Search and voice result lists cap at 500. Species list caps at 10,000 displayed rows (filter to narrow it).

## Client evidence

Static inspection of the previously uploaded `Gw2-64(4).exe`, MD5 `9386702d531c813ca99fceb5463286a5`, preferred image base 0x140000000. Addresses below are image VAs for this build only, not runtime pointers and not dependencies of the implementation.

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

`txtm` V0: stringsPerFile + language array; manifest table selects exact filename for textId/span; slot = textId%span. Conflicting manifests disable lookup rather than arbitrarily choosing one. `txtv` V0: 8-byte textId/voiceId pairs. Preserve multiple voices for a text. `ABIX/BIDX` V0: bank filenames grouped by raw language slot. Slot ordering not yet verified; don't assume bank slot matches text slot. `ABNK/BKCK` V0/1: two dwords then asndFile array; V2: four dwords then array. AsndFileData voiceId at +0, audioData array_ptr at +24 (V0/1) or +36 (V2); ASND standalone has same record shape. Match voice ID exactly, bound audio data to the chunk. Only inline audio is handled; no guessed voiceId-as-File-ID lookup, signature-scanning or external payload recovery. See also gw2-bink-video.md and gw2-text-pack.md.

## Limits and tests

This is a first offline **species and dialogue research browser**, not a complete NPC encyclopedia. Exact NPC display-name schema, per-spawn appearance/equipment/dyes, composite token resolution, NPC-to-speaker association, behavior and live state remain unknown. Search reads raw UTF-16 only; does not use the mutable global key cache. Unsupported versions and failed banks are counted; results can be incomplete. Full bank scans can be slow, and DAT timestamps/size are a change guard rather than cryptographic identity. No new external libraries or API dependency.

Run `cm_test_core.exe npc` and `cm_test_db.exe npc`. Synthetic fixtures exercise both PF pointer widths, type-filtered content, shared tables, scene GUID matches and scene lines, text and voice ID resolution, bank slot selection, exact clip payload, corrupt pointers, stale index and cancellation. Actual retail DAT and Windows GUI/audio smoke testing remain required.
