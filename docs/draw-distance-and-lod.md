# Draw distance and level of detail in Pokémon Violet

This reference describes how Pokémon Violet 4.0.0 decides when something appears and how detailed it is drawn. It is for developers who want to change these distances, investigate pop-in or build a mod. It covers the game's own behaviour only; the settings PokiNative adds are described in [memory-hierarchy.md](memory-hierarchy.md) and [launcher.md](launcher.md).

## Overview

Several independent systems produce what a player calls "pop-in":

| System | Decides | Controlled by |
|---|---|---|
| Component sensors | When a placed object, person, sound or script loads, appears and leaves | Four distances per component |
| Streaming groups | Which sensor distances a list of repeated models gets | S, M, L or XL in the scene data |
| Combined models (CLOD) | When a distant model gives way to individual pieces | Two distances per group |
| Mesh detail | Which mesh of a model is drawn | Three distances per size class |
| Terrain tiles | How finely the ground is divided | One distance per tile level |
| Generation ranges | Where wild Pokémon and other generated objects are created and removed | A table with nine entries |
| Dither fade | How grass and trees dissolve | Begin and end distances |

A fence that suddenly appears is a sensor event. A fence that gains posts and wires is a mesh switch. Raising one distance does not affect the other.

### Scope and evidence

Findings come from the game's code, its data files and controlled replays near the `t03` gym and a mountain in `04_02`. Counts describe the individual samples. Addresses are relative to the `main` module of Violet 4.0.0 and `+0x..` offsets are in bytes; other versions and Scarlet were not checked. Distances are in the game's units, treated as metres. Statements marked *open* are not settled.

## When objects appear: component sensors

A scene object consists of components: a model, a collision body, a script, a sound and so on. Each has its own state and its own four distances. The scene object can exist while its model is absent.

### The four distances

For most small props the distances are 110 / 165 / 220 / 275 m:

| Order | Example | Meaning |
|---|---:|---|
| 1 | 110 | Closer than this: the component can activate if its scene allows it |
| 2 | 165 | Farther than this: the component becomes inactive |
| 3 | 220 | Closer than this: the model is loaded in advance |
| 4 | 275 | Farther than this: the component drops its model |

The gap between 1 and 2 is hysteresis: inside it, the previous state stays. The four values are stored separately, not derived from each other.

| State | Observed meaning |
|---:|---|
| 0 | Not loaded |
| 1 | Between unloaded and loaded |
| 2 | Loaded, inactive |
| 3 | Seen on a few loaded components; meaning open |
| 5 | Active |

Dropping the model clears the component's references. The game can still keep the asset cached.

### How the distance is measured

`distance = length(camera - scene position) - offset`

- The position is a reference point of the scene object, often the model's origin. It is not the nearest visible point.
- The offset is a value from the scene data. It is zero for many props. Of 341 objects with a 110/165/220/275 component, 120 had a positive offset. How the authors chose it is open.
- The model's size is not considered. The fence around the gym is about 60 x 80 m with a zero offset, so it appears at 110 m from its centre even when its edge is much closer.

An object is not necessarily checked every frame. The fence was checked every six frames, so changes can come a few frames late.

### The scene gate

Before checking components, the game compares the scene's distance with a gate derived mainly from the outer distances of its components. Beyond the gate, a scene whose components are all unloaded is skipped entirely. Among 349 model components with a first distance of 110 m, the gate was 360 m for 255 and 275 m for 94. Raising only a component's distances past the gate therefore has no effect.

### Known distance sets

In a separate field capture, 13 `itemball_` scenes each had a ball and a light effect using 55/75/95/115 m, plus an event using 300/320/340/360 m. Six sea effect components also used the shorter distances, so the numbers alone cannot identify pickups.

One replay covered 3,338 components on 1,082 scene objects:

