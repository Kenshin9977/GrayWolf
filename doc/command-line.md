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
- `--cdn-images` downloads the full-size images only the game's server holds, `--cdn-dir <folder>` keeps them in
  that folder for the run (setting `cdn_dir`):
  [Full-size images](updates-and-network.md#full-size-images-from-the-games-cdn). In the report, `cdn_dir_problem=`
  says why the folder cannot be written; nothing is downloaded then.
- `--temp-dir <folder>` keeps the temporary files (install indexes, extracted zones...) in that folder for the run
  (setting `temp_dir`): [Temporary files](updates-and-network.md#temporary-files). In the report, `temp_dir_problem=` says
  why it cannot be used; the run then uses `%TEMP%`. `--cache`, when given, still comes first for what it keeps.
- `--name-filter a,b`: the assets whose name contains `a` or `b`, `=name` that name only. The
  whole in-game name of a weapon (`AK-27`, `ak27`, `"ak 27"`), an operator (`"Mike Harper"`), a skin
  (`Wirecutter`), a camo or a level (`Toshin`) keeps the assets of its code name (`ar_kite`) too; the levels' once
  their names were read (`level-names`, a search, or the game listed in the window).
- The output does not reach a pipe: use `--report <file>` to read a run's result from a script.
  `result=ok` says the run ended: `failures=` counts what was not written, one `failure` line each,
  and `models_without_mesh=` the model files written with bones only, the first ones named on a `warning` line.
- `--material-gdt auto|on|off`: the `.gdt` that makes the models show in the Black Ops III Mod Tools'
  APE; `auto` (the default) writes it with `--model-format xmodel_bin` or `xmodel_export`
  ([Black Ops III Mod Tools](export-formats.md#black-ops-iii-mod-tools)).
- `--bo3-skeleton` with `--type model`: each character's bones on Black Ops III's axes
  ([Export formats](export-formats.md#black-ops-iii-mod-tools))
- `--with-pieces=off` with `--type model`: a character the game dresses with separate models without its
  whole `<body>_COMPLETE` model ([Characters in pieces](games.md#notes-kind-by-kind); written by default).
- `--join-models` with `--assets`: the picked models that fit one skeleton also as one file,
  `<body>_ASSEMBLED` ([Whole characters](export-formats.md)); the models of one run, so of one zone or install folder.
- `--model-hitboxes` with `--type model`: also each model's hitboxes, `<model>_HITBOX`
  ([Hitboxes](export-formats.md#hitboxes); Black Ops III, Black Ops 4).
- `--camo <name>` with `--type model`: the weapon camo the models wear, by its name or its display name,
  as `render-model --gpu` and the viewport draw it; `--camo list` writes each model's camos (name,
  display name, `animated`) in its `camos.txt` instead. The camos are the install's (`--install`), whichever
  zone the model is in. The games (Black Ops 4, Cold War, Black Ops 6 and 7,
  Infinite Warfare, Modern Warfare 2019, II, III and 4, Vanguard): [Camos in the viewport](games.md).
- Without `--install`, a game that keeps data in its install's packages is exported without it: a
  `warning` line says so, and each texture or sound left out has an `absent` line.
- A map's geometry alone, fast (no image read or written), for top-down and navigation tools:
  `disk-export --game <id> <map .ff> --type map --map-textures none [--map-collision on] [--map-navmesh on]`
  ([Maps](maps.md#geometry-only); `--map-navmesh`, Black Ops III and 4: [AI navigation mesh](maps.md#ai-navigation-mesh)).
- Many maps of one game in a row (a sweep, renders in Blender): `--image-format dds --map-textures 1k
  --map-textures-encoder fast --image-cache <folder>` keeps the game's own compressed blocks, takes the 1K mip where the texture
  holds one (else makes it fast), and links each image an earlier export of the same game wrote from the cache folder
  instead of converting it again ([Maps](maps.md#where-a-map-goes)).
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
  `--name-filter`: camos by display name and [weapons, operators, skins and levels by in-game name](games.md#in-game-names) too,
  `AK-27` gives `sat_vm_ar_kite_*`;
  the name shown is the fifth column; `--type fx` for the effects and `--type sound` for the sounds of
  Modern Warfare (2019) and later, which an index kept from before lists after one more read of the zones).
- Containers: `casc-list`, `casc-extract`, `xpak-index`, `xsub-index`, `xsub-extract`,
  `ifs-extract`, `zone-decompress`, `decompress-ff`, `oat-extract`.
- Rendering: `render-model` (software, `--gpu`, `--turntable N`; `--gpu --time 0,1,2`: an animated
  camo at those seconds, side by side), `render-anim`,
  `render-glb-png`, `render-fx`, `preview-window`.
- Videos (the games' films, menu and loading videos: Bink 1 and 2, WebM, Matroska, MP4, RoQ):
  `video-list --install <dir>` lists an install's videos, loose, in its CASC storage or in CoD 1
  and 2's zips; `video-export --install <dir> --out <dir> [--mp4 [--hdr10 [--hdr10-encoder <name>]]] [--audio-track n]`
  writes them as stored to `<out>/videos/`, and with `--mp4` an H.264 / AAC copy beside each (`--name-filter`,
  `--limit` apply; an HDR film's copy is mapped to SDR, or with `--hdr10` kept HDR: HEVC Main 10, BT.2020,
  PQ, encoded on the graphics card when it can (NVIDIA NVENC `hevc_nvenc`, driver 570 or newer; AMD AMF
  `hevc_amf`), else on the processor with x265 (`libx265`, much slower); `--hdr10-encoder` names one to use
  alone; the report's `video_encoder` says which one wrote it, `hdr10_skipped` those that did not open); `video-probe <file or name> [--install <dir>]
  [--frame-png <png> --at <s>] [--frame-hdr10 <base>] [--decode-all]` reports its streams (and an HDR film's
  peak), writes a frame (`--frame-hdr10`: an HDR film's frame as the HDR10 MP4 gets it, `<base>.yuv` in
  yuv420p10le, and the decoder's planes, `<base>.src`), decodes it whole; `--play <s>` and
  `--seek-to <s,s,...>` run the preview's player and time it (frames shown, dropped, how late; each
  seek). In the interface, **Load Game** lists a game's film files under **By asset** (kind video),
  wherever the game keeps them, even before the install is indexed; a double-click plays one from
  there, nothing extracted, and Export writes the ones picked as `video-export` does; a folder's loose videos are
  under Videos in the Library. Both play with their sound; Save original and Save MP4 write them (an
  HDR film's MP4: SDR or HDR10, a choice beside the button).
  Modern Warfare II, III and 4 and Black Ops 6 and 7 keep their films in their packages, named by their fast
  files: `disk-export --game bo6 <zone.ff> --install <dir> --type video [--video-mp4 on]` writes them to
  `<out>/<game>/videos/` ([Videos](games.md)); `--video-hdr sdr|hdr` picks how Modern Warfare 4's HDR
  films are written (the game's SDR version or SDR MP4, or as stored with an HDR10 MP4). `disk-where`
  marks an HDR film's `film` column with `hdr` (`hdr_sdr_twin` when the game holds it in SDR too).
- `zone-preview-check <zone.ff> --game <id> [--install <dir>] [--limit N] --report <file>`: whether an
  asset of each kind the zone holds is read alone, as a preview asks it, or with its whole zone.
- `--one-by-one` (with `disk-export --assets a,b,c`): each asset exported by a run of its own in the same
  process, as the app's previews do; the report gives the time of each one's stages.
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
| `GRAYWOLF_FREE_MEMORY_MB=<n>` | for tests: act as if `n` MB of memory were free. A zone that does not fit is left out, and the report says the export is incomplete |
| `GRAYWOLF_GITHUB_TOKEN` | a token for a private `update_repo` |
| `GRAYWOLF_MCP_OUT` | the MCP server's output folder |
