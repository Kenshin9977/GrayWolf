# Export formats

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · **Export formats** ·
[Command line](command-line.md) · [MCP](mcp.md) · [Maps](maps.md) · [Updates and network](updates-and-network.md)

In the GUI, every format is in **Settings > Export formats…**, and beside **Export** in **Formats & options**: the same
settings. An export by zone or map writes the kinds ticked in **Formats & options**: Models, Images and Maps until you
change them. The command line has its own options, named below.

- **Models**: [Cast](https://github.com/dtzxporter/cast) by default (Blender and Maya plugins from
  its releases), or SEModel, glTF/GLB, OBJ, Maya `.ma`, XNALara, SMD, xmodel_export/xmodel_bin
  (`--model-format`). Each model gets a `<model>.materials.json` sidecar (textures per slot,
  shading settings); Cast files carry the same materials.
- **Transparency and layers of Black Ops 4 and Cold War models** are read from the game's own shaders: the
  sidecar says which materials are opaque, blended, added (glows) or darken what they lie on; a decal that
  only changes the relief under it is drawn as nothing, or as the darkening it makes. Cold War's layered materials keep their layers, and
  an animated screen shows its first picture.
- **Models in Blender**: for the game's own shading, use the `<model>_import.py` written beside each
  Cast or glTF model (GrayWolf's *Open in Blender*, or Blender's Text Editor > Open > Run Script).
  It reads the `.materials.json`, where each value's channel and the game's curves are. Cast's own
  Blender add-on takes a texture whole, so an export in Cast also splits the packed maps its
  materials read (**Split maps** below) and the `.cast` names the split files in its slots. With
  the split off, it names only the textures that read right whole, the packed ones as `extra0`,
  `extra1`...
