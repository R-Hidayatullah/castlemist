# GW2 world map layers

The interactive atlas reads PIMG tile references, floor placements and
mastery region icons from the local archive. A public API snapshot adds
map names, point IDs, marker locations and polygon vertices.

## Client observations

I checked the local Gw2-64.exe with SHA-256
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`.
These are relative virtual addresses from that build. The source paths and
assertions below are embedded in the executable. They identify responsibilities
without requiring the game to run.

| Client component | Example function RVA | Evidence |
| --- | --- | --- |
| WorldMapItemImagePaged | `0x14eca60` | Checks the reference size against chunk texture resolution. The adjacent code selects layer images and handles tile states. |
| WorldMapCoverage | `0x14edbc0`, `0x14ede50` | Indexes coverage by zoom and chunk. This concerns tile availability. |
| WmmLabel | `0x97cd10`, `0x97d510` | The assertion strings distinguish map, point of interest, region and sector data, including references to map definitions. |
| WmPointOfInterest and WmMapLabel | `0x8feb30`, `0x9028e0` | Both creation paths check for a label model. WmWaypointSelect is a separate widget at `0x907a80`. |
| WmmMarkerTaskRegion | `0x981b30`, `0x981ba0` | A separate model tracks changes to a task region and dispatches updates. |
| WmmSectorOutline | `0x988ce0`, `0x989297` | Checks the map, sector, outer vertex count and segment indices. |

The [project annotations](../../tools/gw2_annotations.json) also identify the
world map manager, paged imagery and label widgets. The game rules for
marker visibility, discovery and task progress remain unverified. Castlemist
uses its own zoom thresholds and collision checks. The reference screenshots
and [maps.gw2.io](https://github.com/Snappey/maps.gw2.io) informed the two
map choices and the appearance of the heart highlight. Both viewers read
art from the local archive and work offline with a saved metadata snapshot.

## Marker textures

The following six-byte filename references appear in the inspected executable.
Each resolves through the archive's file ID table. These are reference data
addresses, separate from the widget code listed above. The public
[GW2 file list](https://api.guildwars2.com/v2/files?ids=all) identifies the
common map symbols. The viewer decodes their RGBA textures once per map.
Entrance and objective icons use the file IDs in their API records. If a
texture is missing, the viewer falls back to a text symbol.

| Marker | File ID | Reference RVA |
| --- | --- | --- |
| Waypoint | 157353 | `0x1ae9b98` |
| Heart | 102439 | `0x1b76028` |
| Point of interest | 97461 | `0x1b89488` |
| Vista | 358415 | `0x1b5359c` |
| Hero challenge | 156626 | `0x1b5358c` |
| Adventure | 961368 | `0x1b579f0` |
| Dungeon | 102478 | `0x1b530e8` |

### Mastery insights

The client references file 961390 at RVA `0x1ade620` from `0x311e73`.
That fixed symbol cannot distinguish mastery regions. The colored textures
are referenced through the shared file table in `cntc`. Match the API
mastery point ID to type 76 at +40, follow its +48 object fixup to type
74, and use the file fixup at +64. In this build all 279 points in the
two Tyria snapshots resolve to eight distinct files. New points need a
refreshed API snapshot. The archive supplies the colors independently
of region names and expansion order.

### Floor records

Type 281 points at a type 275 floor definition through +40. Follow the
lists at +48 on types 281 and 282 to type 283. Each placement has four
continent floats at +176 and a +40 link to a type 277 label. Its +72 link
leads to type 45 with map ID at +40 and signed default floor at +392.
The floor definition contains its signed number at +56, dimensions at
+60 and +64, and detail PIMG slots at +104, +144, +176, +160 and +184
in order of increasing resolution. Only the placement list establishes
which maps have artwork. An instance can reuse an open-world rectangle.
The two selectors use the same list and group map IDs by the observed
type and flag combinations at +44 and +152. These categories are
heuristic. An instance without an API name retains its numeric ID.
The viewer checks that at least one interactive resolution has pages.
For example, map 1319 (Descent) has file IDs but empty page lists in
the inspected archive.

## Registering the image

The [GW2 continents API](https://wiki.guildwars2.com/wiki/API%3A2/continents)
provides coordinates in the continent's top-left coordinate system. In this
snapshot Tyria measures 81,920 by 114,688 units. A local archive cross-check
uses Queensdale, map 15. The `cntc` type 52 record for landmark 127 has local
X and Y near −38,048.3 and 21,727.9 at offsets 92 and 96. Its map reference
at offset 56 points to the type 45 record for Queensdale. Using the
[map rectangles](https://wiki.guildwars2.com/wiki/API%3A2/maps) gives

```text
x = 42624 + (-38048.3 - (-43008)) / 24 = 42830.7
y = 28032 + (30720 - 21727.9) / 24     = 28406.7
```

This agrees with the published position for Eda's Orchard. Some other records,
including waypoint 837, lack that inline position. The preview takes all
marker positions and polygon vertices from the same floor snapshot.

## Zoom levels

Each view uses a background and a detail PIMG. The scale is measured in
screen pixels per continent unit. The last step changes the actual artwork
in Queensdale, where the painted representation gives way to overhead
terrain. The texture decoder can also select a mip within a single page.

| Minimum scale | Units per detail pixel | Tyria background / detail | Mists background / detail |
| --- | --- | --- | --- |
| 0 | 8 | 96178 / 100062 | 101892 / 101318 |
| 0.13 | 4 | 96435 / 100071 | 101949 / 101367 |
| 0.26 | 2 | 97460 / 100083 | 102158 / 101499 |
| 0.50 | 1 | 97460 / 100139 | 102158 / 101870 |

These are the ground defaults. Tyria floor 0 uses 93586, 93767, 94310
and 96106. It shows the tunnels below Tarir. Labyrinthine Cliffs (922)
only has a placement on floor 1. At full detail its rectangle intersects
16 ground pages and only two pages in the underground atlas.

Use the file ID aliases, since base IDs change. In the tested archive,
`96106` has 5,433 stored cells in a cropped 68,608 by 105,984 image.
Some areas appear twice, 64 columns and 32 rows apart in the 512-pixel
grid. The two placements can reference different files. Cropping a whole
side of the image would also remove current western areas.

Castlemist builds a single 81,920 by 114,688 continent in reference units.
The overview uses the painted 20 by 28 grid from `96178`. At a scale of
0.033 it adds detail pages clipped to the union of the selected maps' published
`continent_rect` values. A page can straddle more than one map. Clipping
in page coordinates keeps the result aligned through rotation. This is a
viewer reconstruction. The outer edges fade into the background over
144 continent units. Adjacent areas share the same coverage calculation
so that a common boundary stays opaque. Some transitions between different
paintings can still be visible. For registered Tyria detail PIMGs the
inspector applies the same per-page clipping to the floor's complete list
of map rectangles, including the 32-unit overview. Other PIMGs and the
terrain material decoder retain their stored layout.

Divide each marker or polygon vertex by the layer's units per pixel and
subtract the view's grid origin in pixels (zero for the composed map).
Apply the image's fit, zoom, pan and desktop rotation to the result.
Text and markers remain upright.

## Public snapshot and scope

[gw2_api.py](../../tools/gw2_api.py) reads [Tyria floor 1](https://api.guildwars2.com/v2/continents/1/floors/1)
and [floor 49](https://api.guildwars2.com/v2/continents/1/floors/49) for
the Crystal Desert. It keeps maps with waypoints or tasks, preferring the
record with the most such features for each shared map rectangle. This
reduces duplicate story instances. For regions on both floors, the floor
with more distinct selected map rectangles supplies the label. In particular,
floor 1 has only Domain of Istan for Crystal Desert, while floor 49 puts
the label on the mainland. Labels outside all of a region's member maps
move to the closest member map center. A map label outside its own bounds
moves to its center.

Every heart uses the task's published
`bounds`. Sector polygons come from the separate `sectors` collection.
A polygon describes the published footprint. In-game eligibility can depend
on additional state.

[Mists floor 1](https://api.guildwars2.com/v2/continents/2/floors/1) uses
a separate 16,384 by 16,384 reference grid. It includes the PvP arenas,
Heart of the Mists and WvW maps. Filter [WvW objectives](https://api.guildwars2.com/v2/wvw/objectives?ids=all)
by the map IDs present on that floor, using the first two components of
`coord` for the icon. The label position can differ. The sample snapshot
has 21 Mists maps and 97 objectives with markers. Additional maps use
the public map directory for names and local floor records for geometry.
The static view omits live ownership and character progress. The marker
snapshot provides open-world markers only and does not encode altitude.

The sample export included 399 heart markers. Eight had only two distinct
points in their published rings, including Farmer Eda's orchard. Both viewers
keep those markers and omit the unusable polygons.
