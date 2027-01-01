# GW2 world map layers

The interactive atlas has three inputs. PIMG contains tile references.
Map records identify the places. The overlay uses continent positions,
labels and polygon vertices from a local public API snapshot.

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
world map manager, paged imagery and label widgets. The exact game rules for
marker visibility, discovery, task progress and icon art remain unverified.
Castlemist uses its own symbols, zoom thresholds and collision checks.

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

| Example file IDs | Continent units per image pixel |
| --- | --- |
| 96106, 100139, 100261, 100271 | 1 |
| 97460, 94310 | 2 |
| 96435, 93767 | 4 |
| 96178, 93586 | 8 |
| 96113, 93526 | 32 |

Use the file ID aliases, since base IDs change. A sparse layer can have
large empty margins. Dividing by its occupied width would stretch the
overlay. For each vertex, divide by the layer's units per pixel and subtract
the first page's grid origin in pixels. Apply the image's fit, zoom, pan and
desktop rotation to the result. Text and markers remain upright.

## Public snapshot and scope

[gw2_api.py](../../tools/gw2_api.py) reads [Tyria floor 1](https://api.guildwars2.com/v2/continents/1/floors/1)
and [floor 49](https://api.guildwars2.com/v2/continents/1/floors/49) for
the Crystal Desert. It keeps maps with waypoints or tasks, preferring the
record with the most such features for each shared map rectangle. This
reduces duplicate story instances. Every heart uses the task's published
`bounds`. Sector polygons come from the separate `sectors` collection.
A polygon describes the published footprint. In-game eligibility can depend
on additional state.

The overlay covers recognized Tyria PIMG layers, including their different
resolutions. Interior floors, the Mists, terrain weight atlases and 3D scene
views have no such mapping here. A different map floor can have different
features at the same continent position. The two floor exports give a
static overview and do not follow the player's active floor.

The sample export included 399 heart markers. Eight had only two distinct
points in their published rings, including Farmer Eda's orchard. Both viewers
keep those markers and omit the unusable polygons.
