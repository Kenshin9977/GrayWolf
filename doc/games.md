# Games and what they export

[README](../README.md) · **Games** · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

✓ exported, ~ partly (see the notes), – not exported. Choose kinds with `--type` (`model`,
`anim`, `image`, `sound`, `rawfile`, `data`, `localize`, `map`, `script`, `gdt`, `fx`, `camo`, `video`; the
last five only when named; the [data dumps](data-dumps.md) too).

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
| Modern Warfare 2 Campaign Remastered | `mw2cr` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ✓ |
| WWII | `ww2` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ✓ |
| Black Ops 4 | `bo4` | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ~ | ✓ | ~ | ~ | ✓ |
| Modern Warfare (2019) | `mw2019` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ~ | – | ~ |
| Black Ops Cold War | `coldwar` | ✓ | ✓ | ✓ | ~ | ~ | ~ | ~ | ✓ | ✓ | ~ | ~ |
| Modern Warfare II (2022) | `mwii`, `mwii_sp` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ~ |
| Vanguard | `vanguard` | ✓ | ✓ | ✓ | ✓ | – | – | ✓ | ✓ | – | – | ~ |
| Modern Warfare III (2023) | `mwiii`, `mwiii_sp` | ~ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ~ | ✓ | – | ~ |
| Black Ops 6 | `bo6`, `bo6sp` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ~ |
| Black Ops 7 | `bo7` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ✓ | ✓ | ✓ | – | ~ |
| Modern Warfare 4 | `mw4`, `mw4sp` | ✓ | ✓ | ✓ | ✓ | ✓ | ~ | ~ | ✓ | ~ | – | ~ |

<a id="in-game-names"></a>**Search by in-game name**: the asset search (GUI, `disk-where`, MCP) finds a weapon's
assets by the name players know, whatever its punctuation (`AK-27`, `ak27`, `.357`), and shows it
beside them. The same goes for:

