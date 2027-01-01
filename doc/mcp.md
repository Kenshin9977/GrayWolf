# For AI agents (MCP)

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · **MCP** · [Maps](maps.md) · [Updates and network](updates-and-network.md)

`GrayWolf.exe mcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server over
stdio: an agent (Claude Code, Claude Desktop, any MCP client) lists the installs, their zones,
finds which zone defines an asset (camos by display name, weapons, operators, skins and levels by in-game name too:
`AK-27`, `Mike Harper`, `Toshin`), reads text assets and asset
details, estimates and runs exports (Black Ops III mod tools files included), follows or cancels
a background export, and gets a rendered preview of a model.

```
claude mcp add graywolf -- "C:\path\to\GrayWolf.exe" mcp
```

Claude Desktop, in `claude_desktop_config.json`:
`"mcpServers": { "graywolf": { "command": "C:\\path\\to\\GrayWolf.exe", "args": ["mcp"] } }`.

## Tools

- `graywolf_list_installs`, `graywolf_list_zones`, `graywolf_find_assets`: the installs, their
  zones (with level names), and which zone defines an asset (`on_cdn`: a Warzone cosmetic zone
  only the game's CDN holds, downloaded when exported; effects: kind `fx`). `game` takes `warzone` too.
- `graywolf_game_info`: what a game exports: its kinds, the formats of each, its options
  (`map_radiant`, `material_gdt`, `with_heads`...), and whether its full-size images are on its
  CDN. Read from GrayWolf's own code, so it always matches the build you run.
- `graywolf_read_text`: the text of localized strings, rawfiles (Lua too), string tables or
  scripts (`decompile` for source), returned in the answer and never kept on disk. A long text
  comes in pages (`offset`, `max_bytes`).
- `graywolf_asset_info`: a model's bones, LODs (vertices, faces) and materials with their images;
  an image's size, format and mips; a sound's length, rate and channels; an anim's frames, fps and
  bones. The assets are exported to a temporary folder, read, and the folder deleted.
- `graywolf_estimate`, `graywolf_export`: the size of an export, then the export itself.
  `graywolf_export_status` / `graywolf_export_cancel` follow an export started with `wait=false`.
  A client that supports MCP tasks can run `graywolf_export` as a task instead.
  `model_images` places each model's textures as the GUI's **Model textures** does: `true`/`"on"`
  (`models/<model>/images/`, the default), `"material"` (one folder per material) or
  `false`/`"off"`; `split_maps` splits the packed maps (`true`, `false`; not given, only for Cast,
  as the GUI and the command line do); `image_lists` writes each material's `<material>_images.txt`
  ([export formats](export-formats.md)).
- `graywolf_preview_model`: a rendered PNG of a model.

## Where things go

Exports go under `%LOCALAPPDATA%\GrayWolf\mcp` unless `--out <dir>`, the `GRAYWOLF_MCP_OUT`
variable or `"mcp_out"` in `graywolf.json` says otherwise; nothing is written anywhere else, an
install is never written to and no game is started. One export runs at a time. While a client
keeps the server running, GrayWolf cannot update itself: close the client first.

The server changes none of your settings but one, and only with your answer: full-size images.
For Modern Warfare 2019, Modern Warfare II, MWIII, Black Ops 6, Black Ops 7 and Modern Warfare 4, an export follows
the `cdn_images` setting the GUI uses ([Updates and network](updates-and-network.md#full-size-images-from-the-games-cdn)).
When it is `ask`, the server asks you once, through your client, before the export; your answer
is saved as `cdn_images`, and neither the GUI nor the server asks again. They are kept in the folder of the
`cdn_dir` setting (or `--cdn-dir <folder>`, given to the server). With a client that cannot
ask questions nothing is downloaded, and the export's result says how many images stayed at a
lower size and how to turn the download on. A string table may be downloaded once per game build
([Updates and network](updates-and-network.md#string-tables)).

The server and its exports keep their temporary files in the `temp_dir` folder, or in the one of
`--temp-dir <folder>` given to the server ([Temporary files](updates-and-network.md#temporary-files)).

## Reading these docs

Each page here is short and stands alone: [Games](games.md) for what a game exports and the
`--game` ids, [Command line](command-line.md) for commands and options, [Data dumps](data-dumps.md)
for the tables and weapon data.
