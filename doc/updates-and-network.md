# Updates and network

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · **Updates and network**

GrayWolf goes online for three things only, each of which can be turned off: the update check, the
string tables of the games that encrypt their texts, and (only if you allow it) full-size images
from a game's CDN. It never starts a game and never writes to an install.

## Updates

At start, the GUI checks the latest release of [Kenshin9977/GrayWolf](https://github.com/Kenshin9977/GrayWolf)
in the background:

- **Hash name packages** (the `package_index` folder, which turns hashed asset names back into
  names) are downloaded, checked against the release's sha256 and swapped in. If anything fails,
  the previous files stay. They are built with each release, and again each week when their
  sources move, from the community's name lists:
  [cod-name-db](https://github.com/echo000/cod-name-db) and
  [hash-slinging-slasher](https://github.com/KingslayerKyle/hash-slinging-slasher) (the names its
  contributors recover for Black Ops 4 to Modern Warfare 4, every asset type: effects, technique
  sets, Lua files... as well as models, images and sounds; each name is kept only if it hashes to
  its key under its game's rule), and the names found for GrayWolf itself (Modern Warfare 4's
  per-map blended materials). GrayWolf itself never downloads them. A `package_index` you built yourself (one without
  `hash-packages.json`) is never overwritten: `GrayWolf.exe update --force` replaces it.
- **A newer GrayWolf** is only announced, in a bar under the menu: *Download*, then
  *Restart now*, replaces the program files (not your settings or `package_index`) once
  GrayWolf has closed. Or click *Later*. An installed GrayWolf updates the same way, and Windows'
  installed apps list shows the new version. If the replacement stops halfway (the machine shut
  down, the helper ended), the next start of GrayWolf (or `GrayWolf.exe update`) puts the previous
  version back whole, even with the startup check off; a GrayWolf started while the replacement
  runs leaves it alone.
- From the command line: `GrayWolf.exe update` updates the packages and reports a newer
  GrayWolf; `--check` only reports; `--app` also installs the newer GrayWolf.
  Exports never check for updates. The program is not replaced while another
  GrayWolf runs from the same folder (another window, an export, an `mcp` server): the update
  says which process to close.

To turn the check off, untick **Settings > Updates > Check at startup**, set
`"auto_update": "false"` in `graywolf.json`, or set the environment variable
`GRAYWOLF_NO_UPDATE=1`. `update_repo` in `graywolf.json` picks another repository; a private one
needs a GitHub token: set `GRAYWOLF_GITHUB_TOKEN`, or tick **Use the GitHub CLI's token** (it runs
`gh auth token`). The token is sent only to the GitHub API and is never saved.

## String tables

Modern Warfare 2019, Cold War, Vanguard, Modern Warfare II, Modern Warfare III, Black Ops 6, Black
Ops 7 and Modern Warfare 4 encrypt their texts (localized strings, bone and notetrack names). The table that decrypts
them belongs to one build of the game, and is not shipped with GrayWolf: the first export of a game
downloads the table published for its exact build (matched by the exe's size and timestamp) from
[wolff-string-tables](https://github.com/Kenshin9977/wolff-string-tables), checks its SHA-256 and
keeps it in `%LOCALAPPDATA%\wolff\string_tables`. A downloaded table is used only if a sample of the
install's texts decrypts right with it.

When none is published for your build (a game just updated), GrayWolf rebuilds one from the
install's own zones (about a minute, once; a few texts may come out wrong), except Modern Warfare
2019, whose texts are then written empty. `GRAYWOLF_NO_STRING_CIPHER=1` turns the download off.

## Full-size images from the game's CDN

Modern Warfare 2019, Vanguard (Battle.net), Modern Warfare II, MWIII, Black Ops 6, Black Ops 7 and Modern Warfare 4 install
only an image's low mips; the game downloads the large ones while it is played. GrayWolf looks for them in this
order: the installed packages, the game's own `xpak_cache` (read only), GrayWolf's downloads folder,
then the game's CDN.

- **GUI**: asks once, at the first download ever, and keeps the answer; a checkbox under the export
  formats changes it (`cdn_images` in `graywolf.json`: `ask`, `on` or `off`).
- **Command line**: downloads with `--cdn-images`, or when `cdn_images` is `on`; never asks. The
  report counts the images left at a lower size.
- **MCP server**: follows `cdn_images` too. When it is `ask`, it asks once through your client
  (if the client can ask questions) and saves the answer as the GUI does; otherwise nothing is
  downloaded and the export's result counts the images left at a lower size.
- `GRAYWOLF_OFFLINE_IMAGES=1` turns off both the game's cache and the CDN.

**Where they are kept**: `%LOCALAPPDATA%\GrayWolf\cdn`, or the folder you choose, on any drive:
**Downloads folder…** in the GUI's question and under the *Full-size images* box of the export formats,
`"cdn_dir"` in `graywolf.json`, or `--cdn-dir <folder>` for one run. The folder is made when missing.
What was already downloaded stays where it is and is still read from there (the default folder, and
each folder chosen before in the GUI), so nothing is downloaded twice and nothing is moved or deleted;
to free the old drive, move the old folder's contents into the new one yourself. When the folder cannot
be written (its drive is absent, no rights, the drive is full), GrayWolf says so and downloads nothing:
it never uses another folder instead.

The same choice covers Modern Warfare 4's Warzone cosmetic zones that only the CDN holds
(`wz26_tr_cdn`, 46 066 zones of 33 to 170 KB, 2 GB in all, marked CDN in the zone list): one is downloaded when
you export it, never to list or index the install, and kept in the same folder. Without the choice
(or offline) the export lists the zone as needing a download and writes nothing for it.

It also covers the films of Modern Warfare II, MWIII, Black Ops 6, Black Ops 7 and Modern Warfare 4
that only the CDN holds (most store, bundle and loadout videos: about 160 of MWII's, 500 of MWIII's,
1 000 of Black Ops 6's, 1 600 of Black Ops 7's and 1 100 of Modern Warfare 4's, a few MB to a few
hundred MB each). The install index knows each film's size and where it is without downloading
anything; Load Game marks those films **CDN** with their size, and `disk-where --type video` gives
`film_cdn <bytes>`. A film is downloaded, in 2 MB pieces from the same server as the images, when you
preview or export it (the GUI shows the MB downloaded), then kept in the same folder: it is downloaded
whole before it plays. Without the choice (or offline) it is listed as `absent` and the command line's
report counts it (`films_not_downloaded`).

## Temporary files

GrayWolf keeps what it worked out from the games (install indexes, extracted zones, names...) in `greyhound_*` and
`graywolf_*` folders, so that the next start and the next export are faster. They are in Windows' temporary folder
(`%TEMP%`), or in the folder you choose, on any drive:

- **GUI**: **Temporary files folder…** in **Settings > Temporary files**, and under **Downloads folder…** in the export
  formats. It is used from the next start of GrayWolf.
- `"temp_dir"` in `graywolf.json` (empty: `%TEMP%`; a relative path starts from GrayWolf's folder), or
  `--temp-dir <folder>` for one run (a relative path starts from the current folder).

The folder is made when missing. Everything temporary goes there, that of the programs GrayWolf starts (Blender, FFmpeg,
the script decompilers) included. Nothing is moved or deleted when you change it: to keep the indexes already made, close
GrayWolf and move the `greyhound_*` folders from the old folder into the new one; else they are made again. When the folder
cannot be used (its drive is absent, no rights, a path over 120 characters, a name Windows' language settings cannot
write), GrayWolf says so, uses `%TEMP%` for that run and keeps your setting; a command's report says it on a
`temp_dir_problem=` line. `--cache <folder>` still takes the indexes and extracted zones of a run that gives it.

Once a day, in the background, GrayWolf removes from its own folders what was not used for 30 days, and the oldest files
of a folder that grew too large; the install indexes always stay. Untick **Clean up old temporary files** (same places, or
`"temp_cleanup": "off"`) to keep everything: the folder then only grows. The working files a run makes for itself alone
still go at its end. You can delete these folders yourself while GrayWolf is closed: they are made again.
