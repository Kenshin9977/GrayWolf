# For AI agents (MCP)

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · **MCP** · [Maps](maps.md) · [Updates and network](updates-and-network.md)

`GrayWolf.exe mcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server over
stdio: an agent (Claude Code, Claude Desktop, any MCP client) lists the installs, their zones,
finds which zone defines an asset (camos by display name too), estimates and runs exports (Black
Ops III mod tools files included), follows or cancels a background export, and gets a rendered
preview of a model.

```
claude mcp add graywolf -- "C:\path\to\GrayWolf.exe" mcp
```

Claude Desktop, in `claude_desktop_config.json`:
`"mcpServers": { "graywolf": { "command": "C:\\path\\to\\GrayWolf.exe", "args": ["mcp"] } }`.

Exports go under `%LOCALAPPDATA%\GrayWolf\mcp` unless `--out <dir>`, the `GRAYWOLF_MCP_OUT`
variable or `"mcp_out"` in `graywolf.json` says otherwise; nothing is written anywhere else, an
install is never written to and no game is started. The server downloads no image from a game's
CDN; a string table may be downloaded once per game build
([Updates and network](updates-and-network.md#string-tables)). One export runs at a time. While a
client keeps the server running, GrayWolf cannot update itself: close the client first.

## Reading these docs

Each page here is short and stands alone: [Games](games.md) for what a game exports and the
`--game` ids, [Command line](command-line.md) for commands and options, [Data dumps](data-dumps.md)
for the tables and weapon data.
