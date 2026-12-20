# Command line

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
**Command line** · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

`GrayWolf.exe <command> [options]`; no command opens the GUI. `GrayWolf.exe <command> --help` for
each one. The command line and the GUI's **Load Game** panel run the same export.

## Exporting

```
GrayWolf.exe disk-export --game <id> <zone .ff or folder> --install <game folder> --out <dir> --type model,image
```

- `--game`: the ids in [Games](games.md). `--game warzone` is the game holding Warzone this
  season (`mw4` today: [Warzone](games.md)).
- Shared options, before or after the command: `--install`, `--out`, `--cache`, `--threads`,
  `--limit`, `--type`, `--languages`, `--report <file>` (a run's counts, as `key=value` lines),
  `--name-filter`, and the format options ([Export formats](export-formats.md)). A format given
  here holds for that run only.
- `--name-filter a,b`: the assets whose name contains `a` or `b`, `=name` that name only. A weapon's
  whole in-game name (`AK-27`, `ak27`, `"ak 27"`) keeps the assets of its code name (`ar_kite`) too.
- The output does not reach a pipe: use `--report <file>` to read a run's result from a script.
  `result=ok` says the run ended: `failures=` counts what was not written, one `failure` line each,
  and `models_without_mesh=` the model files written with bones only, the first ones named on a `warning` line.
- Without `--install`, a game that keeps data in its install's packages is exported without it: a
  `warning` line says so, and each texture or sound left out has an `absent` line.
- A map's geometry alone, fast (no image read or written), for top-down and navigation tools:
  `disk-export --game <id> <map .ff> --type map --map-textures none [--map-collision on] [--map-navmesh on]`
  ([Maps](maps.md#geometry-only); `--map-navmesh`, Black Ops III and 4: [AI navigation mesh](maps.md#ai-navigation-mesh)).
- Black Ops III's baked lighting is in every map's `.glb` (`--map-lighting on`, the default);
  `--map-lighting off` leaves it out, `raw` also writes the game's volumes as DDS (command line only,
  the GUI always bakes: [Baked lighting](maps.md#baked-lighting-black-ops-iii)).
  `--map-lighting-state <n>|all` (default 0) chooses the lighting state baked (zm_factory has 0 and
  1); `all` writes `<map>_state<n>.glb` beside `<map>.glb` for each other state with data. In
  Blender, `-- --baked-light off` keeps Black Ops II's and III's baked light unwired, and
  `-- --exposure local|median|off` chooses how Black Ops III's is exposed
  ([Exposure](maps.md#exposure-black-ops-iii)).
- Black Ops' placed effects as lights: `--map-effects on|off|scripted` (default on); `scripted` also
  exports what the level's script plays later (Kino's projector screen and beam):
  [Effects](maps.md#effects-black-ops).

## Other commands

- `list-installs`: the Call of Duty installs found on this machine.
- `game-info <game|all>`: what a game exports, as JSON lines: its kinds and their formats, its
  settings, whether its full-size images are on its CDN.
- `mcp`: GrayWolf for AI agents ([MCP](mcp.md)).
- `identify`: a game or an asset from its name or hash. `coverage`: what one fast file gives,
  per asset type. `disk-where`: which zone defines an asset (`--names`, or
  `--name-filter`: camos by display name and weapons by in-game name too, `AK-27` gives `sat_vm_ar_kite_*`;
  the name shown is the fifth column).
- Containers: `casc-list`, `casc-extract`, `xpak-index`, `xsub-index`, `xsub-extract`,
  `ifs-extract`, `zone-decompress`, `decompress-ff`, `oat-extract`.
- Rendering: `render-model` (software, `--gpu`, `--turntable N`), `render-anim`,
  `render-glb-png`, `render-fx`, `preview-window`.
- `ui <dir>`: the asset browser on a folder of exports. `index-assets` / `query-assets`: a
  searchable index of an export and saved filters.
- `open-map`: a map in Blender ([Maps](maps.md#opening-a-map-in-blender)).
- Names: `update`, `update-name-db` (the community [cod-name-db](https://github.com/echo000/cod-name-db)),
  `import-hash-slinger <checkout>` (the names of a checkout of
  [hash-slinging-slasher](https://github.com/KingslayerKyle/hash-slinging-slasher), each checked
  against its key, into `package_index`), `import-hash-csv`.

## Environment variables

| Variable | Effect |
|---|---|
| `GRAYWOLF_NO_UPDATE=1` | no update check |
| `GRAYWOLF_NO_STRING_CIPHER=1` | no string table download ([Updates and network](updates-and-network.md#string-tables)) |
| `GRAYWOLF_OFFLINE_IMAGES=1` | neither the game's image cache nor its CDN |
| `GRAYWOLF_GITHUB_TOKEN` | a token for a private `update_repo` |
| `GRAYWOLF_MCP_OUT` | the MCP server's output folder |