- **operators and their skins** (`Mike Harper`, `Wirecutter`): Black Ops 6 and 7, Modern Warfare 4, MWIII, MW2019
  (with those Warzone took from Black Ops Cold War), Vanguard,
  Black Ops Cold War (there one model can be of several skins, a colour each: it shows the first one's name and is found by any);
- **camos** (`Sponge Tac`): Black Ops 6 and 7, MWII, MWIII, Modern Warfare 4; also by the name in the install's own language there;
- **levels** (`Toshin`, `Nuketown`): every game whose files name them, once they were read (seconds, the first time).

A name several operators share finds all of theirs. Names are English (Call of Duty Online: the weapons its files name in
Latin letters); a level's are the install's, English first. They are matched by the assets' code names: an asset whose name
does not hold one is not found.

`_sp` / `sp` ids are the campaigns, other builds of their games. You need not choose: a zone in the
campaign's own folder (`sp22`, `sp23`, `sp24`, `sp26`) is read as the campaign, with the campaign's
materials, whichever of the two ids is given, and a multiplayer zone as multiplayer. One export can
take both. A few games were tested on part of the game only:
[below](#tested-on-part-of-the-game).

**Warzone** has no install of its own: it is part of the Call of Duty HQ install, its content
under the current season's game, today Modern Warfare 4 (`cod26`, its `wz26_tr*` packages; Black
Ops 7's `cod25` the season before). GrayWolf lists that game as **Modern Warfare 4 / Warzone**, and
`--game warzone` reads with it (`mw4` today).

**Modern Warfare 2 Campaign Remastered** (2020, Battle.net only) is read from the game's storage:
`disk-export --game mw2cr casc:<zone>.ff --install "<Call of Duty Modern Warfare 2 Campaign
Remastered>"`, or the Load Game panel. Its images and sounds come from the storage's `imagefile`
and `soundfile` packages. Every zone is read to its end, with the meshes, materials and parts
models share, and the maps' collision brushes. The weapons' view models (composites) are written
whole when their parts are in the zone. Materials are read as the game's shaders read them
(packed specular maps, weapon camos as a colour layer: [Export formats](export-formats.md)); maps
get their sun and their baked light ([Maps](maps.md#baked-lighting-black-ops-ii)), but no reflection probes. A few placed models whose mesh is another
zone's asset (5 on favela_escape and dc_whitehouse) are left out.

**Modern Warfare II** (2022) is read from Steam's copy (the DMZ beta: multiplayer and DMZ) and from the
Xbox app's (Microsoft Store, PC Game Pass: the whole game, its multiplayer, co-op and DMZ zones the same
build as Steam's): `disk-export --game mwii "<install>\mp_shipment_iw9.ff" --install "<install>"`, or the
Load Game panel. Its **campaign** (the Xbox app's `sp22` folder) is another build of the game, read by
its own tables: `disk-export --game mwii_sp "<Content>\sp22\wounded.ff" --install "<Content>"` (a
zone under `sp22` reads as the campaign whatever `--game` says; a weapon's or a character's textures
from the other campaign zones). Its operators'
bodies and heads (`mp_bd_*`, `mp_hd_*`) and weapons (`mp_av_*`, `mp_aw_*`) are zones of their own, as
Modern Warfare III's. Its maps keep no terrain heightmap (their terrain assets are empty): the ground is world
geometry, exported with the rest. Its script bundles are written as the game keeps
them (a key named when known, else its hash).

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
the CDN on. The HQ root's `cod26_shared_tr.xpak` is not read yet; it holds cosmetic models only (an
older build's), no animation.

**Modern Warfare 4 weapon animations** (first person: idle, fire, reload, inspect...) are in
`cod26\ingame_shared_mp.ff` (Warzone's own weapons: `ingame_br.ff`), not in the weapon's own zones:
`disk-export --game mw4 "<Call of Duty HQ>\cod26\ingame_shared_mp.ff" --install "<Call of Duty HQ>"
--type anim --name-filter rex_vm_ar_mike4` writes the M4's (`rex_vm_ar_mike4_idle`, `_fire`,
`_reload`, `_reload_empty`...). They are named by the [hash name packages](updates-and-network.md);
one those lack is `xanim_<hash>`. Which animation each weapon plays: `--type weaponstats` on
`global_stream_mp.ff`, then on `ingame_shared_mp.ff`, into the same `--out`, writes
`weapon_anims.csv` (weapon, role, animation); for Warzone's weapons, `global_stream_cfwd_mp.ff` and
`ingame_br.ff`.

## Tested on part of the game

These games were built and tested on part of the game only. Their other modes are read too, but
were never checked: models, images or maps from them may be incomplete (a weapon without its
textures, for one). The Load Game panel says so under the game's title, and `disk-export` and
`game-info` report it as `partly_tested`. If an export of another mode looks wrong, a
[report](https://github.com/Kenshin9977/GrayWolf/issues) with its export log (`export.log` in the
output folder, or **Help > Export log**) is welcome.

- **Modern Warfare (2019)**, `mw2019`: tested on the campaign (its 14 levels), co-op (`cp_*`) and
  the multiplayer and Warzone zones of the free part. A few other multiplayer and Warzone zones of the
  full game (`mp_wz_island`, `mp_broadcast2`, `mp_layover_gw`, `mp_port2_gw`, `common_br_mp`) may
  still name a few models `#model_<hash>` (58 of about 1 million assets).
- **Black Ops 7**, `bo7`: tested on multiplayer and zombies. The install read held no campaign zone.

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
  once for it: about 8 s more). Black Ops 6's operator skins are in its `global` too, read the same way
  (about 7 s more), the head taken from its own zone when the body's does not hold it.
- **Characters in pieces** (Black Ops 6, Black Ops 7, Modern Warfare III, Modern Warfare 4): many bosses
  and armoured zombies are a bare body the game dresses with separate models (armour, helmet, cannon,
  extra heads). Exporting the body also writes the whole character, one model on one skeleton, in the
  body's own folder: open **`models/<body>/<body>_COMPLETE_LOD0`**. Its pieces are listed in
  `<body>_COMPLETE.parts.json`; `<body>_LOD0` is still the body alone. The list is the game's own (what it
  attaches to the intact character), so a variant gets its own pieces. On by default;
  `--with-pieces=off` (GUI **Characters in pieces**) writes the body alone. In Modern Warfare III,
  pieces that only another zone holds are not joined: the export says which.
- **Images**: Modern Warfare 2019, Modern Warfare II, MWIII, Black Ops 6, Black Ops 7 and Modern Warfare 4 install only
  an image's low mips; the large ones are downloaded by the game while it is played. GrayWolf reads
  the game's own `xpak_cache` first, then (only if you allow it) the game's CDN: see
  [Updates and network](updates-and-network.md#full-size-images-from-the-games-cdn).
- **Sounds**: the WMA sounds (World at War's xWMA, Black Ops' WMA loaded sounds) are decoded to
  the format you choose, with nothing to install. Black Ops 4 and Cold War sound names are partly still hashes (`xsound_<hash>`),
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
- **Localize**: Black Ops 4 and Cold War keys are partly still hashes. Modern Warfare II and III, Black
  Ops 6, Black Ops 7 and Modern Warfare 4 keep only a key's hash: `package_index\fnv1a_localize.wni`
  names the known ones (about half), the others are written `localize_<hash>`. Modern Warfare 2019,
  Cold War, Vanguard, Modern Warfare II and III, Black Ops 6, Black Ops 7 and Modern Warfare 4 encrypt the
  texts: they are decrypted with the string cipher table of the installed build, which is not
  shipped with GrayWolf but downloaded once (see
  [Updates and network](updates-and-network.md#string-tables)) when one is published for that exact
  build. Without one, all but Modern Warfare 2019 rebuild a table from the install's own zones the
  first time (about a minute). A text of such a table is kept only when every letter of it is sure,
  so some texts, names included, are left empty rather than written with a wrong letter (Modern Warfare II
  in English about one in eight, in French about a third; Modern Warfare 4 about half). Modern Warfare
  2019's texts are then written empty.
- **Maps**: world geometry, static models, entities, lights, sky, collision (`--map-collision`), Black
  Ops III and Black Ops 4's AI navigation mesh (`--map-navmesh`) and,
  for Cold War, MWIII, Black Ops 6/7 and Modern Warfare 4, terrain. MW2019 places each scriptable's
  first model and has no collision; a MW2019 campaign level reads its world and props from its
  transient zones (`hometown_*_tr.ff`, `pw_*_tr.ff`...) beside it; MWIII and Black Ops 6 read their level collision from its Havok
  data (SDK 2021), Black Ops 7 and Modern Warfare 4 from theirs (SDK 2024). Black Ops 7 and Modern
  Warfare 4 write a scriptable whose states show different models as one node per state, the
  highest level (or the intact prop) shown and the others hidden: Modern Warfare 4's upgradable DMZ FOB buildings
  (printer, communication, store, character tent, gun benches), each level a composite model
  assembled from its parts ([Maps](maps.md#scriptables-and-their-states)). MWIII terrain is its
  coarsest level only. Blended surfaces carry each layer's UV set (glTF `TEXCOORD_1`.., Cast
  `u1`..): WWII, MW2019, MWII, MWIII, Vanguard, Black Ops 6 and 7 and Modern Warfare 4, whose
  layers Blender draws by their vertex weights ([Blended surfaces](maps.md#blended-surfaces)). Black Ops and Black Ops II also write their baked lightmaps (UVs, the three pages as HDR/PNG images;
  Black Ops II its reflection probes too: [Maps](maps.md#baked-lighting-black-ops-ii)). Black Ops III bakes its
  probe lighting into every map ([Baked lighting](maps.md#baked-lighting-black-ops-iii); off or raw
  with `--map-lighting`). Both give their sun, a sun lamp in Blender over the baked light; Modern Warfare 2019, Vanguard, MWII, MWIII, Black Ops 6
  and 7 and Modern Warfare 4 give their lightmaps, their models' light, their sun and lamps too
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
  their sizes, its camo item) with its images, for Black Ops 4, Cold War, Infinite Warfare, Modern Warfare 2019,
  Vanguard, MWII, MWIII, Black Ops 6/7 and Modern Warfare 4. Display names come from the language zones
  (kept by the install index once read), and are searched and shown in the GUI and over MCP.
  Black Ops 6 and 7, Modern Warfare 4, MWII and MWIII also give each image's use and layer, `layers` (UV scale,
  offset and rotation, tint, emission, mask, distortion) and, for a camo that moves, `animation`: its
  `tracks`. Some run at a steady rate (`uv_scroll`, `uv_rotation`, `flipbook`, `distortion_scroll`, with
  their times); those of `source` `materialanimation` (`mask_wave`, `mask_weight`, `emission_intensity`,
  `tint`, `emission`, `uv_offset`, `distortion_amount`, `flipbook_frame`) give their `driver` (`loop`,
  `ping_pong`, `noise`, or a value the game sets), `period_ms`, `curve`, `range` and `keys`.
  Modern Warfare 2019 and Vanguard give each image's use and layer too, and `layers` (UV scale, offset and
  rotation, tint, reflectance and gloss ranges, the weapon mask's channel), with `ms_per_unit` on a layer that
  scrolls. Infinite Warfare gives each image's use, the sheet's `columns` and `rows`, and `frame` and `light` (a
  `period` in seconds and `keys`) for a camo that moves.
- **Camos in the viewport** (Black Ops 4, Cold War, Black Ops 6 and 7, Infinite Warfare, Modern Warfare
  2019, MWII, MWIII, Modern Warfare 4, Vanguard): a weapon or weapon part previewed from Extract has a
  **Camo** button; it lists the camos that weapon can wear (its own first, then the general ones by
  display name; searchable, the animated ones marked) and shows the one picked on the weapon, moving as the game's shaders move it, with a pause. The
  list is the whole install's, whichever zone the weapon is read from (a map's prop, the menu's model); once
  per game version the camos of the install are read, in the background when the game is picked (up to a
  minute). The list is then ready with the preview; a camo picked takes from one to a few seconds. A model whose
  materials no camo of the game covers (most equipment, many signature versions of a weapon) says so. What the game drives itself (a kill count, the time since a kill) stays at one
  value. A Black Ops 4 camo that changes in play shows its first stage: Gold is plain until the weapon is
  Pack-a-Punched. In Modern Warfare 2019 a weapon is offered its own game's camos (Cold War's weapons in its
  Warzone files, Cold War's; Vanguard's camos are there without its weapons: `--camo` by name only); its
  Damascus and Obsidian do not move in the game. In Infinite Warfare the models that take one are those
  named `..._camo`. The weapon parts of MWII and MWIII (a receiver, a barrel: each in a zone of its own)
  are in Extract's list, found by the weapon's name ("M4"); an index made before them gets them once, by
  reading those zones again (half a minute for MWII, two or three minutes for MWIII). With no camo, the
  crystals and gems of a Black Ops 4 weapon are left out of the preview; they stay in its export. In Black Ops 4
  and Cold War a camo covers a part without a mask map of its own whole (the VKM 750, the Grav, the RPG-7).
  A camo previewed by itself in Extract's list shows its main image (its largest colour map; a camo of light
  alone, its glow), its other images in the Library; one the game gives no image says so.
- **Videos** (`--type video`, only when named): the films Modern Warfare II and III, Black Ops 6 and 7 and
  Modern Warfare 4 name in their fast files and keep in pieces in their packages (menu and bundle videos,
  loading films, cinematics), each joined back into its Bink 2 file; `--video-mp4 on` (GUI: **Video
  files**) adds an MP4 with its first sound track. Many are only on the game's CDN (most of the store and
  loadout videos): Load Game lists them marked **CDN** with their size, and they are downloaded when
  previewed or exported, under the same choice as the full-size images (`cdn_images`, `--cdn-images`:
  [Updates and network](updates-and-network.md#full-size-images-from-the-games-cdn)); without it they are
  listed as `absent`. Modern Warfare 4 names its films in
  plain text; the other games name them by hash, so some are called `movie_<hash>`. A few
  films of Black Ops 6 and 7 are encrypted and not written. Some Modern Warfare 4 films (79: most mission
  intros, some weapon videos) are HDR; Load Game marks them **HDR**, or **HDR+SDR** for the four the game
  also holds in SDR (the three DMZ intros and the campaign's front-end loop, in 1080p beside the HDR 4K).
  The setting **HDR films** (`--video-hdr`, Modern Warfare 4 only) chooses: `sdr` (default) previews and
  writes the game's SDR version when there is one, and maps the others' HDR to SDR (BT.709) for the
  preview, frames and the MP4; `hdr` writes the HDR film as stored and its MP4 as HDR10 (HEVC Main 10,
  BT.2020, PQ, mastering display and MaxCLL from the film's peak: 1000 or 10000 nits), for an HDR screen
  and a player that reads HDR10 (GrayWolf's own player does not read HEVC). The HDR10 MP4 is encoded on
  an NVIDIA graphics card (NVENC, driver 570 or newer: about 70 s for a 34 s 4K film on an RTX 3080) or
  an AMD one (AMF) when there is one, else on the processor with x265 (about 5 minutes for the same film). The game itself has no SDR copy of the other
  75: on a screen without HDR it tone-maps them while playing. The other games' films are loose files or in their storage:
  [video-list, video-export](command-line.md#other-commands). In the GUI, Load Game's **By asset** lists
  both kinds under the **videos** chip: the film files of the game's folder (files, Battle.net storage,
  archives, with their size and where they are kept), listed even before the install is indexed, and, once
  it is, the films held in its zones with their tags and sizes. A double-click previews either (a file plays
  from where it is stored, nothing extracted); Export writes the files picked as stored to `videos\`, and
  as MP4 too with **Video files** on MP4, as `video-export` does.
- **FX**: each effect's elements, timings and what they draw, as JSON. Load Game's **By asset** lists
  the effects (kind fx) beside the models: searched, previewed and picked like them. An effect picked
  (or named with `--assets fx:<name>`) comes with what it draws and runs, from whichever zone holds it:
  its materials with their images, its models, the effects it starts, and the vector fields it names.
  An index kept from before lists the effects after one more read of the zones, in the background
  (one to three minutes for most games, up to ten from a hard disk); it can be stopped and goes on
  from there. A whole zone's effects
  (`--type fx`) are the JSON alone; `--type fx,image` adds the materials and images they draw, those of
  other zones too. The preview says how many of an effect's materials have no image. Cold War's give their timings, spawn
  shape, angles, rotation, gravity, collision box, atlas, velocity graph, sounds and their colour, size,
  rotation and scale over life (read from the graphs the game samples, written as Black Ops III's visual
  samples: the preview plays them, and the velocity graphs the element turns on), their emitted
  effects' scale, wind, drag, attractor and angle samples (written, not played); two light graphs' meaning
  (radius, fov) is assumed from Black Ops III, one unused graph is written by number. Cold War's effect names are hashes. Black Ops 4's effects are named
  where Black Ops III has an effect of the same name (its folders kept, `fire/fx_fire_...`), their
  sounds where the string index knows the alias; the others stay hashes (`fx_<hash>`, `sound_<hash>`),
  as do a few materials and models.
  Spark fountains (CoD4 to WWII) play as ballistic sparks, their fields' meaning read from their
  names and values, not the games' code; trails are drawn with their profile. Ghosts', Advanced
  Warfare's, MWR's and WWII's vector fields are written with their grids (`vectorFieldDef`, and
  `fx/vectorfields/<name>.json` for the effects of other zones naming them: export the common zone
  too, `common_mp` for WWII's maps) and play as the games apply them on the particles flagged to use
  them: a force added to the velocity each game update (60 a second in the preview), a velocity
  field setting it, strength from the element's alpha (picked between its base and amplitude once
  per effect), turned and scaled by it (AW and after), one field per particle of its element,
  moving with it, as the games' code does; a field the export does not find still plays from its
  name (a guessed push). Fields placed in a map act on nothing (the map export gives no effect
  placement). Their particle simulations are written with their baked frames (`particleSimDef`)
  and played as the games' code plays them: positions, sizes, rotation, lifetime and colour table
  (AW and after; Ghosts draws without it), each sim particle's visual state over its own life when
  the sim asks it, nothing drawn past the sim's duration.
  Particles that collide bounce off a ground plane (their elasticity) and start their impact effect
  there. Smoke the games light from the light grid is lit by a neutral sky light;
  three WWII element types are written by number (15, 19, 20: no visual, their meaning not read). Call of Duty Online's materials have no techset in the JSON (their blend
  factors only).
  Call of Duty and Call of Duty 2 read their `.efx` text (no compiled form): the graphs are sampled
  into the same JSON, with assumed units (rates per second, gravity in units/s², an emitter's
  density per 100 units: the JSON's `notes`); CoD1's animated shaders (`animMap`) give their frames
  and rate (played as an atlas), but the install ships none of their images; cylinders play as a
  ring wall (size and size2 its radii, length its height, along the effect's forward: assumed from
  the fields' names); a camera shake shakes the 3D preview's view (its Shake option; `render-fx` never).
  Infinite Warfare's particle systems (`vfx`) are written as their emitters, states and modules
  (graphs as curves). The preview plays attractors, ground collisions (bounce, impact kill),
  position graphs and spawning on a mesh (its model exported with `--type fx,image,model`). Its
  particle sims and vector fields are in its zones (90 sims in 37 zones, 3 fields) and are written
  with their data (`particleSimDef`, `vectorFieldDef`) when the zone holds them, played as this
  game's code does (a sim's angles about x and y are written, not played); a field held elsewhere
  plays from its name. A vfx sprite's size is a half size, as in the older games (the same effects keep the same
  numbers).
  The Assets tab plays them in 3D (FX), textured when the images are exported with them
  (picked by asset, or `--type fx,image`); `render-fx <json>` draws one offscreen.
  Black Ops 6 (multiplayer and zombies), 7, Modern Warfare 4, MW2019, Modern Warfare II and MWIII
  (`~`): every module
  of the particle systems, as JSON, played through the same modules as Infinite Warfare's where
  their fields are read (ray casts, mesh shapes, position graphs); attractors pull with a constant
  force (no falloff with distance, as these games' code does), attractor graphs at their curves'
  mean point, and drag graphs slow their particles. GPU simulations (`InitFXCompute`) are written
  (their parameters and their program's bytes) and play as ordinary particles through the
  modules beside them; the compute shaders that run them (`cs_fx_update_particles` and the rest,
  DXIL in the code zones) are not reimplemented. A light's settings are written as numbers (a
  spot's cone angles named, used by the preview as its half angle: a guess); pivot, occlusion
  and mirroring are written by field. MWIII's effect names are hashes, its blend read from its
  images' usages (its techsets are hashed). Two of Modern Warfare II's 72 module types are
  not named yet (written by number).
  Vanguard (`~`): its particle systems as MWIII's modules; the init module its code leaves unnamed
  is written as `InitFXCompute` (where the others keep it, and the same data: a guess), and its
  gravity is in MW2019's unit (Black Ops 6, 7 and MWIII's in g).
  Black Ops 6 and 7 and Modern Warfare 4 name an effect's sounds by hash (FNV-1a 64), by name where
  the name lists GrayWolf ships know it (none on the maps tried: the install holds no alias
  names); Black Ops 6's campaign (`bo6sp`) writes no effects. Black Ops 7's light names no light
  definition.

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
| Modern Warfare (2019) | a `.ff`, or `casc:<pattern> --install <game>` (Battle.net); Steam keeps the zones as plain files in the install folder, read in place (`--install <folder>` for the dependencies) |
| Vanguard (Steam) | a `.ff` with `--install <game>` for its `.xsub` files |
| Modern Warfare II (Steam, Xbox app) | a `.ff` with `--install <game>` for its `.xsub` files (every file at the folder's root; the Xbox app's `<game>` is its `Content` folder, the campaign's zones in its `sp22` folder) |
| MWIII, Black Ops 6, Black Ops 7, Modern Warfare 4 | a `.ff` with `--install <game>` for the streamed packages (Black Ops 7, Modern Warfare 4: Steam's `Call of Duty HQ` or Battle.net's `Call of Duty`, whose titles are in `_retail_`) |

`--cache <dir>` keeps what a run builds once (the install index that resolves an asset another
zone defines, material books) for the next runs. One GrayWolf at a time builds an install's index
(the GUI, a command line run, an MCP server's tools): another one waits, then reads it. An index
made by an older GrayWolf gets the camos, films and listed weapon parts added once by reading again
only the zones that hold them (a zone whose own asset list names none is not opened): the GUI does
it in the background when the game is picked (the asset list fills in when it ends), a command
line run or an MCP tool that needs them waits for it. `--languages all|auto|<lang>,...` picks the
languages exported (default all; `auto`: the install's, as Battle.net or Steam says).
