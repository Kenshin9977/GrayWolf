# Games and what they export

[README](../README.md) · **Games** · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

✓ exported, ~ partly (see the notes), – not exported. Choose kinds with `--type` (`model`,
`anim`, `image`, `sound`, `rawfile`, `data`, `localize`, `map`, `script`, `gdt`, `fx`, `camo`; the
last four only when named; the [data dumps](data-dumps.md) too).

| Game | `--game` | Models | Anims | Images | Sounds | Rawfiles | Data | Localize | Maps | Scripts | GDT | FX |
|---|---|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|:-:|
| Call of Duty | `cod1` | ✓ | ✓ | ✓ | ✓ | – | – | ✓ | ✓ | ✓ | – | ✓ |
| Call of Duty 2 | `cod2` | ✓ | ✓ | ✓ | ✓ | – | – | ✓ | ✓ | ✓ | – | ✓ |
| Call of Duty 4: Modern Warfare | `cod4` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| World at War | `waw` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Modern Warfare 2 | `mw2` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Modern Warfare 3 | `mw3` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Black Ops | `bo1` | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Black Ops II | `bo2` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Ghosts | `ghosts` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Call of Duty Online | `codol` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | – | – | ✓ |
| Advanced Warfare | `aw` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Black Ops III | `bo3` | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ | ✓ |
| Infinite Warfare | `iw` | ~ | ✓ | ✓ | ✓ | ~ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Modern Warfare Remastered | `mwr` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| Modern Warfare 2 Campaign Remastered | `mw2cr` | ~ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ✓ |
| WWII | `ww2` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ✓ |
| Black Ops 4 | `bo4` | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ~ | ✓ | ~ | ~ | ✓ |
| Modern Warfare (2019) | `mw2019` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ~ | – | ~ |
| Black Ops Cold War | `coldwar` | ✓ | ✓ | ✓ | ~ | ~ | ~ | ~ | ✓ | ✓ | ~ | ~ |
| Vanguard | `vanguard` | ✓ | ✓ | ✓ | ✓ | – | – | ✓ | ✓ | – | – | – |
| Modern Warfare III (2023) | `mwiii`, `mwiii_sp` | ~ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ~ |
| Black Ops 6 | `bo6`, `bo6sp` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ~ |
| Black Ops 7 | `bo7` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ~ |
| Modern Warfare 4 | `mw4`, `mw4sp` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ~ | ✓ | ~ | – | ~ |

`_sp` / `sp` ids are the campaigns.

**Warzone** has no install of its own: it is part of the Call of Duty HQ install, its content
under the current season's game, today Modern Warfare 4 (`cod26`, its `wz26_tr*` packages; Black
Ops 7's `cod25` the season before). GrayWolf lists that game as **Modern Warfare 4 / Warzone**, and
`--game warzone` reads with it (`mw4` today).

**Modern Warfare 2 Campaign Remastered** (2020, Battle.net only) is read from the game's storage:
`disk-export --game mw2cr casc:<zone>.ff --install "<Call of Duty Modern Warfare 2 Campaign
Remastered>"`, or the Load Game panel. Its images and sounds come from the storage's `imagefile`
and `soundfile` packages. Partly read for now: a model whose meshes or parts another model of the
zone already loaded is written without them, so a level's map lacks those models (about 120 a
level) and its collision brushes. The weapons' view models (composites) are written whole when
their parts are in the zone. `dcburning` is read up to a turret weapon about halfway through.

**Modern Warfare 4 builds**: GrayWolf reads the game as updated on 2026-12-04 (multiplayer and
campaign). The update changed many multiplayer assets, so an install still on the November build
reads only up to where a zone's walk stops (the export says so in a warning): update the game, or use
an earlier GrayWolf release for it.

**Modern Warfare 4 cosmetics**: the game keeps its operators' bodies (`mp_bd_*`), heads (`mp_hd_*`),
arms (`mp_vh_*`), weapon and attachment view and world models (`mp_av_*`, `mp_aw_*`) and charms
(`mp_av_cos_*`) not as `.ff` files but inside its packages: `cod26\common26_tr.xpak` (multiplayer,
5 475 zones), `cod26\wz26_tr.xpak` (Warzone, 13 918 on disk) and the language ones. GrayWolf lists
them as zones of the install, `<package>\<zone>.ff`
(`cod26\common26_tr.xpak\mp_bd_rex_body_mp_ghost_1_1_tr.ff`), named as the game names them. Pick
them in the Load Game panel (Shared content) or export one by name: `disk-export --game mw4
mp_bd_rex_body_mp_ghost_1_1_tr --install "<Call of Duty HQ>"`. The install index includes them, so
`disk-where` finds their models (`rex_body_*`) and a model another zone names is pulled from them. A
zone holds one piece: a body exported alone still gets its head joined (`--with-heads`, below), the
head's zone found and read for it.

