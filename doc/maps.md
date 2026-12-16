# Maps

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · **Maps** · [Updates and network](updates-and-network.md)

`--type map` writes a map's world geometry, static models, entities, lights, sky and terrain (what
each game gives: [Games](games.md#notes-kind-by-kind)).

## Where a map goes

In the GUI, **Map format** picks one destination for a map (each choice names its files), and
the line under it, **Writes:**, lists the files the current settings write. From the command
line, `--target blender|radiant|bo3-modtools|bo3-usermap` sets the same, or the options below.
Every destination also writes the `.glb`, its `<map>_import.py`, `<map>.materials.json` (not with
`--map-textures none`) and the map's entities, `<map>.map_ents`. After an export, the Load Game panel says what each map wrote
and what else is available (Radiant `.map`, Cast scene, collision, navmesh) with the setting
that writes it. The search box at the top of the panel's settings finds a setting by its name,
its values, the files it writes or another word for it (`.map`, `d3dbsp`, `entities`, `navmesh`).

| Destination (GUI) | Command line | What is written |
|---|---|---|
| Blender (.glb + import script) | (default) | a `.glb` and `<map>_import.py`; also a Cast scene with `--map-cast on` (`<map>.cast`, `models/<model>.cast`) |
| Radiant (.map + XMODEL_EXPORT, GDT) | `--target radiant` (`--map-radiant on --material-gdt on`) | `<map>.map` (the clip map's brushes, the entities, misc_model placements) and `<map>_radiant/` (the world and models as XMODEL_EXPORT, a GDT) |
| Black Ops III Mod Tools (.map, .gdt into the tree) | `--target bo3-modtools` (`--map-radiant on --mod-tools on`) | the same, written into the Mod Tools tree ([Export formats](export-formats.md#black-ops-iii-mod-tools)) |
| Black Ops III usermap (zm_&lt;map&gt;, built) | `--target bo3-usermap`, or `--bo3-usermap create\|build` with the two above | a usermap around the map, as the Mod Tools launcher makes one (`usermaps/zm_<map>/`, `map_source/zm/zm_<map>.map` holding the map as a prefab; one already there is kept); `build` then compiles, lights and links it (minutes) |

- `--map-collision on` also writes the map's collision as `<map>_collision.json` (the clip map's
  brushes, brush models, triggers and triangles, each with its game's contents), for navigation and
  top-down tools.
- `--map-navmesh on` (Black Ops III, Black Ops 4) also writes the AI's navigation mesh as
  `<map>_navmesh.json`: see [AI navigation mesh](#ai-navigation-mesh).
- A Black Ops III map always carries the level's baked probe lighting (Black Ops II: its lightmaps),
  with nothing to set in the GUI. On the command line, `--map-lighting off` leaves it out and
  `--map-lighting raw` also writes the game's volumes: see [Baked lighting](#baked-lighting-black-ops-iii).
- `--map-textures full|2k|1k|none`: the textures as they are, or those larger than 2K/1K copied
  smaller beside the map. See [Geometry only](#geometry-only) for `none`.
- `--bo3-usermap-debug prone|cull|both` adds in-game diagnostics to a usermap (where prone fails,
  which models are culled).

### Questions

- **Can I get a `.map` or a `.d3dbsp`?** A `.map`, yes: **Map format > Radiant** (`--target radiant`)
  writes `<map>.map`, the Radiant source with the clip map's brushes, the entities and the model
  placements, and its models as XMODEL_EXPORT with a GDT. A compiled `.d3dbsp` (or a level's fast
  file) is not written: it is what a game's map compiler builds from that `.map` (for Black Ops III,
  **Black Ops III usermap** compiles, lights and links it in the Mod Tools).
- **Where are the map's entities?** In `<map>.map_ents` beside the `.glb`, written by every map
  export whose game keeps an entity string: that string as the game stores it. The
  Radiant `.map` holds them too, as its entities. Black Ops 6 and 7 also have a **Map entities**
  kind (a TSV per zone).

## Geometry only

`--map-textures none` (GUI: **Map texture size > None (geometry only)**) writes the map without
reading or writing an image: the `.glb` holds the world, the placed models and the lights, with
untextured materials that keep their names, and no `.materials.json` is written. The
`.map_ents` and, with `--map-collision on` and `--map-navmesh on`, `<map>_collision.json` and
`<map>_navmesh.json` are written as usual. It is for
top-down renders, navigation and other tools that need only the shapes. Black Ops 4's zm_towers
takes 33 s this way, against about 3.5 minutes with `--map-textures 1k`.

In this `.glb`, each node's `extras.kind` says what it is. Blender shows it as the object's
`kind` property:

| `kind` | What it is |
|---|---|
| `world` | the level's own geometry (BSP) |
| `brushmodel` | one of its brush models (doors, movers) |
| `model` | a placed model (static, dynamic or splined) |
| `sky` | the sky model |

## Baked lighting (Black Ops II)

Black Ops II lights its world surfaces with baked lightmaps. A map export keeps them as data:

- each world surface's **lightmap UV** is the custom attribute `_LIGHTMAP_UV` (glTF `TEXCOORD_1`..
  stay the material layers' UVs) and its lightmap's number is the primitive's `extras.lightmap`
  (a material drawn over two lightmaps is one mesh with a primitive per lightmap);
- each lightmap's three pages are images beside the map, in `textures/`:
  `<map>_lightmap<N>_ambient.hdr` and `<map>_lightmap<N>_highlight.hdr` (HDR colours, linear:
  the game's `rgb / a`, typically 0 to 30), `<map>_lightmap<N>_direction.png` (the dominant light's
  direction in world space, Z up, stored as `rgb * 2 - 1`);
- the scene's `extras.lightmaps` names those files and the game's decode: diffuse light =
  `ambient + highlight * saturate(dot(direction, normal))`, then colour = linear albedo x diffuse x
  the exposure. The game's exposure (`hdrControl0`) is a run-time setting, not stored in the map;
- the scene's `extras.reflection_probes` lists the reflection probes: where each was captured
  (game space) and its cube image. With `--image-format dds` a probe is a cube DDS (six faces,
  all mips: `*reflection_probe<N>`, BC3, HDR as `rgb / a`); PNG and TGA hold its first face only.

The Blender import script adds a **Lightmap** UV map and a `graywolf_lightmap` attribute (the
lightmap's number + 1, 0 for none) to the world objects, and lights the world's materials by them:
a node group **GrayWolf Lightmap** decodes the pages as above, and each material emits its base
colour times that light (`LIGHTMAP_EXPOSURE`, default 1, sets the emission strength). It is an
approximation of the game's shader (no specular from the probes). `BAKED_LIGHT = False` at the top
of `<map>_import.py` (or `blender -P <map>_import.py -- --baked-light off`) keeps the data without
wiring it; the same switch covers Black Ops III's baked light. Cast and Radiant exports do not
carry the lightmaps. Black Ops III has no lightmaps (its world is lit by probe volumes), nor do the
other games yet.

The lightmaps hold the sky's light and the other baked lights, not the sun's: the game draws the
sun as a primary light at run time, with its shadows (on mp_nuketown_2020 the lightmaps' dominant
directions are blue sky light, not the sun's direction). The sun is the map's sun primary light,
which the import script turns into a **sun** lamp: see [The sun](#the-sun).

The report counts `map_lightmaps`, `map_lightmap_pages` and `map_lightmapped_surfaces`.

## Scriptables and their states

A scriptable is an object the game's scripts drive: a prop that breaks, a station, a building the
player upgrades. Black Ops 7 and Modern Warfare 4 place each scriptable's models where the map puts
it. When its states show different models (Black Ops 7's breakable props, intact and broken;
Modern Warfare 4's DMZ FOB buildings: printer, communication, store, character tent, gun benches,
stash, boss board, one composite model per upgrade level and a Blackcell version of each), the
scriptable is a node `scriptable_<K>` holding one node per state, named after it (`level_0` ..
`level_5`, `level_0_blackcell`.., else the composite model's name, else `state_<n>`):

- each composite model is assembled: its parts placed by their own position and rotation around
  the building's origin;
- the highest regular (not Blackcell) level is shown (a scriptable whose states are not levels:
  its first, the prop before it breaks) and the other states hidden. glTF has no
  hidden flag: those nodes carry `extras.hidden` (and `extras.kind` `scriptable` or `state`). The
  import script puts each scriptable in a collection under `scriptables`, one collection per state,
  a hidden state's eye closed: open it to see that level. This is not the player's saved progress,
  which a map's files do not hold;
- a Cast scene and a Radiant map, which have no hidden flag, hold the shown state only (the other
  levels would overlap it).

The report counts them: `map_scriptables_with_states`, `map_scriptable_states` (and
`_hidden`), `map_composite_parts`.

## AI navigation mesh

`--map-navmesh on` (GUI: **Map navmesh**) writes `<map>_navmesh.json` beside the `.glb`: the
navigation mesh the zombies and bots walk on, read from the map's `navmesh` and `navvolume`
assets (Havok AI: Black Ops 4's SDK 2017.2 tagfiles, Black Ops III's hk_2014.2 packfiles). It
covers more than the players' area: the spaces behind the
windows, the spawn closets, the off-map routes. Positions are in the `.map_ents` frame and the
`.glb` meshes' own (Z up, inches; the `.glb` root node turns them into glTF's Y up and metres). On
zm_towers the faces lie 0.3 inch above the drawn floors at the median and every path node is over a
face; on Black Ops III's zm_genesis, zm_stalingrad and zm_factory 0 to 0.4 inch, and all but one
path node of each over a face. Other games write no file.

```
{"format": "graywolf-navmesh", "version": 1, "map": "zm_towers", "units_per_havok_unit": 39.37,
 "meshes": [{
   "asset": "navmesh", "instance": 0, "buffer": 2, "havok_sdk": "20170200",
   "aabb": [[x, y, z], [x, y, z]], "flags": 0, "face_data_stride": 2, "edge_data_stride": 1,
   "vertices": [[x, y, z], ...],
   "faces": [{"v": [vertex, ...], "n": [face or -1, ...], "e": 0, "island": 0, "cluster": 54,
              "data": [1179649, -1], "user_edges": [16719]}, ...],
   "islands": [508, 1287, ...],
   "edges": {"fields": ["a", "b", "face", "opposite_edge", "opposite_face", "opposite_section",
                        "flags", "cost", "data"],
             "rows": [[128, 219, 0, 10347, 2760, 0, 4, 0, [0]], ...]},
   "streaming_sets": [],
   "settings": {"character_height": 72, "max_step_height": 18, "max_walkable_slope_deg": 46, ...},
   "clusters": {"positions": [[x, y, z], ...], "edges": [[from, to, cost, flags], ...]},
   "points": [{"buffer": 5, "points": [[x, y, z], ...]}],
   "strings": ["{\"movingPlatformCarvers\": []}"]}],
 "volumes": [{"asset": "navvolume", "instance": 0, "buffer": 1, "aabb": [...],
              "cells": [{"min": [x, y, z], "max": [x, y, z], "n": [cell, ...], "data": 0}, ...]}],
 "other": []}
```

- A face is a convex polygon: `v` its vertices in Havok's order, `n` the face across each of its
  edges (`v[i]` to `v[i+1]`; -1 a border, -2 a face of another section), `e` its first edge row.
- `island`: the faces joined by shared edges, numbered; `islands` holds each one's face count.
  Islands are joined only by user edges: the traversals (mantles, jumps, windows). A small island
  reached by user edges alone is often a zombie-only space (a spawn closet, an off-map route).
- `edges.rows`: every edge, the faces' own then the user edges, `face` the face it belongs to.
  `flags` are Havok's edge flags: 0x10 a user edge (a traversal; its `opposite_face` the face it
  leads to, `cost` its length), 0x4 set on every edge of zm_towers. `data` is the game's
  value per edge: on zm_towers 0 for ordinary edges and the traversal's number (0-245) for user ones.
- `data` per face (`face_data_stride` values) is the game's own, kept as read. On zm_towers the
  first is a bit set (0x1, 0x20000 and 0x100000 always; 0x40000 and 0x80000 on some faces, their
  meaning not known; 0x80 on 173 small faces at the doors and zone volumes: 20 of the 21
  `zombie_door` triggers are within 100 inches of one), the second -1 or a range `last << 16 | first` into a
  table of 4734 points in the map's `gameworld` asset (not written).
- `clusters`: Havok's coarse graph over the mesh (a face's `cluster`), costs in inches.
- `points`: a list of positions the asset also holds (zm_towers: 375, beside its traversals and
  path nodes; not identified).
- `volumes`: the nav volumes (the flying AI's space), boxes of cells and their neighbours.
- Black Ops III: the mesh has no user edges of its own (every edge's `flags` 4, every face's
  `data` `[1, 0]`); its traversals are in `user_edge_pairs`, which the game adds to the mesh when
  it loads it: `{"a": [two points], "b": [two points], "face_a", "face_b", "data": [2 values],
  "cost", "direction"}`, the edge on `face_a` joined to the one on `face_b` (`cost` about their
  distance, in inches). zm_genesis has 140 (110 of them between two islands). No `settings`
  (the generation settings are not read).

## Baked lighting (Black Ops III)

Black Ops III has no lightmaps: a map's light is baked into probe volumes (3D BC6H textures, an
ambient cube per texel for each of the six axis directions) and a cube-map array of reflection
probes. Every map export (GUI and command line) evaluates them as the game's deferred shader does
and writes the result into the `.glb` (`--map-lighting on`, the default; `--map-lighting off` on
the command line leaves it out):

- every world vertex gets `_BAKED_LIGHT`, a FLOAT VEC3 attribute: the irradiance its normal
  receives, linear RGB, in the game's own units: their scale differs from map to map (zm_prototype's
  floors 2 to 25, zm_factory's about a thousand times less), so a viewer exposes them (the
  Blender script below does it as the game's camera would, see [Exposure](#exposure-black-ops-iii));
- every world vertex also gets `_PROBE_EXPOSURE`, a FLOAT scalar: the probes' exposure there (the
  game's exposure reference, weighted as the light is);
- every placed model's node gets `extras.baked_light_cube`: 18 floats, the ambient cube at the
  centre of its bounds (+X, -X, +Y, -Y, +Z, -Z of the map's Z-up frame, RGB each). A model's own
  vertices have no attribute: its light is `Σ n_k² · face(sign n_k)` for a world normal n; and
  `extras.baked_light_exposure`: the probes' exposure there, then that point (x, y, z, game units);
- the scene's `extras.baked_light` says where it came from (volume, the lighting `state` read and
  the `states` the map has data for, atlas size, probes) and, under `exposure`, the state's EV
  values (`evcmp`, `evmin`, `evmax`), each probe's exposure (`probe_exposure`, the global probe
  first) and the map's `volume_exposure` boxes (`volumes`: origin, planes, the EV values they set,
  priority, banks, blend distances).

**Lighting states.** A level's lighting volume has four states; most maps have data for state 0
only (the light as the level loads), zm_factory (The Giant) for states 0 and 1, which its script
switches between. `--map-lighting-state <n>` (command line, default 0) bakes state n (a state
without data: a warning, and state 0); `--map-lighting-state all` writes one `.glb` per state
with data, `<map>.glb` for the first and `<map>_state<n>.glb` (with its import script) for the
others, and skips the states without data (`map_light_states_dummy` in the report).

`--map-lighting raw` also writes `<map>_lighting/`: the game's own volumes
(`probe_volume_x.dds`, `_y`, `_z`: 3D BC6H, the positive directions in the first half of the depth,
the negative ones in the second), the reflection probes (`reflection_probes.dds`, a BC6H cube array, all
levels) and `probes.json` (each probe's box, axes, atlas placement, exposure and attenuation boxes:
what is needed to sample them; the state read, the states with data and the exposure data as in
the scene's extras). It is for the command line only; `on` writes none of it.

The Blender import script shows the light: each material's emission becomes its colour times the
baked light (the world's `BakedLight` colour attribute, a model's `baked_*` attributes), exposed
as below (`BAKED_LIGHT = False`, or `-- --baked-light off` on Blender's command line, keeps the
data without wiring it, for Black Ops II's lightmaps too). The map's sun adds its direct light on
top: see [The sun](#the-sun).

### Exposure (Black Ops III)

The baked light spans a huge range (on Kino der Toten the street is about 600 times brighter than
the theatre's inside); the game's camera adapts to where it stands. The import script's `EXPOSURE`
(or `blender -P <map>_import.py -- --exposure local|median|off`) chooses:

- `local` (the default): each place is exposed as the game's camera would expose it there. The
  key `A = clamp(2^evcmp · L, 0.18 · 2^(evmin − 3), 0.18 · 2^(evmax − 3))` is taken at each vertex
  (a model: at its centre) from the probes' exposure `L` there and the state's EV values, or those
  of the `volume_exposure` box holding it (bank `EXPOSURE_BANK`, default 1, the highest priority
  last, blended over its blend distances); the light is shown as `0.18 · light / A`. Dark rooms
  stay dark and bright streets bright, within the map's EV limits, as in the game;
- `median`: the light divided by the world's median (one exposure for the whole map; a map
  exported before this data existed falls back to it);
- `off`: the light as stored.

`BAKED_LIGHT_SCALE` multiplies the result (with `median`, it replaces the median's scale). `local`
approximates the game: no frame metering (the game nudges the exposure by up to 1 EV from what is
on screen), no adaptation over time, no dynamic lights, and the probes' exposure stands for the
game's exposure grids (their cells, about 1, and the view direction are left out).

What it leaves out: the shader's second probe pass, the reflection probes' specular part, and
dynamic lights. A model is lit at one point, its centre.
The probes hold no direct sunlight: the game adds the sun at run time, as the import script's sun
lamp does. Other games write nothing for this option.

## The sun

Where the map gives its sun, the `.glb`'s import script (`SUN`, the direction toward it, and
`SUN_COLOR`) adds a **sun** lamp: its direct light and its shadows over the baked light, which holds
the sky's and the other lights' light but not the sun's, so the two add up without counting the sun
twice. `SUN_STRENGTH` (default 3 W/m²) sets its strength, `0` leaves the lamp out. The game's own
sun intensity is not carried over (its scale does not match the baked light's in Blender):
balance the two with `SUN_STRENGTH` and `BAKED_LIGHT_SCALE` / `LIGHTMAP_EXPOSURE`.

- Black Ops II: the map's sun primary light (white on mp_nuketown_2020);
- Black Ops III: the sun settings the level runs (pitch, yaw and colour, read from its first
  lighting volume: zm_prototype's blue moonlight 25° above the horizon);
- Black Ops 4, Call of Duty and Call of Duty 2 give theirs as well; the other games' sun stays one
  of the `lights` (hidden in the viewport).

## Opening a map in Blender

After a map export, the **Load Game** panel lists the exported maps under **Maps**, and the
**Viewport** shows the same buttons for a selected map: **Open in Blender** imports the map the
first time (its `<map>_import.py`) and saves `<map>.blend` beside the `.glb`; later it opens that
`.blend` directly. **Re-import** imports it again after a new export and overwrites the `.blend`.
Blender is found by itself (the `BLENDER` variable, the newest *Blender Foundation* install,
Steam, the registry, `PATH`); **Settings > Blender** sets another `blender.exe`. From the command
line: `GrayWolf.exe open-map <map .glb, .blend or folder> [--reimport] [--background]`
(`--background` imports and saves without opening Blender's window).
