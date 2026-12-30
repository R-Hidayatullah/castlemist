# Character locomotion in Explore

## Client evidence

I inspected the local `Gw2-64.exe` statically. The PE timestamp is
`0x6b245f8f`, the image base is `0x140000000` and the file SHA-256 is
`15a948d0deab34418e65f762ce546ac3c2b696a0627a82be98e10fc50a963540`.
The addresses below are RVAs and will change with patches.

The file contains paths for `Movement/MvMovementEvaluator.cpp`,
`Char/Cli/ChCliMovement.cpp`, `AgentView/AvCharMachine.cpp` and
`AgentView/AvCharMotion.cpp`. The strongest evidence for animation selection
is the set of references to the assertions next to `AvCharMachine.cpp` at
`0x2165c20`. The following indexed reads use 32-bit state IDs.

| Assertion or branch | Code RVA | Table RVA | Index |
| --- | --- | --- | --- |
| `s_stateAirJump` | `0x115587d` | `0x2165b48` | Jump set |
| `s_stateWaterSwim` | `0x11559ea` | `0x2165ac0` | 26 spatial directions |
| `s_stateWaterLimp` | `0x1155a17` | `0x2165a30` | 26 spatial directions |
| `s_stateWaterSurfaceSwim` | `0x1155aa3` | `0x2165a98` | 8 planar directions |
| `s_stateGroundSlide` | `0x1155be5` | `0x21659a8` | 8 planar directions |

The lookup at `0x112fc30` bounds the state index at 197 and reads a pointer
from `0x25db270 + 8 * index`. The pointers lead to UTF-16 state names. For
example, 155 is Water Surface Swim Forward and 172 is Water Swim Forward.
The swim tables use the same first eight directions, starting at forward
and proceeding toward the left. The spatial table adds down, eight down
diagonals, up and eight up diagonals. The fall assertion uses `m_jumpSet`
at `0x115610c`. A separate switch references `ECharLocale` at `0x115cf0d`.

### How the ground state is selected

In the ordinary ground branch starting at `0x1156620`, the two thresholds
can come from movement settings. The fallback path at `0x115680d` loads
280 and 105. Another path uses a field plus 20 for the lower threshold and,
when the upper setting is nonpositive, 0.6 times a different field.
At `0x11568b3` the selector loads a float and compares it to those
thresholds. These are state selection thresholds. They do not establish
the character's actual velocity or acceleration.

| Range | Table RVA | Forward | Left / right | Backward |
| --- | --- | --- | --- | --- |
| Below lower | `0x21659e8` | Walk 100 | Walk 103 / 104 | Walk 97 |
| Between | `0x2165988` | Run 82 | Run 85 / 86 | Walk 97 |
| At or above upper | `0x21659c8` | Sprint 90 | Run 85 / 86 | Walk 97 |

Each table includes four diagonal states. The highest branch checks the
selected state by name, falling back to the middle table if its lookup
returns null. Backward diagonals use states 98 and 99 in all three tables.
The exact connection from each state name to an animation variant remains
open.

## Input and movement in Explore

