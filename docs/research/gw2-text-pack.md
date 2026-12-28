---
name: gw2-text-pack
description: GW2 text/localization subsystem — how cntc content names/voices resolve through the txtm/txtv/txtV packs
metadata: 
  node_type: memory
  type: reference
  originSessionId: 56a747ce-ba42-4311-a680-fd5e2bdb9c40
  modified: 2026-07-25T15:14:59.925Z
---

# Text manifests, localized strings and voice references

GW2 localization is a family of PF packfiles that [gw2-strs-decrypt](gw2-strs-decrypt.md) string tables plug into, and that [castlemist-app](castlemist-app.md) cntc content objects point into by textId.

- **txtm** container / chunk `txtm` v0 = `TextPackManifest` `{dword stringsPerFile; array_ptr languages -> TextPackLanguage{ array_ptr filenames -> filename }}`. THE index: a global textId maps to strs file `textId / stringsPerFile` and string slot `textId % stringsPerFile`, per language. `filenames[]` are the fileIds of the strs entries. (1 entry: base 5133.)
- **txtv** container / chunk `txtv` v0 = `TextPackVoices` `{array_ptr voices -> {dword textId; dword voiceId}}`. Maps a spoken textId → its voice audio id (resolves to ASND/ABNK). (1 entry: base 69220.)
- **txtV** container / chunk `vari` v0 = `TextPackVariants` `{array_ptr variants -> {dword textId; array_ptr variantTextIds(dword)}}`. Maps a textId → gender/race/profession variant textIds. (1 entry: base 156894.)
- **txtp** / `TextPackPasswords`; **eula** / `PackEulaV0` `{array_ptr Language->{byte Language; wchar_ptr Text}; byte Version}` (URLs to the user agreement, 3 entries).

Relationship: txtm/txtv/txtV are all keyed by the same global **textId** (txtm resolves textId→localized string in a strs file — VERIFIED, e.g. English file 0 = fileId 2440724 yields "Wildflame Caverns"; txtv→voice audio id; txtV→gendered variant textIds).

**Updated 2026-12-23.** The link from cntc to txtm is type-specific.
The original experiment located local codenames through
`PackContent.stringIndices`. Those indices only address the pack's own
string table. The global name textId is a separate dword within the
object, e.g. at +104 for skins and +128 for items on the tested build.
The root pack supplies the shared fileRefs table for the shards. See
[offline asset names](asset-names.md) for measurements and queries.

Also: **ABIX** container / chunk `BIDX` v0 = `BankIndexDataV0` (audio bank index, per-language bankFileName filerefs, PF **v1/32-bit**); **CSCN** = cinematic `SceneDataV0..V36`. castlemist parses eula/ABIX/CSCN/txt* into readable text-preview summaries.