| Distances 1 / 2 (m) | Distances 3 / 4 (m) | Components | Used by |
|---|---|---:|---|
| 30 / 40 | 50 / 60 | 328 | Tree reaction scripts and their triggers |
| 47.5 / 49.5 | 67.5 / 69.5 | 168 | Town people and placed Pokémon |
| 50 / 55 | 95 / 105 | 27 | Pokémon Center staff, shopkeepers, machines, music |
| 55 / 75 | 95 / 115 | 30 | Item balls and their particles |
| 110 / 165 | 220 / 275 | 545 | Trainers, small props, hedges, shrubs, placed grass, leaf particles, tree sounds |
| 150 / 160 | 220 / 230 | 14 | Sounds: rain on roofs, flags, trees |
| 200 / 300 | 400 / 500 | 2 | Pokémon Center lighting |
| 300 / 320 | 340 / 360 | 1,853 | Collision-related components |
| 550 / 605 | 660 / 715 | 192 | Buildings, doors, cliffs, waterfall effects, torches |
| 660 / 715 | 770 / 825 | 4 | Sounds: flag, river, wind |
| 1,000 / 1,200 | 1,400 / 1,600 | 45 | Pokémon Center buildings and monitors |
| 1,760 / 1,815 | 1,870 / 1,925 | 50 | Cliffs, lighthouse parts, base flags, cloud effects |
| 3,025 / 3,080 | 3,135 / 3,190 | 75 | Mountains, caves, bridges, windmills |
| 999,999 (all) | 999,999 (all) | 2 | `HikoNushiActor` and its Pokémon setup |
| 9,999,999 (all) | 9,999,999 (all) | 3 | `HaganeNushiActor`, its Pokémon setup and particles |

Six more sets appear only in the savestate; their behaviour in play was not observed:

| Distances 1 / 2 (m) | Distances 3 / 4 (m) | Components | Used by |
|---|---|---:|---|
| 50 / 100 | 200 / 400 | 59 | Side-event people, five placed Pokémon, rewards |
| 200 / 210 | 250 / 260 | 7 | Rock event |
| 300 / 310 | 400 / 410 | 24 | Dragon event |
| 300 / 355 | 410 / 465 | 34 | Base barricades and eight people |
| 400 / 450 | 480 / 500 | 49 | Keep-out walls and triggers |
| 1,000 / 1,010 | 1,050 / 1,060 | 13 | Ground event: Pokémon, roar, smoke |

Components of different kinds share a set. Scaling every 110/165 entry would also change trainers, scripts and sounds, so a change has to select components by type.

### Streaming groups

Repeated models such as vegetation, props and building parts are placed through instance lists (`.trins`). The path of each list names one of four groups. All 358 lists in the savestate followed this mapping:

| Path contains | Distances 1 / 2 (m) | Distances 3 / 4 (m) | Lists |
|---|---:|---:|---:|
| `streaming_s_` | 110 / 165 | 220 / 275 | 285 |
| `streaming_m_` | 550 / 605 | 660 / 715 | 62 |
| `streaming_l_` | 1,760 / 1,815 | 1,870 / 1,925 | 10 |
| `streaming_xl_` | 3,025 / 3,080 | 3,135 / 3,190 | 1 |

