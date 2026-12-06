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
- `--bo3-usermap-debug prone|cull|both` adds in-game diagnostics to a usermap (where prone fails,
  which models are culled).

## Opening a map in Blender

After a map export, the **Load Game** panel lists the exported maps under **Maps**, and the
**Viewport** shows the same buttons for a selected map: **Open in Blender** imports the map the
first time (its `<map>_import.py`) and saves `<map>.blend` beside the `.glb`; later it opens that
`.blend` directly. **Re-import** imports it again after a new export and overwrites the `.blend`.
Blender is found by itself (the `BLENDER` variable, the newest *Blender Foundation* install,
Steam, the registry, `PATH`); **Settings > Blender** sets another `blender.exe`. From the command
line: `GrayWolf.exe open-map <map .glb, .blend or folder> [--reimport] [--background]`
(`--background` imports and saves without opening Blender's window).