- **Whole characters** (`_COMPLETE`, `_ASSEMBLED`): beside a model's own file, its folder may hold one file with
  several models on one skeleton, in the same formats, with its own `_import.py` and a `.parts.json` naming
  the models in it. Open that one file: nothing is left to place by hand.
  - `<body>_COMPLETE_LOD0`: a body and the pieces the game itself dresses it with
    ([Characters in pieces](games.md#notes-kind-by-kind)).
  - `<body>_ASSEMBLED_LOD0`: models **you** picked together that fit one skeleton (a body, a head, a cannon),
    placed as the Viewport shows them, even from different zones. 2 to 32 picked models; those that do not
    fit keep only their own files, and the panel says which. On the command line: `--join-models` with `--assets`.
    The Library's **Save as one file** writes the same from models already exported, in Cast (without face shapes).
- **Split maps**: `--split-maps` (GUI **Packed maps**) says when the packed maps are also written as
  one standard file each (`<image>_normal`, `_roughness`, `_metalness`, `_ao`...; PNG, or TGA when
  the images are TGA) beside the stored ones:
  - `auto` (the default): for the models written in Cast, and for a map's Cast scene
    (`--map-cast on`). Other formats get no extra file.
  - `on`: for every model and map of the export folder, whatever the format.
  - `off`: never. The files take room: two Modern Warfare 2019 characters in DDS go from 75 to
    198 MB, two Black Ops III ones from 64 to 101 MB.

  Earlier versions saved `off` for every game opened in the GUI, chosen or not: the first start of
  this version sets those back to `auto`, once. To keep it off, choose **As stored** again.

  The stored images are written either way, and the `.materials.json` describes those. A `.cast`
  that is already in the folder and up to date is kept: to get the split names in one exported
  before, export it to another folder or turn off skipping existing models.
- **Materials**: the packed maps are read as each game stores them, in the Blender import scripts,
  the preview and `--split-maps` (one standard file per map: `_normal`, `_roughness`,
  `_metalness`, `_ao`...). The normal of Infinite Warfare to Black Ops 7 is octahedral (green and
  alpha). The normal maps of Call of Duty 2 to Ghosts are two slopes, not a unit vector's x and y:
  their shaders light `normalize(x, y, 1)` (CoD4, World at War, MW2, Black Ops, MW3 and CoD Online:
  x = alpha × 4.08 − 2.08, y = green × 4.06452 − 2.06452; BO2 red and green × 4.015748 − 2.015748;
  Ghosts twice its signed red and green; CoD2 alpha and green × 2 − 1). With `patchnormals` on
  (the default) a PNG, TGA or TIFF is written as that normal, a plain XYZ normal map (green as the
  game stores it, DirectX); off, or in DDS (the game's own blocks, never patched), as stored, the
  sidecar giving the slopes' channels, scale and bias,
  which the preview, the Blender scripts and `--split-maps` decode the same way.
- **Foliage of Call of Duty** (the first): its `skins/foliage_masked@*` and `skins/foliage_detail@*`
  images show the plant where their alpha is low. Their alpha is written inverted, in every format,
  DDS included, so that the plant is the opaque part, as in every other image.
  A gloss becomes a roughness through the game's own curve where it is known (Black Ops,
  BO2, BO3, BO4, Advanced Warfare, MWR, WWII, Infinite Warfare, MW2019 and the older IW games, read
  off their shaders: CoD4 to CoD Online and Ghosts light a Phong lobe of power 2^(9.3775 g) + 7, read as a
  Blinn power four times it; Black Ops' specular alpha is a roughness, its gloss 1 − alpha);
  MWIII and later store `1 - roughness` (their shaders: roughness = 1 - gloss); Cold War's `_g`
  maps are the roughness itself. The specular map
  of MW2, MW3, CoD Online, Black Ops, BO2 and Ghosts is gamma 2.0 (their shaders square it); Black
  Ops' and BO2's is the reflectance itself (F0 = map²), the other pre-PBR games' a reflection
  colour scaled to 0.2 (MW2, MW3, CoD Online and Ghosts: by the material's envMapParms.x instead, up to 1,
  where the material holds one). MW2 Campaign Remastered's colour and specular maps are gamma 2.0
  too (F0 = specular²); its materials whose technique set holds `os0` pack the specular map, red
  the reflectance (F0 = red², grey), green the gloss, blue the occlusion: the sidecar names the
  specular's channel (`"mask": true`, `"channel": "r"`, F0 = tint × channel^gamma), which the
  preview, the Blender scripts and `--split-maps` read. Its weapon camos (`dc1` technique sets)
  are a colour layer over the colour map, through the camo mask. The metalness comes from the colour map's alpha on Infinite Warfare, MW2019, MWIII,
  Black Ops 6 and 7 and Modern Warfare 4 (a reflectance: up to 0.1 a non-metal's F0, above it the
  metal; a colour map stored without alpha, such as BC1, gives no metalness), and from WWII's
  specular map.
- **Model textures**: each image is written once, in the export's `images/` folder
  (`<out>/<game>/images/<image>.png`), however many models read it. The setting `model_images`
  (GUI **Model textures**, `--model-images`) says how the models reach them:
  - `on` (the default): each model folder also gets its own `images/`, holding the textures its
    materials read as hard links to the shared files (no extra disk space; a copy where a link
    cannot be made, such as another drive or FAT). The model files, the Cast materials, the
    `.materials.json` and the Blender script name `images\<image>.png`: the model folder can be
    moved or zipped whole.
  - `material`: the same, one folder per material: `models/<model>/images/<material>/<image>.png`
    (the material's name without its folder part; a texture two materials read is in both
    folders, two links to one file).
  - `off`: no copy beside the model; its files name `..\..\images\<image>.png`.

  Switching values and exporting again rewrites the models' files and moves the links; files the
  model no longer names are removed from its `images/`. The Library's "Hide model textures" filter
  hides the links. `exportmodelimg` in `graywolf.json` (default `true`; GUI **With their
  textures**, under **Model format**) is whether a model's textures are written at all; `false` writes the models
  alone (the material GDT turns it back on), and the GUI's result says so.
- **Image lists**: `exportimgnames` in `graywolf.json` (GUI **Model format > + Image lists**,
  `--image-lists on`; off by default) also writes `<material>_images.txt` beside each model, one
  per material, as Greyhound did: a CSV `semantic,image_name`, the semantic named from the game's
  hash where it is known, else the material's role for that image (`albedo`, `normal`...), else
  `unk_semantic_0x<hash>`; the image as the model names it (a path relative to the model folder,
  with its extension). Each export with it on rewrites a listing that changed and removes the
  listing of a material the model no longer has; with it off, the listings are left as they are.
  Greyhound's other image settings are gone: `mdlmtlfolders` (its
  `_images/<material>/` folders) is `model_images=material`, and `global_images` is the shared
  `images/` folder every export now uses. A `graywolf.json` that still holds them is not read
  for them.
- **Anims**: Cast, SEAnim or xanim_export (`--anim-format`), with their notetracks (on Black Ops 6,
  7 and Modern Warfare 4 a one-shot sound note is `AudioOneShot@<sound alias>`). An XANIM_BIN
  without its skeleton is written with a warning.
- **Images**: PNG, TGA or DDS (`--image-format`).
- **Sounds**: Opus (the default), WAV or FLAC (`--audio-format`). Opus
  keeps the Opus of Cold War, Vanguard, Modern Warfare II, MWIII, Black Ops 6/7, Modern Warfare 4 and MW2019 as it is
  (repackaged in Ogg, not re-encoded); the other games' sounds are encoded (64 kb/s a channel,
  48 kHz).
- **Maps**: a `.glb` with a Blender import script (instanced props, materials, lights), or a Cast
  scene (`--map-cast`); `--map-radiant` writes a Radiant `.map` with its models and lights,
  `--map-textures full|2k|1k` sizes the textures (with DDS images; `none`: the geometry alone, no texture), `--image-cache <folder>` shares the images between exports of one game. Every
  map export also writes its lights as `<map>_lights.json` (Cast has no light node). The `.glb`'s
  lights follow `KHR_lights_punctual`: `range` in metres, a spot's inner cone kept. See
  [Maps](maps.md#lights).

## Hitboxes

`--model-hitboxes` (GUI **Hitboxes**; off by default; Black Ops III and Black Ops 4) also writes what
bullets hit on each model: `<model>_HITBOX`, beside the model and in the same formats. It holds the
game's own boxes, one per bone that has one, each bound to its bone on the model's skeleton. A box is
named by its bone and hit location (`j_head__head`, `tag_eggsack_weakspot_le__torso_lower`) in OBJ, Cast,
glTF, Maya, XMODEL_EXPORT and XMODEL_BIN; SEModel has no mesh names. An OBJ has the boxes and
no skeleton: take the Cast or Maya file for the rig.

In the Black Ops III Mod Tools, the xmodel's **Hit Box Model** field takes the `_HITBOX` XMODEL_BIN; the
models' GDT (below) fills it in when the file is there. A large prop's bullet mesh is not written.

## Black Ops III Mod Tools

- **A character's skeleton** (`--bo3-skeleton`, GUI **Skeleton**; off by default): Infinity Ward's and
  Sledgehammer's characters have Black Ops III's bone names on other axes (right side and spine), so
  its stock anims break them. With it the bones are on Black Ops III's axes, in every model format; the
  mesh does not change. Give the XMODEL_BIN written that way to `--xanim-rig`, and the game's own anims come
  out on the same axes; Cast and SEAnim anims keep the game's. Measured on WWII's zombies; a model on Black Ops III's axes
  already is left as it is.
- **The models' GDT** (`--material-gdt auto|on|off`, GUI **Mod tools materials**): the Mod Tools' APE
  lists an asset only when a `.gdt` in `source_data` declares it. GrayWolf writes one,
  `<out>/<game>/source_data/graywolf_<game>.gdt`: the models (naming their XMODEL_BIN or
  XMODEL_EXPORT), their materials and their images.
  - The anims written as XANIM_BIN get theirs beside it, `graywolf_<game>_anims.gdt`: each file, the
    skeleton it was made on (`--xanim-rig`), its type (delta, relative...) and whether it loops. Its
    paths take `anims/` copied to `xanim_export/graywolf/<game>/anims/`, where `--mod-tools` puts it.
    An anim already in the export folder is not written again and gets no entry: use a new folder.
  - `auto` (the default): when the models are written as XMODEL_BIN or XMODEL_EXPORT. Other formats
    alone get no GDT and no extra file.
  - `on`: always; XMODEL_BIN is added when neither format is on, and the models' images when they
    are off. With `--map-radiant on`, the map's GDT gets its materials too.
  - `off`: never.

  A Black Ops III material keeps the game's own material type (`lit_micro_tile_blend`,
  `lit_decal_reveal`...), which the Mod Tools know by the same name, with its images and its values
  (gloss range, tints, tiling...) in the fields of that type. The other games' materials take the
  nearest type of the Mod Tools.

  To use it, copy `<out>/<game>/` to `model_export/graywolf/<game>/` in the Black Ops III folder and
  the `.gdt` to its `source_data/`, then restart APE; or set **Mod tools files** to **Into the BO3
  Mod Tools** (`--mod-tools on`), which puts both in place.

  The GDT needs textures as Black Ops III reads them, written beside the stored ones in `images/`:
  the packed maps split (Black Ops 7's normal, gloss and occlusion, each its own image), a DDS or TGA also as PNG. This
  takes time and room on a first export. With `exportmodelimg` `false`, `auto` writes no GDT.
  The XMODEL files then name their materials as the GDT does (lower case, `_` for other characters).
  A `graywolf.json` from 0.26 or earlier held `off` for every game opened in the GUI, chosen or not:
  the first start of this version sets those to `auto`, once. Choose **None** again to keep it off.
- `--sound-aliases` writes an alias CSV; its sounds are written as WAV where they would be Opus (the
  mod tools read WAV and FLAC).
- `--type gdt` writes asset entries.
- `--mod-tools on` writes these files (and `--map-radiant`'s map) straight into an installed Black
  Ops III Mod Tools tree, under GrayWolf names (`map_source/graywolf/`, `model_export/graywolf/`,
  `source_data/graywolf_*.gdt`, `share/raw/sound/aliases/graywolf_*.csv`); `--mod-tools-root` names
  the Black Ops III folder (default: `bo3_mod_tools_root` in `graywolf.json`, else the install found
  with them). A write that fails says why (file open in another program, access denied or
  Controlled folder access, disk full). In the GUI (**Mod tools files**) the default is `auto`: the
  Radiant map, a GDT set to `on` and the sound aliases go into the Mod Tools when they are installed;
  the GDT `auto` adds stays in the export folder. The command line writes there only with `on`.

What an export needs for what else is on (for example the images `--material-gdt` names) is set for
that run, not saved.

A `graywolf.json` from an earlier version keeps its formats; a format given on the command line
holds for that run only.
