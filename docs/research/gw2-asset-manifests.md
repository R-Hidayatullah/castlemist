# Asset manifests and the portal loader

See the [MFST Browser walkthrough](../../README.md#browse-asset-manifests)
for group selection and [language coverage](gw2-manifest-coverage.md) for
ID lookups and missing files.

These notes come from static inspection of the installed `Gw2-64.exe`
(43,203,976 bytes, PE timestamp 1797545871, preferred base `0x140000000`)
and read-only comparisons with the Local.dat manifests for build **211934**
and the corresponding Gw2.dat index. Addresses are preferred virtual
addresses for this executable. Counts are observations from this installation.

## From a group to an archive entry

1. In `ApExe.cpp` at `0x140FEEF91`, the patcher requests logical ID
   `0x1005` (4101). The lookup at `0x141584280` opens MFST v6, compares the
   first word of each 16-byte record and returns the next two words as file
   ID and size. In Local.dat, directory ID 4101 resolves to the ARMF root.
2. `MultiManifest.cpp` at `0x140DA29A0` opens the **ARMF v1** chunk.
   The loop at `0x140DA2A60` takes each group's logical ID and UTF-16 name.
   `0x140DA2630` resolves a name to a group ID. `0x140DA1494` tests group
   flag `0x08` for language selection and checks an English fallback.
   The separate walk at `0x140FF1770` passes each child file ID and size
   to `0x140FEF9E0`, which opens the **ARMF** container and **MFST v6** chunk.
3. `0x140DA169B` requests MFST v6. The loop at `0x140DA1720` calls the
   asset registry at `0x140DA6D10` with logical ID, file ID, flags and size.
   The list accumulated for the archive request contains logical IDs.
4. CastleMist resolves an MFST **file ID** through the active Gw2.dat
   directory. The resulting one-based MFT row is the **Base ID** shown in
   the UI. The client's record field called `baseId` is shown as **Asset ID**.
   Substituting one of these for the other can silently select a different file.

## Packed layouts

Both chunks use the PF container tag `ARMF`. Each array has a four-byte count
followed by a signed, self-relative pointer. PF flag `4` selects eight-byte
pointers. Other files use four-byte pointers. Offsets below assume the
eight-byte form. Record fields are unsigned 32-bit values unless specified.

| Structure | Layout |
| --- | --- |
| ARMF v1 root | +0 buildId, +4 manifests, +16 extraFiles |
| Manifest file | +0 baseId, +4 fileId, +8 size, +12 flags, +16 name pointer |
| Extra file | +0 baseId, +4 fileId, +8 size, +12 fileType |
| MFST v6 root | +0 buildId, +4 totalRecordSize (u64), +12 records, +24 streams, +36 properties, +48 propertyTable |
| Record | +0 baseId, +4 fileId, +8 size, +12 flags |
| Stream | +0 parentBaseId, +4 streamBaseId |
| Property | +0 type (u8), +1 data byte array, 13 bytes packed |
| Property table entry | +0 baseId, +4 zero-based index into properties |

The executable registers the version families at `0x1423211A8` and
`0x1423211E8`. The current structure descriptors start at `0x142321630`
and `0x142321A00`.

## What extraFiles.fileType means

The verifier at `0x140FF26D4` requests **fileType 0**, the CRC manifest.
The helper at `0x140DA26B0` walks the root's 16-byte extra files, compares
the word at +12 with the requested type, returns the file ID at +4 and
writes the size at +8 to the caller. After downloading that file the
verifier checks for the `CRCM` tag at `0x140FF27F3`. The descriptor at
`0x142321740` defines a CRC record with baseId, fileId, size and crc.

The only extra file listed in this build is asset 296103, file 3855468,
type 0. Its payload was absent from both local archives. The root preview
identifies the role from the client code and leaves other values numeric.
For regular MFST records the browser gets the file type from the matching
Gw2.dat index entry. The fourth word in these records contains flags.

## Why a texture can have two entries

At `0x140DA1770` the loader follows the property table, indexing the packed
13-byte records. `0x140DA7050` stores values by logical ID and property type.
The remap path in `MultiArchive.cpp` at `0x140D9F550` checks request mode 1,
reads property type 0 and takes a four-byte payload as the remapped ID.
The wrapper at `0x140D9FDB0` returns zero on failure. Call sites in
`GrTex2d.cpp` include `0x140A78749`, `0x140A78A0A` and `0x140A78B96`.

The browser combines explicit stream pairs and four-byte type-0 remaps,
deduplicating the same edge. Both endpoints resolve through records in the
same group. Of 573,994 links across the installed groups, 566,191 were
ATEX to ATEX and 7,803 were DDS to DDS. All endpoints had records.
The Global group alone has 230 pairs with nonconsecutive file IDs.
For example, search for file 202680 in Global and click **Stream**.

| Role | Asset ID | File ID | Archive Base ID | Bytes |
| --- | ---: | ---: | ---: | ---: |
| Parent | 18044 | 202680 | 261592 | 349596 |
| Stream | 18045 | 18045 | 261734 | 1048596 |

## Which types are used together

The index contained 307 groups with 2,537,235 memberships. Of these,
2,427,957 resolved by file ID. All matched record sizes agreed with the
indexed decompressed sizes. [Checking the archive directory](gw2-manifest-coverage.md)
traced all 109,278 unresolved memberships to three language groups.
A group can share records with another group. The
reported `totalRecordSize` is displayed verbatim because it can differ
from the sum of the rows.

| Group | Observed types and their roles |
| --- | --- |
| ClientContent64 | 32 cntc content datastores. Open one to browse objects and their referenced assets. |
| MapCanthaKaineng | One mapc scene, one PIMG atlas, one mpsd shadow and one STAR sky chart, plus MODL models, AMAT materials, textures and audio. |
| Global | Shared textures, MODL, AMAT, strs text, CINP cinematics, portal packs and other files. |
| Composite | cmpc, models, materials and textures. |
| Ui | Mostly ATEU textures, plus AFNT and other resources. |
| Collision | 9,252 hvkC collision files. |
| Audio | ASND sounds, AMSP pools and ABIX bank index. |
| English | 37,672 ABNK sound banks. |

Membership describes a load group. A direct dependency such as a model's
material still needs to be read from the source asset. The SQL view
`manifest_assets` retains missing records via a left join. The importer
refreshes its three tables and view in one transaction. It reads the root
and its named children only, leaving account and settings entries alone.

## Lowercase prlt/mfst

The case-sensitive `mfst` tag at `0x14237CFA8` belongs to a different
version family, `ContentPortalManifest`. The portal loader opens version 2
at `0x1417FDE80` and `0x141800581`. Its maps have GUIDs, redirectors and
starts. Each start has a token, position, radius and model array. A model
contains an encoded PF filename, flags, type and permutation.

CastleMist lists maps with starts, then the starts and their referenced
files in the content browser. It keeps repeated and zero tokens as separate
rows. The text view lists exits and start positions. Truncating a long text
listing leaves the interactive file list intact.

In Global, search for `file:2892432` or `asset:81639`. A plain search for
`81639` also matches another record's archive Base ID on this installation. The
portal file has 13 maps. The first map has 17 starts and its first start
has 944 model references. These filenames use normal PF reference decoding.
