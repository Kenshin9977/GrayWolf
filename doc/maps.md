# Maps

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · **Maps** · [Updates and network](updates-and-network.md)

`--type map` writes a map's world geometry, static models, entities, lights, sky and terrain (what
each game gives: [Games](games.md#notes-kind-by-kind)).

## Where a map goes

In the GUI, **Export for** picks one destination for a map; from the command line, the options below.

| Destination | Command line | What is written |
|---|---|---|
| Blender | (default) | a `.glb` and `<map>_import.py`, or a Cast scene with `--map-cast` |
| Radiant | `--map-radiant on` | `<map>.map` (the clip map's brushes, the entities, misc_model placements) and `<map>_radiant/` (the world and models as XMODEL_EXPORT, a GDT) |
| Black Ops III Mod Tools | `--map-radiant on --mod-tools on` | the same, written into the Mod Tools tree ([Export formats](export-formats.md#black-ops-iii-mod-tools)) |
| Black Ops III zombies usermap | `--bo3-usermap create\|build` with the two above | a usermap around the map, as the Mod Tools launcher makes one (`usermaps/zm_<map>/`, `map_source/zm/zm_<map>.map` holding the map as a prefab; one already there is kept); `build` then compiles, lights and links it (minutes) |

- `--map-collision on` also writes the map's collision as `<map>_collision.json` (the clip map's
  brushes, brush models, triggers and triangles, each with its game's contents), for navigation and
  top-down tools.
- `--map-navmesh on` (Black Ops III, Black Ops 4) also writes the AI's navigation mesh as
  `<map>_navmesh.json`: see [AI navigation mesh](#ai-navigation-mesh).
- `--map-textures full|2k|1k|none`: the textures as they are, or those larger than 2K/1K copied
  smaller beside the map. See [Geometry only](#geometry-only) for `none`.
- `--bo3-usermap-debug prone|cull|both` adds in-game diagnostics to a usermap (where prone fails,
  which models are culled).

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

## Opening a map in Blender

After a map export, the **Load Game** panel lists the exported maps under **Maps**, and the
**Viewport** shows the same buttons for a selected map: **Open in Blender** imports the map the
first time (its `<map>_import.py`) and saves `<map>.blend` beside the `.glb`; later it opens that
`.blend` directly. **Re-import** imports it again after a new export and overwrites the `.blend`.
Blender is found by itself (the `BLENDER` variable, the newest *Blender Foundation* install,
Steam, the registry, `PATH`); **Settings > Blender** sets another `blender.exe`. From the command
line: `GrayWolf.exe open-map <map .glb, .blend or folder> [--reimport] [--background]`
(`--background` imports and saves without opening Blender's window).