Warzone's 46 066 other cosmetic zones (mostly content carried over from MWII to Black Ops 7) are only
on the game's CDN: they are listed too (`cod26\wz26_tr_cdn.xpak\<zone>.ff`, marked **CDN** in the
zone list, `cdn` in `level-names`, `on_cdn` over [MCP](mcp.md)) and downloaded when exported, as the
full-size images are: with `--cdn-images`, the setting `cdn_images=on`, or the GUI's answer
([Full-size images from the game's CDN](updates-and-network.md#full-size-images-from-the-games-cdn)).
Without it the export says the zone needs a download (`zones_not_downloaded`). They are not in the
install index (indexing them would download about 2 GB), but each zone is named after the model it
holds (`mp_av_sat_vm_pi_atlas_stock_tr` holds `sat_vm_pi_atlas_stock`): the Load Game panel's asset
search, `disk-where` (a sixth column `cdn`) and `graywolf_find_assets` (`on_cdn`) find them by that
name, and exporting one downloads its zone as above. The game cuts a zone's name at 57 characters:
when no other model completes it, the name found is the model's first characters and a `*`
(`cdn_cut`, `name_cut` over MCP), which `--assets model:<name>*` takes as it is.
A Warzone zone carried over from an earlier game often keeps its mesh on the CDN too: export it with
the CDN on. The HQ root's `cod26_shared_tr.xpak` is not read yet.

## Notes, kind by kind

- **Models**: MWIII multiplayer reads a model's LODs
  from the zones that hold them (the install index lists the `_tr` zones' meshes); its campaign does
  not. A few Infinite Warfare level models have no mesh (mp_rivet: 30 of 981). WWII and MW2 Campaign
  Remastered write a composite model (weapons, heads) whole, from the parts its zone holds, with a
  `<model>.parts.json` naming them. `--with-heads` (on by default) also
  writes each character's body with its head joined, one model on one skeleton
  (`models/<body>+<head>/`), as the game's character data pairs them; `--with-heads=all` one per head
  the body may wear, `off` none. Every game but Call of Duty Online and the OAT readers. Black Ops 7
  and Modern Warfare 4 keep an operator's body and head in zones of their own (`mp_bd_*`, `mp_hd_*`)
  and pair them in `global`'s operator skins: a body exported alone finds its skins and its head's
  zone through the install index, and writes `models/<body>+<head>/` too (a run reads `global`
  once for it: about 8 s more).
- **Images**: Modern Warfare 2019, MWIII, Black Ops 6, Black Ops 7 and Modern Warfare 4 install only
  an image's low mips; the large ones are downloaded by the game while it is played. GrayWolf reads
  the game's own `xpak_cache` first, then (only if you allow it) the game's CDN: see
  [Updates and network](updates-and-network.md#full-size-images-from-the-games-cdn).
- **Sounds**: the WMA sounds (World at War's xWMA, Black Ops' WMA loaded sounds) are decoded by
  [FFmpeg](https://ffmpeg.org) when one is found (`ffmpeg.exe` on `PATH`, `ffmpeg_exe` in
  `graywolf.json` or `--ffmpeg-exe`); without it World at War's stay as the game keeps them and Black
  Ops' are left out. Black Ops 4 and Cold War sound names are partly still hashes (`xsound_<hash>`),
  and Cold War leaves out its few `rev/` vehicle engine models (not audio).
- **Rawfiles**: the game's raw files (configs, scripts' sources, visions, animtrees, ...), inflated
  where the game compresses them, and its Lua files, as `.lua` (source) or `.luac` (bytecode).
  With `--decompile` the bytecode is decompiled to `.lua` through
  [cod-luajit-decompiler](https://github.com/Nico-Posada/cod-luajit-decompiler) (Cold War, MWIII,
  Black Ops 6/7) and [CoDLuaDecompiler](https://github.com/Nico-Posada/CoDLuaDecompiler) (Havok
  Script: Black Ops III and 4, Ghosts to WWII; MW2019; the files the first one does not read), on `PATH` or
  set in `graywolf.json` (`cod_luajit_decompiler_exe`, `cod_lua_decompiler_exe`); a file neither
  reads stays `.luac`. Both name hashes from a `PackageIndex` folder beside their own exe (a junction
  to GrayWolf's `package_index` works). Black Ops 6 decompiles about a quarter of its files: on a
  Windows whose decimal separator is a comma, cod-luajit-decompiler fails every file holding a
  fractional number. The recent games hash their names: names the name packages know, else
  `rawfile_<hash>` (with the extension the asset says, MWIII to Modern Warfare 4). Cold War leaves out
  its encrypted `rawfilepreproc` and `rawtextfile`; Infinite Warfare leaves out the few whose name
  the zone keeps elsewhere.
- **Data**: string tables as CSV (`data/stringtables/`; a typed cell of the recent games written as
  acts writes it: `#name` a hash, `&#name` a localized one, `TRUE`/`FALSE`...) for MW2/MW3, CoD4,
  World at War, Black Ops, Black Ops II, Call of Duty Online and Ghosts to Modern Warfare 4 (MW2/MW3
  under `data/`; not Vanguard); Black Ops III materials, string tables, structured tables and
  DDL as JSON. Black Ops and Black Ops II's other data goes through `bo1-oat` / `bo2-oat` (below).
- **Localize**: Black Ops 4 and Cold War keys are partly still hashes. Modern Warfare III, Black
  Ops 6, Black Ops 7 and Modern Warfare 4 keep only a key's hash: `package_index\fnv1a_localize.wni`
  names the known ones (about half), the others are written `localize_<hash>`. Modern Warfare 2019,
  Cold War, Vanguard, Modern Warfare III, Black Ops 6, Black Ops 7 and Modern Warfare 4 encrypt the
  texts: they are decrypted with the string cipher table of the installed build, which is not
  shipped with GrayWolf but downloaded once (see
  [Updates and network](updates-and-network.md#string-tables)) when one is published for that exact
  build. Without one, all but Modern Warfare 2019 rebuild a table from the install's own zones the
  first time (about a minute; a few texts may come out wrong). Modern Warfare 2019's texts are then
  written empty. Modern Warfare 4 keeps only the texts that pass its hash check (about half).
- **Maps**: world geometry, static models, entities, lights, sky, collision (`--map-collision`), Black
  Ops III and Black Ops 4's AI navigation mesh (`--map-navmesh`) and,
  for Cold War, MWIII, Black Ops 6/7 and Modern Warfare 4, terrain. MW2019 places each scriptable's
  first model and has no collision; MWIII and Black Ops 6 read their level collision from its Havok
  data (SDK 2021), Black Ops 7 and Modern Warfare 4 from theirs (SDK 2024). Black Ops 7 and Modern
  Warfare 4 write a scriptable whose states show different models as one node per state, the
  highest level (or the intact prop) shown and the others hidden: Modern Warfare 4's upgradable DMZ FOB buildings
  (printer, communication, store, character tent, gun benches), each level a composite model
  assembled from its parts ([Maps](maps.md#scriptables-and-their-states)). MWIII terrain is its
  coarsest level only. WWII's blended surfaces carry each layer's UV set (glTF `TEXCOORD_1`.., Cast
  `u1`..). Black Ops II also writes its baked lightmaps (UVs, the three pages as HDR/PNG images)
  and its reflection probes ([Maps](maps.md#baked-lighting-black-ops-ii)). Black Ops III bakes its
  probe lighting into every map ([Baked lighting](maps.md#baked-lighting-black-ops-iii); off or raw
  with `--map-lighting`). Both give their sun, a sun lamp in Blender over the baked light
  ([The sun](maps.md#the-sun)). Where a map goes (Blender, Radiant, the
  Black Ops III Mod Tools): see [Maps](maps.md).
- **Scripts**: GSC/CSC, as compiled files or decompiled (`--decompile`) through
  [acts](https://github.com/ate47/atian-cod-tools) and [gsc-tool](https://github.com/xensik/gsc-tool)
  (both on `PATH`, or set in `graywolf.json`). The oldest games ship their scripts as source.
  Black Ops 4 names are partly hashes; MW2019 keeps its encrypted string literals; Modern Warfare 4's
  are compiled only (no decompiler reads its script VM yet).
- **GDT**: Black Ops III Mod Tools entries: Black Ops III's own assets, Black Ops 4 and Cold War
  weapons ported.
- **Camos** (`--type camo`, only when named): each weapon camo as JSON (its images slot by slot,
  their sizes, its camo item) with its images, for Black Ops 4, Cold War, Modern Warfare 2019,
  Vanguard, MWIII, Black Ops 6/7 and Modern Warfare 4. Display names come from the language zones
  (kept by the install index once read), and are searched and shown in the GUI and over MCP.
- **FX**: each effect's elements, timings and what they draw, as JSON. Cold War's give their spawn, spawn delay
  and life span timings only; Black Ops 4's effects, materials and sounds are partly hashes.
  Spark fountains (CoD4 to WWII) play as ballistic sparks, their fields' meaning read from their
  names and values, not the games' code; trails are drawn with their profile. Ghosts', Advanced
  Warfare's, MWR's and WWII's particle simulations and vector fields are written, not played; smoke the games light from the light grid is lit by a neutral sky light;
  three WWII element types are written by number (15, 19, 20). Call of Duty Online's materials have no techset in the JSON (their blend
  factors only).
  Call of Duty and Call of Duty 2 read their `.efx` text (no compiled form): the graphs are sampled
  into the same JSON, with assumed units (rates per second, gravity in units/s², an emitter's
  density per 100 units: the JSON's `notes`); CoD1's animated shaders (`animMap`) give their frames
  and rate (played as an atlas), but the install ships none of their images; cylinders play as a
  ring wall (size and size2 its radii, length its height, along the effect's forward: assumed from
  the fields' names), camera shakes are written, not played.
  Infinite Warfare's particle systems (`vfx`) are written as their emitters, states and modules
  (graphs as curves); the preview leaves out vector fields, attractors, GPU particle sims, mesh
  spawning and collisions. Whether a vfx sprite's size is its width or half of it is not settled
  (the vertices are made on the GPU): the preview takes it as the width.
  The Assets tab plays them in 3D (FX), textured when the images are exported with them
  (`--type fx,image`, the common zone's too); `render-fx <json>` draws one offscreen.
  Black Ops 6 (multiplayer and zombies), 7 and Modern Warfare 4: every module of the particle
  systems, as JSON; the preview leaves out what it has no model for (GPU simulations, vector fields,
  meshes, collisions).
  MW2019 and MWIII (`~`): their particle systems' modules as JSON; the preview leaves out GPU
  simulations, vector fields and mesh spawns; MWIII's effect names are hashes, its blend read from
  its images' usages (its techsets are hashed).

## Through OpenAssetTools

Black Ops, Black Ops II, CoD4, World at War, MW2 and MW3 can also go through
[OpenAssetTools](https://github.com/Laupetin/OpenAssetTools): `bo1-oat`, `bo2-oat`, `cod4-oat`,
`waw-oat`, `mw2-oat`, `mw3-oat` (models, anims, images, sounds, rawfiles, data, localize; maps for
Black Ops and Black Ops II).

## What each game reads

| Game | Input |
|---|---|
| CoD, CoD 2 | the install folder, or one `.pk3` / `.iwd` |
| CoD4, World at War, Black Ops | a `.ff` or a zone folder; images and sounds from `main\*.iwd` |
| Black Ops II | a `.ff` or a zone folder; images from the `.ipak`, sounds from `sound\` |
| MW2, MW3 | a `.ff` or a zone folder (multiplayer zones included); images from `main\*.iwd` |
| Call of Duty Online | the install folder, an `.ifs` archive or a `.ff` |
| Ghosts, Advanced Warfare, Infinite Warfare, MW Remastered, WWII | a `.ff` or the install folder, with the `.pak` / `.toc` files beside the zones |
| Black Ops III | a `.ff`, with the `.xpak` files beside it |
| Black Ops 4, Cold War, MW2 Campaign Remastered | the Battle.net storage: `casc:<zone>.ff --install <game>` |
| Modern Warfare (2019) | a `.ff`, or `casc:<pattern> --install <game>` |
| Vanguard (Steam) | a `.ff` with `--install <game>` for its `.xsub` files |
| MWIII, Black Ops 6, Black Ops 7, Modern Warfare 4 | a `.ff` with `--install <game>` for the streamed packages (Black Ops 7, Modern Warfare 4: Steam's `Call of Duty HQ` or Battle.net's `Call of Duty`, whose titles are in `_retail_`) |

`--cache <dir>` keeps what a run builds once (the install index that resolves an asset another
zone defines, material books) for the next runs. One GrayWolf at a time builds an install's index
(the GUI, a command line run, an MCP server's tools): another one waits, then reads it. `--languages all|auto|<lang>,...` picks the
languages exported (default all; `auto`: the install's, as Battle.net or Steam says).
