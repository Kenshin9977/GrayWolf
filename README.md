<p align="center">
  <img src=".github/assets/graywolf-icon.png" width="128" height="128" alt="GrayWolf icon: a grey wireframe wolf head with orange eyes on a dark tile">
</p>

<h1 align="center">GrayWolf</h1>

<p align="center">
  <b>A Call of Duty asset extractor that reads every game offline, from its files.</b>
</p>

<p align="center">
  Models, animations, images, sounds, raw files, data tables, localized strings, scripts, effects
  and whole maps, from Call of Duty (2003) to Modern Warfare 4. No running game needed: a Dear ImGui
  asset browser and a command line run the same export.
</p>

<p align="center">
  <a href="https://github.com/Kenshin9977/GrayWolf/releases/latest"><img alt="Latest release" src="https://img.shields.io/github/v/release/Kenshin9977/GrayWolf?style=flat-square&color=f5a524"></a>
  <a href="https://github.com/Kenshin9977/GrayWolf/releases"><img alt="Downloads" src="https://img.shields.io/github/downloads/Kenshin9977/GrayWolf/total?style=flat-square&color=f5a524"></a>
  <a href="https://github.com/Kenshin9977/GrayWolf/actions/workflows/build.yml"><img alt="Build" src="https://img.shields.io/github/actions/workflow/status/Kenshin9977/GrayWolf/build.yml?style=flat-square"></a>
  <br>
  <img alt="License: GPL-3.0" src="https://img.shields.io/badge/license-GPL--3.0-blue?style=flat-square">
  <img alt="Written in C++" src="https://img.shields.io/badge/written%20in-C%2B%2B-00599c?style=flat-square">
  <img alt="Platform: Windows x64" src="https://img.shields.io/badge/platform-Windows%2010%20%C2%B7%2011%20x64-555?style=flat-square">
  <img alt="Games: CoD 2003 to Modern Warfare 4" src="https://img.shields.io/badge/games-CoD%20(2003)%20%E2%86%92%20Modern%20Warfare%204-2b2d31?style=flat-square">
</p>

<p align="center">
  <a href="https://github.com/Kenshin9977/GrayWolf/releases/latest"><img alt="Download GrayWolf" src="https://img.shields.io/badge/Download-GrayWolf-f5a524?style=for-the-badge&logo=github&logoColor=white" height="40"></a>
</p>

<p align="center">
  <a href=".github/assets/graywolf-presentation.mp4"><img src=".github/assets/graywolf-presentation.jpg" width="860" alt="GrayWolf's presentation video: a Black Ops 7 operator previewed in the Library, with a play button"></a>
  <br>
  <sub>▶ 59 s: a Black Ops 4 weapon searched, previewed and exported, then models, textures, sounds, FX, animations and Nuketown</sub>
</p>