The group is separate from the size classes used for mesh detail, and neither model size nor group extent predicts it. A house in group M and the flowers on it in group S share an origin, so the flowers appear about 440 m later. Some models occur in both S and M in different scenes. How the authors chose the group is open. [Appendix A](#appendix-a-models-in-the-m-l-and-xl-groups) lists the models found in the larger groups.

## When a whole group changes shape: combined models (CLOD)

A mountain can look like one object from a distance. Up close, the game draws several separate cliffs in its place. The group has its own reference point and two distances: one for switching to the pieces on approach and one for returning to the combined model on departure. Between them the previous choice persists. These thresholds do not describe a fade.

The mountain replay started 481 m from the centre of `04_02_clod002_far_cliff`. All seven cliff components already held model references. Their sensor profile matched M (550/605/660/715 m), and their bounding spheres spanned mesh classes M and L. The group switched to the pieces at 480 m and back at 500 m. Each piece measures its own sensor distance from a different point, so these numbers cannot be read as a single sequence of camera positions.

| Group in the mountain save | Member activation profile | Approach / departure |
|---|---:|---:|
| `04_02_clod002_far_cliff` | 550 m | 480 / 500 m |
| `c01_both_01_clod002` (cliffs) | 550 m | 350 / 370 m |
| `c01_both_01_clod005` (buildings) | 550 m | 230 / 240 m |
| `c01_both_01_clod006` (buildings) | 550 m | 300 / 320 m |

The snapshot contained 205 groups with readable distant models and 37 distance pairs. Of these, 119 used 480/500 m. Member models could be matched in 58 groups: 54 had a 550 m activation profile, two had 1,760 m and two had 325 m. Matching a distance profile does not establish that a scene uses a named streaming list. Whether all four streaming classes participate remains open.

In a controlled replay, increasing cliff activation from 550 to 825 m alone left the ridge largely unchanged. Moving the group's thresholds to 600/620 m exposed the detailed ridge at the starting position. A neighbouring group had no model references for its three pieces. Switching early without checking the pieces risks gaps.

`main+0x20bfd08` compares squared 3D distance from `CLODEntity +0xe0` with `+0x80c` on approach and `+0x808` on departure. The cached member handles start at `+0x8b8`. The callback at `main+0x20c12c8` changes the scene mask at `+0x438` and recomputes the flag at `+0x430` checked by the component sensor. Mesh selection below still applies to the individual models.

## Which mesh is drawn: mesh detail

A model can have several meshes. The game requests level 0 (finest) to 3 (coarsest) from three distances D1, D2 and D3:

| Distance | Requested level |
|---|---:|
| Below D1 | 0 |
| D1 to below D2 | 1 |
| D2 to below D3 | 2 |
| D3 and beyond | 3 |

The request is limited to the levels the model has. With three meshes, level 3 becomes level 2, so **D3 does not hide the model**.

### The distance table

The setting `trinity_ModelLodSetting` holds three entries. `field_graphic` adds seven size classes:

| Entry | Radius below (m) | D1 | D2 | D3 |
|---|---:|---:|---:|---:|
| `pokemon` | | 10 | 20 | 30 |
| `chara_model` (people) | | 8 | 15 | 30 |
| `field_graphic` (no class fits) | | 20 | 40 | 60 |
| `field_graphic_xxs` | 2 | 30 | 40 | 60 |
| `field_graphic_xs` | 5 | 40 | 80 | 100 |
| `field_graphic_s` | 25 | 80 | 150 | 250 |
| `field_graphic_m` | 60 | 100 | 200 | 300 |
| `field_graphic_l` | 200 | 180 | 280 | 400 |
| `field_graphic_xl` | 350 | 350 | 500 | 1,000 |
| `field_graphic_xxl` | 1,000 | 650 | 900 | 1,500 |

The first class whose limit is strictly larger than the bounding-sphere radius wins: a radius of exactly 5 is class S. From 1,000 m on, the `field_graphic` entry itself applies. Tests on both sides of all seven limits confirmed this.

Not every model uses the size classes. A model can also name an entry or carry its own distances; 230/300/400 and 450/600/1,000 were observed. An engine-wide multiplier per distance and profile applies on top and was 1 in the savestate.

### Which sphere counts

- **Ordinary models:** the class comes from the radius of the model's bounding sphere, the distance from the camera to the sphere's centre.
- **Instance groups:** a second sphere supplies the radius for the class, while the distance is measured to the group's sphere minus the group's radius. A wide group of tiny plants therefore gets the smallest class, but counts as near while the camera is inside it. All 84 instance lists that could be matched used this path.

### Delay when switching

The requested mesh may not be loaded yet, and the old mesh stays until it is. In one trace, a lamp post requested its next level at 78.5 m and switched at 74.8 m. In a rendered walk, posts and fence switched 7 to 9% farther away when leaving than when approaching. The loading delay explains part of this difference; the selection itself has no separate distance for leaving.

### Effect of changing the table

- Changing D1 or D2 of class XS moved the mesh switch of a lamp post as expected.
- Raising the whole table sharpened distant walls, mountains, ground and rocks in play. Trees, fences and houses did not gain detail earlier, and nothing appeared earlier.

## Terrain

The ground is a quadtree of square tiles, 500 m wide at the coarsest level. A tile splits into four smaller ones while the camera is close enough. The coarsest level always splits.

A tile splits when `camera distance - half the tile's diagonal < base + table[level]`. The base is 25 m and the table, coarsest level first, is:

| Table value (m) | With the base (m) |
|---:|---:|
| 994.37 | 1,019.37 |
| 464.04 | 489.04 |
| 198.87 | 223.87 |
| 66.29 | 91.29 |
| 0 | 25 |

Each value adds 1.5 tile diagonals of the next finer level to the one below it. The tile list for the GPU and the terrain vertex shader use the same sums, so a change should cover both. Doubling only the shader values turned much of the ground black.

Tiles appear to share one vertex grid: a tracked draw kept its vertex buffer and 1,536 indices while its tile size changed. A finer tile then covers less ground with the same number of triangles, so keeping fine tiles farther out raises the tile count. The tile list has room for 4,096 entries.

The setting `trinity_TerrainStreamingSetting` additionally holds `terrainGridSize`, `terrainSearchRadius`, `terrainUnloadRadius` and `terrainMaxUpdateCount`. Their effect is *open*. Far terrain also exists as ordinary models (`clod_far...`).

## People

- Town people and placed Pokémon use the sensor distances 47.5 / 49.5 / 67.5 / 69.5 m for script, character and Pokémon setup alike. The 2 m gap between appearing and leaving is much narrower than the 55 m of small props.
- Trainers use 110 / 165 m, Pokémon Center staff 50 / 55 m.
- At most 12 town people are shown at once. The people manager holds this limit.
- The mesh detail of people follows `chara_model` (8/15/30 m).

## Wild Pokémon

Wild Pokémon are not placed objects and no sensor set was found for them. They are created around the player according to `world/data/system/object_generation_range`, which has nine entries:

| Index | Type | Created at (m) | Removed at (m) | Most at once |
|---:|---:|---|---|---:|
| 0 | 5 | 100 | 120 | |
| 1 | 2 | 500 | 600 | |
| 2 | 1 | 25 to 40 | 45 | 15 |
| 3 | 7 | up to 50 | | 12 |
| 4 | 8 | | | 5 |
| 5 | 3 | | | |
| 6 | 4 | 30 | 40 | |
| 7 | | | | 10 |
| 8 | 6 | | | 3 |

Empty cells are not set in the file. Type 1 is wild Pokémon; the other types are *open*.

The active Lua manager stores the type 1 limit, near distance, far distance and squared removal distance in array slots 3–6. In both field snapshots these were 15, 25, 40 and 2025 (45 m squared). The VM read these slots during play.

- Raising only the creation distance did not make Pokémon visibly appear earlier. Raising the `pokemon` mesh distances (last value 30 m) as well did.
- Scaling every entry made houses disappear, so the other types include more than Pokémon.

## Grass and trees

In the ridge snapshot, 311 terrain tree render objects belonged to 69 groups. The visibility checks at `main+0x20df740` and `main+0x20df8a4` read an 800 m range before accounting for the bounding sphere. Loaded terrain still limits which groups are available.

The tree mesh selector at `main+0x2a641e0` reads three distances at `+0x7f4`, `+0x7f8` and `+0x7fc`. In that sample 303 objects used 50/300/500 m and eight used 150/250/350 m. These values also feed the instance renderer. Two bush models with tree-like names followed the ordinary mesh path.

- **Trees:** reaction to touch (30/40 m), collision (300/320 m), sound (110/165 m) and model have separate sensors. A tree's reaction distance says nothing about when it appears.
- **Placed grass:** the named `main_grass` models use 110/165 m, usually with an offset.
- **Ground grass:** drawn by its own shader. What limits its distance is *open*.

The file `field_dither_fade` sets where grass and trees dissolve:

| Fade | Begin (m) | End (m) |
|---|---:|---:|
| Grass, near the camera | 0.6 | 3.2 |
| Trees, near the camera | 0 | 5 |
| Trees, far | 10,000 | 10,000 |

There is no far value for grass. A separate file, `model_dither_fade_default_param`, holds 75/90 m as its far fade, but multiplying it by eight changed nothing visible.

## Example: approaching a gym

Measured while walking towards the gym in `t03` and back. Distances are from the camera to the model's origin.

| Event | Approaching (m) | Leaving (m) |
|---|---:|---:|
| Lamp post A appears | 106.3 | Still visible at 113.5 |
| Fence appears | 103.6 | Still visible at 112.9 |
| Fence switches mesh | 94.5 | 101.9 |
| Lamp post A, medium mesh | 75.5 | 81.4 |
| Lamp post B, fine mesh | 38.0 | 40.8 |

The lamp posts have a radius of 4.44 m (class XS: 40/80/100) and the fence 50.15 m (class M: 100/200/300). Both appear at the same 110 m sensor distance despite their different sizes.

## Open questions

- What the ground grass distance depends on
- What the terrain streaming radii control
- How sensor offsets and streaming groups were chosen
- What generation types other than 1 create
- Which distances control shadows

## Developer reference

### Functions

| Address in `main` | Role |
|---|---|
| `+0xc3e3c4` | Scene update: computes the distance, checks the gate, calls each component's sensor |
| `+0x2a61328` | Component sensor: compares the four distances and changes the state |
| `+0xd5af00` | Computes the scene gate |
| `+0xcf6428` | Reads the sensor offset from the scene data |
| `+0xb6ee7c` | Compares the requested mesh level with the levels that are ready |
| `+0xb6f280` | Limits the request to the model's level count |
| `+0xb6f5d0` | Handles a forced level, otherwise calls the selector |
| `+0xb87474` | Mesh level selector |
| `+0xb87f80` | Finds the size class for a radius |
| `+0xc4fbc0` | Terrain update: stores the base distance, starts the split pass |
| `+0xb5a974` | Walks the terrain quadtree and marks splits |
| `+0x208b038` | Terrain split test |
| `+0xb7ae24` | Writes the terrain tile list |
| `+0x1510008` | Reads `trinity_TerrainStreamingSetting` |

### Scene object (vtable `main+0x44a4b90`)

| Offset | Content |
|---|---|
| `+0xc0` | Scale, three floats |
| `+0x370` | Pointer to the name |
| `+0x638`, `+0x640` | Begin and end of the component list, 32 bytes per entry |
| `+0x72c` | Gate distance |
| `+0x730` | Current distance |
| `+0x740` | Reference position |
| `+0x7b0` | Sensor offset |
| `+0x7c3` | Set when all components are unloaded |

### Component

| Offset | Content |
|---|---|
| `+0x10`, `+0x18` | Name pointer and length |
| `+0x28` | State |
| `+0x30` | Pointer to the four distances in use |
| `+0x48` | Sensor function |
| `+0xd0` | Model components: source data; its first field is the `.trmdl` path, readable before the model loads |
| `+0x308` | Model components: the loaded model |

| Component type | Vtable in `main` |
|---|---|
| Model | `+0x44a1f38` |
| Instance list | `+0x44a2ba0` |
| Particles | `+0x44a2b00` |
| Script | `+0x44a2ab0` |
| Character creation | `+0x44a2940` |
| Pokémon setup | `+0x4445240` |
| Collision-related | `+0x449f5f0` |
| Sound generator | `+0x4501dd0` |

Collision-related components also hold a pointer at `+0x38`; the distances in use are the ones at `+0x30`.

### Model (vtable `main+0x44d1c88`)

| Offset | Content |
|---|---|
| `+0x48` | Name pointer |
| `+0x158` | Number of mesh levels |
| `+0x2e0`, `+0x2f0` | Bounding box, minimum and maximum |
| `+0x300`, `+0x30c` | Bounding sphere, centre and radius |

The same sphere is stored in field 6 of the `.trmdl` root table. All 303 loaded models matched it exactly. The size in the world is the radius times the largest scale of the scene object.

### Mesh detail manager (vtable `main+0x44a00b8`)

To reach it, read the pointer at `main+0x46d4e00`, dereference it once more, then follow `+0x38` and `+0x50`.

| Offset | Content |
|---|---|
| `+0x30` | Entry map; its first node is at map `+0x38` |
| `+0x90` | Multipliers, three floats per profile |
| `+0xc0` | Active profile |

| Offset in a node | Content |
|---|---|
| `+0x00` | Next node |
| `+0x18`, `+0x20` | Name pointer and length |
| `+0x58` | D1, D2, D3 |
| `+0x68`, `+0x70` | Begin and end of the size classes, 24 bytes each: radius limit at `+0x8`, D1 to D3 at `+0xc` |

### Terrain object (vtable `main+0x449d098`)

| Offset | Content |
|---|---|
| `+0x30` | Pointer to the split test |
| `+0xb8`, `+0xc0` | Begin and end of the distance table |
| `+0xf0` | Base distance, written every frame |
| `+0x100` | Size of the coarsest tile |

### People manager (vtable `main+0x4468fd8`)

The pointer at `main+0x473af30` leads to it. The limit on town people is a 32-bit integer at `+0xe8`.

### Wild Pokémon entry

Offsets in the unpacked `object_generation_range` file (312 bytes):

| Offset | Content |
|---|---|
| `+0xd4`, `+0xd8` | Nearest and farthest creation distance |
| `+0xdc`, `+0xe0` | Nearest and farthest removal distance |
| `+0xe4` | Most at once |

## Appendix A: models in the M, L and XL groups

The savestate has 73 such lists with 68 different models. Names start with `objects_un_` unless they already begin with `ground_` or `objects_`. Braces list alternatives.

**M (57 models)**

```text
base_barricade04 base_board01 base_flag02_dark base_house01
base_house01_{option,slope01,stand02,stand03}
base_ministage02 base_stage01 base_stage01_frame base_step02
c01bridgegate01_tower c01newcity1building01_s0 c01newcity1building02_{r1s1,s1}
c01newcity1building04_first_{r1s0,r1s1,wa1,wa2,wa3,wc1}
c01newcity1building04_second_{r1s0,r1s1,s0,wa1,wa3}
c01newcity1building05 c01newcity1test01_left_s1
c01oldcity1building02_r2s1 c01oldcity1building04_s0 c03building01 c03building02_shop
ground_un_region00_com_cliff{02,05} ground_un_region12_com_cliffrock02_01
objects_a_w09_colorfulflag{01,02} parking02
plan_ruin01_crosswall_{l01,l04,s01} plan_ruin01_pillar01
plan_ruin01_wall_{end_l02,l01,l04} plan_ruin02_arch_l01 plan_ruin02_crosswall_l02
ruin01_tower02 t01fence01 t03house01 t03pool01 t03shop01 t06pavement01
t09house01 t09house02 t09shop01
```

**L (10 models)**

```text
base_flag01_dark base_flag01_dark_base base_flag01_fighting base_flag01_fighting_base
base_flag01_poison base_flag01_poison_base bridge01_04 c03searchlight01
ground_un_sea_cliff04 ground_un_sea_cliff05
```

**XL (1 model)**

```text
bridge01_02
```