The [movement speed table](https://wiki.guildwars2.com/wiki/Movement_Speed)
gives 294 units/s forward out of combat, 210 in combat, 180 sideways,
105 backward and 80 walking. Forward and backward take precedence over
strafe for speed. The controller normalizes diagonal input and selects
the animation sector from actual velocity relative to the heading.
The fallback thresholds above allow a forward start to progress through
walk, run and sprint. C requests combat pace, without simulating combat.

The [movement keys](https://wiki.guildwars2.com/wiki/Controls) include
Q/E turning, A/D strafing, R auto-run and V or double-tap to dodge.
Left drag orbits without changing the heading. Right drag steers. Holding
both buttons drives forward. A [dodge](https://wiki.guildwars2.com/wiki/Dodge)
on foot commits to its starting direction for 0.75 seconds and travels
300 units on unobstructed ground. The preview uses a 100-point endurance
pool, 50 per dodge and 5 per second recovery. It has no damage simulation.

Acceleration, braking, limited airborne steering and jump gravity are
preview tuning. The controller integrates at most 1/120 second per step.
Takeoff selects the jump set, the apex switches to its fall loop and
touchdown briefly uses the landing clip. Water entry cancels the landing.

## Archive evidence and preview choices

The [animation bank resolver](gw2-animation-banks.md) exposes the following
names on the ten playable rigs in the local archive. Spaces used as padding
in direction fields are omitted below. Bank file IDs here are for HumanFemale
(model 29193, external skeleton 15212).

| Action | Clip names | Example bank |
| --- | --- | --- |
| Stand, walk, run, sprint | `ugmidle`, `ugmwalkf`, `ugmrunf`, `ugmsprintf` | 15941 |
| Jump, falling loop | `uamjumpf`, `uamfallf08` | 15828 |
| Swim, surface stroke, tread water | `uwmswimf`, `uwmswims`, `uwmidle` | 15955 |
| Sit, laugh, wave, dance | `ugesit08`, `ugelaugh`, `ugewave`, `ugedance08` | 15877 |
| Riding | `ummidle`, `ummrunf`, `ummwalkf` | 1503558, 1503536 |
| Chair | `ChairA`, `ChairLaugh`, `ChairWave` | 586172, 3017562 |

The distinction between the two swim strokes is inferred from their poses.
For example, at time zero the head of the HumanFemale rig sits 46 units
above the root for the S variant and 34 for F. HumanMale bank 16835
also has Q, E, Z and C underwater strokes. The head offsets at time zero
point forward left, forward right, backward left and backward right,
respectively. Explore prefers these strokes on rigs that supply them.
Other rigs mix their two cardinal strokes. Diving and rising pitch the
body around the pelvis. The water plane is at render Y = 0.

On land, the playable banks have cardinal walks and runs even though
the state tables distinguish all eight directions. Explore combines
the forward or backward clip with the corresponding lateral clip at
equal weight for diagonals. The character keeps its heading. When
changing gait, the two clips share a normalized stride clock. For each
clip, twelve samples of the left and right foot action points estimate
the phase of left foot contact. This matters on HumanFemale, for example,
where the backward walk starts on the opposite foot from the side walks.

Both clips are sampled live in local bone space. The last displayed pose
fades into this combination over 120 ms, or 70 ms entering a roll, jump,
fall or landing. The mix, contact alignment and fade lengths approximate
the client. The state table alone does not identify the blend weights.
No client process is needed.

Raptor 1749836 and Springer 1750673 expose `actionpoint:MountA` and
their own `umm` tracks. Explore synchronizes the rider to the mount's clip
phase and follows the animated socket position, keeping the rider upright.
Some furniture has a bare `MountA` joint. The chair feature uses these
seats with the character's chair clips. Seat orientation, character scale
and missing or differently named sockets can affect fit. The mini follows
a trailing target on terrain or water with its own pose clock. Rabbit
26096 and cat 2418392 both have ground and swim clips. Custom
models use file IDs directly. The preview has no account unlock checks,
collision against props or scripted novelty behavior.

## Mounts, gliding and skills

A second static pass over the same executable found UTF-16 labels for the
directional air glide and boost states at file offsets `0x2160c48` through
`0x2160e08`, Water Swim Down at `0x21627e8` and Water Swim Up at
`0x2162aa8`. Mount Air Fall, Jump and Pitch Up/Down precede the separate
ground, water and surface idle/moving pairs at `0x2162c80` through
`0x2162df0`. The strings identify states. The movement rules, skill
durations for shortcuts, energy costs and physics in this viewer are
preview settings. No live client is required.

The default type 302 IDs in the local catalog are 1 Raptor, 2 Skimmer,
3 Springer, 4 Griffon, 6 Jackal, 103 Roller Beetle, 161 Warclaw,
186 Skyscale and 397 Siege Turtle. For custom files the controller
checks characteristic clips, with `ummhover` and `ummwall` taking
precedence over the glide set shared by Griffon and Skyscale. Each
actor resolves its own bank. For example, the Skimmer has `ummsprintf`
but lacks `ummrunf`. Its rider may have both. The phase is normalized
to the mount clip. See the [controls](../../README.md#mount-controls).
Movement references include the [mount introduction](https://www.guildwars2.com/en-gb/news/introduction-to-mounts-in-guild-wars-2/),
[Skyscale flight](https://wiki.guildwars2.com/wiki/Skyscale) and
[engage skills](https://wiki.guildwars2.com/wiki/Engage_skill).

Player glide loops include `uamgfallf` and `uamgfalll`. The
`wga`, `wgc`, `wwa` and `wwc` actions are exposed by clip name,
including separate intro, loop and exit phases. A selected skill
plays once at its decoded duration. The shortcut actions have fixed
preview windows. These are animation previews without profession,
targeting, damage or server-side behavior.

## Sound and cloth

The tested mount and rider MODLs reported zero soundScript IDs.
Explore maps local events to short ASND variants from the movement
AMSP 13211 and weapon AMSP 9235. Examples include grass toe contacts
11813 and 12052, water entry 10051, wing flap 12751 and sword swing
618548. XAudio2 plays each as a one-shot on a cached voice. On foot,
Explore uses ANIM foot-down markers on the primary leg pose when available,
including its stride phase offset. Other strides use distance. The remaining
actions use approximate timing. [Model Preview](filetypes.md#audio) also
supports direct AMSP markers and selected handlers.

The bgfx renderer previously rebuilt the rest surface of a direct
cloth mesh only once. In Explore, a dynamic buffer receives simulated
positions and a rebuilt tangent frame. The solver skins locked vertices
from the current local bone palette. The shader applies only the world
transform to avoid a second skinning pass. Gravity is transformed from
renderer space into the cloth attachment frame. Reset and large changes
of origin initialize all vertices against the current pose. Closing
Explore restores the original buffer. Human hair 35421 and cape 2229225
provide direct pieces for the archive test. Coarse proxy binding and
collision with the full animated body remain open.

## Explorer catalogs

The [archive comparison](explorer/README.md) lists the 536 records absent
from the local API import on build 211934. Explore scans the archive in a
worker on first use and caches the results for the editor session. It uses
the API name if present, then the readable English name from the text
manifest, then the category and ID. Filters apply independently. A leading
`#` selects an exact collectible ID. Each emote choice comes from matching
the archive's `emoc` tokens against clips on the current character rig.

The PF64 object links below are offsets within the target content data
array. A local fixup stays in the current pack. An external fixup supplies
the target pack ordinal relative to file 1282830. Both the index and the
target object's +16 type must match. The reader checks the file fixup
before resolving a model slot, including slot zero.

| Object | Link to preview or name |
| --- | --- |
| Mount skin 302 | +64 model. +48 links to type 298, whose +160 points to the family's default skin |
| Mini 48 | +48 links to species 67 and its +240 model. +72 links to item 35 and its +128 name text ID |
| Novelty 410 | +72 selects chair, instrument, held item, toy or tonic. +112 and +120 describe a local array of pointers to type 183 |
| Preview 183 | +120 can be a model slot. Groups with +40 equal to 1 use the array at +96 and count at +104 for their children |

Of 2,301 content IDs, 2,251 resolved to one or more models. The remaining
48 minis, mount skin 511 and novelty 334 stay searchable. A model reference
alone does not guarantee a usable seat or rig. Skimmer uses `ummsprintf`
when `ummrunf` is absent. Model-only previews scale the mesh bounds to fit
beside the player. A multi-model tonic lists its distinct models separately.

## Explore shaders

Entering Explore selects **Game 1:1** for the duration of the preview.
The player, equipment and companions retain their own archive material
programs. The ground uses AMAT file 184988 through the same bgfx effect
selection and submission path. Setting `CASTLEMIST_BGFX_TRACE` to a log
path captured opaque pass 0, variant 0, VS 5 and PS 81 on build 211934.
The generated mesh provides signed float
normal, tangent and bitangent vectors and two UV sets. The four color and
normal pairs come from the first terrain patch of map file 1513607.
The blend and brightness maps use the preview's own path, shoreline and
contact shadows. The ground also participates in the opaque scene capture.

This verifies use of the archive programs. The generated surface, tiling,
fog, lighting, neutral reflection cube, sky, trees and water still differ
from a live map. Missing terrain inputs select the labeled procedural
fallback. Other map preview modes are independent of Explore.

## Checking playback

Run the `movement` group in `cm_test_render.exe`. The controller tests
are independent of the archive. Set `GW2_TEST_BGFX_DAT` to the local
archive path and `GW2_TEST_TEMPLATE` to the packfile JSON for the D3D11
scene test. Set `GW2_TEST_FRAME_PREFIX` to a path prefix to keep 640 by
640 BGRA readbacks of the preview stages.