- **Zones read by tables**: each game's fast files are walked by *zonekit* reader tables
  (Wolff's `profiles/<game>`, shipped as `zonekit/profiles/<game>`), generated from the game's own zone loaders and checked against
  them; the zone is then served to GrayWolf's asset readers.
- **Two front ends, one use case**: a Dear ImGui asset browser (Load Game panel, model, anim and
  map preview, image thumbnails, an audio player) and a command line
  (`GrayWolf.exe disk-export --game <id> --install <dir> --out <dir>`, `GrayWolf.exe --help`).
  Both run the same export.
- **Hashed names back**: name packages (`package_index`) turn the hashed asset names of the recent
  games back into names; they update from the releases (see [Updates and network](doc/updates-and-network.md)).

## Download

From the [latest release](https://github.com/Kenshin9977/GrayWolf/releases/latest)'s assets
(Windows 10 or 11, x64; signed), take either:

- **The installer**, `GrayWolf-<version>-x64-setup.exe`: installs for your user only, no
  administrator rights, in `%LocalAppData%\Programs\GrayWolf`, with a Start menu entry and an
  uninstaller (your `graywolf.json` settings are kept when uninstalling).
- **The portable zip**, `GrayWolf-<version>-x64.zip`: unzip it anywhere you can write to (not
  `Program Files`) and run `GrayWolf.exe`.

Either way, GrayWolf then updates itself from the releases
(see [Updates and network](doc/updates-and-network.md)).

Building it yourself: see [BUILDING.md](BUILDING.md).

## Games

Every PC Call of Duty from 2003 to 2026, by its `--game` id:

| Years | Games |
|---|---|
| 2003-2008 | `cod1`, `cod2`, `cod4`, `waw` |
| 2009-2014 | `mw2`, `bo1`, `mw3`, `bo2`, `ghosts`, `codol` (Call of Duty Online), `aw` |
| 2015-2019 | `bo3`, `iw` (Infinite Warfare), `mwr`, `ww2`, `bo4`, `mw2019` |
| 2020-2026 | `coldwar`, `mw2cr` (Modern Warfare 2 Campaign Remastered), `vanguard`, `mwii` / `mwii_sp` (Modern Warfare II: multiplayer, co-op and DMZ / campaign), `mwiii` / `mwiii_sp`, `bo6` / `bo6sp`, `bo7`, `mw4` / `mw4sp` |

What each one exports, kind by kind, and what it reads: [doc/games.md](doc/games.md).

A few games were built and tested on part of the game only: their other modes may be incomplete
([detail](doc/games.md#tested-on-part-of-the-game)), and a report with the export log is welcome.
- `mw2019`: campaign, co-op and part of multiplayer and Warzone (a few full-game multiplayer zones may misname some models).
- `bo7`: multiplayer and zombies only (the campaign is untested).

## Documentation

Each page is short and stands alone.

| Page | What is in it |
|---|---|
| [Games](doc/games.md) | the table of games and kinds, the notes per kind, the input each game takes |
| [Data dumps](doc/data-dumps.md) | material and sound links, script bundles, map entities, weapons and weapon stats |
| [Export formats](doc/export-formats.md) | model, anim, image and sound formats; Black Ops III Mod Tools files |
| [Maps](doc/maps.md) | where a map goes (Blender, Radiant .map, BO3 Mod Tools, BO3 usermap), its entities, collision, opening in Blender; can I get a .map or .d3dbsp? |
| [Command line](doc/command-line.md) | `disk-export`, the shared options, the other commands, environment variables |
| [MCP](doc/mcp.md) | GrayWolf as a Model Context Protocol server for AI agents |
| [Updates and network](doc/updates-and-network.md) | the update check, string tables, full-size images from a game's CDN |

## Credits and license

GrayWolf is a modified version of [Greyhoundx](https://github.com/dest1yo/Greyhoundx) by dest1yo,
itself a fork of [Greyhound](https://github.com/Scobalula/Greyhound) by Scobalula, which is based
on Wraith Archon by DTZxPorter. It was renamed once little of the original code was left.
It uses [OpenAssetTools](https://github.com/Laupetin/OpenAssetTools) for the `*-oat` games and runs
[acts](https://github.com/ate47/atian-cod-tools) and [gsc-tool](https://github.com/xensik/gsc-tool)
to decompile scripts, [cod-luajit-decompiler](https://github.com/Nico-Posada/cod-luajit-decompiler)
and [CoDLuaDecompiler](https://github.com/Nico-Posada/CoDLuaDecompiler) to decompile Lua files,
and [FFmpeg](https://ffmpeg.org) to decode WMA sounds. Films are decoded by
[librempeg](https://github.com/librempeg/librempeg) (an FFmpeg fork, GPL-3.0 or later; its license and
source reference are beside its DLLs in `ffmpeg/`). The names of hashed assets come from the
community's [cod-name-db](https://github.com/echo000/cod-name-db) (echo000) and
[hash-slinging-slasher](https://github.com/KingslayerKyle/hash-slinging-slasher) (KingslayerKyle and
its contributors). The weapons' in-game names come from SadSlothXL's
[COD-Weapon-codenames](https://github.com/SadSlothXL/COD-Weapon-codenames), with the author's
agreement, and the sources it credits: [The Stig](https://github.com/Stiggary), the
[Call of Duty Wiki](https://callofduty.fandom.com/wiki/Call_of_Duty_Wiki) and the CoD HQ Weapons
Database. The model preview's environments
(`environments\`) are baked from [Poly Haven](https://polyhaven.com) HDRIs, CC0 (public domain):
Studio Small 09 and Empty Warehouse 01 by Sergej Majboroda, Kloofendal Overcast and Kloofendal 48d
Partly Cloudy by Greg Zaal (`environments\NOTICE.txt`). The model viewport's ambient occlusion is
Intel's [XeGTAO](https://github.com/GameTechDev/XeGTAO) and its optional anti-aliasing filter
[SMAA](https://github.com/iryoku/smaa) (both MIT; their licenses are beside their sources in
`src/GrayWolf/GrayWolf/PreviewPost/ThirdParty`).

GrayWolf is distributed under the GNU General Public License v3.0, as the projects it comes from;
see [LICENSE](LICENSE).
