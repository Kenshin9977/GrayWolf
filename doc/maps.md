# Maps

[README](../README.md) · [Games](games.md) · [Data dumps](data-dumps.md) · [Export formats](export-formats.md) ·
[Command line](command-line.md) · [MCP](mcp.md) · **Maps** · [Updates and network](updates-and-network.md)

`--type map` writes a map's world geometry, static models, entities, lights, sky and terrain (what
each game gives: [Games](games.md#notes-kind-by-kind)).

## Where a map goes

In the GUI, **Map format** picks one destination for a map (each choice names its files), and
the line under it, **Writes:**, lists the files the current settings write. From the command
line, `--target blender|radiant|bo3-modtools|bo3-usermap` sets the same, or the options below.
Every destination also writes the `.glb`, its `<map>_import.py`, `<map>.materials.json` (not with
`--map-textures none`), the map's entities, `<map>.map_ents`, and its lights, `<map>_lights.json`
(see [Lights](#lights)); for some games also the light and the post as the game stores them, `<map>_look.json`
(see [The light as the game stores it](#the-light-as-the-game-stores-it)). After an export, the Load Game panel says what each map wrote
and what else is available (Radiant `.map`, Cast scene, collision, navmesh) with the setting
that writes it. The search box at the top of the panel's settings finds a setting by its name,
its values, the files it writes or another word for it (`.map`, `d3dbsp`, `entities`, `navmesh`).

| Destination (GUI) | Command line | What is written |
|---|---|---|
| Blender (.glb + import script) | (default) | a `.glb` and `<map>_import.py`; also a Cast scene with `--map-cast on` (`<map>.cast`, `models/<model>.cast`) |
| Radiant (.map + XMODEL_EXPORT, GDT) | `--target radiant` (`--map-radiant on --material-gdt on`) | `<map>.map` (the clip map's brushes, the entities, misc_model placements) and `<map>_radiant/` (the world and models as XMODEL_EXPORT, a GDT) |
| Black Ops III Mod Tools (.map, .gdt into the tree) | `--target bo3-modtools` (`--map-radiant on --mod-tools on`) | the same, written into the Mod Tools tree ([Export formats](export-formats.md#black-ops-iii-mod-tools)) |
| Black Ops III usermap (zm_&lt;map&gt;, built) | `--target bo3-usermap`, or `--bo3-usermap create\|build` with the two above | a usermap around the map, as the Mod Tools launcher makes one (`usermaps/zm_<map>/`, `map_source/zm/zm_<map>.map` holding the map as a prefab; one already there is kept); `build` then compiles, lights and links it (minutes) |

- `--map-collision on` also writes the map's collision as `<map>_collision.json` (the clip map's
  brushes, brush models, triggers and triangles, each with its game's contents), for navigation and
  top-down tools.
- `--map-navmesh on` (Black Ops III, Black Ops 4) also writes the AI's navigation mesh as
  `<map>_navmesh.json`: see [AI navigation mesh](#ai-navigation-mesh).
- A Black Ops III, Black Ops 4 or Cold War map always carries the level's baked probe lighting (Black Ops II: its lightmaps),
  with nothing to set in the GUI. On the command line, `--map-lighting off` leaves it out and
  `--map-lighting raw` also writes the game's volumes: see [Baked lighting](#baked-lighting-black-ops-iii).
- `--map-textures full|2k|1k|none`: the textures as they are, or those larger than 2K/1K copied
  smaller beside the map (`maps/textures/`; with `--image-format dds` only: PNG and TGA are written
  whole). A texture that holds a mip at that size gives it and the mips below as the game stores them,
  nothing decoded; one stored without (Cold War's: its top mip alone) is decoded, resized and encoded
  again in its own format. See [Geometry only](#geometry-only) for `none`.
- `--map-textures-encoder best|fast` (GUI: **2K/1K texture copies**): how those encoded copies are compressed.
  `best`, the default, takes the GPU for BC7 and BC6H, one texture at a time; `fast` writes the same
  formats on the CPU, several times faster and a little less exact (BC6H stays as with `best`).
- `--image-cache <folder>`: for many maps of one game in a row, the images shared between exports. An
  image an earlier export wrote, in the same format, from the same install (its files unchanged) and
  the same GrayWolf build, is hard-linked from the folder (copied on another drive) instead of being
  read and converted again; every image written, and every smaller copy, is kept there. Off by default;
  the folder may be shared by exports running side by side. It grows with every new image: delete it
  when it is no longer needed (one folder per game makes that easy).
- `--map-content materials` (GUI: **Map content > Materials again**): only the materials of a map already
  exported to the same folder, with the same options, are written again: `<map>.materials.json` and, with
  `--map-radiant on --material-gdt on`, the material GDT. The geometry, the models and the `.map` stay
  as they are, and only the textures missing from the folder are written. For a new version of
  GrayWolf that reads the materials better, without exporting the whole map again.
- `--bo3-usermap-debug prone|cull|both` adds in-game diagnostics to a usermap (where prone fails,
  which models are culled).

### Questions

- **Can I get a `.map` or a `.d3dbsp`?** A `.map`, yes: **Map format > Radiant** (`--target radiant`)
  writes `<map>.map`, the Radiant source with the clip map's brushes, the entities and the model
  placements, and its models as XMODEL_EXPORT with a GDT. A compiled `.d3dbsp` (or a level's fast
  file) is not written: it is what a game's map compiler builds from that `.map` (for Black Ops III,
  **Black Ops III usermap** compiles, lights and links it in the Mod Tools).
- **Can I edit the world itself in Radiant?** For Black Ops III, `--map-surfaces patches` (**Radiant
  surfaces > As brushes and patches**) writes the world as its source held it instead of as models:
  the brushes with their materials and texture alignment (caulk where nothing is drawn, the clip
  brushes with their own tool material), and what no brush draws as mesh patches with their vertex
  colours, decal layer and collision. A brush side the game cut into several pieces is one side again.
  The patches players collide with come back as the source had them (same rows, points and splits)
  wherever the order of the map's collision points tells them, and so do its curves, as `curve`
  patches with their control points and smoothness; elsewhere, and for patches without collision, the
  drawn triangles are joined into patches that draw the same. It takes one to two minutes more on a
  large map. The pictures a map's lights throw (cookies) that the Mod Tools do not ship are written
  with the material GDT, as `light.gdf` entries. The other games have their drawn triangles joined into mesh patches the same way
  (2,600,000 drawn triangles at most). A patch may hold cells without area: where two
  surfaces touch with different UVs, their common edge is written twice in one patch. When the map
  would pass 85 % of the draw surfaces Black Ops III's compiler takes (393,216: one a patch and one a
  brush side), such cells also link near patches of one material that do not touch; a warning says so.
  They draw nothing and collide with nothing. `--map-fit off` writes no such links.
  The level is closed by a sky box and holds one `umbra_volume` brush, as Treyarch's own sources do:
  keep both, the compiler needs them on a map of that size.
- **Will Black Ops III's compiler take my `.map`?** `GrayWolf.exe map-limits <file.map>` answers in a few
  seconds without compiling: one line for each limit of cod2map (planes, brushes, patches, collision,
  sky, models, decals) with the map's count, and exit code 1 when it would refuse the map.
  With the Mod Tools installed (or named by `--mod-tools-root`), `models_missing` also names the models
  the map places that the tools do not have: the map compiles, but the linker reports each one and the
  level goes without it. `--target bo3-modtools` exports those models with the map.
- **Where are the map's entities?** In `<map>.map_ents` beside the `.glb`, written by every map
  export whose game keeps an entity string: that string as the game stores it. The
  Radiant `.map` holds them too, as its entities. Black Ops 6 and 7 also have a **Map entities**
  kind (a TSV per zone).

## Geometry only

`--map-textures none` (GUI: **Map texture size > None (geometry only)**) writes the map without
reading or writing an image: the `.glb` holds the world, the placed models and the lights, with
untextured materials that keep their names, and no `.materials.json` is written. The
`.map_ents` and, with `--map-collision on` and `--map-navmesh on`, `<map>_collision.json` and
`<map>_navmesh.json` are written as usual. It is for
top-down renders, navigation and other tools that need only the shapes. Black Ops 4's zm_towers
takes 33 s this way, against about 3.5 minutes with `--map-textures 1k`.

In this `.glb`, each node's `extras.kind` says what it is. Blender shows it as the object's
`kind` property:

| `kind` | What it is |
|---|---|
| `world` | the level's own geometry (BSP) |
| `brushmodel` | one of its brush models (doors, movers) |
| `model` | a placed model (static, dynamic or splined) |
| `sky` | the sky model |

A map may place models that another file of the game holds (the teddy bears and perk bottles of Black Ops' Kino der
Toten are in `common_zombie.ff`): GrayWolf finds that file in the install and puts them in the map too. A model no file
holds leaves its objects without a mesh; the report then warns and counts them (`map_models_missing`).

## Models laid along a curve

Black Ops 4, Cold War and the games from Modern Warfare 2019 to Modern Warfare 4 lay roads, kerbs, cables, fences,
trims and some rocks along curves: the game bends the model as it draws it. A map export bends them the same way. A
piece the curve leaves straight stays the shared model, placed; a bent one is a copy of its own,
`<model>_spline_<n>`. The report counts them (`map_splines_straight`, `map_splines_bent`). Those GrayWolf cannot bend
(none on the maps checked) are not drawn: they sit in the hidden group `splines_unplaced`, and the report says how many.

## Blended surfaces

The map compiler merges the materials painted over each other on a surface (dirt over asphalt,
a puddle over concrete) into one material named by their ids (`*23n_28n_49n`; Modern Warfare 2019
without the `*`: `12n_22n_13n`). Each such layer has its own UV set. A map export writes every set:
in the `.glb` layer k is `TEXCOORD_k`, in the Cast scene `u<k>`, in Blender the UV map `UVMap<k>`
(the first is `TEXCOORD_0` / `UVMap`). The games: WWII and the older IW games, Modern Warfare 2019,
Modern Warfare II, Modern Warfare III, Vanguard, Black Ops 6, Black Ops 7 and Modern Warfare 4.

From Modern Warfare 2019 to Modern Warfare 4, the vertex colour of such a surface holds its
layers' weights, not a colour: G the second layer's, B the third's, A the fourth's. The `.glb`
writes them as `_LAYER_WEIGHTS` (and a white `COLOR_0`); Blender's `LayerWeights` attribute. The
`.materials.json` describes the composite's `layers`: layer k's colour and gloss maps, its UV set
(`"uv_set": k`) and its weight (`"weight": "g"`, `"b"` or `"a"`). The Blender import script draws
each layer on its UV map over the layers below by its weight.

**Surfaces the game never draws** (caulk, clips, shadow casters, blank logos: a flag of the
material) are left out of the maps of Modern Warfare II, Modern Warfare III (multiplayer), Black Ops 6, Black
Ops 7 and Modern Warfare 4; the report counts their triangles (`map_triangles_not_drawn`, `map_model_faces_not_drawn`).
So are the shadow casters of Ghosts, Advanced Warfare, WWII, Infinite Warfare, Modern Warfare Remastered and
Modern Warfare 2 Campaign Remastered (`map_shadow_triangles_skipped`).

**Layers as the game lays them** (Modern Warfare 2019, Vanguard, Modern Warfare II and III, Black Ops 6 and 7,
Modern Warfare 4). Each material's own constants say how each of its layers is
tiled, painted, revealed and mixed (cover, multiply, overlay), on the world and on models (a container's paint and stickers, rust on
a crane). The sidecar's `"stack"` holds them, and the Blender import script draws the material by it: painted containers, chipped
paint where the vertices say so, leaves and nets cut out, decals and glass blended. Surfaces the game never draws (caulk, shadow
casters) are left out (`map_surfaces_undrawn`, `map_model_faces_not_drawn` in the report). The models of a map are read with the
vertex colours and the second UV set their materials need, whatever "Export Vertex Colors" says. Leaves, cloth and lamp shades let
light through as their material says. Not drawn: decals projected on what they touch, the refraction of glass and water,
movement. A water body of
Modern Warfare II to Modern Warfare 4 has no image nor colour in its material: it comes out a plain surface.

**Terrain in colour** (Modern Warfare III). The terrain's own textures are put together from the pages the map holds, as
`terrain_<map>_color` and `terrain_<map>_nog` (gloss and normal), and drawn on it.

**Surfaces of Black Ops III, Black Ops 4 and Black Ops Cold War.** Their materials say how each
image is laid: how often it repeats and how it is turned, the colour painted by a mask, the colour of
the whole object over a repeated detail (a rock's), what is bare metal, a gloss without an image, and
up to three grounds laid over one another by a mask or by the vertices' alpha. This is read in the
game's shaders for each of their technique sets, written to the `.materials.json` and drawn by the
Blender import. A map of Black Ops III that names a grime (dust or snow on what faces one way) has it
too (`"weather_cover"`); Black Ops 4's and Cold War's are not drawn. A technique set that was not read
keeps its first layer, its images laid once.

A composite of more than four layers (Modern Warfare 2019 up to 5, Vanguard up to 7) has a second
colour per vertex: R, G, B, A the weights of its fifth to eighth layers. The `.glb` writes it as
`_LAYER_WEIGHTS_1`, Blender as the `LayerWeights1` attribute, the `.materials.json` as `"weight":
"r1"` to `"a1"`. (Before, those surfaces' weights were read with the wrong spacing: on MW2019's
mp_shipment 208 of their 576 vertices had wrong weights, on Vanguard's mp_shipment_s4 510 of 1 200.)

Black Ops' composites (`*302n_132n_15n(<base>_<layer>_<layer>)`) carry the same UV sets and
weights; their technique set names how each layer covers the ones below (`l_sm_r0c0n0s0x0_b1c1n1s1_b2c2n2s2x2`:
a token `<op><k>` per layer). Read off Kino der Toten's layered shaders, with c and a the layer's
colour map and its alpha on its UV set and w its weight, before the colour's gamma: `b` blends
`lerp(below, c, a w)`, `m` multiplies `below x lerp(1, c, w)`, `t` draws c where `a w >= 0.5`, `a`
adds `c a w`. The `.materials.json` gives each such layer `"blend"` (`alpha`, `multiply`, `test`,
`add`), and Blender draws them so: Kino's hall floor gets its paper litter back (a `b` layer of 67
floor composites), its walls their grime and blood. A layer's normal and specular maps
(`"normal"`, `"specular"` in the layer) cover the base's by the same amount as its colour (the game
blends the texels, or picks them, the same way), so the litter has its own bumps and gloss in
Blender; the preview draws their base layer only.

Black Ops II's composites (`lit_sm_r0c0n0x0_b1c1n1s1v1_m2c2`) are described and drawn the same way, as read
in mp_raid's shaders, with two more cases. A `b` layer with `x<k>` keeps its gloss in its alpha and
covers by its weight alone (`"blend": "cover"`). One with `v<k>` is revealed where its alpha is highest
first: `"reveal": [k, e]` gives its cover `saturate((a - lo) / (hi - lo))`, with
`lo = saturate(1 - w - k w^e)` and `hi = saturate(1 - w + k (1 - w)^e)`.

The composites of Ghosts, Advanced Warfare, Modern Warfare Remastered, Modern Warfare 2 Campaign Remastered, WWII and
Infinite Warfare are described and drawn as their shaders do: each layer covers by its map's alpha times its weight,
sharpened by its reveal map (`"reveal_map"`), with its own normal, reflection and, in Ghosts and Infinite Warfare, its
paint (`"color_tint"`): the rust of a metal roof, the snow on a cliff, the grass over a dirt track. Their decals with a
reveal map end where it says too (`"alpha_map"`). Layers past the fourth are not described.

How this was read, and what is left out:

- Modern Warfare III, from its shaders (`techsets_mp_jup_shipment_iw9`): an n-layer composite's
  vertex shader passes n UV sets (set k at the surface's UV offset + (vertex × layer count + k) ×
  8 bytes); its pixel shader draws layer k from the material's colour and gloss maps of layer k,
  sampled on set k, weighted by vertex colour channel k (the 2-, 3- and 4-layer shaders read
  `COLOR.y`, `.yz`, `.yzw`). Black Ops 6's and Black Ops 7's composite shaders
  (`techsets_mp_t10_sm_eclipse`, `techsets_mp_sat_sm_liminal`) pass the same UV sets and loop over
  the layers, layer k weighted by vertex colour channel k (layer 0 by R, which is 255 there).
- On each game's test map, every composite has as many UV sets as its name has ids (MW2019 176 of
  176, MWII 80, MWIII 79, Vanguard 192, Black Ops 6 135, Black Ops 7 104, Modern Warfare 4's
  mp_rew_escape 150), its colour maps in the slots of layers 0 to n-1 (MW2019's
  `12n_22n_22n_13n_13n`: cement, dirt, dirt, puddle, puddle), and a vertex colour whose G, B, A
  vary on its second to fourth layers and are 0 past its last. For MW2019, MWII and Vanguard
  that data is the evidence: their shaders were not read. Modern Warfare 4's composite shaders
  (`techsets_mp_rew_escape`) loop over the layers as Black Ops 7's: a two-layer one reads
  `COLOR.xy`, a three-layer one `.xyz` (1 931 of the map's composites).
- Composites in a `tw` folder (`tw/*28n_24n`) read no vertex colour (Modern Warfare III's, Black
  Ops 6's and Modern Warfare 4's shaders; their vertex colours are all white): each upper layer
  shows where its own mask map says (Modern Warfare 4's shader). Which of the material's maps is
  that mask is not established, so Blender draws their first layer only.
- A composite is told by its name. The map compiler makes these names, one set per map, and the
  name lists GrayWolf reads only hold the ones someone found. A composite still named by its hash
  (`xmaterial_<hash>`) keeps its UV sets and weights in the `.glb`, but its `.materials.json` has
  no `layers`, and Blender draws its first layer. Modern Warfare 4's were found back from their
  hashes on every map (67 959 names; on mp_rew_escape all 2 108 that were hashed) and ship in the
  hash name packages: once they are installed, escape's composites with layers go from 148 to
  2 192.
- The game sharpens each weight by the layer's reveal map (a height map): with w the vertex
  weight, r the reveal map and a, b two numbers of the material, it draws the layer by
  `saturate((r - lo) / (hi - lo))`, where `lo = saturate(1 - w - a w^b)` and
  `hi = saturate(1 - w + a (1 - w)^b)` (Modern Warfare III's and Modern Warfare 4's shaders). Where
  the material keeps a, b and its reveal map is not established, so Blender blends by the weight
  alone. Vanguard's R varies on composites of up to four layers; what it holds is not established.

## Sky

A map whose game draws its sky from an image gets that image as an equirectangular panorama,
`maps/textures/<image>_sky.hdr` (Radiance HDR, linear), which `<map>_import.py` sets as Blender's
world background. It is made in the game's axes (Z up), as the game's own sky shader reads the
image, so it needs no turn in Blender: the sun painted in the sky sits where the map's sun lamp
points (when the artists put it there).

| Game | The sky image | Made from |
|---|---|---|
| Call of Duty | six images its sky shader names (`skyParms env/<name>`: `_rt`, `_lf`, `_bk`, `_ft`, `_up`, `_dn`) | the six, arranged as Quake 3 does: `textures/<name>_sky.hdr` (the six images are not written by the map export) |
| Call of Duty 2 | a cube map (the sky material's colour map) | its six faces, read as sRGB |
| CoD4, World at War, MW2, MW3, Ghosts, Advanced Warfare, Infinite Warfare, MW Remastered | a cube map (GfxWorld's sky) | its six faces, turned by worldspawn's `skyrotation` when it has one; an 8-bit cube read as sRGB, a BC6H one kept HDR. World at War's sky model (domes and cloud layers drawn over the cube) stays visible |
| Black Ops, Black Ops II | a cube shown by the sky box model (`mc_sky_cubemap_hdr`, `mc_skycubemaphdr`) | its six faces, turned by the material's `skyBoxRotation` and read upside down when its size (w) is negative, as the shader does (a cube holding two skies); decoded as it does: Black Ops squares the texels, times the material's `cloudsHeights.z`, worldspawn's `sky_intensity_factor0` (a level view) and the colour temperature its art script sets (`r_skyColorTemp`), Black Ops II takes `rgb / a` times `skyColorParm.y` (HDR); the box model is hidden in Blender (`SKY_HIDES_MODEL`) |
| Black Ops III | a panorama or a cube shown by the sky model (`sky_latlong_hdr`, `sky_hdr`) | read toward the view as its shader does, times the material's `skyScale` (the unit of the map's light), turned by the sun's yaw; shown at the exposure the game gives its open air, to the camera only (the baked light already holds the sky's) |
| Black Ops 4, Cold War | a panorama shown by the sky model of the map's lighting | as Black Ops III's, turned by the sun's yaw |
| WWII | a 2D image of the sky's dome (`sky_c`) | projected back from the dome as the shader reads it (the rim 5° below the horizon, mirrored under it) |
| Modern Warfare 2019 to Modern Warfare 4 | a 2D image, an octahedron unfolded, on a dome around the map or behind it (`sky_3_sky`) | folded back toward the view as its shader does, times the material's brightness; the panorama stands for the dome. |

The panorama is made from the image's pixels whatever `--image-format` says (a PNG of a cube
holds one face). The image itself is still written as before, and the script falls back to it
(`SKY_IMAGE`) when no panorama was made. Later games than those of the table, and the Black Ops 4 and Cold War
maps that draw their sky by scattering: unchanged. The report counts `map_sky_panorama` (and
`_hdr`), `map_sky_unfit` (an image that is not what the game's shader reads: left as the
background), `map_sky_panorama_missing` and `map_sky_sun_offset_deg`, the angle between the
panorama's brightest region above the horizon and the map's sun (a check of the orientation: large
when the painted sun is not where the map's light comes from, or the sky is overcast).

## Baked lighting (Black Ops II)

Black Ops II (and Black Ops, below) lights its world surfaces with baked lightmaps. A map export
keeps them as data:

- each world surface's **lightmap UV** is the custom attribute `_LIGHTMAP_UV` (glTF `TEXCOORD_1`..
  stay the material layers' UVs) and its lightmap's number is the primitive's `extras.lightmap`
  (a material drawn over two lightmaps is one mesh with a primitive per lightmap);
- each lightmap's three pages are images beside the map, in `textures/`:
  `<map>_lightmap<N>_ambient.hdr` and `<map>_lightmap<N>_highlight.hdr` (HDR colours, linear:
  the game's `rgb / a`, typically 0 to 30), `<map>_lightmap<N>_direction.png` (the dominant light's
  direction in world space, Z up, stored as `rgb * 2 - 1`);
- the scene's `extras.lightmaps` names those files and the game's decode: diffuse light =
  `ambient + highlight * saturate(dot(direction, normal))`, then colour = linear albedo x diffuse x
  the exposure. The game's exposure (`hdrControl0`) is a run-time setting, not stored in the map;
- the scene's `extras.reflection_probes` lists the reflection probes: where each was captured
  (game space) and its cube image. With `--image-format dds` a probe is a cube DDS (six faces,
  all mips: `*reflection_probe<N>`, BC3, HDR as `rgb / a`); PNG and TGA hold its first face only.

**Black Ops** keeps its lightmaps differently (chroma pages and luminances), and GrayWolf decodes
them as its world shaders do into the same three pages: `ambient` and `highlight` (linear HDR) and
`direction`, here a slope in the surface's tangent space (`d = rg * 4 - 2`, the normal map's own
space), marked `"direction_space": "tangent_slope"` in `extras.lightmaps`. Its diffuse light is
`ambient * (0.4 + 0.6 e^-|n|²) + highlight * saturate(w (1 + d·n))`, with `n` the normal map's
slope and `w = (0.4 + 0.6 e^-|d|²)(0.4 + 0.6 e^-|n|²)`.

Black Ops also draws, at run time, one **primary light** over each lightmapped surface (the map's
spot and omni lamps: Kino's teal and warm hall lights), masked by the shadow it baked into the
lightmap. A Black Ops export bakes that light per lightmap texel, as the game's shaders compute it
(falloff, cone, attenuation, the vertex normal), into a fourth page,
`<map>_lightmap<N>_primary.hdr` (linear HDR, `"primary"` in `extras.lightmaps`), which the
import script adds to the lightmap's light. The sun is one of them, drawn over the surfaces it
lights: its colour and strength are the map's (`r_lightTweakSunLight` when the art script sets it),
its shadow the one baked in the lightmap, which the game itself uses beyond its near shadow map (the
shadow map's finer edges near the camera are not drawn). Many surfaces name no primary light: their
primitives' extras hold `"primary_light": false` (Blender: the `graywolf_no_primary` attribute) and the
page is not added to them, as its texels are shared with their neighbours'.

The Blender import script adds a **Lightmap** UV map and a `graywolf_lightmap` attribute (the
lightmap's number + 1, 0 for none) to the world objects, and lights the world's materials by them:
a node group **GrayWolf Lightmap** decodes the pages as above, with each material's normal map (its
inputs **Normal** and **Slope**: the lightmapped light follows the bumps, as in the game), and each
material emits its base colour times that light (`LIGHTMAP_EXPOSURE`, default 1, sets the emission
strength). It is an approximation of the game's shader (no specular from the probes). See
[Render settings](#render-settings) for what else lights the map. `BAKED_LIGHT = False` at the top
of `<map>_import.py` (or `blender -P <map>_import.py -- --baked-light off`) keeps the data without
wiring it; the same switch covers Black Ops III's baked light. Cast and Radiant exports do not
carry the lightmaps. Black Ops III has no lightmaps (its world is lit by probe volumes). The lightmaps light the world only: the props (models placed by the map) are lit
in the game by its **light grid**, which a Black Ops or Black Ops II export reads too (below; Modern Warfare
II and III: a box of light for each model).

**Modern Warfare 2019, Vanguard, Modern Warfare II and III, Black Ops 6 and 7, Modern Warfare 4**
(multiplayer) keep a lightmap for the world, in the same three pages, and a small box of light for
each placed model, exported as its `extras.baked_light_cube`. The direction page is in tangent
space (`"direction_space"`: `"tangent_unit"` for Modern Warfare 2019 and Vanguard,
`"tangent_octahedral"` for the others; `extras.lightmaps.diffuse` gives the formula). These
lightmaps hold the sky and what bounces off the walls, not the sun nor the lamps' own light: the game
draws those over them, and so does the import script, in the game's own unit (`"lamps": "live"`,
`extras.lightmaps.sun.live`). The exposure is the game's own rule, metered on each frame, with the
values of the map's vision file (Modern Warfare 2019, Vanguard, Modern Warfare II and III, Black Ops 7); Black
Ops 6, Modern Warfare 4 and a Black Ops 7 map without a vision file are exposed to each frame's mean light (counted
`map_exposure_stand_in`). A model the game gives no box takes the nearest lit one. Of these games' reflection
probes, only Black Ops 7's are read ([`<map>_look.json`](#the-light-as-the-game-stores-it)).

**Black Ops' light grid.** A point every 32 inches across and 64 up, each with 56 packed light
samples (the lightmaps' colour encoding), one a direction. The export fits the light of a prop's six sides to
them, gives each placed model the grid's light at its origin (trilinear between the eight points around it) as
its `extras.baked_light_cube`, and beside it how much of the sun reaches it (`extras.baked_extra`, first
number; the sun itself is `extras.baked_light.sun` of the scene, added by the import script on the sides
turned to it), the samples scaled as the map's art script asks (`r_lightGridIntensity`,
`r_lightGridContrast`), and names the source in the scene's
`extras.baked_light` (`"models_only": true`: the world keeps its lightmaps). The import script makes
a prop's material emit its base colour times that light (node group **GrayWolf model light**), toward its normal map's normal, as
the game lights its models; a material the world shares adds it to its lightmap's light. Kino's
seats and rubble were black or lit by the sky stand-in; they are now the dim grey they are in the
game. An earlier export read the lightmaps' 16-bit luminances by their high byte only: the ambient
was a quarter too dark and half the highlight texels were 0 (fixed).

**Black Ops II's light grid** has the same points; each holds the light by direction (nine spherical
harmonics), so that a prop's six sides each take the light that comes toward them, where the game takes
it for that prop. Many props (rocks, cars, furniture: the `mlv/` models) have instead their own light at
each vertex: the export gives each of their six sides the mean of the lit vertices facing it. The sun is left to its lamp.
Where the grid has no point, the box of the map that holds the prop gives its light, as in the game.
Its `extras.baked_light` has `"normal": "mapped"` (as Black Ops' and World at War's): the game lights both sides of a face by the vertices' own normal (a tree's
leaf cards all look up), where Blender turns a back face's to the viewer; the import script undoes it.

**Call of Duty** (the first) keeps one colour a texel, the surface's whole baked light, the sun's
included: each page is written as `<map>_lightmap<N>_ambient.hdr` alone (linear), and the import
script lights the surface by it, without the sun lamp. How bright a page is on screen is a choice,
not read in the game: twice the stored value, as Quake 3 does with the overbright bit the game's
configuration sets (`r_overBrightBits 1`); the game's own autosave pictures agree with it roughly
(1.4 to 3 over seven maps), not exactly. The placed models have no baked light yet.

**Call of Duty 2** keeps, for red, green and blue, four coefficients a texel (the light along the
surface's normal and along three directions around it) and a mask of where the sun reaches. Its pages are
written side by side as one lightmap: `<map>_lightmap0_basis_r.png`, `_basis_g.png`, `_basis_b.png` (the
coefficients in r, g, b, a), `_sun_visibility.png` (twice as fine) and `_ambient.hdr` (the light of a flat
normal without the sun, linear, for other tools). `extras.lightmaps.maps[0]` gives the sun's light
(`sun_light`, from the map's own settings) and the formula (`diffuse`). As in the game's shader, the import
script weights the coefficients by the normal map, adds the sun where the mask lets it through and
multiplies the colour map by the sum, all in the display's values. The placed models have no baked light
yet: the sun lamp lights them, as strong as the sun is over the map's mean lightmap (a choice).

**World at War** lights its world as Black Ops does, but with the display's values: the same three pages
and formula (`"tangent_slope"`), marked `"light_space": "display"` in `extras.lightmaps.maps`, with
`_sun_visibility.png` (where the sun reaches, at its own size) and, where a surface is lit by a lamp and not
by the sun, `_primary.hdr` (the lamp's light: its colour, falloff image and cone). The import script adds the
sun (`sun_light`) and the lamps to the light, then multiplies the colour map as the game does. Its **light
grid** lights the placed models: each point's 56 samples by direction, as Black Ops', with the sun or the lamp the
point sees (`"display": true`: display values).

**Reflections (World at War, Black Ops, Black Ops II).** Each surface and prop of these games reflects one probe of the map.
The probes are written as panoramas, one under the other, in `<map>_reflections.hdr`, named by the scene's `extras.reflections`
(`count`, `formula`: how the game's shaders weigh them); a vertex's probe is its `_REFLECTION_PROBE`, a placed model's the second
number of its `extras.baked_extra`. The import script adds them in EEVEE (node group **GrayWolf probe reflection**); Cycles
reflects the scene. **Tree canopies** of the three games are lit as their shaders do: by a normal bent toward the outside
of the tree, darker inside, and in Black Ops II by the sun through the leaves.

Black Ops' and Black Ops II's lightmaps hold the sky's light and the other baked lights, not the sun's: the game draws the
sun as a primary light at run time, with its shadows (on mp_nuketown_2020 the lightmaps' dominant
directions are blue sky light, not the sun's direction). On Black Ops II the sun is the map's sun
primary light, which the import script turns into a **sun** lamp: see [The sun](#the-sun). On Black
Ops it is in the primary page and in the light grid's light (above), and needs no lamp.

**Modern Warfare II and III** keep one lightmap a map, decoded into the same three pages. `direction` is the
light's direction in the surface's tangent space, packed in two channels and marked `"direction_space":
"tangent_octahedral"`; the light is `ambient * (1 + n.z) / 2 + highlight * saturate(dot(n, l))`, `n` the normal
map's normal (the formula is in `extras.lightmaps`). Each placed model has its own small box of light in the map,
and the export gives its six sides the light at the middle of each (`extras.baked_light_cube`; the game takes it at each
vertex). A model the entities place has no box: it takes the smallest one around it, or the nearest model's. The
map's vision file gives the exposure (`extras.vision.exposure`, in EV), from the middle of the range the game's
automatic exposure works in. The sun is in no page: it is a lamp with the map's own strength, which casts
its shadows over the lightmapped world too (`extras.lightmaps.sun`, `live`). The other lamps' own intensity is not
carried over yet, nor is the game's tone curve.

**Modern Warfare 2, Modern Warfare 3, Ghosts, Advanced Warfare, Modern Warfare Remastered, Modern Warfare 2
Campaign Remastered, WWII and Infinite Warfare** keep one lightmap or several, decoded into the same three pages, marked
`"direction_space": "tangent_unit"`: `direction` is a unit vector in the surface's tangent space, and the formula
is in `extras.lightmaps`. A fourth page, `sun_visibility`, is where the sun reaches: the import script adds the sun
there, and no sun lamp lights the lightmapped world twice. The lamps that the game draws through a mask of the lightmap are baked at its
resolution in the `primary` page, as Black Ops'; WWII and Infinite Warfare draw theirs live, and so does Blender.
The placed models take the light the map keeps for each (Advanced Warfare, both Remastered, WWII, Infinite Warfare)
or that of its light grid (`map_light_models_grid`, `map_light_models_vertex`, `map_light_models_probe` in the report).
In Infinite Warfare the baked edge of the sun's shadow has a width we chose: the game's is sharp by default.

The report counts `map_lightmaps`, `map_lightmap_pages` and `map_lightmapped_surfaces`; on Modern Warfare II and
III also `map_light_models` and how many of them lie in their own box (`map_light_models_in_their_box`).
When the boxes are not read (`map_light_unread`), the import script lights the placed models by the lightmap's median.

## Scriptables and their states

A scriptable is an object the game's scripts drive: a prop that breaks, a station, a building the
player upgrades. Black Ops 7 and Modern Warfare 4 place each scriptable's models where the map puts
it. When its states show different models (Black Ops 7's breakable props, intact and broken;
Modern Warfare 4's DMZ FOB buildings: printer, communication, store, character tent, gun benches,
stash, boss board, one composite model per upgrade level and a Blackcell version of each), the
scriptable is a node `scriptable_<K>` holding one node per state, named after it (`level_0` ..
`level_5`, `level_0_blackcell`.., else the composite model's name, else `state_<n>`):

- each composite model is assembled: its parts placed by their own position and rotation around
  the building's origin;
- the highest regular (not Blackcell) level is shown (a scriptable whose states are not levels:
  its first, the prop before it breaks) and the other states hidden. glTF has no
  hidden flag: those nodes carry `extras.hidden` (and `extras.kind` `scriptable` or `state`). The
  import script puts each scriptable in a collection under `scriptables`, one collection per state,
  a hidden state's eye closed: open it to see that level. This is not the player's saved progress,
  which a map's files do not hold;
- a Cast scene and a Radiant map, which have no hidden flag, hold the shown state only (the other
  levels would overlap it).

The report counts them: `map_scriptables_with_states`, `map_scriptable_states` (and
`_hidden`), `map_composite_parts`.

## AI navigation mesh

`--map-navmesh on` (GUI: **Map navmesh**) writes `<map>_navmesh.json` beside the `.glb`: the
navigation mesh the zombies and bots walk on, read from the map's `navmesh` and `navvolume`
assets (Havok AI: Black Ops 4's SDK 2017.2 tagfiles, Black Ops III's hk_2014.2 packfiles). It
covers more than the players' area: the spaces behind the
windows, the spawn closets, the off-map routes. Positions are in the `.map_ents` frame and the
`.glb` meshes' own (Z up, inches; the `.glb` root node turns them into glTF's Y up and metres). On
zm_towers the faces lie 0.3 inch above the drawn floors at the median and every path node is over a
face; on Black Ops III's zm_genesis, zm_stalingrad and zm_factory 0 to 0.4 inch, and all but one
path node of each over a face. Other games write no file.

```
{"format": "graywolf-navmesh", "version": 1, "map": "zm_towers", "units_per_havok_unit": 39.37,
 "meshes": [{
   "asset": "navmesh", "instance": 0, "buffer": 2, "havok_sdk": "20170200",
   "aabb": [[x, y, z], [x, y, z]], "flags": 0, "face_data_stride": 2, "edge_data_stride": 1,
   "vertices": [[x, y, z], ...],
   "faces": [{"v": [vertex, ...], "n": [face or -1, ...], "e": 0, "island": 0, "cluster": 54,
              "data": [1179649, -1], "user_edges": [16719]}, ...],
   "islands": [508, 1287, ...],
   "edges": {"fields": ["a", "b", "face", "opposite_edge", "opposite_face", "opposite_section",
                        "flags", "cost", "data"],
             "rows": [[128, 219, 0, 10347, 2760, 0, 4, 0, [0]], ...]},
   "streaming_sets": [],
   "settings": {"character_height": 72, "max_step_height": 18, "max_walkable_slope_deg": 46, ...},
   "clusters": {"positions": [[x, y, z], ...], "edges": [[from, to, cost, flags], ...]},
   "points": [{"buffer": 5, "points": [[x, y, z], ...]}],
   "strings": ["{\"movingPlatformCarvers\": []}"]}],
 "volumes": [{"asset": "navvolume", "instance": 0, "buffer": 1, "aabb": [...],
              "cells": [{"min": [x, y, z], "max": [x, y, z], "n": [cell, ...], "data": 0}, ...]}],
 "other": []}
```

- A face is a convex polygon: `v` its vertices in Havok's order, `n` the face across each of its
  edges (`v[i]` to `v[i+1]`; -1 a border, -2 a face of another section), `e` its first edge row.
- `island`: the faces joined by shared edges, numbered; `islands` holds each one's face count.
  Islands are joined only by user edges: the traversals (mantles, jumps, windows). A small island
  reached by user edges alone is often a zombie-only space (a spawn closet, an off-map route).
- `edges.rows`: every edge, the faces' own then the user edges, `face` the face it belongs to.
  `flags` are Havok's edge flags: 0x10 a user edge (a traversal; its `opposite_face` the face it
  leads to, `cost` its length), 0x4 set on every edge of zm_towers. `data` is the game's
  value per edge: on zm_towers 0 for ordinary edges and the traversal's number (0-245) for user ones.
- `data` per face (`face_data_stride` values) is the game's own, kept as read. On zm_towers the
  first is a bit set (0x1, 0x20000 and 0x100000 always; 0x40000 and 0x80000 on some faces, their
  meaning not known; 0x80 on 173 small faces at the doors and zone volumes: 20 of the 21
  `zombie_door` triggers are within 100 inches of one), the second -1 or a range `last << 16 | first` into a
  table of 4734 points in the map's `gameworld` asset (not written).
- `clusters`: Havok's coarse graph over the mesh (a face's `cluster`), costs in inches.
- `points`: a list of positions the asset also holds (zm_towers: 375, beside its traversals and
  path nodes; not identified).
- `volumes`: the nav volumes (the flying AI's space), boxes of cells and their neighbours.
- Black Ops III: the mesh has no user edges of its own (every edge's `flags` 4, every face's
  `data` `[1, 0]`); its traversals are in `user_edge_pairs`, which the game adds to the mesh when
  it loads it: `{"a": [two points], "b": [two points], "face_a", "face_b", "data": [2 values],
  "cost", "direction"}`, the edge on `face_a` joined to the one on `face_b` (`cost` about their
  distance, in inches). zm_genesis has 140 (110 of them between two islands). No `settings`
  (the generation settings are not read).

## Baked lighting (Black Ops III)

Black Ops III has no lightmaps: a map's light is baked into probe volumes (3D BC6H textures, an
ambient cube per texel for each of the six axis directions) and a cube-map array of reflection
probes. Every map export (GUI and command line) evaluates them as the game's deferred shader does
and writes the result into the `.glb` (`--map-lighting on`, the default; `--map-lighting off` on
the command line leaves it out):

- every world vertex gets `_BAKED_LIGHT`, a FLOAT VEC3 attribute: the irradiance its normal
  receives, linear RGB, in the game's own units: their scale differs from map to map (zm_prototype's
  floors 2 to 25, zm_factory's about a thousand times less), so a viewer exposes them (the
  Blender script below does it as the game's camera would, see [Exposure](#exposure-black-ops-iii));
- every world vertex also gets `_PROBE_EXPOSURE`, a FLOAT scalar: the probes' exposure there (the
  game's exposure reference, weighted as the light is);
- every placed model's node gets `extras.baked_light_cube`: 18 floats, the ambient cube at the
  centre of its bounds (+X, -X, +Y, -Y, +Z, -Z of the map's Z-up frame, RGB each). A model's own
  vertices have no attribute: its light is `Σ n_k² · face(sign n_k)` for a world normal n; and
  `extras.baked_light_exposure`: the probes' exposure there, then that point (x, y, z, game units);
- the scene's `extras.baked_light` says where it came from (`source`, volume, the lighting `state` read and
  the `states` the map has data for, atlas size, probes) and, under `exposure`, the state's EV
  values (`evcmp`, `evmin`, `evmax`), each probe's exposure (`probe_exposure`, the global probe
  first) and the map's `volume_exposure` boxes (`volumes`: origin, planes, the EV values they set,
  priority, banks, blend distances).

**Black Ops 4 and Cold War** keep the same light in later forms of the same records, and their maps carry the same attributes and
extras: Cold War's probes each have a volume of their own (the finest of its three resolutions that fits in memory is read) and no
reflection cube in the diffuse light; Black Ops 4's zm_red has three lighting volumes, each lighting its own part of the map. Their
map's sun, colour and strength come from there too (a night map's is off). Without the game's install (`--install`) a Black Ops 4 or
Cold War map has no baked light, its volumes being in the packages.

**Lighting states.** A level's lighting volume has four states; most maps have data for state 0
only (the light as the level loads), zm_factory (The Giant) for states 0 and 1, which its script
switches between, Cold War's zm_silver (Die Maschine) for three (day, dark, dark with lightning). `--map-lighting-state <n>` (command line, default 0) bakes state n (a state
without data: a warning, and state 0); `--map-lighting-state all` writes one `.glb` per state
with data, `<map>.glb` for the first and `<map>_state<n>.glb` (with its import script) for the
others, and skips the states without data (`map_light_states_dummy` in the report).

`--map-lighting raw` also writes `<map>_lighting/`: the game's own volumes
(`probe_volume_x.dds`, `_y`, `_z`: 3D BC6H, the positive directions in the first half of the depth,
the negative ones in the second), the reflection probes (`reflection_probes.dds`, a BC6H cube array, all
levels; Black Ops 4 writes no cube, Cold War a `probe_volume_<n>.dds` a probe, X, Y and Z side by side) and `probes.json` (each probe's box, axes, atlas placement, exposure and attenuation boxes:
what is needed to sample them; the state read, the states with data and the exposure data as in
the scene's extras). It is for the command line only; `on` writes none of it.

The Blender import script shows the light: each material's emission becomes its colour times the
baked light (the world's `BakedLight` colour attribute, a model's `baked_*` attributes), exposed
as below (`BAKED_LIGHT = False`, or `-- --baked-light off` on Blender's command line, keeps the
data without wiring it, for Black Ops II's lightmaps too). The map's sun adds its direct light on
top: see [The sun](#the-sun).

### Exposure (Black Ops III)

The baked light spans a huge range (on Kino der Toten the street is about 600 times brighter than
the theatre's inside); the game's camera adapts to where it stands. The import script's `EXPOSURE`
(or `blender -P <map>_import.py -- --exposure local|median|off`) chooses:

- `local` (the default): each place is exposed as the game's camera would expose it there. The
  key `A = clamp(2^evcmp · L, 0.18 · 2^(evmin − 3), 0.18 · 2^(evmax − 3))` is taken at each vertex
  (a model: at its centre) from the probes' exposure `L` there and the state's EV values, or those
  of the `volume_exposure` box holding it (bank `EXPOSURE_BANK`, default 1, the highest priority
  last, blended over its blend distances); the light is shown as `0.18 · light / A`. Dark rooms
  stay dark and bright streets bright, within the map's EV limits, as in the game;
- `median`: the light divided by the world's median (one exposure for the whole map; a map
  exported before this data existed falls back to it);
- `off`: the light as stored.

`BAKED_LIGHT_SCALE` multiplies the result (with `median`, it replaces the median's scale). `local`
approximates the game: no frame metering (the game nudges the exposure by up to 1 EV from what is
on screen), no adaptation over time, no dynamic lights, and the probes' exposure stands for the
game's exposure grids (their cells, about 1, and the view direction are left out).

What it leaves out: the reflection probes' specular part, dynamic lights and, in Black Ops 4 and Cold War, the sky light some
maps keep for the places no probe holds (the level's own probe lights them). A model is lit at one point, its centre.
The probes hold no direct sunlight: the game adds the sun at run time, as the import script's sun
lamp does. Other games write nothing for this option.

## The sun

Where the map gives its sun, the `.glb`'s import script (`SUN`, the direction toward it, and
`SUN_COLOR`) adds a **sun** lamp: its direct light and its shadows over the baked light, which holds
the sky's and the other lights' light but not the sun's, so the two add up without counting the sun
twice. `SUN_STRENGTH` (W/m²) sets its strength, `0` leaves the sun out. Left as it is (`None`), it is the
map's own sun on Black Ops II and III and 3 elsewhere, where the game's intensity is not carried over (its scale
does not match the baked light's in Blender): balance the two with `SUN_STRENGTH` and
`BAKED_LIGHT_SCALE` / `LIGHTMAP_EXPOSURE`. The lamps keep their own brightness when you change it.

- Black Ops II: the map's sun, its colour, light and exposure (the scene's `extras.lightmaps.sun`), in the
  lightmaps' unit. The world takes it from its lightmap, as the game does: the direction page's alpha
  says how much of the sun each texel sees. The models take it from the lamp, whose strength is pi
  times the sun's light;
- Black Ops III: the sun settings the level runs (pitch, yaw, colour and intensity, read from its first
  lighting volume: zm_prototype's blue moonlight 25° above the horizon). With `EXPOSURE` `local` the sun and the
  lamps are shown as the game shows them, under the exposure of the baked light: the sun's is the open air's, a
  lamp's that of the model nearest to it. An overcast map's sun is faint then (mp_ruins), a bright one's strong
  (mp_freerun_01: its grass is paler than in the game, which lowers the exposure by what is on screen);
- Call of Duty 4, World at War, Call of Duty Online, Modern Warfare 2, Modern Warfare 3, Ghosts,
  Advanced Warfare, Infinite Warfare and WWII: the map's first sun primary light, its colour's hue;
- Modern Warfare Remastered and MW2 Campaign Remastered: the map's sun primary light (estate's
  matches its worldspawn `sundirection`). These maps carry no baked light in the export, so the
  lamp is their only sunlight;
- Black Ops 4, Call of Duty and Call of Duty 2 give theirs as well; the other games' sun stays one
  of the `lights` (hidden in the viewport).

## Render settings

The import script sets Blender's render settings once, for the look of the game with no manual
tweak; the Render, World and Color Management panels change them after. Its summary line
(`GrayWolf: look: ...` in the console) says what it chose.

- **The sky lights less when the lightmaps are wired** (Black Ops, Black Ops II). The lightmaps
  already hold the sky's light; lit a second time by the world, the map looked washed out and flat,
  with a grey sheen on every surface (on Kino, 40% of the image). The camera still sees the sky. The
  world has two outputs, one per engine:
  - **EEVEE**: the world lights at 0.25 of its strength (the props, which the lightmaps leave
    unlit, would be black without it; the lightmapped surfaces take none of it, see below);
  - **Cycles**: the world lights nothing, but Cycles' reflections still see it.

  Where the light grid lights the props (Black Ops, Black Ops II), EEVEE's world lights nothing
  either, and EEVEE loses its reflections with it. On Black Ops II the sky's reflection is added to each material
  showing baked light, by its roughness and reflectance, weaker where little baked light comes in
  (node group **GrayWolf sky reflection**, the formula of the game's shaders). Only the sky is
  reflected, not the map: it is brought to the mean light of the game's reflection probes, and a grey
  stands for the ground below the horizon.

  `WORLD_LIGHT` sets it: one number, or `(EEVEE, Cycles)`; `1` gives the old look. On the command
  line: `-- --world-light 0.25,0`. Black Ops III keeps its world as it was (without it, zm_theater's
  interior went from a quarter to more than half near-black), and so do maps without baked light.
- **Cycles: the lightmapped surfaces light the props.** Their emission lights the props and the
  surfaces without a lightmap, and nothing else (light linking: the collection **GrayWolf baked
  light receivers**), which stands in for the game's light grid. On Black Ops III, whose surfaces
  and props are all lit already, the baked emission lights nothing. `LIGHTMAP_LIGHTS_PROPS = False`
  turns it off. EEVEE cannot light from emissive surfaces this way.
- **Cycles' sampling** is set for a map: light tree on (many lights and emissive triangles), 256
  samples with adaptive sampling (noise threshold 0.02), denoising in the render and the viewport.
  The render engine stays EEVEE; switching to Cycles uses these settings.
- **EEVEE's shadows**: the largest shadow pool Blender offers (Blender 5.2: 2 GB), and coarser shadow
  maps past 64 shadowed lights (resolution scale 0.5; 0.25 past 256), so "Shadow buffer full" does
  not appear (it did on Kino, 85 shadowed lights, and mp_nuketown_2020; none on zm_theater's 609).
- **A lightmapped surface is lit by its lightmap alone** (`LIGHTMAP_ONLY`, default `True`): its
  diffuse colour is black where `graywolf_lightmap` is set, so Blender's lamps and the world light
  the props and the surfaces without a lightmap only. The game's lightmaps already hold its static
  lamps and sky; lit again, Kino's walls were 17% brighter. Its emission (colour x lightmap) and
  specular are unchanged.
- **Exposure** (`EXPOSURE_EV`, Color Management > Exposure): with lightmaps, half a metering of
  their median light, `0.5 * log2(1 / median)` within -2 and 0 EV: a bright map is darkened
  (mp_nuked -0.3, mp_nuketown_2020 -0.5), a dark one is left dark (Kino 0: the game's world shader
  writes `sqrt(colour² x light)`, which AgX or Standard at 0 EV already show; +1 EV made its
  theatre a lit hall). Black Ops II's maps hold their exposure, used as it is (mp_raid: -3 EV) with
  the game's own display curve, in the compositor (Blender 5.0 and later) under the Standard view; its
  bloom and its vision set's colours are not applied. Modern Warfare II's and III's maps use their vision
  file's (mp_shipment_iw9 -2.7 EV). Black Ops III's light is already exposed by the script's `EXPOSURE`; other
  maps get 0. On the command line: `-- --exposure-ev 0.5`.
- **Look** (`VIEW_LOOK`, Color Management > Look): with lightmaps, **AgX - Punchy**, for the
  contrast of the games' own tone curve (Black Ops' visions set an S-curve, `r_sCurve*`); other
  maps keep the scene's look. On the command line: `-- --view-look None`.
- **View transform** (Color Management > View Transform): Call of Duty and Call of Duty 2 light in
  display space and have no tone curve, so their maps' `.glb` asks for **Standard** (the scene's
  `extras.view_transform`), at 0 EV and without a look. Call of Duty's was compared with the game's
  own pictures; Call of Duty 2's is a choice, its engine being of the same family. Other games'
  maps have no such field and keep the settings above.
- **Fog** (`FOG`, Black Ops): the map's height fog, as its art script sets it
  (`maps/createart/<map>_art.gsc`, `maps/mp/createart/` for a multiplayer map: `setVolFog`'s start
  distance, half distance, half height, base height, colour and its scale, the sun's fog colour,
  direction and angles, opacity), is carried in the `.glb`
  (the scene's `extras.fog`) and drawn on every material as the game's shaders do (`extras.fog.linear`):
  each surface mixed, in linear light, toward the fog colour times its `fog_scale`, itself drawn
  toward the sun's fog colour as the view nears the sun, by `max_opacity (1 - min(1, 2^(start / half
  distance - ln 2 d / half distance x density)))`, the density halving every half height above the
  base, averaged along the view ray (node group **GrayWolf Fog**). The sky is fogged too, whole at the
  horizon and thinner overhead (the eye taken at the fog's base height). `FOG_SCALE` (default 1)
  scales the fog colour. `FOG = False` (or
  `-- --fog off`) leaves it out. Kino's fog is the one its script sets at load; the scripts change it
  later (dog rounds).
- **Fog of Call of Duty 1 and 2**: the standing fog the map's script sets (`setExpFog`, `setCullFog`
  in its `main()`, or in a function it starts), the same at every height: `1 - e^(-density distance)`, or
  straight from a start to an end distance (`extras.fog` with `"space": "display"`). The games mix it
  with the lit picture as displayed, and so does the script. The sky is not fogged. An event's fog
  is left out, and some maps have none (mp_decoy, mp_tigertown).
- **Fog of World at War**: the `setVolFog` of the map's art script (`maps/mp/createart/<map>_art.gsc`,
  `maps/createart/` for a campaign or zombies level: the one of a full screen, not of a split one), with Black Ops'
  opacity (start, half distance, half height, base height), mixed as displayed (`"space": "display"` with a
  `half_height`). The sky is not fogged. The fogs the scripts set later are not followed.
- **Fog of Modern Warfare 2 and 3, Ghosts, Advanced Warfare and Infinite Warfare**: the distance fog the map's fog
  script or vision file sets (start, half distance, colour, greatest opacity, a second colour and density near the
  sun), the same at every height, as the games' shaders mix it; the sky takes its own share of it, by elevation. Many
  maps of Advanced Warfare, WWII and Modern Warfare 2 Remastered have a haze instead, light scattered by the air, thicker
  low down and brighter toward the sun: drawn too (`extras.fog.model` is `ray` for the first, `atmosphere` for the
  second). Modern Warfare Remastered's fogs are not read. Modern Warfare 2019 and Vanguard have
  the haze too, from their vision files.
- **Placed models of Call of Duty 1 and 2** are lit as the games bake it, in place of the lamps:
  Call of Duty's lights (the sun, the open sky and the lamps that reach the model, over the map's least light), Call of Duty 2's light
  grid (eight colours a point, and the sun where it reaches), each model's `extras.baked_light_cube`.
- **Unlit materials glow** (Black Ops): a material whose technique set is unlit (lamp glass, screens,
  monitors, blinking lights: `mc_unlit_replace`, `mc_sw4_3d_animated_unlit`, `*unlitdecalblend_add`;
  not the multiply decals) draws its colour as it is in the game; the materials sidecar gives it as
  its emission (28 materials on Kino). An effect's material (`effect`, `effect_add`: not lit ones)
  glows the same way.
- **Multiply decals** (any game whose material blends by multiplying: Modern Warfare
  Remastered's wall stains, which also fade by their vertices' alpha, Black Ops'
  `unlitdecalblend_multiply`, dirt, a truck's lettering) darken what lies under them by their
  colour and take no light: a Transparent BSDF of their colour, clear where their alpha cuts them
  out, and no fog of their own. Drawn lit, mp_nuked's truck lettering turned black once the world
  light stopped lighting the props.
- **Lamp highlights** (the games lighting a Phong gloss: CoD4 to MW3, CoD Online, Ghosts) are kept under
  the game's: its highlight never passes the material's reflectance times the light, where Blender's
  grows with the gloss, up to 336 times that, and turned every glossy bump into a white sparkle. The
  lamps' specular factor is 1/336 on those maps; what reflects the world is unchanged. A lamp has one
  factor for all materials, so a matte one's highlight is fainter than the game's.
- **Black Ops III's screens and holograms** (`lit_emissive*_transparent`) are blended: the light they give is
  their map's colour times its alpha, and its brightness is added to the opacity, so their dark parts are
  seen through (`"emissive"` with `"covers"`).
- **Unlit backdrop cards** (Modern Warfare Remastered: the clouds under the skyline) show their colour
  as it is, with no light and no shadow on them (`"unlit"` in the materials sidecar).
- **Additive cards** (Modern Warfare 2, 3 and Remastered: god rays, dust, light pools, painted numbers) add
  their colour times their alpha, each times the vertices', to what lies behind them and take no light: a Transparent BSDF plus an Emission,
  `"additive"` in the materials sidecar. The game also fades some by the view's angle and distance;
  that fade is not drawn.
- **Ground layers** (Call of Duty 1 and 2: snow, mud, grass and dirt over one another; Modern Warfare 2, 3
  and Remastered: roads, sand, rubble, a pond's murky bottom) fade by their colour map's alpha times their
  vertices' (`"vertex_alpha"` in the materials sidecar), as in the game. Remastered's reveal maps (`_rvl`:
  an edge cut by a map where the vertices' alpha falls) are still drawn whole.
- **Decals and typed surfaces** (Call of Duty 1): an image named `<type>@<name>` draws as the game's shader
  type says: decals are blended over the wall or the ground, fences and foliage cut out, the rest opaque.
- **Grates, nets and light flares** (Black Ops III): what the game's shaders cut out (grates, chains, nets, foliage)
  is cut out where its alpha is under 0.5; far hills and glowing decals are blended, light flares added.
- **Decals** (Black Ops III): grass, sand, moss, dirt and paint over the ground and the walls blend as the game's
  shaders blend them, by their colour map's alpha times the vertices' (`"vertex_alpha"`), or by a reveal map that
  uncovers them as the vertices' alpha grows (`"alpha_map"` with `"reveal"`: its soft edge and ramp). An oil stain,
  which the game draws as a sheen only, is a metal.
- **Projected decals** (Black Ops III, 4, Cold War): dirt, rust, leaks, paint and signs the game projects from a box have no mesh of
  their own. The export lays each on the ground, the walls and the props inside its box, as triangles with a material named
  `<material>_vd`, faded at the box's edges as the game does. The report counts `map_projected_decals` and
  `map_projected_decals_shown`. Moving models take none.
- **Glass** (Black Ops III, 4, Cold War) is see-through, tinted, and reflects more at a grazing angle (`"glass"`); a thick pane
  darkens what is behind it by its thickness. It does not bend the view.
- **Leaves** (Black Ops III, 4, Cold War) let the light behind them through (`"transmission"`).
- **Fog** (Black Ops III): the fog volume most of the map stands in, in the unit of its sun
  ([The light as the game stores it](#the-light-as-the-game-stores-it)); `--fog off` leaves it out.
- **Fog** (Black Ops 4, Cold War): the map's ground fog, in the unit of its sun.
- **Terrain** (Cold War) shows its ground layers (grass, mud, snow, rock), each on its own tiling, mixed at the vertices.
- **Broken states** (Call of Duty 1 and 2): what the game's scripts hide until an explosion (rubble,
  wrecks, broken walls), the vehicles they spawn later and the effects' markers are in a hidden
  collection, `hidden at start`.
- **Highlights** (Call of Duty 2): the sun's only, as its shader adds them (`"sun_highlight"`: the specular
  map's colour, its width in the alpha).
- **Detail maps** (Call of Duty 2): the fine grain its shaders add to a colour map is added in Blender
  (`"detail"`: the image and its `scale` over the UVs).
- **Vertex-lit surfaces** (Call of Duty 1 and 2): trees, distant cars and lit windows without a lightmap
  show their colour times their vertices', which hold the game's light (`"unlit_vertex_color"`).
- **No highlight** (Call of Duty 1 and 2): a material without a specular map has none, as in the game
  (`"matte"` in the materials sidecar).
- **Call of Duty 2's stains, light stains and snow**: its stains (`effect_multiply`) darken the wall by
  their colour times the vertices', faded to white by the vertices' alpha (`"multiply_fades"`, on
  display values: `"multiply_display"`); its light stains and its snow over bricks (`phong_add`) add
  their colour under the wall's own lightmap (`"additive_lit"`). The game adds display values, which
  a Blender shader cannot do without knowing what lies under: the sum is right over a mid-dark
  wall (`ADD_OVER`, a choice) and a little off over others.
- **Effect lights** (`EFFECT_LIGHTS`, Black Ops, the export's `--map-effects`): see
  [Effects](#effects-black-ops).
- **Vision set** (`VISION`, Black Ops, Blender 5.0 or later): a map's vision
  file (`vision/<name>.vision`, the name its art script's `VisionSetNaked` gives, else the map's) is
  read from its zone, else from the game's `code_post_gfx` (the first maps': mp_nuked, mp_crisis,
  mp_havoc...), else `vision/default.vision`, as the game does (mp_cairo, mp_stadium name a set no
  zone holds). Where a zombies map's client script
  takes another set up and keeps it, that one is read, with the fog it leaves: zombie_cosmodrome has its
  look with the power on, zombie_coast its own between two blizzards. Sets swapped by area or for a
  moment are not followed. The `.glb` carries its dvars and the post the game
  makes of them (`extras.vision.post`, read off Black Ops' executable and its `code_post_gfx`
  shaders), and the script draws that post in the compositor (node group **GrayWolf vision**), with
  the **Standard** view at 0 EV: the tone curve on the scene's light, `y = white x h(x)`,
  `x = exposure x L` (`r_sCurve*`, Hable's form, white point 8; the exposure the map's own,
  GfxWorld's: Kino 1.234), with the game's bloom added to `x` first (`r_bloom*`: the frame blurred,
  remapped per channel by `r_bloomCurve*`, blurred by `r_bloomBlurRadius` and scaled by
  `r_bloomColorScale`; Kino's curve lifts the blue of its dark frame most, which is where the game's
  blue cast comes from; a vision without `r_bloomColorScale` has none), then the film the game bakes in its colour LUT:
  for its dark, mid and light zones a colour matrix (colour temperature by a Bradford adaptation
  from 6500 K, hue, saturation, tint and contrast: `r_filmColorTemp`, `r_filmHue`,
  `r_filmSaturation`, `r_film*Tint`, `r_filmContrast`, `r_filmBleach`), blended by luminance between
  `r_filmMidStart` and `r_filmMidEnd` with their feathers. The game runs the curve and the film on
  every map, also those whose file leaves out `r_sCurveEnable` and `r_filmEnable`. The bloom's streaks and tint, and the
  exposure volumes some rooms set, are left out; its blur sizes assume a 1080-line frame. Older Blenders skip it with a message.
  `VISION = False` (or `-- --vision off`) leaves it out.
  **World at War's** vision set (the map's name, or the one a campaign's art script gives the players; read
  from the map's zone, else `common_mp` or `common`) is simpler: one film on the displayed picture, contrast, brightness,
  desaturation and a tint from dark to light (`r_film*`; `extras.vision.post.film`). Its glow (`r_glow*`) is not drawn.
  **Modern Warfare 2 to Infinite Warfare** (Modern Warfare 2 and 3, Ghosts, Advanced Warfare, the two Remastered, WWII,
  Infinite Warfare): sun, lamps and sky keep the game's own unit, so their share of the light is the game's. From
  Advanced Warfare on, the exposure is the game's automatic one: each rendered frame is metered in the compositor and
  exposed by the map's own settings, then drawn by its tone curve (`extras.vision.post.metering`, `tone`); a view
  toward the sky comes out darker than one indoors, as in the game. The viewport, which has no compositor unless you
  turn it on, needs an exposure set by hand. Ghosts has its own simpler metering; Modern Warfare 2 and 3 have none. The
  vision's film (contrast, brightness, three tints, two desaturations) follows. The colour tables some maps add
  (`*_clut`), the white balance and the glow are not drawn, nor WWII's film.
- **Anisotropic filtering**: a user preference (Edit > Preferences > Viewport > Texture >
  Anisotropic Filtering) that EEVEE's renders use, 2x by default: floors and walls seen at a grazing
  angle blur. Set it to **16x**. The script sets it only for a command-line render (`blender -b`,
  not saved), and prints this hint in Blender's window; `ANISOTROPIC = True` sets it for the
  session there too (not saved), `False` never.

## Effects (Black Ops)

Much of a Black Ops map's light comes from its effects, not its lights: Kino's projector screen and
beam, its teleporters, its lamps' halos. `--map-effects` (Load Game panel: **Map effects**) exports
them:

- **on** (default): each effect its createfx script places (`clientscripts/createfx/<map>_fx.csc`,
  the effect each id loads read from `clientscripts/<map>_fx.csc`) gives its light elements (omni
  lights: colour, radius) as point lights. An effect with no light but a lamp's glow (a looping
  sprite of a `gfx_fxt_light_*` material) gives its brightest glow as a point light, a stand-in:
  the game lights nothing there, its glow is a sprite. Kino: 12 lights, 23 glows.
- **scripted**: also what the level's client script plays later, in the state an in-game player
  sees: on Kino, once the screen is in place (`sip`), the projector's beam light and its screen, a
  quad of the effect's sprite (its first film frame) in the group **effects (scripted: sip)**.
- **off**: none.

The lights are `.glb` lights like the map's own (below), with `extras.effect` (their linear colour,
radius in inches, 1 placed or 2 scripted) and `"effect"` in `<map>_lights.json`. The game draws them
live over its lightmaps, so the import script adds them to the baked light as its omni light pass
does: `colour x (1 - min(1, d²/r²))² x saturate(n·l)` (node group **GrayWolf effect lights**, on the
world's and the props' materials), and hides their lamps in render (collection **effect lights**,
under **lights**). `EFFECT_LIGHTS = False` at the top of `<map>_import.py` renders the lamps instead.

## Lights

A map's primary lights (its sun, spots and omni lights, as the game keeps them) go to every
destination:

- **`.glb`**: `KHR_lights_punctual` lights, one node `light_<n>` each. As the extension says,
  `range` is in metres (the game's radius × 0.0254: a node's scale does not apply to it) and the
  intensity is not scaled either (candela, lux for the sun: the colour's brightest channel, times
  2000 for a spot or omni and 4 for the sun, a rough match that CoD's non-physical lights leave to
  tune). The colour is the hue, linear; CoD4 and World at War keep their light colours in gamma
  space (see the Radiant `.map` below), so their hue is made linear from sRGB first. A spot keeps
  its inner cone (`innerConeAngle`, the angle the light starts to fade at) where the game has one,
  `extras.shadows` says whether the game lets the light cast shadows, where it is read, and Black
  Ops II's and III's lights carry their distance fade as `extras.falloff` and `extras.d_attenuation` (game
  units, as in `<map>_lights.json` below). A spot shines away from what holds it: the games keep
  a light's direction toward the light (the sun's toward the sun; Black Ops 4 the other way), and
  the `.glb` turns it around
  (earlier exports aimed the spots of every game but Black Ops 4 backwards). On Advanced Warfare, Modern Warfare
  Remastered and 2 Remastered, Infinite Warfare, Black Ops III, 4 and Cold War the intensities are the game's
  own, in candela, and the scene's `extras.light_units` holds the brightness of the sun they go with, and the sky's: the
  import script keeps that unit where the game's exposure is known (Advanced Warfare, the Remastered games, WWII, Infinite
  Warfare: see **Vision set**; Black Ops III: see [The sun](#the-sun)), else makes the lamps as bright beside
  the sun lamp (3 W/m²) as they are beside the game's sun. The other games'
  intensities are rough values. Cold War's sun is not read: Black Ops 4's usual one stands in for it.
- **Blender** (`<map>_import.py`): a spot's size is twice the outer cone's half angle and its blend
  `1 − inner / outer` (as Blender's glTF importer reads the two cones; a game without an inner
  cone gives 1, a fade over the whole cone); the range is the lamp's custom distance, in metres; a
  light the game casts no shadow from gets **Shadow** off. A Black Ops II or III spot or omni light fades
  as the game's shaders fade it, in **Cycles**: its light nodes (node group **GrayWolf Light
  Falloff**) apply the game's fade in and fade out along the spot's axis (an omni light's distance)
  and its `d_attenuation / d²` term, in place of Blender's inverse-square falloff, so that within
  its reach a light gives what the plain lamp gives at 1 m. That part is the game's formula (a
  test render matches it to the pixel); the spot's cone is still Blender's round cone and blend,
  where the game's is a soft-edged superellipse that the export does not carry. EEVEE ignores a
  light's nodes and shows the plain lamp. Black Ops III holds a light at one brightness nearer than its
  `falloffdistance`: Cycles draws that too; for EEVEE the lamp's power is lowered so that it sheds the same
  light in all within its reach (a choice). `GAME_FALLOFF = False` at the top of `<map>_import.py`
  keeps the plain lamps in Cycles too.
- **`<map>_lights.json`** (format `graywolf-lights`), beside the `.glb` with every export, for the
  Cast scene (Cast has no light node) and other tools: per light its `name` (the `.glb` node),
  `type` (`sun`, `spot`, `point`), `origin`, `direction` (toward the light), `color` (as the game
  keeps it: its brightness is the intensity; linear, but gamma space for CoD4 and World at War,
  whose file says `"color_space": "gamma"`) and `radius`, all in game units (inches, Z
  up); a spot's `cos_half_fov_outer` and `outer_half_angle` (degrees), and its
  `cos_half_fov_inner` and `inner_half_angle` where the game has an inner cone; `shadows` and the
  light's definition (`def`, such as `white_light` or `ies_6`) where read; Black Ops II's and III's spots and
  omni lights also give the game's distance fade as it keeps it, `d_attenuation` (in square
  inches: twice the radius, squared, on almost every Black Ops II light seen; Black Ops III's
  `falloffdistance`, squared, 12 by default) and `falloff` (four distances in
  inches, its Radiant's `cut_on`, `radius`, `near_edge` and `far_edge`: the light starts at the
  first and fades in until the third, fades out from the fourth to the second), which the Blender
  script draws in Cycles (above). The report counts `map_lights_json` and `map_lights_inner_cone`.
- **Radiant `.map`**: a `light` entity per spot and omni light, in Black Ops III Radiant's keys
  (`PRIMARY_TYPE` `PRIMARY_SPOT` / `PRIMARY_OMNI`, `origin`, `angles`, `_color`, `stops`, `radius`,
  `fov_outer`, `fov_inner`, `PRIMARY_NOSHADOWMAP`, the four `lightingstate` on), measured against
  the Mod Tools' own prefab of mp_sector: the game's colour is `_color` (sRGB) made linear times
  2^`stops`, `fov_outer` the full cone in degrees, and the light's direction the entity's up axis
  (a spot shines down its −Z). Exported again, mp_sector's 254 lights give back the prefab's types,
  cones, directions, colours and shadow flags. Another game's light is written the same way
  (`stops` the log2 of its colour's brightest channel). Where a game's own scripted lights show
  how its Radiant's keys become the game's colour, the keys carry over: Black Ops and Black Ops II
  keep `_color` made linear times `intensity` (Kino der Toten's 36 scripted lights, Haiti's 17 and
  Karma's 5), so `stops` is the log2 of their `intensity` and `_color` the same; CoD4 and World at
  War keep `_color` (its brightest channel 1) times `intensity` unconverted, in gamma space (102 of
  102 lights on four CoD4 maps, 173 of 173 on four World at War maps; their lighting predates the
  linear one), so their `_color` is written as the game keeps it (earlier exports sRGB-encoded it:
  World at War's `1 0.502 0` became `1 0.735 0`) and `stops` is again the log2 of `intensity`.
  Whether two games' renderers light the same value alike is not known, and the other games
  (MW2, MW3 and the later ones) keep no light entity to measure their keys by: tune their
  brightness. A light the map's own entities already
  hold (Black Ops' scripted lights) is not written twice; the sun is left out. The report counts
  `map_radiant_lights`.
- **A Black Ops III map's `.map`** gets back what its compiler moved out of the entities, in the keys of
  Treyarch's own sources (compared with the Mod Tools' `zm_giant.map`):
  - `light`: every key of the game's record (cone, falloff, shadow, culling, cookie, volumetric, lighting
    states, the spot's roll) and its exploders. The game keeps an exploder's name as a hash only: one not
    known is written `exploder_<hash>`.
  - `reflection_probe`: each probe with its settings, reflection planes and blend volume; a further
    volume of the same probe is an entity that targets it.
  - `misc_volume_decal`: each projected decal with its material, size, feather, painted mask and sort
    layer, in place of the geometry other formats lay it out as. A decal the editor had reordered gets the
    layer of the same number.
  - The volumes (sun, fog, lit fog, exposure, outdoor, weather grime, fps tool, vista, export) with their
    brush in their tool material, and the `fog` and `ssi` GDT entries they name.
  - The placed models' posed bones (`br.`, `bt.`) and `siege_anim`; the dynamic ones as `dyn_model`, or in
    the Mod Tools tree as the tools' `misc_prop` where they have one.
  - The keys the compiler adds (`guid`, `invalid_s_m_i_d`, `planeN`...) are left out, and so are the
    volumes it keeps no shape of (`umbra_volume`).

  Not in the game, so not restored: prefabs, `PROBE_ONLY` lights, `virtual` probes, `no_collmap`, an omni
  light's angles.

What each game keeps:

| Games | Inner cone | Shadow flag | Definition |
|---|---|---|---|
| CoD4, World at War, CoD Online, MW2, MW3, Black Ops, Black Ops II | yes | yes | yes |
| Ghosts, Advanced Warfare, MW Remastered, MW2 Campaign Remastered | yes | yes | |
| Infinite Warfare, WWII, MW2019, Vanguard | yes | yes | yes |
| MWII, MWIII, Black Ops 6 | yes | | |
| Black Ops 4, Cold War | its `fov_feather` (the part of the cone it fades over) | | |
| Black Ops III | no | yes | |

Black Ops and Black Ops II's inner cone is the engine's own (1 − cos inner = 0.75 × (1 − cos
outer) on every light), not the `fov_inner` their scripted lights' entities name. Kino der Toten
(`zombie_theater`) has 89 lights: its sun, 76 spots and 12 omni lights (slot 0 of the game's 90 is
empty).

## The light as the game stores it

`<map>_look.json` (format `graywolf-look`, version 1), beside the `.glb`, holds a map's light and post as the game's
files give them, for a port to another engine or for tuning by hand. Every value is the game's own, in its unit and under
its own name where one is known; nothing is converted to Blender's. A section is there only when the map has it, and a
map with none of them has no file.

- `sun`: the sun's colour, intensity and direction or angles.
- `exposure`: the exposure the map asks for (EVs, adjustments, limits).
- `fog`: a list, each with its `kind`.
- `color_grading`: the colour table the game's post reads: its `name`, its `size` (a side), `file`, the table as a
  `.cube` (red changing first), `input` and `output`, the space it is read with and gives, where known, and the film or
  tone values that go with it.
- `reflection_probes`: a list; each has its `origin`, the `box` it stands for (`center`, `half` sizes, `axis`: three
  unit rows), and its `image`. With `layout` `panorama` the image holds equirectangular views (Z up, linear), `slices` of
  them one under the other, this probe's the `slice`-th from the top (0 first); with `cube` a cube map.
- `volumetrics`, `weather`: lists, as `fog`.
- `raw`: the game's own text (`text`) or names and values (`values`), untouched, and the file or asset they come from.

A section's numbers are under `values`, their units under `units`, where they were read under `from`. `inferred` lists the
values whose meaning was worked out rather than read in the game's code; the numbers themselves are always the
game's. Positions and sizes are in game units (inches, Z up). Image paths start from the file's folder;
`--map-textures none` writes the colour table alone.

### Black Ops 7

- `exposure`: the vision file's `tonemap...` values, under the game's names. What the file does not say is the game's own
  default, listed in `defaults`: the game fills them the same way when it loads a map. A map without a vision file of
  its own (Liminal, Onsen) gets them all: a fixed exposure of 10 EV. The level's scripts, which may change the vision
  during the game, are not read. The Blender script uses the exposure of a map that has a vision file; without one
  it keeps its own metering, as before.
- `sun`: the lightstate's. `illuminance` 0: the map has no sun (Liminal, an indoor map).
- `fog`, `volumetrics`, `weather`: the vision's `fog...`, `volumetric...` and `cloudshadow...` values; the fog volumes
  (`height_map`), cloud layers (`cloud`) and wind (`wind`) the map holds of its own. Fields named `field_<n>` are the
  asset's floats at that byte: what they do is not known.
- `color_grading`: the table the vision names (32 a side), when the zones read hold it, and its white balance. Few maps
  name one. The space it is read in is not written: near the identity, it looks like the display's.
- `reflection_probes`: every probe of the map. `image` holds the light as the baked light does (linear, 1 = 1 000 cd/m²),
  seen along the world's axes. A probe with more than one box has the others in `more_boxes`; `global` is the
  whole map's. A few have no box and no image: none was found for them in the installed files.
- `raw`: the vision file's text. Its keys are hashes: the names used above are those that were found.

### Black Ops III

- `sun`, `exposure`: the lighting state exported (`--map-lighting-state`), its sun, sky model and EV limits, with the
  Mod Tools' names, and the map's `volume_exposure` entities.
- `fog`: every fog volume of the map and each of its banks (a script changes bank during a game: a dogs round, a
  scorestreak), its box, the lighting states it is for, its settings under the Mod Tools' names, and last the fog outside
  every volume. `kind` says which of the game's two fogs its settings draw, `atmosphere` or `height`; `drawn` false: none.
  Blender has one fog, not one a volume: the one marked `drawn_in_blender`, bank 1 of the volume that holds the most
  placed models (a choice). It is drawn by the game's own formulas, on the sky too. A map whose volumes differ (a tunnel,
  under water) shows that one everywhere.
- `color_grading`: the map's image holds 32 tables and its scripts choose; `file` is the first (inferred: what a map shows
  when no script asks for another), and `tables_that_change_colours` numbers those that do something. `input` is the
  game's film curve, which the table is read after.
- `reflection_probes`: the cubes the game's surfaces reflect, as panoramas, with their `exposure` (light = image x
  exposure) and the `attenuation` boxes that weigh them. The import script draws them in EEVEE (`--probes off`, or `PROBES =
  False`, leaves them out): each placed model and each corner of the world's faces reflects its heaviest probe, a face
  going from one to the other between its corners (as a grain at few samples), where the game weighs them at every
  pixel. The images are in the probe's own axes (`box.axis`). As in the game, a reflection meets the probe's `walls`
  (planes: normal, distance; its box when it has none) and is held to the light of the place on rough surfaces. Cycles
  does not take them: it traces the map. Several maps were baked under another sun and sky than the ones they show
  (`ssi_baked` beside `ssi`): the sky in their reflections is then brighter than the one behind.
- `volumetrics`: the lit fog volumes (the light shafts), written, not drawn. `weather`: the weather grime volumes.
- `raw`: the `worldspawn` and `volume_sun` entities.

The vision sets and bloom that `worldspawn` names (`vcolor`, `vbloom`, `vsky`) are not read: only their names are in `raw`.

### Black Ops 4

- The import script shows the map as the game's last passes do (Blender 5.0 or later, in the compositor): the frame metered as the
  game does (`exposure`: at most `metering_range` EV from the level's own exposure, inside `evmin` and `evmax`), its film curve
  (`film_log`, `film_poly`, on Rec. 2020 colours), then the map's colour table. The view is then Standard. `--vision off` leaves the
  three out, and `EXPOSURE_EV` in the script sets the exposure by hand. The game meters around the exposure of the probe where the
  camera stands; Blender's camera is taken as standing in the open. Bloom is not drawn.
- `fog`: `height` for the world, `height_sky` for the sky (its own `half_height`), `water` for the sea. `min_transmittance` is the least the
  fog lets through: it stops there.
- `volumetrics`: the game's volumetric fog (`froxels`), values only. `weather`: the moss, snow or dust the level is covered with, its
  images among the exported ones; not drawn.
- `reflection_probes`: each cube at 64 texels a face, in the probe's own axes (`box.axis`); its light is the image times `exposure`. `global`
  marks the level's own, for what no other covers. The import script draws them with `--probes on` only: they change little here and ask
  for much memory.
- A map with several lighting volumes (Blood of the Dead) has the others' fogs and probes in the same lists (`from` says whose) and
  their sun and exposure under `raw`.
- The band of clouds and the far hills some skies have over their panorama are drawn on the background, still; the cloud layers on planes over
  the map are not (`map_sky_clouds_unread` in the report).

## Black Ops games: water, snow and surfaces never drawn

- The surfaces the game never draws in the scene (shadow casters, tool textures, the foliage's shadow
  cards) are left out of the map, from Black Ops to Cold War, by a flag of their material; the report counts
  them (`map_surfaces_undrawn`, `map_model_faces_not_drawn`).
- **Black Ops II's unlit materials** (lamps, signs, skylines, screens, glows) are drawn as their shaders
  do: their colour, times their vertices' (`"unlit_vertex_color"`), by their own brightness
  (`"unlit_scale"`, in the baked light's unit; `"unlit_display"`, what the game writes to the frame whatever
  the exposure). A screen of two to four layers has them all in `"layers"`, each with its place
  (`"uv_scale"`, `"uv_offset"`) and strength (`"weight_value"`), over its colour map times its alpha
  (`"times_alpha"`); `"layers_alpha"` says the opacity comes from them together. A film strip shows its
  first picture. Glows and god rays are added (`"additive_display"`: on what the frame holds, which Blender
  can only do for one brightness of what lies behind, a choice; `"additive_solid"`: their alpha is
  unread), stains darken as `"multiply_frame"` says (1 `lerp(1, colour, alpha)`, 2 the colour squared, on the
  square root of the light). Not drawn: the scroll, the turns and the depth of a screen's layers, its faint
  reflection, the flicker (its mean is taken).
- **Black Ops II's lit windows, signs and lamps** (`phong_emissive`) have a glow map over their lit colour: `emissive` with
  `"gamma"` (the map as stored, times its alpha when `"times_alpha"`, to that power, times `color`), which the import script
  adds to the surface beside its baked light. An `emissive` without `"gamma"` is an sRGB colour, as in the other games.
- **Water** (seas, pools, rivers, falls) is described in the `.materials.json` as `"water"`: its colour,
  its reflection (`f0`, and `environment`: a panorama of the map's reflection probe, or of the water's
  own cube), its opacity, how it fades where it is shallow (`depth_fade`, per game inch) and how its
  waves repeat. Blender draws it with them: the import script measures the depth of water under each
  surface and bakes it in an image. Fountains, stagnant puddles and caustics are described too. The
  game's refraction, its reflection of what is on the screen, the sun's glint and the movement of the
  water are not drawn.
- **Black Ops II's reflections** follow each lit material's shader: one without a specular map or a gloss
  reflects nothing (`"matte"` in the sidecar), and one whose colour map holds the gloss in its alpha
  takes its roughness there, its layers' included.
- **Black Ops II's blended materials**: rocks of two tiles (the second by a mask, `"weight_map"`, each at its
  own scale), wet ground and burning embers have both their pictures, placed and weighed as their shaders
  do. Not drawn: the tiles' own small normals and specular, the waves of the wet film, the embers' flicker
  (its mean is taken) and the glow of those that glow through two maps.
- **Black Ops II's destructibles** (barrels, cars, mannequins: the entities with a `destructibledef`) are placed
  whole, as the level starts. The other models its scripts place are not.
  A car is the model of its definition (`_whole`, which the entity does not name), without the broken parts that
  model also holds: only the first stage of each of its pieces is drawn.
- **Black Ops II's running water** (`water_wall_enhanced`, `water_on_surface_simple`: mp_drone's river, mp_express's
  aqueduct, dripping walls, mp_uplink's wet containers) is its lit surface under a film: one reflectance for the whole
  material (`film_f0`, with the lights' highlight when `film_highlight`), its waves the normal map at `uv_scale` times
  `strength`. It stands still, and one of its two sheets of waves is drawn.
- **Black Ops II's vehicle paint** (`vehicle_paint` techniques) is a layer over the colour map where the paint mask
  says. A two-tone paint changes colour with the view in the game; here it is one colour, the mean of its gradient
  (`color_scale`, three numbers). Its sparkles are left out.
- **Black Ops III's shores and seas** (`water_shore_flow`) are described with `"shore"`: a control map's red goes from
  the shallow colour to the deep one, its green shows the bed in place of the water. The foam, the drift of the
  waves and the fade to the horizon's colour are not drawn.
- **Black Ops 4's and Cold War's open seas** take the level's own water colour; their waves are a stand-in for the swell the game
  computes as it runs.
- **Black Ops II's flowing waters** (pakistan's floods, mp_concert's fountain) are described as `"water"` too, with
  one colour by the mean depth of their control map. Their flow, the refraction and the part of the
  reflection taken from the screen are not drawn.
- **Black Ops II's** pools are described the same way, and so are the seas with a shore: their colour by
  depth and their foam are written as an image (`<material>_water`) with the sun's light in it, as those
  seas take none from the lightmaps. `horizon` and `horizon_fade` give the colour their reflection goes
  to far away.
- **Black Ops III's, 4's and Cold War's** rivers, pools and falls have their colour by depth as a strip
  (`ramp`) and their own colour by the angle they are seen at (`view`), or as a picture times a `tint`; a
  `flow` map calms or raises their waves. Not drawn: their foam, their drift, and the shores of Black
  Ops III's far waters. The pieces of a map placed by an entity (water, glass, doors) are where that entity stands.
  Black Ops III's window glass is see-through, as dark as its material says.
- **Snow on props** (Call of the Dead) is `"top_cover"`: a second colour on the faces that look up.

## Call of Duty 1 and 2, World at War, Call of Duty 4, Modern Warfare 2 and Ghosts: water

- **World at War's** pools and seas are written as `"water"` from the game's own constants: the water's
  colour, the two colours it reflects (the sky's, and the ground's for a pool), how that grows at a
  grazing angle, the waves, and how it clears where it is shallow. A sea takes its colour from the map's
  vertices. Its foam and its swell are not drawn.
- **Call of Duty 4's and Modern Warfare 2's** water has its colour and its transparency. The game makes its
  waves while it runs and no file holds them, so it is flat. Call of Duty 4's reflects the map's own
  reflection probe, as in the game; Modern Warfare 2's the map's sky in its place.
- **Call of Duty 4's lit surfaces** are their colour map times their vertices' colour (`"vertex_color"`), as in
  the game: painted brick, wet tarmac, the mud under a puddle.
- **Call of Duty 1 and 2's** water has its colour, its transparency and the reflection of its own cube map, growing at
  a grazing angle as in the game. The game makes its waves while it runs and no file holds them, so it is flat.
- **Ghosts'** water is an ordinary surface under a layer that only bends what is behind it: that layer
  is not drawn, as in Modern Warfare 3.

## Opening a map in Blender

After a map export, the **Load Game** panel lists the exported maps under **Maps**, and the
**Viewport** shows the same buttons for a selected map: **Open in Blender** imports the map the
first time (its `<map>_import.py`) and saves `<map>.blend` beside the `.glb`; later it opens that
`.blend` directly. **Re-import** imports it again after a new export and overwrites the `.blend`.
Blender is found by itself (the `BLENDER` variable, the newest *Blender Foundation* install,
Steam, the registry, `PATH`); **Settings > Folders…** sets another `blender.exe`. From the command
line: `GrayWolf.exe open-map <map .glb, .blend or folder> [--reimport] [--background]`
(`--background` imports and saves without opening Blender's window).
