# Export formats

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · **Export formats** ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

- **Models**: [Cast](https://github.com/dtzxporter/cast) by default (Blender and Maya plugins from
  its releases), or SEModel, glTF/GLB, OBJ, Maya `.ma`, XNALara, SMD, xmodel_export/xmodel_bin
  (`--model-format`). Each model gets a `<model>.materials.json` sidecar (textures per slot,
  shading settings); Cast files carry the same materials.
- **Materials**: the packed maps are read as each game stores them, in the Blender import scripts,
  the preview and `--split-maps on` (one standard file per map: `_normal`, `_roughness`,
  `_metalness`, `_ao`...). The normal of Infinite Warfare to Black Ops 7 is octahedral (green and
  alpha). A gloss becomes a roughness through the game's own curve where it is known (Black Ops,
  BO2, BO3, BO4, Advanced Warfare, MWR, WWII, Infinite Warfare, MW2019 and the older IW games, read
  off their shaders); MWIII and later store `1 - roughness` (their shaders: roughness = 1 - gloss). The metalness comes from the colour map's alpha on Infinite Warfare, MW2019, MWIII,
  Black Ops 6 and 7 (a reflectance: up to 0.1 a non-metal's F0, above it the metal), and from
  WWII's specular map.
- **Anims**: Cast, SEAnim or xanim_export (`--anim-format`), with their notetracks. An XANIM_BIN
  without its skeleton is written with a warning.
- **Images**: PNG, TGA or DDS (`--image-format`).
- **Sounds**: WAV (the default), FLAC or Opus (`--audio-format`, or **Settings > Sounds**). Opus
  keeps the Opus of Cold War, Vanguard, MWIII, Black Ops 6/7, Modern Warfare 4 and MW2019 as it is
  (repackaged in Ogg, not re-encoded); the other games' sounds are encoded (64 kb/s a channel,
  48 kHz).
- **Maps**: a `.glb` with a Blender import script (instanced props, materials), or a Cast scene
  (`--map-cast`); `--map-radiant` writes a Radiant `.map` with its models, `--map-textures
  full|2k|1k` sizes the textures (`none`: the geometry alone, no texture). See [Maps](maps.md).

## Black Ops III Mod Tools

- `--material-gdt` writes a GDT for the exported materials (and the models' xmodel entries, naming
  their XMODEL_BIN; an xmodel format is then always written, with the models' images).
- `--sound-aliases` writes an alias CSV; its sounds are written as WAV where they would be Opus (the
  mod tools read WAV and FLAC).
- `--type gdt` writes asset entries.
- `--mod-tools on` writes these files (and `--map-radiant`'s map) straight into an installed Black
  Ops III Mod Tools tree, under GrayWolf names (`map_source/graywolf/`, `model_export/graywolf/`,
  `source_data/graywolf_*.gdt`, `share/raw/sound/aliases/graywolf_*.csv`); `--mod-tools-root` names
  the Black Ops III folder (default: `bo3_mod_tools_root` in `graywolf.json`, else the install found
  with them). A write that fails says why (file open in another program, access denied or
  Controlled folder access, disk full).

What an export needs for what else is on (for example the images `--material-gdt` names) is set for
that run, not saved.

A `graywolf.json` from an earlier version keeps its formats; a format given on the command line
holds for that run only.
