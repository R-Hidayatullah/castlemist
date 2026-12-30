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
above the root for the S variant and 34 for F. Explore uses the directional
ground rules above, turning the character for diagonals. It uses the
surface stroke on top and directional clips plus vertical controls below.
It uses a custom height field and ballistic jump, with the water plane at
render Y = 0. During locomotion changes the preview blends the last
displayed local bone transforms into the next clip over 140 ms, taking
the shorter quaternion arc. The fade length is a preview choice. No
client process is needed.

Raptor 1749836 and Springer 1750673 expose `actionpoint:MountA` and
their own `umm` tracks. Explore synchronizes the rider to the mount's clip
phase and follows the animated socket position, keeping the rider upright.
Some furniture has a bare `MountA` joint. The chair feature uses these
seats with the character's chair clips. Seat orientation, character scale
and missing or differently named sockets can affect fit. The mini follows
a trailing target on terrain or water with its own pose clock. Rabbit
26096 and cat 2418392 both have ground and swim clips. Custom
models use file IDs directly. The preview has no account unlock checks,
movement abilities, collision against props or scripted novelty behavior.

## Checking playback

Run the `movement` group in `cm_test_render.exe`. The controller tests
are independent of the archive. Set `GW2_TEST_BGFX_DAT` to the local
archive path and `GW2_TEST_TEMPLATE` to the packfile JSON for the D3D11
scene test. Set `GW2_TEST_FRAME_PREFIX` to a path prefix to keep 640 by
640 BGRA readbacks of the preview stages.
