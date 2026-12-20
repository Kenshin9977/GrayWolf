#include "stdafx.h"

#include "MapImportScript.h"

#include <sstream>

namespace Maps
{
namespace
{
    // a Python string literal
    std::string Quoted(const std::string& S)
    {
        std::string O = "\"";
        for (const char C : S)
        {
            if (C == '\\' || C == '"') O += '\\';
            O += C;
        }
        return O + "\"";
    }

    extern const char* const Body;
}

std::string ImportScript(const ImportScriptParams& P)
{
    std::ostringstream Py;
    Py << "# Greyhoundx map import: run in Blender (Scripting tab > Run Script, or blender -P this file).\n"
          "# Reads the .glb beside it; each model placed more than once becomes one collection in\n"
          "# 'models' (excluded from the view layer), placed by instances. Blender 4.0 or later.\n"
          "GLB = " << Quoted(P.Glb) << "\n"
          "MATERIALS = " << Quoted(P.Materials) << "\n"
          "# the sky: its cube as an equirectangular panorama (game axes), else its image as the game keeps it\n"
          "SKY = " << Quoted(P.Sky) << "\n"
          "SKY_IMAGE = " << Quoted(P.SkyImage) << "\n"
          "SKY_HIDES_MODEL = " << (P.SkyHidesModel ? "True" : "False") << "\n"
          "# the direction toward the sun (game axes), None when unknown; ATMOSPHERE: the game draws\n"
          "# the sky by scattering (no texture), rebuilt as Blender's physical sky\n"
          "SUN = ";
    if (P.Sun) Py << "(" << P.Sun[0] << ", " << P.Sun[1] << ", " << P.Sun[2] << ")";
    else Py << "None";
    // its colour (linear RGB) when it is not white
    if (P.Sun && P.SunColor && (P.SunColor[0] != 1 || P.SunColor[1] != 1 || P.SunColor[2] != 1))
        Py << "\nSUN_COLOR = (" << P.SunColor[0] << ", " << P.SunColor[1] << ", " << P.SunColor[2] << ")";
    Py << "\nATMOSPHERE = " << (P.Atmosphere ? "True" : "False") << "\n"
          "# the props (models placed more than once):\n"
          "# \"fast\": one object per map cell (props_<x>_<y>) placing them by Geometry Nodes (fastest\n"
          "#   viewport; select some cells, then Object > GrayWolf: Make selection editable turns them\n"
          "#   into one object per prop);\n"
          "# \"objects\": one object per prop (linked duplicates sharing the model's mesh, a collection per\n"
          "#   map cell): slower to import and to draw on a big map (tens of thousands of objects);\n"
          "# \"collection\": one collection instance per prop.\n"
          "# GrayWolf's open-map --props (or Settings > Blender) overrides it for one import.\n"
          "PROPS = \"fast\"\n";
    // the body's newlines as \n whatever the checkout made of the source file's (the file is
    // written as text, which gives the platform's)
    for (const char* C = Body; *C; C++)
        if (*C != '\r') Py << *C;
    return Py.str();
}

namespace
{
// ---- the script body (tools/mapimport/map_import.py, embedded by embed.py: edit it there)
const char* const Body =
R"PY(import bpy, os, sys, json, struct, time, math
import numpy as np
# the props (models placed more than once): "fast", one object per map cell placing them by Geometry
# Nodes (Object > GrayWolf: Make selection editable turns a region's into objects); "objects", one
# object per placement (linked duplicates, a collection per map cell); "collection", one collection
# instance per placement. Blender's command line may choose: -- ... --props objects. A script
# written before PROPS has INSTANCES ("geometry_nodes" is "fast").
_ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if "--props" in _ARGS[:-1]:
    PROPS = _ARGS[_ARGS.index("--props") + 1]
PROPS = globals().get("PROPS") or {"geometry_nodes": "fast"}.get(globals().get("INSTANCES"), globals().get("INSTANCES", "fast"))
if PROPS not in ("fast", "objects", "collection"):
    print("GrayWolf: PROPS = %r unknown, \"fast\" used" % PROPS)
    PROPS = "fast"
INSTANCES = {"fast": "geometry_nodes"}.get(PROPS, PROPS)
# the map's baked light shown as each material's emission (the material's colour times the light),
# the sun lamp (SUN) adding its direct light and shadows on top:
# - Black Ops III (map_lighting): the world's BakedLight colour attribute and the models' baked_*
#   properties, exposed as EXPOSURE says (below: by default as the game's camera would there);
# - Black Ops and Black Ops II (lightmaps): every world surface's lightmap UV ("Lightmap" UV map) and
#   lightmap (the attribute graywolf_lightmap, its index + 1, 0 none), lit as the game decodes it with
#   the material's normal map (lightmap_group) times LIGHTMAP_EXPOSURE.
# False (or -- ... --baked-light off): the data is kept but not wired.
BAKED_LIGHT = globals().get("BAKED_LIGHT", True)
if "--baked-light" in _ARGS[:-1]:
    BAKED_LIGHT = _ARGS[_ARGS.index("--baked-light") + 1] not in ("off", "0", "false")
LIGHTMAP_EXPOSURE = float(globals().get("LIGHTMAP_EXPOSURE", 1.0))
# a lightmapped surface is lit by its lightmap alone, as in the game (whose lightmaps hold its static
# lamps and sky): its diffuse colour is black, so Blender's lamps and sky light the props only
LIGHTMAP_ONLY = globals().get("LIGHTMAP_ONLY", True)
# how Black Ops III's baked light is exposed (or -- ... --exposure local|median|off):
# - "local": each place as the game's camera would expose it there, the key
#   A = clamp(2^evcmp * L, 0.18 * 2^(evmin - 3), 0.18 * 2^(evmax - 3)) from the probes' exposure L at
#   the vertex (_PROBE_EXPOSURE; a model's at its centre) and the EV values of the map's lighting
#   state, overridden by the volume_exposure boxes holding it (those of bank EXPOSURE_BANK), shown
#   as 0.18 * light / A. An approximation of the game: no frame metering (its +-1 EV), no adaptation
#   over time, no dynamic lights; a map exported before GrayWolf wrote L falls back to "median";
# - "median": the light divided by the world's median (one exposure for the whole map);
# - "off": the light as stored (the game's scale, very dark or very bright).
# BAKED_LIGHT_SCALE, when set, multiplies the result (median: replaces the median's scale).
EXPOSURE = globals().get("EXPOSURE", "local")
if "--exposure" in _ARGS[:-1]:
    EXPOSURE = _ARGS[_ARGS.index("--exposure") + 1]
EXPOSURE_BANK = int(globals().get("EXPOSURE_BANK", 1))
# the sun lamp's strength (W/m2) and colour (SUN_COLOR, linear RGB, written when not white), when the
# map gives its sun (SUN): its direct light and shadows, which the baked light leaves out. 0: no sun
# lamp. None: pi times the map's own sun light (Black Ops II, extras.lightmaps.sun), else 3
SUN_STRENGTH = globals().get("SUN_STRENGTH")
# the render's look (GrayWolf's doc/maps.md, "Render settings"). WORLD_LIGHT: how much the sky lights
# a map whose baked light is wired, (EEVEE, Cycles) or one number; the camera still sees it. None:
# LOOK's default (-- ... --world-light <eevee>[,<cycles>])
WORLD_LIGHT = globals().get("WORLD_LIGHT")
if "--world-light" in _ARGS[:-1]:
    WORLD_LIGHT = tuple(float(x) for x in _ARGS[_ARGS.index("--world-light") + 1].split(","))
# the map's effects' lights (map_effects): added to the baked light as the game's omni light pass adds
# them (True: the node group 'GrayWolf effect lights', their lamps hidden in render), or lamps (False)
EFFECT_LIGHTS = globals().get("EFFECT_LIGHTS", True)
# Cycles: the lightmapped surfaces light the props only (light linking), as the game's light grid would
LIGHTMAP_LIGHTS_PROPS = globals().get("LIGHTMAP_LIGHTS_PROPS", True)
# the view's exposure (AgX), None: LOOK's default (-- ... --exposure-ev <ev>)
EXPOSURE_EV = globals().get("EXPOSURE_EV")
if "--exposure-ev" in _ARGS[:-1]:
    EXPOSURE_EV = float(_ARGS[_ARGS.index("--exposure-ev") + 1])
# the view's look (AgX's "AgX - Punchy", "None", ...), None: LOOK's default (-- ... --view-look <name>)
VIEW_LOOK = globals().get("VIEW_LOOK")
if "--view-look" in _ARGS[:-1]:
    VIEW_LOOK = _ARGS[_ARGS.index("--view-look") + 1]
# the map's fog (the .glb's extras.fog, Black Ops: its art script's setVolFog) as each material's
# lerp toward the fog colour, as the game's shaders do; FOG_SCALE scales that colour (1: the
# game's own). False (or -- ... --fog off): no fog
FOG = globals().get("FOG", True)
if "--fog" in _ARGS[:-1]:
    FOG = _ARGS[_ARGS.index("--fog") + 1] not in ("off", "0", "false")
FOG_SCALE = float(globals().get("FOG_SCALE", 1.0))
# the map's vision set (extras.vision.post: the game's own tone curve and film, as its reader computed
# them) in the compositor, under the Standard view at 0 EV, with its bloom. False: none
VISION = globals().get("VISION", True)
if "--vision" in _ARGS[:-1]:
    VISION = _ARGS[_ARGS.index("--vision") + 1] not in ("off", "0", "false")
# 16x anisotropic filtering, a user preference: "auto" sets it in a command-line render (-b) only,
# True for this session (not saved), False never
ANISOTROPIC = globals().get("ANISOTROPIC", "auto")
from urllib.parse import unquote
from mathutils import Matrix, Vector

# ---- shared by the map and the model import scripts (tools/mapimport/materials.py, put in place
# of their "# ---- materials.py" line by embed.py): the folder, and the materials built from the
# .materials.json sidecar (MaterialDescription.h describes its fields)
def script_dir(names):
    """The export folder (the model or map file, its materials and images are named relative to
    it): this script's folder when Blender runs it as a file (blender --python, GrayWolf's Open in
    Blender); from the Text Editor, __file__ is only the text block's name, its file is the block's
    filepath. NAMES: the files one of which must be there."""
    f = globals().get("__file__") or ""
    paths = [f]
    try:
        sd = bpy.context.space_data
        if sd is not None and sd.type == "TEXT_EDITOR" and sd.text is not None:
            paths.append(sd.text.filepath)
    except AttributeError:
        pass
    paths += [t.filepath for t in bpy.data.texts if t.filepath and os.path.basename(bpy.path.abspath(t.filepath)) == os.path.basename(f)]
    paths += [t.filepath for t in bpy.data.texts if t.filepath]
    for p in paths:
        if p:
            d = os.path.dirname(os.path.abspath(bpy.path.abspath(p)))
            if any(os.path.isfile(os.path.join(d, n)) for n in names):
                return d
    raise FileNotFoundError(
        "GrayWolf: %s is not beside this script (%s). Open the script from the export folder "
        "(Text Editor > Open, then Run Script), or use GrayWolf's Open in Blender." % (" or ".join(names), f or "unsaved text"))


def new_material(name):
    mat = bpy.data.materials.new(name)
    if bpy.app.version < (5, 0, 0):   # always on from 5.0 (the property is deprecated)
        mat.use_nodes = True
    nt = mat.node_tree
    bsdf = nt.nodes.get("Principled BSDF")
    return mat, nt, bsdf


def set_alpha(mat, nt, bsdf, color, src, alpha=None):
    """The .glb material's alphaMode: MASK cut out at alphaCutoff, BLEND blended. The alpha is
    ALPHA (a socket) when given, else the colour map's."""
    mode = src.get("alphaMode", "OPAQUE")
    if (color is None and alpha is None) or mode == "OPAQUE":
        return
    if alpha is None:
        alpha = color.outputs["Alpha"]
    if mode == "MASK":
        cut = nt.nodes.new("ShaderNodeMath")
        cut.operation = "GREATER_THAN"
        cut.inputs[1].default_value = src.get("alphaCutoff", 0.5)
        cut.location = (-250, 450)
        nt.links.new(alpha, cut.inputs[0])
        alpha = cut.outputs[0]
    nt.links.new(alpha, bsdf.inputs["Alpha"])
    if hasattr(mat, "surface_render_method"):   # Blender 4.2 and later
        mat.surface_render_method = "BLENDED" if mode == "BLEND" else "DITHERED"
    try:   # what the Workbench (solid view) reads, and EEVEE before 4.2
        mat.blend_method = "BLEND" if mode == "BLEND" else "CLIP"
        mat.alpha_threshold = src.get("alphaCutoff", 0.5)
    except (AttributeError, TypeError):
        pass


FILES = {}
CHANNEL = {"r": 0, "g": 1, "b": 2, "a": 3}
UNREAD = {}   # the images Blender could not read, by file: why (the summary lists them)
# a model's import decodes the DDS formats Blender cannot read and checks that each image decoded;
# a map's (thousands of images, its signed ones written unsigned under textures/) sets it False
DECODE = True
# the DDS formats Blender cannot read (DXGI numbers): R8G8_SNORM, R8_UNORM (one-channel maps),
# BC4_SNORM, BC5_SNORM (Ghosts' normals); any other one it fails on is caught after loading
DDS_UNREAD = {51: "R8G8_SNORM", 61: "R8_UNORM", 81: "BC4_SNORM", 84: "BC5_SNORM"}


def dds_format(path):
    """A DDS file's DXGI format number, or 0 (not a DX10 DDS)."""
    try:
        with open(path, "rb") as f:
            head = f.read(132)
        return struct.unpack_from("<I", head, 128)[0] if head[84:88] == b"DX10" else 0
    except (OSError, struct.error):
        return 0


def blender_reads(path):
    """False for the DDS formats Blender cannot read."""
    return not path.lower().endswith(".dds") or dds_format(path) not in DDS_UNREAD


def bc4(b, signed):
    """BC4 blocks (n, 8 bytes) decoded: (n, 16) values, 0..1 (-1..1 signed), texels row by row."""
    e = (np.maximum(b[:, :2].view(np.int8).astype(np.float32), -127.0) / 127.0) if signed else b[:, :2] / np.float32(255.0)
    r0, r1 = e[:, 0:1], e[:, 1:2]
    i7, i5 = np.arange(1, 7, dtype=np.float32), np.arange(1, 5, dtype=np.float32)
    eight = np.concatenate([r0, r1, ((7 - i7) * r0 + i7 * r1) / 7], axis=1)
    six = np.concatenate([r0, r1, ((5 - i5) * r0 + i5 * r1) / 5, np.full_like(r0, -1.0 if signed else 0.0), np.ones_like(r0)], axis=1)
    pal = np.where(r0 > r1, eight, six)
    bits = np.zeros((len(b), 8), np.uint8)
    bits[:, :6] = b[:, 2:8]
    sel = (bits.view("<u8") >> (np.arange(16, dtype=np.uint64) * np.uint64(3))) & np.uint64(7)
    return np.take_along_axis(pal, sel.astype(np.int64), axis=1)


def decode_dds(path):
    """The DDS formats Blender cannot read, decoded here (mip 0) as a packed image (it is saved in
    the .blend): one channel as grey, two as red and green; signed values v as v * 0.5 + 0.5, as
    the normal maps' unsigned encoding reads them."""
    fmt = dds_format(path)
    if fmt not in DDS_UNREAD:
        return None
    with open(path, "rb") as f:
        data = f.read()
    h, w = struct.unpack_from("<II", data, 12)
    bw, bh = max(1, (w + 3) // 4), max(1, (h + 3) // 4)
    raw = np.frombuffer(data, np.uint8, offset=148)
    if fmt in (81, 84):   # BC4, BC5: 8 bytes a channel a block
        k = 1 if fmt == 81 else 2
        blocks = raw[:bw * bh * 8 * k].reshape(-1, k, 8)
        ch = [bc4(np.ascontiguousarray(blocks[:, c]), True).reshape(bh, bw, 4, 4).transpose(0, 2, 1, 3).reshape(bh * 4, bw * 4)[:h, :w]
              for c in range(k)]
    else:   # R8_UNORM, R8G8_SNORM
        k = 1 if fmt == 61 else 2
        px = raw[:w * h * k].reshape(h, w, k)
)PY"
R"PY(        ch = [px[:, :, c] / np.float32(255.0) if fmt == 61 else np.maximum(px[:, :, c].view(np.int8).astype(np.float32), -127.0) / 127.0
              for c in range(k)]
    signed = fmt != 61
    ch = [c * 0.5 + 0.5 if signed else c for c in ch]
    rgba = np.ones((h, w, 4), np.float32)
    if k == 1:
        rgba[:, :, 0] = rgba[:, :, 1] = rgba[:, :, 2] = ch[0]
    else:
        rgba[:, :, 0], rgba[:, :, 1], rgba[:, :, 2] = ch[0], ch[1], 0.5 if signed else 0.0
    img = bpy.data.images.new(os.path.splitext(os.path.basename(path))[0], w, h, alpha=False)
    img.pixels.foreach_set(rgba[::-1].ravel())   # Blender's rows bottom up
    img.pack()
    return img


def readable_copy(path):
    """PATH, else a copy Blender reads: GrayWolf's under textures/ (a map's: unsigned v * 0.5 + 0.5
    for a signed DDS, or smaller with mips), or the same image beside it as PNG, TGA or TIFF (an
    export in that image format); None when there is none."""
    if not path.lower().endswith(".dds"):
        return path
    stem = os.path.splitext(path)[0]
    for p in [os.path.join("textures", os.path.basename(path))] + [stem + e for e in (".png", ".tga", ".tiff", ".tif")]:
        if os.path.exists(os.path.join(DIR, p)):
            return p
    return path if blender_reads(os.path.join(DIR, path)) else None


def file_image(path, color):
    key = (path, color)
    if key not in FILES:
        img = None
        use = readable_copy(path)
        if use is not None and not os.path.exists(os.path.join(DIR, use)):
            # not written by the export (a "$" engine image the zone holds no pixels for)
            UNREAD[path] = "missing"
            FILES[key] = None
            return None
        try:
            if use is None and DECODE:
                img = decode_dds(os.path.join(DIR, path))
            elif use is not None:
                # a data map gets its own image (its colour space differs from a colour map's)
                img = bpy.data.images.load(os.path.join(DIR, use), check_existing=color)
            if img is None:
                UNREAD[path] = "DDS %s" % DDS_UNREAD.get(dds_format(os.path.join(DIR, path)), "format")
            # loaded lazily: a file Blender cannot decode has no pixels (asked only by a model's
            # import: a map's thousands of images would all be decoded during it)
            elif DECODE and img.size[0] == 0:
                UNREAD[path] = "not decoded" if os.path.exists(os.path.join(DIR, use)) else "missing"
                bpy.data.images.remove(img)
                img = None
            else:
                # alpha apart from the colour: it often holds other data (a reflectance, a gloss), and
                # Blender's straight alpha multiplies the colour by it (a low one: black or white)
                img.alpha_mode = "CHANNEL_PACKED"
                if not color:
                    img.colorspace_settings.is_data = True
        except Exception as e:
            UNREAD[path] = str(e)
            img = None
        FILES[key] = img
    return FILES[key]


def alpha_masks(img, cutoff):
    """Whether a colour map's alpha masks something (the sidecar's "auto" alpha), as GrayWolf's
    preview judges it (AlphaRule.h): 2% of the texels clear, 80% clear or opaque, some opaque; read on
    a copy scaled down to 256 texels a side."""
    if img is None or img.channels < 4 or img.size[0] == 0:
        return False
    small = img.copy()
    try:
        small.scale(min(256, img.size[0]), min(256, img.size[1]))
        px = np.empty(small.size[0] * small.size[1] * 4, np.float32)
        small.pixels.foreach_get(px)
        a = px[3::4]
        clear, solid = (a < 0.1).sum(), (a > 0.9).sum()
        return solid > 0 and clear * 50 >= a.size and (clear + solid) * 5 >= a.size * 4
    except Exception:
        return False
    finally:
        bpy.data.images.remove(small)


def sidecar_alpha(d, albedo):
    """A sidecar material's alpha as a glTF alphaMode: cutout, blend, or auto (cut out when its
    colour map's alpha masks something)."""
    a = d.get("alpha", "opaque")
    cut = d.get("alpha_cutoff", 0.5)
    if a == "cutout" or (a == "auto" and albedo is not None and alpha_masks(albedo.image, cut)):
        return {"alphaMode": "MASK", "alphaCutoff": cut}
    if a == "blend":
        return {"alphaMode": "BLEND"}
    return {"alphaMode": "OPAQUE"}


def tex_node(nt, m, color, y, vec=None):
    img = file_image(m["path"], color) if m and m.get("path") else None
    if img is None:
        return None
    n = nt.nodes.new("ShaderNodeTexImage")
    n.image = img
    n.location = (-700, y)
    n["graywolf_map"] = m["path"]   # its sidecar path (cover_maps finds the base's maps by it)
    if vec is not None:
        nt.links.new(vec, n.inputs["Vector"])
    return n


def channel(nt, node, name, y):
    ch = CHANNEL.get(str(name).lower(), 0)
    if ch == 3:
        return node.outputs["Alpha"]
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    sep.location = (-450, y)
    nt.links.new(node.outputs["Color"], sep.inputs[0])
    return sep.outputs[ch]


def feed(nt, sock, v):
    if isinstance(v, (int, float, tuple, list)):
        sock.default_value = v
    else:
        nt.links.new(v, sock)


def fmath(nt, op, a, b=None, c=None, y=0, clamp=False):
    """A Math node on sockets or numbers."""
    m = nt.nodes.new("ShaderNodeMath")
    m.operation = op
    m.use_clamp = clamp
    m.location = (-250, y)
    for i, v in enumerate((a, b, c)):
        if v is not None:
            feed(nt, m.inputs[i], v)
    return m.outputs[0]


def one_minus(nt, out, y):
    return fmath(nt, "SUBTRACT", 1.0, out, y=y)


def vmath(nt, op, a, b=None, c=None, y=0, scale=None):
    """A Vector Math node on sockets or 3-tuples (SCALE: its factor, a socket or a number)."""
    m = nt.nodes.new("ShaderNodeVectorMath")
    m.operation = op
    m.location = (-250, y)
    for i, v in enumerate((a, b, c)):
        if v is not None:
            feed(nt, m.inputs[i], v)
    if scale is not None:
        feed(nt, m.inputs["Scale"], scale)
    return m.outputs[0]


def color_power(nt, color, e, y=0):
    """A colour's channels to the power e."""
    g = nt.nodes.new("ShaderNodeGamma")
    g.location = (-250, y)
    g.inputs["Gamma"].default_value = e
    feed(nt, g.inputs["Color"], color)
    return g.outputs[0]


def mix(nt, kind, fac, a, b, y=0):
    """lerp(a, b, fac): kind FLOAT, VECTOR or RGBA."""
    m = nt.nodes.new("ShaderNodeMix")
    m.data_type = kind
    m.location = (-250, y)
    i = {"FLOAT": 2, "VECTOR": 4, "RGBA": 6}[kind]
    feed(nt, m.inputs[0], fac)
    feed(nt, m.inputs[i], a)
    feed(nt, m.inputs[i + 1], b)
    return m.outputs[{"FLOAT": 0, "VECTOR": 1, "RGBA": 2}[kind]]


def rgba(c):
    return tuple(c[:3]) + (1.0,)


def flip_v(nt, vec, y=0):
    """Blender's uv (v up) to the game's (v down), and back: (u, 1 - v)."""
    return vmath(nt, "MULTIPLY_ADD", vec, (1.0, -1.0, 1.0), (0.0, 1.0, 0.0), y)


def layer_uv(nt, uv, scale, rotation, y):
    """uv' = (R(-rotation) (uv - 0.5) + 0.5) * scale in the game's uv (the preview's LayerUV)."""
    g = flip_v(nt, uv, y)
    if rotation:
        r = nt.nodes.new("ShaderNodeVectorRotate")
        r.rotation_type = "Z_AXIS"
        r.inputs["Center"].default_value = (0.5, 0.5, 0.0)
        r.inputs["Angle"].default_value = -rotation
        r.location = (-900, y)
        nt.links.new(g, r.inputs["Vector"])
        g = r.outputs[0]
    return flip_v(nt, vmath(nt, "MULTIPLY", g, (scale[0], scale[1], 1.0), y=y), y)


def placed_uv(nt, uv, m, y):
    """uv * "uv_scale" + "uv_offset" in the game's uv; uv itself without an offset or a scale."""
    s, o = m.get("uv_scale", [1, 1]), m.get("uv_offset", [0, 0])
    if list(s) == [1, 1] and list(o) == [0, 0]:
        return uv
    g = vmath(nt, "MULTIPLY", flip_v(nt, uv, y), (s[0], s[1], 1.0), y=y)
    return flip_v(nt, vmath(nt, "ADD", g, (o[0], o[1], 0.0), y=y), y)


def normal_xy(nt, m, y, vec=None):
    """A normal map's slopes (x / z, y / z, 0) as the game reads it, or None: normal_out makes them
    normalize(x / z, y / z, 1), the normal itself. xy, ag: a unit vector's x, y (x in r, or in a),
    z rebuilt; xyz: all three; oct: IW to BO7's nog; slope: the two slopes CoD2 to Ghosts store
    (GrayWolf's NormalSlope.h: channel * scale + bias, z 1)."""
    n = tex_node(nt, m, False, y, vec)
    if n is None:
        return None
    enc = m.get("encoding", "xy")
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    sep.location = (-450, y)
    nt.links.new(n.outputs["Color"], sep.inputs[0])

    def ch(c):
        return n.outputs["Alpha"] if c == 3 else sep.outputs[c]

    def signed(c):
        return fmath(nt, "MULTIPLY_ADD", ch(c), 2.0, -1.0, y=y)

    z = None
    if enc == "slope":
        s = m.get("slope") or {}
        sc, b = s.get("scale", [2.0, 2.0]), s.get("bias", [-1.0, -1.0])
        x = fmath(nt, "MULTIPLY_ADD", ch(CHANNEL.get(s.get("x", "a"), 3)), sc[0], b[0], y=y)
        yy = fmath(nt, "MULTIPLY_ADD", ch(CHANNEL.get(s.get("y", "g"), 1)), sc[1], b[1], y=y)
    elif enc == "oct":
        # u in g, v in a turned 45 degrees: x = g + a - 1, y = g - a, z = 1 - |x| - |y|
        x = fmath(nt, "SUBTRACT", fmath(nt, "ADD", ch(1), ch(3), y=y), 1.0, y=y)
        yy = fmath(nt, "SUBTRACT", ch(1), ch(3), y=y)
        z = fmath(nt, "SUBTRACT", fmath(nt, "SUBTRACT", 1.0, fmath(nt, "ABSOLUTE", x, y=y), y=y), fmath(nt, "ABSOLUTE", yy, y=y), y=y)
        z = fmath(nt, "MAXIMUM", z, 0.05, y=y)
    else:
        x, yy = signed(3 if enc == "ag" else 0), signed(1)
        if enc == "xyz":
            z = fmath(nt, "MAXIMUM", signed(2), 0.05, y=y)
        else:
            r2 = fmath(nt, "ADD", fmath(nt, "MULTIPLY", x, x, y=y), fmath(nt, "MULTIPLY", yy, yy, y=y), y=y)
            z = fmath(nt, "SQRT", fmath(nt, "MAXIMUM", one_minus(nt, r2, y), 0.0025, y=y), y=y)
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    comb.location = (-100, y)
    nt.links.new(x if z is None else fmath(nt, "DIVIDE", x, z, y=y), comb.inputs[0])
    nt.links.new(yy if z is None else fmath(nt, "DIVIDE", yy, z, y=y), comb.inputs[1])
    return vmath(nt, "SCALE", comb.outputs[0], y=y, scale=m["strength"]) if "strength" in m else comb.outputs[0]


def normal_out(nt, bsdf, xy, flip_y, y):
    """Slopes (x, y) as Blender's tangent normal normalize(x, y, 1) (the node's normalise): OpenGL
    green (a DirectX map's y negated)."""
    c = vmath(nt, "MULTIPLY_ADD", xy, (0.5, 0.5 if flip_y else -0.5, 0.0), (0.5, 0.5, 1.0), y)
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.location = (-100, y)
    nt.links.new(c, nm.inputs["Color"])
    nt.links.new(nm.outputs[0], bsdf.inputs["Normal"])


def roughness_of(nt, m, value, y, vec=None, gloss_range=None, gloss_bias=2.0, gloss_sqrt=False, span=None):
    """A roughness map's channel; through the game's gloss curve when its range is known, the gloss g
    the channel (invert) or 1 - it (g = 1 - sqrt(1 - g) when gloss_sqrt, power p = 2^(lo + g (hi - lo)),
    GGX alpha^2 = 2 / (p + bias), roughness alpha^(1/2): Materials::RoughnessFromSample); else a gloss
    (invert) as 1 - it; span: the roughness its 0..1 spans ("roughness_range"); no map: the value."""
    r = tex_node(nt, m, False, y, vec)
    if r is None:
        return value
    out = channel(nt, r, m.get("channel", "r"), y)
    if gloss_range and gloss_range[0] >= 0:
        if not m.get("invert"):
            out = one_minus(nt, out, y)
        if gloss_sqrt:
            out = one_minus(nt, fmath(nt, "SQRT", one_minus(nt, out, y), y=y), y)
        return gloss_roughness(nt, out, gloss_range, gloss_bias, y)
    if m.get("invert"):
        return one_minus(nt, out, y)
    return fmath(nt, "MULTIPLY_ADD", out, span[1] - span[0], span[0], y=y) if span else out


def gloss_roughness(nt, g, gloss_range, gloss_bias, y):
    e = fmath(nt, "MULTIPLY_ADD", g, gloss_range[1] - gloss_range[0], gloss_range[0], y=y)
    p = fmath(nt, "POWER", 2.0, e, y=y)
)PY"
R"PY(    a = fmath(nt, "DIVIDE", 2.0, fmath(nt, "ADD", p, gloss_bias, y=y), y=y)
    return fmath(nt, "POWER", a, 0.25, y=y)


def glossed(nt, d, albedo, covers, srgb):
    """The roughness of a composite whose gloss is its colour map's alpha (Black Ops II's "x0"): a
    multiply layer scales the gloss by its luminance, a "cover" one brings its own, the others
    leave it."""
    g = albedo.outputs["Alpha"]
    for Ly, f, own in covers:
        mode = Ly.get("blend")
        if mode not in ("multiply", "cover"):
            continue
        t = tex_node(nt, Ly.get("albedo"), srgb, -100, own)
        if t is None:
            continue
        if mode == "cover":
            g = mix(nt, "FLOAT", f, g, t.outputs["Alpha"], -100)
        else:
            dot = nt.nodes.new("ShaderNodeVectorMath")
            dot.operation = "DOT_PRODUCT"
            feed(nt, dot.inputs[0], mix(nt, "RGBA", f, (1.0, 1.0, 1.0, 1.0), t.outputs["Color"], -100))
            dot.inputs[1].default_value = (0.3, 0.6, 0.1)
            g = fmath(nt, "MULTIPLY", g, dot.outputs["Value"], y=-100)
    return gloss_roughness(nt, g, d["gloss_range"], d.get("gloss_bias", 2.0), 0)


def painted(nt, ct, color, y, vec=None):
    """A "color_tint" on a colour: rgb *= lerp(1, its colour, its mask), by its colour everywhere
    when it has no "mask". A mask whose image is missing paints nothing."""
    by = tuple(ct.get("color", [1, 1, 1])[:3])
    if ct.get("mask"):
        mt = tex_node(nt, ct["mask"], False, y, vec)
        if mt is None:
            return color
        by = mix(nt, "RGBA", channel(nt, mt, ct["mask"].get("channel", "r"), y), (1.0, 1.0, 1.0, 1.0), rgba(by), y)
    return vmath(nt, "MULTIPLY", color, by, y=y)


def layered(nt, d, uv, base_rough):
    """The layers: each colour tinted by its alpha, then by its own "color_tint" (painted), on its UV
    set ("uv_set"), an upper layer over what is below by its mask or its vertex weight ("weight"),
    detail normals adding their xy to the base normal's (the sidecar's "layers", described in
    GrayWolf's MaterialDescription.h)."""
    color = rough = det = first = None
    for i, Ly in enumerate(d["layers"]):
        y = 900 - 700 * i
        own = uv
        if Ly.get("uv_set", 0) > 0:   # its own UV set (a blended surface's TEXCOORD_k)
            un = nt.nodes.new("ShaderNodeUVMap")
            un.uv_map = "UVMap%d" % Ly["uv_set"]
            un.location = (-1300, y)
            own = un.outputs["UV"]
        luv = layer_uv(nt, own, Ly.get("uv_scale", [1, 1]), Ly.get("uv_rotation", 0.0), y)
        a = tex_node(nt, Ly.get("albedo"), True, y, luv)
        # a layer without a colour map keeps what is below (a gloss or normal layer: BO6's skin)
        c = (0.8, 0.8, 0.8, 1.0) if color is None else color
        if a is not None:
            first = first or a
            tint = mix(nt, "RGBA", a.outputs["Alpha"], (1.0, 1.0, 1.0, 1.0), rgba(Ly.get("tint", [1, 1, 1])), y)
            c = vmath(nt, "MULTIPLY", a.outputs["Color"], tint, y=y)
            if Ly.get("color_tint"):
                c = painted(nt, Ly["color_tint"], c, y + 100, luv)
        rv = Ly.get("roughness_value", -1.0)
        r = roughness_of(nt, Ly.get("roughness"), rv if rv >= 0 else base_rough, y - 200, luv, span=Ly.get("roughness_range"))
        n = normal_xy(nt, Ly.get("normal"), y - 400, luv)
        n = (0.0, 0.0, 0.0) if n is None else vmath(nt, "SCALE", n, y=y - 400, scale=Ly.get("normal_scale", 1.0))
        if color is None or ("mask" not in Ly and "weight" not in Ly):
            color, rough, det = c, r, n
            continue
        if "weight" in Ly:   # the vertex's layer weight (LayerWeights G B A; "r1".."a1": LayerWeights1, layers 4 to 7)
            wt = str(Ly["weight"])
            wn = nt.nodes.new("ShaderNodeVertexColor")
            wn.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
            nt["graywolf_" + wn.layer_name] = True   # its mesh needs that layer, all white or not
            wn.location = (-700, y + 200)
            m = channel(nt, wn, wt[0], y + 200)
        else:
            mk = Ly["mask"]
            muv = vmath(nt, "MULTIPLY", flip_v(nt, uv, y), tuple(mk.get("uv_scale", [1, 1])) + (1.0,), y=y)
            mt = tex_node(nt, mk, False, y + 200, flip_v(nt, muv, y))
            m = channel(nt, mt, mk.get("channel", "r"), y + 200) if mt else 0.0
            if mt and "levels" in mk:
                lv = nt.nodes.new("ShaderNodeMapRange")
                lv.location = (-450, y + 200)
                nt.links.new(m, lv.inputs["Value"])
                for k, v in zip(("From Min", "From Max", "To Min", "To Max"), mk["levels"]):
                    lv.inputs[k].default_value = v
                if mk["levels"][1] - mk["levels"][0] < 1e-4:   # a step, as the shader's max(high - low, 1e-4)
                    lv.inputs["From Max"].default_value = mk["levels"][0] + 1e-4
                m = lv.outputs["Result"]
        color = mix(nt, "RGBA", m, color, c, y)
        rough = mix(nt, "FLOAT", m, rough, r, y - 200)
        det = mix(nt, "VECTOR", m, det, n, y - 400)
    return color, rough, det, first


def revealed(nt, a, w, k, e, y):
    """Black Ops II's reveal: a layer's cover by its weight w, where its alpha a is highest first:
    saturate((a - lo) / (hi - lo)), lo = saturate(1 - w - k w^e), hi = saturate(1 - w + k (1 - w)^e)."""
    n = one_minus(nt, w, y)
    lo = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", w, e, y=y), -k, n, y=y, clamp=True)
    hi = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", n, e, y=y), k, n, y=y, clamp=True)
    span = fmath(nt, "MAXIMUM", fmath(nt, "SUBTRACT", hi, lo, y=y), 1e-4, y=y)   # Blender divides by 0 to 0
    return fmath(nt, "DIVIDE", fmath(nt, "SUBTRACT", a, lo, y=y), span, y=y, clamp=True)


def blended_layers(nt, d, uv, color, srgb):
    """The layers after the first over the colour by their "blend" (GrayWolf's Materials::Layer::
    Blend), c and a a layer's colour and alpha on its UV set, w its vertex weight: alpha
    lerp(below, c, a w), multiply below * lerp(1, c, w), test c where a w >= 0.5, add below + c a w,
    cover lerp(below, c, w); a "reveal" replaces alpha's a w (revealed).
    Returns the colour and each layer's cover (the layer, the factor its maps cover the base's by,
    its UV) for cover_maps."""
    covers = []
    for i, Ly in enumerate(d["layers"][1:]):
        y = 900 - 500 * i
        mode = Ly.get("blend", "lerp")
        own = uv
        if Ly.get("uv_set", 0) > 0:
            un = nt.nodes.new("ShaderNodeUVMap")
            un.uv_map = "UVMap%d" % Ly["uv_set"]
            un.location = (-1300, y)
            own = un.outputs["UV"]
        if own is not None and ("uv_offset" in Ly or Ly.get("uv_scale", [1, 1]) != [1, 1]):
            own = placed_uv(nt, own, Ly, y)
        t = tex_node(nt, Ly.get("albedo"), srgb, y, own)
        if t is None:
            continue
        w = Ly.get("weight_value", 1.0)
        if "weight" in Ly:
            wt = str(Ly["weight"])
            wn = nt.nodes.new("ShaderNodeVertexColor")
            wn.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
            nt["graywolf_" + wn.layer_name] = True   # its mesh needs that layer, all white or not
            wn.location = (-700, y + 200)
            w = channel(nt, wn, wt[0], y + 200)
        if Ly.get("vertex_alpha"):
            col = nt.nodes.new("ShaderNodeVertexColor")
            col.layer_name = "Col"
            col.location = (-700, y + 250)
            w = fmath(nt, "MULTIPLY", w, col.outputs["Alpha"], y=y + 200)
        wm = tex_node(nt, Ly.get("weight_map"), False, y + 300, uv)
        if wm is not None:
            v = channel(nt, wm, Ly["weight_map"].get("channel", "r"), y + 300)
            w = fmath(nt, "MULTIPLY", w, fmath(nt, "POWER", v, Ly["weight_map"].get("gamma", 1.0), y=y + 300), y=y + 250)
        aw = fmath(nt, "MULTIPLY", t.outputs["Alpha"], w, y=y + 100)
        c = t.outputs["Color"]
        cm = tex_node(nt, Ly.get("color_map"), False, y + 400, uv)
        if cm is not None or Ly.get("color_scale"):
            k = Ly.get("color_scale", 1.0)
            if isinstance(k, list):
                c, k = vmath(nt, "MULTIPLY", c, tuple(k), y=y + 50), 1.0
            c = vmath(nt, "SCALE", c, y=y, scale=k if cm is None else fmath(nt, "MULTIPLY", channel(nt, cm, Ly["color_map"].get("channel", "r"), y + 400), k, y=y + 350))
        if mode == "multiply":
            color = vmath(nt, "MULTIPLY", color, mix(nt, "RGBA", w, (1.0, 1.0, 1.0, 1.0), c, y), y=y)
            f = w
        elif mode == "add":
            color = vmath(nt, "ADD", color, vmath(nt, "SCALE", c, y=y, scale=aw), y=y)
            f = aw
        elif mode == "test":
            f = fmath(nt, "GREATER_THAN", aw, 0.4999, y=y + 100)
            color = mix(nt, "RGBA", f, color, c, y)
        else:   # alpha (and cover, lerp: by the weight alone)
            f = aw if mode == "alpha" else w
            if mode == "alpha" and Ly.get("reveal"):
                f = revealed(nt, t.outputs["Alpha"], w, *Ly["reveal"], y + 100)
            color = mix(nt, "RGBA", f, color, c, y)
        covers.append((Ly, f, own))
    return color, covers


def cover_maps(nt, d, covers):
    """The layers' normal and specular maps over the base's (Black Ops' composites: the shaders
    lerp the texels, or select them, by the colour's cover): every texture node of the base's map
    feeds what it fed through a mix toward each layer's map, sampled on the layer's UV set. A base
    without the map keeps none. The specular texels of a simple dielectric are its occlusion, not a
    colour: a layer without an "occlusion" covers it by 1, and a layer with one covers a specular
    colour by the dielectric's 0.2 (F0 0.04 before its square). Returns the texture nodes covered."""
    done = 0
    # the specular map's texels feed the roughness (its alpha) and the occlusion (a simple
    # dielectric's g) too: each of those nodes is covered
    packed = not (d.get("specular") or {}).get("path") and bool((d.get("occlusion") or {}).get("path"))
    for key, of in (("normal", ("normal",)), ("specular", ("specular", "roughness", "occlusion"))):
        base = {(d.get(k) or {}).get("path") for k in of} - {None, (d.get("albedo") or {}).get("path")}
        mine = [(Ly, f, own) for Ly, f, own in covers if (Ly.get(key) or {}).get("path")]
        if not base or not mine:
            continue
        for node in [n for n in nt.nodes if n.type == "TEX_IMAGE" and n.get("graywolf_map") in base]:
            color = node.image is not None and node.image.colorspace_settings.name != "Non-Color"
            uses = [(o.name, l.to_socket) for o in (node.outputs["Color"], node.outputs["Alpha"]) for l in o.links]
            if not uses:
                continue
            col, alp = node.outputs["Color"], node.outputs["Alpha"]
            for Ly, f, own in mine:
                t = tex_node(nt, Ly[key], color, node.location.y - 150, own)
                if t is None:
                    continue
                over = t.outputs["Color"]
                if key == "specular" and packed != bool((Ly.get("occlusion") or {}).get("path")):
                    over = (1.0, 1.0, 1.0, 1.0) if packed else (0.2, 0.2, 0.2, 1.0)
                col = mix(nt, "RGBA", f, col, over, node.location.y)
                alp = mix(nt, "FLOAT", f, alp, t.outputs["Alpha"], node.location.y - 50)
            for name, to in uses:
                nt.links.new(col if name == "Color" else alp, to)
            done += 1
    return done


def tinted(nt, d, color, uv):
    """color_tint (painted), then tint (rgb *= G(u, v), v the game's v moved by
    scale * (2 * offset - 1)), as the preview draws them."""
    if d.get("color_tint"):
        color = painted(nt, d["color_tint"], color, 700)
    t = d.get("tint")
    if not t or not t.get("path") or uv is None:
        return color
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(uv, sep.inputs[0])
)PY"
R"PY(    v = one_minus(nt, sep.outputs[1], 1100)
    off = t.get("offset")
    ot = tex_node(nt, off, False, 1300) if off else None
    if ot is not None:
        o = fmath(nt, "MULTIPLY_ADD", channel(nt, ot, off.get("channel", "r"), 1300), 2.0, -1.0, y=1300)
        v = fmath(nt, "MULTIPLY_ADD", o, off.get("scale", 0.0), v, y=1100)
    v = one_minus(nt, fmath(nt, "ADD", v, 0.0, y=1100, clamp=True), 1100)
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    comb.inputs[0].default_value = t.get("u", 0.5)
    nt.links.new(v, comb.inputs[1])
    g = tex_node(nt, t, True, 1100, comb.outputs[0])
    if g is None:
        return color
    g.extension = "EXTEND"
    if t.get("channel", "rgb") == "rgb":
        gc = g.outputs["Color"]
    else:
        gc = vmath(nt, "SCALE", tuple(t.get("color", [1, 1, 1])), y=1100, scale=channel(nt, g, t["channel"], 1100))
    return vmath(nt, "MULTIPLY", color, gc, y=1100)


def detailed(nt, m, color, uv):
    """A detail map (Call of Duty 2's): its texel less a half added to the colour, both as displayed."""
    at = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, 1500), tuple(m.get("scale", [1, 1])) + (1.0,), y=1500), 1500)
    t = tex_node(nt, m, False, 1500, at)
    if t is None:
        return color
    c = vmath(nt, "ADD", display(nt, color, 1 / 2.2), vmath(nt, "SUBTRACT", t.outputs["Color"], (0.5, 0.5, 0.5), y=1500), y=1500)
    return display(nt, vmath(nt, "MAXIMUM", c, (0.0, 0.0, 0.0), y=1500), 2.2)


def sidecar_material(name, d, src):
    mat, nt, bsdf = new_material(name)
    L = nt.links
    base_rough = d.get("roughness_value", 0.6)
    bsdf.inputs["Roughness"].default_value = base_rough
    bsdf.inputs["Metallic"].default_value = d.get("metalness_value", 0.0)
    uv = None
    placed = "uv_offset" in (d.get("albedo") or {})
    if d.get("layers") or d.get("tint") or d.get("alpha_map") or d.get("detail") or placed or "uv_scale" in (d.get("emissive") or {}):
        uvn = nt.nodes.new("ShaderNodeUVMap")
        uvn.location = (-1300, 0)
        uv = uvn.outputs["UV"]
    gamma = (d.get("albedo") or {}).get("gamma", 0.0)
    # a colour map that is not sRGB (Black Ops, BO2: c^2) is read as data and raised to its gamma
    albedo = tex_node(nt, d.get("albedo"), not gamma, 300, placed_uv(nt, uv, d["albedo"], 300) if placed else None)
    color = albedo.outputs["Color"] if albedo else None
    if color is not None and d["albedo"].get("times_alpha"):
        color = vmath(nt, "SCALE", color, y=300, scale=albedo.outputs["Alpha"])
    film = d.get("opacity_value")   # one opacity and no colour: its colour map is not drawn
    if film is not None:
        color = None
    # layers blended over the colour before its gamma (Black Ops' composites: "blend" per layer)
    over = color is not None and any("blend" in Ly for Ly in d.get("layers") or [])
    covers = []
    if over:
        color, covers = blended_layers(nt, d, uv, color, not gamma)
    if color is not None and gamma:
        g = nt.nodes.new("ShaderNodeGamma")
        g.location = (-450, 300)
        g.inputs["Gamma"].default_value = gamma
        nt.links.new(color, g.inputs["Color"])
        color = g.outputs[0]
    rough = det = None
    if d.get("layers") and not over:
        color, rough, det, first = layered(nt, d, uv, base_rough)
        albedo = albedo or first
    if color is not None and not isinstance(color, tuple) and (d.get("tint") or d.get("color_tint")):
        color = tinted(nt, d, color, uv)
    if color is not None and not isinstance(color, tuple) and d.get("top_cover"):
        color = top_covered(nt, d["top_cover"], color)
    if color is not None and not isinstance(color, tuple) and d.get("detail"):
        color = detailed(nt, d["detail"], color, uv)
    if color is not None and not isinstance(color, tuple) and d.get("vertex_color"):   # times the vertices' (Call of Duty 4's lit surfaces)
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 750)
        color = vmath(nt, "MULTIPLY", color, col.outputs["Color"], y=750)
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    # the occlusion darkens the colour (Principled has no occlusion input)
    o = tex_node(nt, d.get("occlusion"), False, 500)
    if o is not None and color is not None and not isinstance(color, tuple):
        ao = channel(nt, o, d["occlusion"].get("channel", "r"), 500)
        if "gamma" in d["occlusion"]:
            ao = fmath(nt, "ADD", fmath(nt, "POWER", ao, d["occlusion"]["gamma"], y=500), d["occlusion"].get("bias", 0.0), y=500, clamp=True)
        color = mix(nt, "RGBA", ao, (0.0, 0.0, 0.0, 1.0), color, 500)
    if color is not None:
        feed(nt, bsdf.inputs["Base Color"], color)
    elif film is not None:
        bsdf.inputs["Base Color"].default_value = (0.0, 0.0, 0.0, 1.0)
    elif d.get("base_color"):   # no colour map: its flat colour
        bsdf.inputs["Base Color"].default_value = rgba(d["base_color"])
    # metal workflow: the metalness map; else a specular map, its F0 as Specular IOR Level
    # (F0 = 0.08 * level), a pre-PBR one's colour times its scale
    mt = tex_node(nt, d.get("metalness"), False, -900)
    if mt is not None:
        mv = channel(nt, mt, d["metalness"].get("channel", "r"), -900)
        enc = d["metalness"].get("encoding")
        if enc in ("reflectance", "reflectance_linear"):
            # a reflectance (Materials::FromReflectance): v (WWII: squared), metal (v - 0.1) / 0.9,
            # a non-metal's F0 min(v, 0.1) as Specular IOR Level (F0 = 0.08 * level)
            v = fmath(nt, "MULTIPLY", mv, mv, y=-900) if enc == "reflectance" else mv
            if "Specular IOR Level" in bsdf.inputs:
                feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MULTIPLY", fmath(nt, "MINIMUM", v, 0.1, y=-1000), 12.5, y=-1000))
            mv = fmath(nt, "MULTIPLY_ADD", v, 1.0 / 0.9, -0.1 / 0.9, y=-900, clamp=True)
        feed(nt, bsdf.inputs["Metallic"], mv)
    # a specular map not sRGB (MW2 to Ghosts: map^2) read as data and raised to its gamma
    sgamma = (d.get("specular") or {}).get("gamma", 0.0)
    smask = (d.get("specular") or {}).get("mask", False)
    sp = tex_node(nt, d.get("specular"), not sgamma and not smask, -900) if mt is None else None
    if sp is not None and "Specular IOR Level" in bsdf.inputs and smask:
        # a mask: F0 = tint * map[channel]^gamma, the tint's mean (Specular IOR Level is grey)
        v = channel(nt, sp, d["specular"].get("channel", "r"), -900)
        if sgamma:
            v = fmath(nt, "POWER", v, sgamma, y=-900)
        t = d["specular"].get("tint", [1.0, 1.0, 1.0])
        feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MULTIPLY", v, 12.5 * sum(t) / 3.0, y=-900, clamp=False))
    elif sp is not None and "Specular IOR Level" in bsdf.inputs:
        bw = nt.nodes.new("ShaderNodeRGBToBW")
        bw.location = (-450, -900)
        sc = sp.outputs["Color"]
        if sgamma:
            g = nt.nodes.new("ShaderNodeGamma")
            g.location = (-600, -900)
            g.inputs["Gamma"].default_value = sgamma
            nt.links.new(sc, g.inputs["Color"])
            sc = g.outputs[0]
        nt.links.new(sc, bw.inputs[0])
        scale = d["specular"].get("scale", 1.0)
        feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MULTIPLY", bw.outputs[0], 12.5 * scale, y=-900, clamp=False))
    n = normal_xy(nt, d["normal"], -300, placed_uv(nt, uv, d["normal"], -300) if "uv_offset" in (d.get("normal") or {}) and uv is not None else None) if d.get("normal") else None
    if det is not None and not isinstance(det, tuple):
        n = vmath(nt, "ADD", (0.0, 0.0, 0.0) if n is None else n, det, y=-300)
    if n is not None:
        normal_out(nt, bsdf, n, d.get("normal", {}).get("flip_y", False), -300)
    if d.get("matte") and "Specular IOR Level" in bsdf.inputs:   # no highlight (the importer's is 0.5)
        bsdf.inputs["Specular IOR Level"].default_value = 0.0
    if d.get("film_f0") and "Specular IOR Level" in bsdf.inputs:
        bsdf.inputs["Specular IOR Level"].default_value = 12.5 * d["film_f0"]
        if not d.get("film_highlight"):
            mat["graywolf_film"] = True   # map_import's sky_reflections takes the lamps' highlight off
    if (rough is None and covers and d.get("gloss_range") and (d.get("roughness") or {}).get("channel") == "a"
            and d["roughness"].get("invert") and d["roughness"].get("path") == d["albedo"].get("path")):
        rough = glossed(nt, d, albedo, covers, not gamma)
    if rough is None:
        rough = roughness_of(nt, d.get("roughness"), base_rough, 0, gloss_range=d.get("gloss_range"),
                             gloss_bias=d.get("gloss_bias", 2.0), gloss_sqrt=d.get("gloss_decode") == "sqrt",
                             span=d.get("roughness_range"))
    feed(nt, bsdf.inputs["Roughness"], rough)
    framed = "uv_scale" in (d.get("emissive") or {})   # an animated picture's first one
    over_light = "gamma" in (d.get("emissive") or {})   # added to the lit surface (glow_over)
    e = None if over_light else tex_node(nt, d.get("emissive"), True, -600, placed_uv(nt, uv, d["emissive"], -600) if framed else None)
    glow = None
    if e:
        ec = d["emissive"].get("color")
        lit = vmath(nt, "MULTIPLY", e.outputs["Color"], tuple(ec), y=-600) if ec else e.outputs["Color"]
        if d["emissive"].get("covers"):   # times its map's alpha; its luminance covers what lies behind (the alpha, below)
            lit = vmath(nt, "SCALE", lit, y=-600, scale=e.outputs["Alpha"])
            glow = vmath(nt, "DOT_PRODUCT", lit, (0.299, 0.587, 0.114), y=-700).node.outputs["Value"]
        feed(nt, bsdf.inputs["Emission Color"], lit)
        bsdf.inputs["Emission Strength"].default_value = 1.0
    if albedo is not None:
        nt.nodes.active = albedo   # the solid view's Texture colour: the albedo, not the last map made
    # a map setting the alpha in place of the colour map's: saturate((v - low) / (high - low)) at
    # uv * uv_scale (a reveal map's soft edge)
    alpha = None
    am = d.get("alpha_map")
    if am and uv is not None:
        muv = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, -1200), tuple(am.get("uv_scale", [1, 1])) + (1.0,), y=-1200), -1200)
        at = tex_node(nt, am, False, -1200, muv)
        if at is not None:
            v = channel(nt, at, am.get("channel", "r"), -1200)
            if am.get("reveal"):   # by the vertex alpha, as a decal's shader does
                col = nt.nodes.new("ShaderNodeVertexColor")
                col.layer_name = "Col"
                col.location = (-900, -1400)
                w = fmath(nt, "MULTIPLY_ADD", col.outputs["Alpha"], 0.998, 0.001, y=-1400, clamp=True)
                alpha = revealed(nt, v, w, *am["reveal"], -1400)
                mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
        if at is not None and alpha is None:
            r = nt.nodes.new("ShaderNodeMapRange")
            r.location = (-450, -1200)
            r.clamp = True
            nt.links.new(v, r.inputs["Value"])
            r.inputs["From Min"].default_value = am.get("low", 0.0)
            r.inputs["From Max"].default_value = am.get("high", 1.0)
            alpha = r.outputs["Result"]
    if film is not None:
        value = nt.nodes.new("ShaderNodeValue")
        value.location = (-450, 600)
        value.outputs[0].default_value = film
        alpha = value.outputs[0]
    if src is None:   # a model's: the sidecar's alpha
        src = sidecar_alpha(d, albedo)
        if alpha is not None and src["alphaMode"] == "OPAQUE":
            src = {"alphaMode": "MASK", "alphaCutoff": d.get("alpha_cutoff", 0.5)}
    if d.get("layers_alpha") is not None and albedo is not None:   # the screens' layers together
        alpha = fmath(nt, "MULTIPLY", albedo.outputs["Alpha"], d["layers_alpha"], y=600)
        for Ly, f, own in covers:
)PY"
R"PY(            alpha = fmath(nt, "ADD", alpha, f, y=600, clamp=True)
        alpha = fmath(nt, "SQRT", alpha, y=600)
    if d.get("vertex_alpha") and (alpha is not None or albedo is not None):
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 600)
        alpha = fmath(nt, "MULTIPLY", alpha if alpha is not None else albedo.outputs["Alpha"], col.outputs["Alpha"], y=600)
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    if glow is not None:
        base = alpha if alpha is not None else albedo.outputs["Alpha"] if albedo is not None else 0.0
        alpha = fmath(nt, "ADD", base, glow, y=600, clamp=True)
    set_alpha(mat, nt, bsdf, albedo, src, alpha)
    if covers:
        cover_maps(nt, d, covers)
    if d.get("multiply"):
        multiply_decal(mat, nt, albedo, src, d.get("multiply_fades", False), d.get("multiply_display", False), d.get("multiply_frame", 0))
    elif d.get("additive"):
        additive_layer(mat, nt, albedo, color, d.get("additive_lit", False), d.get("additive_solid", False))
    elif d.get("unlit"):   # its colour as it is: emitted, nothing of the lamps on it
        for link in list(bsdf.inputs["Base Color"].links):
            nt.links.remove(link)
        bsdf.inputs["Base Color"].default_value = (0.0, 0.0, 0.0, 1.0)
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.0
        if color is not None:
            if d.get("unlit_vertex_color"):
                col = nt.nodes.new("ShaderNodeVertexColor")
                col.layer_name = "Col"
                col.location = (-700, 750)
                color = vmath(nt, "MULTIPLY", color, col.outputs["Color"], y=750)
                mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
            feed(nt, bsdf.inputs["Emission Color"], color)
            bsdf.inputs["Emission Strength"].default_value = 1.0
            mat["graywolf_unlit"] = True
    if over_light:
        glow_over(nt, d["emissive"])
    return mat


def glow_over(nt, em):
    """A glow map added to the lit surface (Black Ops II's phong_emissive: the map's colour, times its
    alpha, to its gamma, times "color"): an Emission of its own beside the surface, whose emission
    input the map's baked light takes."""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    t = tex_node(nt, em, False, -600)
    if t is None or out is None or not out.inputs["Surface"].is_linked:
        return
    c = t.outputs["Color"]
    if em.get("times_alpha"):
        c = vmath(nt, "SCALE", c, y=-600, scale=t.outputs["Alpha"])
    g = nt.nodes.new("ShaderNodeGamma")
    g.location = (-250, -600)
    g.inputs["Gamma"].default_value = em["gamma"]
    nt.links.new(c, g.inputs["Color"])
    glow = nt.nodes.new("ShaderNodeEmission")
    glow.location = (out.location.x - 400, out.location.y - 300)
    nt.links.new(vmath(nt, "MULTIPLY", g.outputs[0], tuple(em.get("color", [1, 1, 1])), y=-600), glow.inputs["Color"])
    both = nt.nodes.new("ShaderNodeAddShader")
    both.location = (out.location.x - 200, out.location.y - 200)
    nt.links.new(out.inputs["Surface"].links[0].from_socket, both.inputs[0])
    nt.links.new(glow.outputs[0], both.inputs[1])
    nt.links.new(both.outputs[0], out.inputs["Surface"])


def additive_layer(mat, nt, albedo, color, lit=False, solid=False):
    """An additive card (MW3's god rays and dust): its colour times its alpha, each times the
    vertices', added unlit to what lies behind it (a Transparent BSDF plus an Emission), nothing
    without its colour map; solid: the alphas are unread"""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    if out is None:
        return
    clear = nt.nodes.new("ShaderNodeBsdfTransparent")
    clear.location = (out.location.x - 400, out.location.y + 300)
    surface = clear.outputs[0]
    if albedo is not None and color is not None and not isinstance(color, tuple):
        glow = nt.nodes.new("ShaderNodeEmission")
        glow.location = (out.location.x - 400, out.location.y + 450)
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (out.location.x - 1000, out.location.y + 450)
        nt.links.new(vmath(nt, "MULTIPLY", color, col.outputs["Color"], y=700), glow.inputs["Color"])
        if lit:   # (its light: the map's apply_lightmaps)
            mat["graywolf_additive_lit"] = True
        elif not solid:
            nt.links.new(fmath(nt, "MULTIPLY", albedo.outputs["Alpha"], col.outputs["Alpha"], y=600), glow.inputs["Strength"])
        both = nt.nodes.new("ShaderNodeAddShader")
        both.location = (out.location.x - 200, out.location.y + 350)
        nt.links.new(clear.outputs[0], both.inputs[0])
        nt.links.new(glow.outputs[0], both.inputs[1])
        surface = both.outputs[0]
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    nt.links.new(surface, out.inputs["Surface"])
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "BLENDED"
    mat["graywolf_multiply"] = True   # what lies behind it is fogged already


def multiply_decal(mat, nt, albedo, src, fades=False, shown=False, frame=0):
    """A multiply decal (Black Ops' unlitdecalblend_multiply: dirt, a truck's lettering) darkens what
    lies under it by its colour and takes no light: a Transparent BSDF of its colour (clear where its
    alpha cuts it out), in place of the lit surface that turned black once the world lit nothing.
    Without its colour map (the code image $white, a portal's: nothing to darken) it is clear. fades: it
    is lerp(1, its colour times the vertices', their alpha) (Modern Warfare Remastered's stains); shown: on
    display values, the map's alpha unread (Call of Duty 2's). frame: on the square root of the light
    (Black Ops II's), 1 lerp(1, its colour times the vertices', their alphas' product), 2 that
    product of colours squared."""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    if out is None:
        return
    tint = nt.nodes.new("ShaderNodeBsdfTransparent")
    tint.location = (out.location.x - 200, out.location.y + 300)
    tint.inputs["Color"].default_value = (1.0, 1.0, 1.0, 1.0)
    if albedo is not None:
        shade = albedo.outputs["Color"]
        if fades:
            col = nt.nodes.new("ShaderNodeVertexColor")
            col.layer_name = "Col"
            col.location = (out.location.x - 1000, out.location.y + 450)
            shade = vmath(nt, "MULTIPLY", shade, col.outputs["Color"], y=700)
            shade = mix(nt, "RGBA", col.outputs["Alpha"], (1.0, 1.0, 1.0, 1.0), color_power(nt, shade, 1 / 2.2, 700) if shown else shade, 700)
            if shown:
                shade = color_power(nt, shade, 2.2, 700)
            mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
        elif frame:
            col = nt.nodes.new("ShaderNodeVertexColor")
            col.layer_name = "Col"
            col.location = (out.location.x - 1000, out.location.y + 450)
            shade = vmath(nt, "MULTIPLY", shade, color_power(nt, col.outputs["Color"], 1 / 2.2, 700), y=700)
            if frame == 2:
                shade = color_power(nt, shade, 2.0, 700)
            else:
                a = fmath(nt, "MULTIPLY", albedo.outputs["Alpha"], col.outputs["Alpha"], y=600)
                shade = mix(nt, "RGBA", a, (1.0, 1.0, 1.0, 1.0), shade, 700)
            shade = color_power(nt, shade, 2.0, 700)
            mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
        nt.links.new(shade, tint.inputs["Color"])
    surface = tint.outputs[0]
    if albedo is not None and not shown and not frame and src.get("alphaMode", "OPAQUE") != "OPAQUE":
        clear = nt.nodes.new("ShaderNodeBsdfTransparent")
        clear.location = (out.location.x - 200, out.location.y + 450)
        m = nt.nodes.new("ShaderNodeMixShader")
        m.location = (out.location.x - 100, out.location.y + 350)
        a = albedo.outputs["Alpha"]
        if src.get("alphaMode") == "MASK":
            a = fmath(nt, "GREATER_THAN", a, src.get("alphaCutoff", 0.5), y=out.location.y + 500)
        nt.links.new(a, m.inputs[0])
        nt.links.new(clear.outputs[0], m.inputs[1])
        nt.links.new(tint.outputs[0], m.inputs[2])
        surface = m.outputs[0]
    nt.links.new(surface, out.inputs["Surface"])
    if hasattr(mat, "surface_render_method"):   # a coloured transparency: blended
        mat.surface_render_method = "BLENDED"
    mat["graywolf_multiply"] = True


def normal_only(d):
    """A decal whose colour map is its normal map (BO3's puddles, raindrops, running water: they
    change the gloss and the normals of what lies under them, not its colour), or one whose shader
    writes no colour (the sidecar's "normal_only": Cold War's welds, rivets)."""
    if d.get("normal_only"):
        return True
    a, n = d.get("albedo") or {}, d.get("normal") or {}
    return bool(d.get("decal") or "decal" in str(d.get("techset", "")).lower()) and bool(a.get("path")) and a.get("path") == n.get("path")


def darkening(mat, nt, w):
    """A normal-only decal's "darken": what lies under it times lerp(1, color, cover), the cover the reveal
    map's by the vertex alpha (revealed): a Transparent BSDF of that colour."""
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    t = tex_node(nt, w, False, 0, placed_uv(nt, nt.nodes.new("ShaderNodeUVMap").outputs[0], w, 0))
    if t is None:
        return False
    v = channel(nt, t, w.get("channel", "r"), 0)
    if w.get("invert"):
        v = one_minus(nt, v, 0)
    col = nt.nodes.new("ShaderNodeVertexColor")
    col.layer_name = "Col"
    a = fmath(nt, "MULTIPLY_ADD", col.outputs["Alpha"], 0.998, 0.001, y=300, clamp=True)
    tint = nt.nodes.new("ShaderNodeBsdfTransparent")
    nt.links.new(mix(nt, "RGBA", revealed(nt, v, a, *w["reveal"], 200), (1.0, 1.0, 1.0, 1.0), tuple(w["color"]) + (1.0,), 200), tint.inputs["Color"])
    nt.links.new(tint.outputs[0], out.inputs["Surface"])
    mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    mat["graywolf_multiply"] = True       # what lies behind it is fogged already
    return True


def invisible_material(name, d=None):
    """Drawn as nothing: a normal map as a colour covered the streets in lilac sheets. The sidecar's
    "darken" of D alone, when it has one."""
    mat, nt, bsdf = new_material(name)
    if (d or {}).get("darken") and darkening(mat, nt, d["darken"]):
        if hasattr(mat, "surface_render_method"):
            mat.surface_render_method = "BLENDED"
        return mat
    bsdf.inputs["Alpha"].default_value = 0.0
    mat.diffuse_color = (0.8, 0.8, 0.8, 0.0)   # the solid view's colour
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "DITHERED"
    try:
        mat.blend_method = "CLIP"
        mat.shadow_method = "NONE"
    except (AttributeError, TypeError):
        pass
    mat["greyhoundx_note"] = "a decal that changes only the normals and the gloss of what it lies on: drawn as nothing"
    return mat


# ---- snow on the upward faces (the sidecar's "top_cover": Black Ops' dual_auto_blend)

INCH = 0.0254   # a game inch in the imported scene (a map's SCALE)


def top_covered(nt, c, color):
    """COLOR under the cover's on the faces that look up, as Materials::TopCover gives it."""
    y = 900
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1300, y)
    s = c.get("tile_scale", [1.0, 1.0])
    top = tex_node(nt, c, not c.get("gamma"), y, vmath(nt, "MULTIPLY", geo.outputs["Position"], (s[0] / INCH, s[1] / INCH, 0.0), None, y))
    if top is None:
        return color
    uvn = nt.nodes.new("ShaderNodeUVMap")
    uvn.location = (-1300, y + 300)
)PY"
R"PY(    k = c.get("noise_uv_scale", 1.0)
    a = tex_node(nt, c, False, y + 300, vmath(nt, "MULTIPLY", uvn.outputs["UV"], (k, k, 1.0), None, y + 300)).outputs["Alpha"]
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    sep.location = (-900, y)
    nt.links.new(geo.outputs["Normal"], sep.inputs[0])
    n = c.get("noise", 0.0)
    x = fmath(nt, "MULTIPLY_ADD", a, 2.0 * n, c.get("phase", 0.0) - n, y)
    x = fmath(nt, "ADD", fmath(nt, "MAXIMUM", sep.outputs["Z"], 0.0, y=y), x, y=y, clamp=True)
    t = fmath(nt, "SUBTRACT", 1.0, fmath(nt, "POWER", one_minus(nt, x, y), 7.389056, y=y), y=y)
    t = fmath(nt, "SQRT", fmath(nt, "MULTIPLY", fmath(nt, "POWER", x, 0.135335, y=y), t, y=y), y=y)
    amp = c.get("amplitude", 1.0)
    t = fmath(nt, "MULTIPLY_ADD", t, amp, 0.5 - 0.5 * amp, y, clamp=True)
    over = top.outputs["Color"]
    if c.get("gamma"):
        g = nt.nodes.new("ShaderNodeGamma")
        g.location = (-450, y)
        g.inputs["Gamma"].default_value = c["gamma"]
        nt.links.new(over, g.inputs["Color"])
        over = g.outputs[0]
    return mix(nt, "RGBA", t, color, over, y)


# ---- water (the sidecar's "water": seas, rivers and pools)


def wants_vertex_alpha(d):
    """A material fading by the vertex colour's alpha, or an additive one (times the vertices'
    colour): its mesh needs the colours, all white or not (a missing layer reads as black)."""
    d = d or {}
    w = d.get("water") or {}
    return bool(w.get("vertex_alpha") or w.get("vertex_color") or d.get("darken") or (d.get("alpha_map") or {}).get("reveal") or any(d.get(k) for k in (
        "additive", "vertex_alpha", "multiply_fades", "multiply_frame", "unlit_vertex_color", "vertex_color")) or any(
        Ly.get("vertex_alpha") for Ly in d.get("layers") or []))


def display(nt, color, gamma):
    """The colour to the power of gamma: light to display values (1 / 2.2) and back (2.2)."""
    g = nt.nodes.new("ShaderNodeGamma")
    g.location = (-300, 300)
    g.inputs["Gamma"].default_value = gamma
    nt.links.new(color, g.inputs["Color"])
    return g.outputs[0]


def water_uv(nt, w):
    """The UVs a water samples its maps at: turned (the game's uv, v down) x its scale; an atlas's
    first cell, as its shader reads a padded one."""
    uvn = nt.nodes.new("ShaderNodeUVMap")
    uvn.location = (-1500, 0)
    s = w.get("uv_scale", [1.0, 1.0])
    s = s if isinstance(s, (list, tuple)) else (s, s)
    g = vmath(nt, "MULTIPLY", flip_v(nt, uvn.outputs["UV"]), (s[0], s[1], 1.0))
    if w.get("uv_turn"):
        r = nt.nodes.new("ShaderNodeVectorRotate")
        r.rotation_type = "Z_AXIS"
        r.inputs["Angle"].default_value = math.radians(w["uv_turn"])
        r.location = (-1100, 0)
        nt.links.new(g, r.inputs["Vector"])
        g = r.outputs[0]
    if w.get("atlas"):
        n = w["atlas"]
        g = vmath(nt, "MULTIPLY_ADD", vmath(nt, "FRACTION", g), (0.5, 0.5, 0.0), (0.25, 0.25, 0.0))
        g = vmath(nt, "DIVIDE", g, (n[0], n[1], 1.0))
    return flip_v(nt, g)


def water_fade(nt, w, depth, inch):
    """How opaque the water is by the depth of it the view crosses, or None: depth, the image of the
    water's thickness along its normal (bake_water_depth). The game takes the scene's depth less the
    water's along the camera's axis: thickness / (n.v) x (view z / distance), a flat bed's exactly."""
    k = w.get("depth_fade", 0.0)
    if not k or depth is None:
        return None
    y = 1200
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, y)
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    sep.location = (-1300, y)
    nt.links.new(geo.outputs["Position"], sep.inputs[0])
    uv = nt.nodes.new("ShaderNodeCombineXYZ")
    uv.location = (-1000, y)
    for i, a in enumerate(depth["axes"]):
        size = depth["size"][i]
        nt.links.new(fmath(nt, "MULTIPLY_ADD", sep.outputs[a], 1.0 / size, -depth["low"][i] / size, y), uv.inputs[i])
    t = nt.nodes.new("ShaderNodeTexImage")
    t.location = (-800, y)
    t.image = depth["image"]
    t.extension = "EXTEND"
    nt.links.new(uv.outputs[0], t.inputs["Vector"])
    cam = nt.nodes.new("ShaderNodeCameraData")
    cam.location = (-1500, y - 300)
    nv = nt.nodes.new("ShaderNodeVectorMath")
    nv.operation = "DOT_PRODUCT"
    nv.location = (-1300, y - 200)
    nt.links.new(geo.outputs["True Normal"], nv.inputs[0])
    nt.links.new(geo.outputs["Incoming"], nv.inputs[1])
    along = fmath(nt, "DIVIDE", cam.outputs["View Z Depth"], fmath(nt, "MAXIMUM", cam.outputs["View Distance"], 1e-6, y=y), y=y)
    along = fmath(nt, "DIVIDE", along, fmath(nt, "MAXIMUM", fmath(nt, "ABSOLUTE", nv.outputs["Value"], y=y), 0.02, y=y), y=y)
    x = fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY", t.outputs["Color"], along, y=y), k * depth["range"] / inch, y=y)
    if w.get("depth_curve"):
        return one_minus(nt, fmath(nt, "POWER", 2.0, fmath(nt, "MULTIPLY", x, -1.0, y=y), y=y), y)
    return fmath(nt, "MINIMUM", x, 1.0, y=y)


def ramp_water_material(name, d, inch, depth=None):
    """A water of Treyarch's since Black Ops III, as its shader draws it: what lies under it, s, times the
    ramp's colour at its depth, the body's colour C (the strip by the view's angle, or the colour map times
    its tint) laid over it by C's alpha times the ramp's, all of it by the opacity o, under a reflection
    F = 0.02 + 0.98 (1 - n.v)^5:
        (1 - F) (s T + o A C light) + F reflection,  A = C.a ramp.a,  T = 1 - o + o (1 - A) ramp.rgb.
    The lit surface's alpha is 1 - (1 - F) min(T), so that the baked light and the fog find it there; the rest
    of T, its tint, is let through beside it. Left out: the foam, the refraction, the waves' drift."""
    mat, nt, bsdf = new_material(name)
    L = nt.links
    w = d["water"]
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    bsdf.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    bsdf.inputs["Metallic"].default_value = 0.0
    uv = water_uv(nt, w)

    # ---- the waves
    slopes = normal_xy(nt, d["normal"], -500, uv) if d.get("normal") else None
    flow = w.get("flow")
    f = tex_node(nt, flow, False, -900) if flow else None
    if slopes is not None and f is not None:
        low, k = flow.get("scale", [1.0, 0.0])
        size = nt.nodes.new("ShaderNodeVectorMath")
        size.operation = "LENGTH"
        size.location = (-450, -900)
        L.new(vmath(nt, "MULTIPLY_ADD", f.outputs["Color"], (2.0, 2.0, 0.0), (-1.0, -1.0, 0.0), -900), size.inputs[0])
        slopes = vmath(nt, "SCALE", slopes, None, None, -700, fmath(nt, "MULTIPLY_ADD", size.outputs["Value"], k, low, -900))
    if slopes is not None:
        normal_out(nt, bsdf, slopes, bool(d["normal"].get("flip_y")), -500)
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, 700)
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, 700)
    L.new(bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"], dot.inputs[0])
    L.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "MULTIPLY", dot.outputs["Value"], 1.0, y=700, clamp=True)
    f0 = w.get("f0", 0.02)
    under = one_minus(nt, fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", one_minus(nt, nv, 700), 5.0, y=700), 1.0 - f0, f0, y=700), 700)

    def strip(m, u, y):
        """a strip's colour and alpha at u along it"""
        at = nt.nodes.new("ShaderNodeCombineXYZ")
        at.location = (-900, y)
        feed(nt, at.inputs[0], u)
        at.inputs[1].default_value = 1.0   # the game's first row
        n = tex_node(nt, m, True, y, at.outputs[0])
        if n is None:
            return (1.0, 1.0, 1.0), 1.0
        n.extension = "EXTEND"
        return n.outputs["Color"], n.outputs["Alpha"]

    # ---- how much of it the view crosses (past the bake's reach, and without it: all it counts)
    x = water_fade(nt, w, depth, inch)
    inches = 1.0 / w["depth_fade"]
    u = fmath(nt, "LOGARITHM", 2.0 * inches + 1.0, 2.0) if x is None else fmath(
        nt, "LOGARITHM", fmath(nt, "MULTIPLY_ADD", x, 2.0 * inches, 1.0, 1200), 2.0, y=1200)
    through, shown = strip(w["ramp"], fmath(nt, "MULTIPLY", u, 1.0 / 12.0, y=1200), 1200)
    if w.get("view"):
        color, a = strip(w["view"], nv, 900)
    else:
        t = w.get("tint", [1.0, 1.0, 1.0, 1.0])
        n = tex_node(nt, d.get("albedo"), True, 900, uv)
        color, a = tuple(t[:3]), t[3]
        if n is not None:
            color = vmath(nt, "MULTIPLY", n.outputs["Color"], tuple(t[:3]), None, 900)
            a = fmath(nt, "MULTIPLY", n.outputs["Alpha"], t[3], y=900)
    body = fmath(nt, "MULTIPLY", a, shown, y=1000)

    # ---- T, its least channel, the lit surface and the rest
    o = w.get("opacity", 1.0)
    clear = vmath(nt, "SCALE", through, None, None, 600, fmath(nt, "MULTIPLY", one_minus(nt, body, 600), o, y=600))
    clear = vmath(nt, "ADD", clear, (1.0 - o, 1.0 - o, 1.0 - o), None, 600)
    clear = vmath(nt, "SCALE", clear, None, None, 600, under)
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    sep.location = (-200, 600)
    L.new(clear, sep.inputs[0])
    least = fmath(nt, "MINIMUM", fmath(nt, "MINIMUM", sep.outputs[0], sep.outputs[1], y=600), sep.outputs[2], y=600)
    alpha = fmath(nt, "MAXIMUM", one_minus(nt, least, 500), 0.001, y=500)
    feed(nt, bsdf.inputs["Alpha"], alpha)
    lit = fmath(nt, "DIVIDE", fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY", body, o, y=400), under, y=400), alpha, y=400)
    L.new(vmath(nt, "SCALE", color, None, None, 300, lit), bsdf.inputs["Base Color"])
    if "Specular IOR Level" in bsdf.inputs:   # F0 = 0.08 level, whole though the surface is partly clear
        feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MINIMUM", fmath(nt, "DIVIDE", f0 / 0.08, alpha, y=200), 1.0, y=200))
    rest, add = nt.nodes.new("ShaderNodeBsdfTransparent"), nt.nodes.new("ShaderNodeAddShader")
    rest.location, add.location = (out.location.x - 400, 400), (out.location.x - 200, 200)
    L.new(vmath(nt, "SUBTRACT", clear, least, None, 500), rest.inputs["Color"])
    L.new(bsdf.outputs[0], add.inputs[0])
    L.new(rest.outputs[0], add.inputs[1])
    L.new(add.outputs[0], out.inputs["Surface"])
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "BLENDED"
    if hasattr(mat, "use_transparency_overlap"):
        mat.use_transparency_overlap = False   # its nearest face alone
    mat.diffuse_color = (0.1, 0.15, 0.15, 1.0)   # the solid view's colour
    return mat


def shore_water_material(name, d):
    """A sea and its shore (Black Ops III's water_shore_flow), opaque, as its shader draws it: the control map's
    red takes its colours from shallow to deep, F = f0 + (1 - f0)(1 - n.v)^5 takes them from the scattered
    one to the surface's, the map's green puts the bed (the colour map) in place of the water, and what it
    reflects is a constant share, off where the bed shows. Left out: the foam, the waves' drift, the fade
    to the horizon's colour."""
    mat, nt, bsdf = new_material(name)
    L = nt.links
    w = d["water"]
    s = w["shore"]
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    bsdf.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    bsdf.inputs["Metallic"].default_value = 0.0
    if "Specular IOR Level" in bsdf.inputs:   # the reflection is the glossy part below
        bsdf.inputs["Specular IOR Level"].default_value = 0.0
    slopes = normal_xy(nt, d["normal"], -500, water_uv(nt, w)) if d.get("normal") else None
    flow = w.get("flow")
    f = tex_node(nt, flow, False, -900) if flow else None
    if slopes is not None and f is not None:
        low, k = flow.get("scale", [1.0, 0.0])
        size = nt.nodes.new("ShaderNodeVectorMath")
        size.operation = "LENGTH"
        size.location = (-450, -900)
        L.new(vmath(nt, "MULTIPLY_ADD", f.outputs["Color"], (2.0, 2.0, 0.0), (-1.0, -1.0, 0.0), -900), size.inputs[0])
)PY"
R"PY(        slopes = vmath(nt, "SCALE", slopes, None, None, -700, fmath(nt, "MULTIPLY_ADD", size.outputs["Value"], k, low, -900))
    if slopes is not None:
        normal_out(nt, bsdf, slopes, bool(d["normal"].get("flip_y")), -500)
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, 700)
    normal = bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"]
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, 700)
    L.new(normal, dot.inputs[0])
    L.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "MULTIPLY", dot.outputs["Value"], 1.0, y=700, clamp=True)
    f0 = w.get("f0", 0.02)
    fresnel = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", one_minus(nt, nv, 700), 5.0, y=700), 1.0 - f0, f0, y=700)

    c = tex_node(nt, s.get("control"), False, 1000)
    deep, bed = (channel(nt, c, k, 1000) for k in "rg") if c is not None else (1.0, 0.0)
    surface = mix(nt, "RGBA", deep, rgba(s["shallow"]), rgba(s["deep"]), 900)
    scatter = mix(nt, "RGBA", deep, rgba(s["shallow_scatter"]), rgba(s["deep_scatter"]), 800)
    color = mix(nt, "RGBA", fresnel, scatter, surface, 600)
    if d.get("albedo") and c is not None:
        uvn = nt.nodes.new("ShaderNodeUVMap")
        uvn.location = (-1500, 300)
        b = s.get("bed_scale", [1.0, 1.0, 0.0, 0.0])
        at = flip_v(nt, vmath(nt, "MULTIPLY_ADD", flip_v(nt, uvn.outputs["UV"]), (b[0], b[1], 0.0), (b[2], b[3], 0.0), 300))
        sand = tex_node(nt, d["albedo"], True, 300, at)
        if sand is not None:
            color = mix(nt, "RGBA", bed, color, sand.outputs["Color"], 400)
    feed(nt, bsdf.inputs["Base Color"], color)
    gloss, add = nt.nodes.new("ShaderNodeBsdfGlossy"), nt.nodes.new("ShaderNodeAddShader")
    gloss.location, add.location = (out.location.x - 400, 400), (out.location.x - 200, 200)
    gloss.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    L.new(normal, gloss.inputs["Normal"])
    share = fmath(nt, "MULTIPLY", one_minus(nt, bed, 500), s.get("reflection", 0.0), y=500)
    feed(nt, gloss.inputs["Color"], vmath(nt, "SCALE", (1.0, 1.0, 1.0), None, None, 500, share))
    L.new(bsdf.outputs[0], add.inputs[0])
    L.new(gloss.outputs[0], add.inputs[1])
    L.new(add.outputs[0], out.inputs["Surface"])
    mat.diffuse_color = tuple(s["deep"]) + (1.0,)   # the solid view's colour
    return mat


def water_material(name, d, inch, depth=None):
    """A water surface as Materials::WaterSurface gives it: its colour (its own two, grazing and
    facing, or its colour map), its waves, the reflection of its environment (a panorama: the map's
    reflection probe; without one, Blender's own of its F0) and its opacity, by the depth of water
    under it too (DEPTH, water_fade). INCH: a game inch in the scene's units. Left out: the game's
    refraction, its screen-space reflection, its animation."""
    if d["water"].get("ramp"):
        return ramp_water_material(name, d, inch, depth)
    if d["water"].get("shore"):
        return shore_water_material(name, d)
    mat, nt, bsdf = new_material(name)
    L = nt.links
    w = d["water"]
    bsdf.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    bsdf.inputs["Metallic"].default_value = 0.0
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    uv = water_uv(nt, w)
    albedo = tex_node(nt, d["albedo"], False, 300, uv) if d.get("albedo") else None
    if w.get("additive"):   # light over what is under it (the caustics)
        nt.nodes.remove(bsdf)
        mat["graywolf_multiply"] = True   # what it lies on is fogged already
        if hasattr(mat, "surface_render_method"):
            mat.surface_render_method = "BLENDED"
        add, clear, em = (nt.nodes.new(k) for k in ("ShaderNodeAddShader", "ShaderNodeBsdfTransparent", "ShaderNodeEmission"))
        if albedo is not None:
            L.new(vmath(nt, "MULTIPLY", albedo.outputs["Color"], albedo.outputs["Color"]), em.inputs["Color"])
        else:
            em.inputs["Strength"].default_value = 0.0
        L.new(clear.outputs[0], add.inputs[0])
        L.new(em.outputs[0], add.inputs[1])
        L.new(add.outputs[0], out.inputs["Surface"])
        return mat
    f0 = min(max(w.get("f0", 0.02), 0.0), 1.0)
    root = min(f0, 0.95) ** 0.5
    if "IOR" in bsdf.inputs:
        bsdf.inputs["IOR"].default_value = (1.0 + root) / (1.0 - root)

    # ---- the waves
    world = [s for s in w.get("world_scale", []) if s > 0]
    slopes = None
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, -500)
    if d.get("normal") and world:
        for i, s in enumerate(world):
            at = vmath(nt, "MULTIPLY", geo.outputs["Position"], (s / inch, s / inch, 0.0), None, -500 - 250 * i)
            xy = normal_xy(nt, d["normal"], -500 - 250 * i, at)
            slopes = xy if slopes is None or xy is None else vmath(nt, "ADD", slopes, xy, None, -500)
    elif d.get("normal"):
        slopes = normal_xy(nt, d["normal"], -500, uv)
    if slopes is not None:
        k, sc, b = w.get("strength", 1.0), w.get("slope_scale", [1.0, 1.0]), w.get("slope_bias", [0.0, 0.0])
        slopes = vmath(nt, "MULTIPLY_ADD", slopes, (k * sc[0], k * sc[1], 0.0), (b[0], b[1], 0.0), -500)
        # (waves laid on the world's axes, not the UVs': y as it is)
        normal_out(nt, bsdf, slopes, bool(world) or bool(d["normal"].get("flip_y")), -500)
        if world:
            bsdf.inputs["Normal"].links[0].from_node.space = "WORLD"
    normal = bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"]

    # ---- n.v, the Fresnel term, the reflection
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, 700)
    L.new(normal, dot.inputs[0])
    L.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "MULTIPLY", dot.outputs["Value"], 1.0, y=700, clamp=True)
    fresnel = None
    if w.get("fresnel", True):
        fresnel = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", one_minus(nt, nv, 700), 5.0, y=700), 1.0 - f0, f0, y=700)
    if w.get("falloff"):
        fx, fy, fz = w["falloff"]
        if w.get("falloff_curve") == "exp2":   # its n.v both ways
            facing = fmath(nt, "MULTIPLY", fmath(nt, "ABSOLUTE", dot.outputs["Value"], y=700), fz, y=700)
            fresnel = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", 2.0, facing, y=700), fy, fx, y=700, clamp=True)
        else:
            fresnel = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", one_minus(nt, nv, 700), fz, y=700), fy - fx, fx, y=700, clamp=True)
    env = w.get("environment")
    img = file_image(env["path"], False) if env else None
    reflection = None
    if img is not None:
        seen = nt.nodes.new("ShaderNodeVectorMath")
        seen.operation = "REFLECT"   # the view's ray (from the eye) off the waves
        seen.location = (-900, 900)
        L.new(vmath(nt, "SCALE", geo.outputs["Incoming"], None, None, 900, -1.0), seen.inputs[0])
        L.new(normal, seen.inputs[1])
        e = nt.nodes.new("ShaderNodeTexEnvironment")
        e.image = img
        e.location = (-700, 900)
        L.new(seen.outputs[0], e.inputs["Vector"])
        if w.get("falloff_curve") == "power":   # a display value, its part mixed below
            reflection = display(nt, e.outputs["Color"], 2.2)
        else:
            reflection = vmath(nt, "MULTIPLY", vmath(nt, "MULTIPLY", e.outputs["Color"], e.outputs["Color"], None, 900),
                               tuple(w.get("reflect", [1.0, 1.0, 1.0])), None, 900)
        m = tex_node(nt, w.get("reflect_map"), False, 1000, uv)
        if m is not None:
            reflection = vmath(nt, "MULTIPLY", reflection, m.outputs["Color"], None, 900)
        if fresnel is not None and w.get("falloff_curve") != "power":
            reflection = vmath(nt, "SCALE", reflection, None, None, 900, fresnel)
        if "Specular IOR Level" in bsdf.inputs:   # the panorama is the whole reflection
            bsdf.inputs["Specular IOR Level"].default_value = 0.0

    elif w.get("reflect_sky"):   # two colours in place of an image
        seen = nt.nodes.new("ShaderNodeVectorMath")
        seen.operation = "REFLECT"
        seen.location = (-900, 900)
        L.new(geo.outputs["Incoming"], seen.inputs[0])
        L.new(normal, seen.inputs[1])
        sep = nt.nodes.new("ShaderNodeSeparateXYZ")
        sep.location = (-700, 900)
        L.new(seen.outputs[0], sep.inputs[0])
        up = fmath(nt, "GREATER_THAN", fmath(nt, "ABSOLUTE", sep.outputs["Z"], y=900), 0.2, y=900)
        reflection = mix(nt, "RGBA", up, rgba(w.get("reflect_ground", w["reflect_sky"])), rgba(w["reflect_sky"]), 900)
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.0

    # ---- its colour under the reflection, and far away the far colour alone
    if albedo is not None:
        color = albedo.outputs["Color"]
        if (d["albedo"].get("gamma") or 1.0) != 1.0:
            g = nt.nodes.new("ShaderNodeGamma")
            g.location = (-450, 300)
            g.inputs["Gamma"].default_value = d["albedo"]["gamma"]
            L.new(color, g.inputs["Color"])
            color = g.outputs[0]
    elif w.get("vertex_color"):   # c lerp(0.3, 1, a), a display value's product
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 300)
        color = vmath(nt, "SCALE", col.outputs["Color"], None, None, 300,
                      fmath(nt, "POWER", fmath(nt, "MULTIPLY_ADD", col.outputs["Alpha"], 0.7, 0.3, y=300), 2.2, y=300))
    else:
        color = mix(nt, "RGBA", nv, rgba(w.get("color", [0, 0, 0])), rgba(w.get("facing", w.get("color", [0, 0, 0]))), 300)
    if w.get("falloff") and reflection is not None and (env is None or w.get("falloff_curve") == "power"):   # mixed as display values, as its shader does
        color = display(nt, mix(nt, "RGBA", fresnel, display(nt, color, 1.0 / 2.2), display(nt, reflection, 1.0 / 2.2), 300), 2.2)
        reflection = None
    elif w.get("falloff"):   # its share of a display value; the reflection is Blender's
        color = vmath(nt, "SCALE", color, None, None, 300, fmath(nt, "POWER", one_minus(nt, fresnel, 500), 2.2, y=500))
    elif fresnel is not None:
        color = vmath(nt, "SCALE", color, None, None, 300, one_minus(nt, fresnel, 500))
    if w.get("far_fade") and img is not None:
        cam = nt.nodes.new("ShaderNodeCameraData")
        cam.location = (-900, 500)
        near = fmath(nt, "EXPONENT", fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY", cam.outputs["View Distance"], w["far_fade"] / inch, y=500, clamp=True), -1.0, y=500), y=500)
        color = mix(nt, "RGBA", near, rgba(w.get("far", [0, 0, 0])), color, 300)
        reflection = vmath(nt, "SCALE", reflection, None, None, 900, near)

    # ---- the opacity
    alpha = w.get("opacity", 1.0)
    factors = []
    if w.get("vertex_alpha"):
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-450, 450)
        factors.append(col.outputs["Alpha"])
    if w.get("albedo_alpha") and albedo is not None:
        factors.append(albedo.outputs["Alpha"])
    om = w.get("opacity_map")
    o = tex_node(nt, om, False, 600, uv)
    if o is not None:
        v = channel(nt, o, om.get("channel", "g"), 600)
        a = fmath(nt, "MULTIPLY_ADD", v, om.get("scale", 1.0), om.get("bias", 0.0), 600, clamp=True)
        factors.append(fmath(nt, "MULTIPLY", a, fmath(nt, "GREATER_THAN", v, om.get("cut", -1.0), y=600), y=600))
    fade = water_fade(nt, w, depth, inch)
    if fade is not None:
        factors.append(fade)
    for v in factors:
        alpha = fmath(nt, "MULTIPLY", v, alpha, y=450)
    feed(nt, bsdf.inputs["Alpha"], alpha)

    # ---- the surface: the colour (and a lit reflection) takes the baked light, the rest is added
    glow = []
)PY"
R"PY(    if w.get("unlit"):
        glow.append(color)
        color = (0.0, 0.0, 0.0, 1.0)
        mat["graywolf_glow"] = True   # all it shows is the emission below (apply_fog)
    if reflection is not None:
        if w.get("reflect_lit"):
            color = vmath(nt, "ADD", color, reflection, None, 300)
        else:
            glow.append(reflection)
    feed(nt, bsdf.inputs["Base Color"], color)
    if glow:
        c = glow[0] if len(glow) == 1 else vmath(nt, "ADD", glow[0], glow[1], None, 900)
        em, add = nt.nodes.new("ShaderNodeEmission"), nt.nodes.new("ShaderNodeAddShader")
        em.location, add.location = (out.location.x - 400, 400), (out.location.x - 200, 200)
        L.new(c, em.inputs["Color"])
        feed(nt, em.inputs["Strength"], alpha)   # as much as the water shows
        L.new(bsdf.outputs[0], add.inputs[0])
        L.new(em.outputs[0], add.inputs[1])
        L.new(add.outputs[0], out.inputs["Surface"])
    if factors or w.get("opacity", 1.0) < 1.0:
        if hasattr(mat, "surface_render_method"):
            mat.surface_render_method = "BLENDED"
        if hasattr(mat, "use_transparency_overlap"):
            mat.use_transparency_overlap = False   # its nearest face alone
    mat.diffuse_color = tuple(w.get("color", [0.1, 0.1, 0.1])) + (1.0,)   # the solid view's colour
    return mat


DIR = script_dir([GLB])
DECODE = False   # a map's thousands of images are not decoded during its import
T0 = time.time()
# Blender 4.0 and 4.1 have no 4x4 matrix attribute nor Set Instance Transform node (4.2): the
# placements are then stored as rotation and scale vectors
MATRIX_ATTR = bpy.app.version >= (4, 2, 0)
SPENT = {"meshes": 0.0, "materials": 0.0}   # seconds, for the summary line


def read_glb(path):
    with open(path, "rb") as f:
        data = f.read()
    json_len = struct.unpack_from("<I", data, 12)[0]
    doc = json.loads(data[20:20 + json_len])
    off = 20 + json_len
    bin_len = struct.unpack_from("<I", data, off)[0] if off + 8 <= len(data) else 0
    return doc, memoryview(data)[off + 8:off + 8 + bin_len]


DOC, BIN = read_glb(os.path.join(DIR, GLB))
DTYPE = {5126: np.float32, 5121: np.uint8, 5123: np.uint16, 5125: np.uint32}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}
# the most UV sets a primitive has: a blended surface's layer k is drawn on its TEXCOORD_k, a mesh's
# UV map "UVMap<k>" (the sidecar layer's "uv_set")
UV_SETS = max([1] + [sum(k.startswith("TEXCOORD_") for k in p["attributes"]) for m in DOC.get("meshes", []) for p in m["primitives"]])


def accessor(i):
    a = DOC["accessors"][i]
    v = DOC["bufferViews"][a["bufferView"]]
    n = WIDTH[a["type"]]
    arr = np.frombuffer(BIN, DTYPE[a["componentType"]], a["count"] * n, v.get("byteOffset", 0) + a.get("byteOffset", 0))
    return arr.reshape(-1, n) if n > 1 else arr


def gl_matrix(m):
    return Matrix([m[0:16:4], m[1:16:4], m[2:16:4], m[3:16:4]])


# glTF is Y up in metres, the game Z up in inches: the scene root converts. Blender is Z up, so
# the whole conversion is a uniform scale (baked into the vertices and placements).
nodes = DOC.get("nodes", [])
def lightmap_median():
    """the lightmaps' median light (ambient + 0.6 highlight, lit texels); 0: none"""
    lum = []
    for m in ((DOC.get("scenes") or [{}])[0].get("extras", {}).get("lightmaps") or {}).get("maps", []):
        page = {}
        for k in ("ambient", "highlight"):
            try:
                img = bpy.data.images.load(os.path.join(DIR, unquote(m[k])), check_existing=True) if k in m else None
                px = np.empty(img.size[0] * img.size[1] * 4, np.float32)
                img.pixels.foreach_get(px)
                page[k] = px.reshape(-1, 4)[:, :3] @ np.array([0.2126, 0.7152, 0.0722], np.float32)
            except Exception:
                page[k] = None
        if page["ambient"] is not None:
            t = page["ambient"] + (0.6 * page["highlight"] if page["highlight"] is not None and len(page["highlight"]) == len(page["ambient"]) else 0.0)
            lum.append(t[t > 1e-4])
    lum = np.concatenate(lum) if lum else np.zeros(0)
    return float(np.median(lum)) if len(lum) else 0.0


# map_lighting: what the scene's extras say of its baked light (none: the map has none)
BAKED = (DOC.get("scenes") or [{}])[DOC.get("scene", 0)].get("extras", {}).get("baked_light")
BAKED_FACES = ("baked_px", "baked_nx", "baked_py", "baked_ny", "baked_pz", "baked_nz")
# a lightmap whose models' light was not read, on a map without lamps of its own in the render (its sun is live):
# the lightmap's median on every side of every placed model (a choice), not black models
UNREAD_CUBE = None
if BAKED is None and BAKED_LIGHT and (((DOC.get("scenes") or [{}])[0].get("extras", {}).get("lightmaps") or {}).get("sun") or {}).get("live"):
    UNREAD_CUBE = [lightmap_median()] * 18
    if UNREAD_CUBE[0] > 0:
        BAKED = {"models_only": True, "source": "not read: the lightmap's median, %.3g" % UNREAD_CUBE[0]}
    else:
        UNREAD_CUBE = None
# a baked light for the placed models only (Black Ops' light grid): the world keeps its lightmaps
MODEL_LIGHT = bool(BAKED and BAKED.get("models_only"))
BAKED_WORLD = None if MODEL_LIGHT else BAKED
if EXPOSURE not in ("local", "median", "off"):
    print("GrayWolf: EXPOSURE = %r unknown, \"local\" used" % EXPOSURE)
    EXPOSURE = "local"
if EXPOSURE == "local" and BAKED_WORLD and not BAKED_WORLD.get("exposure"):
    print("GrayWolf: the map's export holds no exposure data (exported before GrayWolf wrote it): EXPOSURE \"median\" used")
    EXPOSURE = "median"
LOCAL_EXPOSURE = bool(BAKED_WORLD) and EXPOSURE == "local"


def exposure_volume_weight(v, P):
    """how much a volume_exposure box holds the points P (game units): 1 inside, 0 outside, ramping
    over its blend_mins / blend_maxs inside each side (a plane's along its normal's main axis)"""
    D = P - np.asarray(v.get("origin", (0, 0, 0)), np.float32)
    w = np.ones(len(P), np.float32)
    for pl in v.get("planes", []):
        n = np.asarray(pl[:3], np.float32)
        inside = np.float32(pl[3]) - D @ n
        axis = int(np.argmax(np.abs(n)))
        side = v.get("blend_mins") if n[axis] < 0 else v.get("blend_maxs")   # the box's low or high side
        blend = float((side or (0, 0, 0))[axis] or 0)
        w *= np.clip(inside / blend, 0.0, 1.0) if blend > 0 else (inside >= 0)
    return w


def exposure_scale(L, P):
    """0.18 / the game's exposure key at the points P (game units) whose probe exposure is L"""
    E = BAKED["exposure"]
    L = np.asarray(L, np.float32)
    P = np.asarray(P, np.float32).reshape(-1, 3)
    ev = {k: np.full(len(L), float(E.get(k) or 0.0), np.float32) for k in ("evcmp", "evmin", "evmax")}
    vols = [v for v in E.get("volumes", []) if EXPOSURE_BANK in v.get("banks", [])]
    for v in sorted(vols, key=lambda v: v.get("priority") or 0):   # the highest priority last
        w = exposure_volume_weight(v, P)
        if not w.any():
            continue
        for k in ev:
            if v.get(k) is not None:
                ev[k] += (np.float32(v[k]) - ev[k]) * w
    key = np.clip(L * np.exp2(ev["evcmp"]), 0.18 * np.exp2(ev["evmin"] - 3), 0.18 * np.exp2(ev["evmax"] - 3))
    return (0.18 / np.maximum(key, 1e-12)).astype(np.float32)
root = next((n for n in nodes if "children" in n and n.get("name") == "cod_to_gltf"), None)
Y_UP_TO_Z_UP = Matrix(((1, 0, 0, 0), (0, 0, -1, 0), (0, 1, 0, 0), (0, 0, 0, 1)))
TO_BLENDER = Y_UP_TO_Z_UP @ (gl_matrix(root["matrix"]) if root and "matrix" in root else Matrix.Identity(4))
SCALE = TO_BLENDER.to_scale()[0]
AXES = TO_BLENDER.to_3x3().normalized().to_4x4()


def local_matrix(node):
    return gl_matrix(node["matrix"]) if "matrix" in node else Matrix.Identity(4)


def placement(node, parent=None):
    """the node's placement in Blender; parent: its parent's matrix in the game's space (a group's)"""
    m = local_matrix(node) if parent is None else parent @ local_matrix(node)
    m.translation = m.translation * SCALE
    return AXES @ m


# ---- images and materials (from the .glb: the base colour and the alpha mode)
IMAGES = {}


def image(index):
    if index in IMAGES:
        return IMAGES[index]
    img = None
    src = DOC["images"][index]
    try:
        if "uri" in src:
            img = bpy.data.images.load(os.path.join(DIR, unquote(src["uri"])), check_existing=True)   # a URI: %-encoded
        elif "bufferView" in src:
            v = DOC["bufferViews"][src["bufferView"]]
            data = bytes(BIN[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]])
            img = bpy.data.images.new(src.get("name", "image"), 8, 8)
            img.source = "FILE"
            img.filepath = src.get("name", "image") + ".png"
            img.pack(data=data, data_len=len(data))
    except Exception as e:
        print("Greyhoundx: image %s: %s" % (src.get("uri", src.get("name")), e))
    IMAGES[index] = img
    return img


def gltf_material(index):
    src = DOC["materials"][index]
    mat, nt, bsdf = new_material(src.get("name", "material"))
    pbr = src.get("pbrMetallicRoughness", {})
    bsdf.inputs["Base Color"].default_value = pbr.get("baseColorFactor", [1, 1, 1, 1])
    bsdf.inputs["Roughness"].default_value = 0.8
    tex = DOC["textures"][pbr["baseColorTexture"]["index"]] if "baseColorTexture" in pbr else {}
    source = tex.get("source", tex.get("extensions", {}).get("MSFT_texture_dds", {}).get("source"))
    img = image(source) if source is not None else None
    if img:
        node = nt.nodes.new("ShaderNodeTexImage")
        node.image = img
        node.location = (-400, 200)
        nt.links.new(node.outputs["Color"], bsdf.inputs["Base Color"])
        nt.nodes.active = node   # what the solid view's Texture colour shows
    set_alpha(mat, nt, bsdf, node if img else None, src)
    return mat


# ---- materials from the sidecar (the game's own image files, DDS included: Blender reads them),
# for the textures the .glb does not carry (normal, roughness, emission)
SIDECAR = {}
if MATERIALS:
    try:
        with open(os.path.join(DIR, MATERIALS), encoding="utf-8") as f:
            SIDECAR = {m["name"]: m for m in json.load(f).get("materials", [])}
    except Exception as e:
        print("Greyhoundx: %s: %s" % (MATERIALS, e))
MATERIALS_BY_INDEX = {}
WATER_DEPTH = {}   # the water under each water material, by its name (bake_water_depth)


ADD_OVER = 0.3   # the displayed value an additive layer takes what lies under to have: a choice


def display_emission(mat, d):
    """An emission its game's shader writes to the frame as a display value (the sidecar's
    emissive.display): that much of the scene's light, over the exposure the map's post applies."""
    d = d or {}
    k = (d.get("emissive") or {}).get("display")
    if not mat.node_tree or not (k or d.get("unlit_display") or d.get("unlit_scale") or d.get("additive_display")):
        return
    extras = DOC.get("scenes", [{}])[0].get("extras", {})
    tone = ((extras.get("vision") or {}).get("post") or {}).get("tone") or {}
    scale = tone.get("scale", 1.0) or 1.0
    if not k:   # an unlit colour's light: in the map's unit, or the frame's square over the exposure
        sun = (extras.get("lightmaps") or {}).get("sun") or {}
        gain = scale / 8.0 if tone or "exposure" not in sun else 2.0 ** -sun["exposure"]
        k = d["unlit_display"] / gain if d.get("unlit_display") else d.get("unlit_scale", 1.0)
        if d.get("additive_display"):
            add_to_frame(mat.node_tree, k, 1.0 / gain)
            return
        scale = 1.0
    for n in mat.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED" and "Emission Strength" in n.inputs:
            n.inputs["Emission Strength"].default_value *= k / scale


def add_to_frame(nt, k, unit):
    """An additive card whose game adds to the frame the square root of its light x (Black Ops II:
    frame^2 = light / unit): over a frame of ADD_OVER, the light added is x + 2 ADD_OVER sqrt(x unit)."""
)PY"
R"PY(    glow = next((n for n in nt.nodes if n.type == "EMISSION" and n.inputs["Color"].is_linked), None)
    if glow is None:
        return
    x, s = glow.inputs["Color"].links[0].from_socket, glow.inputs["Strength"]
    x = vmath(nt, "SCALE", x, scale=fmath(nt, "MULTIPLY", s.links[0].from_socket, k) if s.is_linked else k)
    more = vmath(nt, "SCALE", color_power(nt, x, 0.5), scale=2.0 * ADD_OVER * unit ** 0.5)
    for link in list(s.links):
        nt.links.remove(link)
    s.default_value = 1.0
    nt.links.new(vmath(nt, "ADD", x, more), glow.inputs["Color"])


def material(index):
    if index < 0:
        return None
    if index not in MATERIALS_BY_INDEX:
        t = time.time()
        name = DOC["materials"][index].get("name", "material")
        d = SIDECAR.get(name)
        if d is not None and d.get("water"):
            MATERIALS_BY_INDEX[index] = water_material(name, d, SCALE, WATER_DEPTH.get(name))
        elif d is not None and normal_only(d):
            MATERIALS_BY_INDEX[index] = invisible_material(name, d)
        else:
            MATERIALS_BY_INDEX[index] = (sidecar_material(name, d, DOC["materials"][index])
                                         if d is not None else gltf_material(index))
            display_emission(MATERIALS_BY_INDEX[index], d)
        SPENT["materials"] += time.time() - t
    return MATERIALS_BY_INDEX[index]


# a decal (the sidecar's flag, or a decal technique set) lies on another surface: the game draws it
# with a depth bias, Blender would make the two z-fight in stripes; it is lifted by DECAL_LIFT (m).
# So is a cut-out world surface: many lie on the very plane of the wall behind them (MW3's
# aq_brick_damage_dec, 324 of 349 triangles), which a ray let through a cleared texel then missed,
# so that the hole showed black. A decal drawn as nothing (normal_only) goes as far under it: over it, where it
# lies on the plane of another decal, EEVEE showed the ground black (Black Ops III's mp_arena)
DECAL_LIFT = 0.004


def is_decal(index):
    if index < 0:
        return False
    d = SIDECAR.get(DOC["materials"][index].get("name", ""), {})
    return bool(d.get("decal")) or "decal" in str(d.get("techset", "")).lower()


def lift_of(index, world):
    """how far (m) a material's surfaces are moved along their normals"""
    d = SIDECAR.get(DOC["materials"][index].get("name", ""), {}) if index >= 0 else {}
    if normal_only(d) and not d.get("darken"):
        return -DECAL_LIFT
    return DECAL_LIFT if is_decal(index) or world and is_cutout(index) else 0.0


def is_cutout(index):
    return index >= 0 and DOC["materials"][index].get("alphaMode") == "MASK"


# ---- meshes: a glTF mesh read as arrays (every primitive, its triangles numbering their glTF
# material), then one Blender mesh with a material slot per material used
ARRAYS = ("pos", "nrm", "uv", "xuv", "col", "wts", "wts1", "lgt", "lmuv", "lm", "npl")


def gather(index, world=False):
    src = DOC["meshes"][index]
    pos, nrm, uv, xuv, col, wts, wts1, lgt, lmuv, lm, npl, idx, tmat, lift = [], [], [], [], [], [], [], [], [], [], [], [], [], []
    base = 0
    for p in src["primitives"]:
        a = p["attributes"]
        P = accessor(a["POSITION"])
        pos.append(P)
        nrm.append(accessor(a["NORMAL"]) if "NORMAL" in a else np.zeros_like(P))
        uv.append(accessor(a["TEXCOORD_0"]) if "TEXCOORD_0" in a else np.zeros((len(P), 2), np.float32))
        # the other UV sets (TEXCOORD_1..), zero where a primitive has fewer
        x = np.zeros((len(P), UV_SETS - 1, 2), np.float32)
        for k in range(1, UV_SETS):
            if "TEXCOORD_%d" % k in a:
                x[:, k - 1] = accessor(a["TEXCOORD_%d" % k])
        xuv.append(x)
        col.append(accessor(a["COLOR_0"]) if "COLOR_0" in a else np.full((len(P), 4), 255, np.uint8))
        # a layered material's blend weights (G the second layer's, B the third's, A the fourth's)
        wts.append(accessor(a["_LAYER_WEIGHTS"]) if "_LAYER_WEIGHTS" in a else np.full((len(P), 4), 255, np.uint8))
        # layers 4 to 7's (a layered material of more than four layers)
        wts1.append(accessor(a["_LAYER_WEIGHTS_1"]) if "_LAYER_WEIGHTS_1" in a else np.full((len(P), 4), 255, np.uint8))
        # the level's baked light (map_lighting), linear RGB
        light = accessor(a["_BAKED_LIGHT"]) if "_BAKED_LIGHT" in a else np.zeros((len(P), 3), np.float32)
        if LOCAL_EXPOSURE and "_PROBE_EXPOSURE" in a:   # exposed as the game would there (EXPOSURE)
            light = light * exposure_scale(accessor(a["_PROBE_EXPOSURE"]), P)[:, None]
        lgt.append(light)
        # a baked lightmap's UV and its number + 1 (0: none)
        lit = "_LIGHTMAP_UV" in a and "lightmap" in p.get("extras", {})
        lmuv.append(accessor(a["_LIGHTMAP_UV"]) if lit else np.zeros((len(P), 2), np.float32))
        lm.append(np.full(len(P), p["extras"]["lightmap"] + 1 if lit else 0, np.int32))
        # 1 where the game draws no primary light (Black Ops: the lightmap's primary page is not theirs)
        npl.append(np.full(len(P), 1 if lit and p["extras"].get("primary_light") is False else 0, np.int32))
        I = accessor(p["indices"]).astype(np.int32) + base
        idx.append(I)
        m = p.get("material", -1)
        tmat.append(np.full(len(I) // 3, m, np.int32))
        lift.append(np.full(len(P), lift_of(m, world), np.float32))
        base += len(P)
    g = {"pos": np.concatenate(pos).astype(np.float32) * np.float32(SCALE),
         "nrm": np.concatenate(nrm).astype(np.float32), "uv": np.concatenate(uv), "xuv": np.concatenate(xuv),
         "col": np.concatenate(col), "wts": np.concatenate(wts), "wts1": np.concatenate(wts1),
         "lgt": np.concatenate(lgt).astype(np.float32),
         "lmuv": np.concatenate(lmuv), "lm": np.concatenate(lm), "npl": np.concatenate(npl)}
    lift = np.concatenate(lift)
    if lift.any():
        g["pos"] = g["pos"] + g["nrm"] * lift[:, None]
    tris = np.concatenate(idx).reshape(-1, 3)
    # a triangle using one vertex twice is not a face to Blender (it would break its normals)
    keep = (tris[:, 0] != tris[:, 1]) & (tris[:, 1] != tris[:, 2]) & (tris[:, 0] != tris[:, 2])
    g["tris"], g["tmat"] = tris[keep], np.concatenate(tmat)[keep]
    return g


def subset(g, mask):
    """the triangles of g that mask keeps, with only the vertices they use"""
    tris = g["tris"][mask]
    used, inv = np.unique(tris.ravel(), return_inverse=True)
    out = {k: g[k][used] for k in ARRAYS}
    out["tris"], out["tmat"] = inv.reshape(-1, 3).astype(np.int32), g["tmat"][mask]
    return out


def concat(parts):
    if len(parts) == 1:
        return parts[0]
    out = {k: np.concatenate([p[k] for p in parts]) for k in ARRAYS + ("tmat",)}
    base = np.cumsum([0] + [len(p["pos"]) for p in parts[:-1]])
    out["tris"] = np.concatenate([p["tris"] + int(b) for p, b in zip(parts, base)])
    return out


def make_mesh(name, g, origin=None):
    """a Blender mesh of g, its vertices relative to origin (Blender units) when given"""
    pos = g["pos"] if origin is None else g["pos"] - np.asarray(origin, np.float32)
    mats, slot = np.unique(g["tmat"], return_inverse=True)
    idx = g["tris"].ravel()
    me = bpy.data.meshes.new(name)
    me.vertices.add(len(pos))
    me.vertices.foreach_set("co", pos.astype(np.float32).ravel())
    me.loops.add(len(idx))
    me.loops.foreach_set("vertex_index", idx)
    me.polygons.add(len(idx) // 3)
    me.polygons.foreach_set("loop_start", np.arange(0, len(idx), 3, dtype=np.int32))
    me.polygons.foreach_set("material_index", slot.ravel().astype(np.int32))
    uvs = g["uv"][idx]
    uvs[:, 1] = 1.0 - uvs[:, 1]
    me.uv_layers.new(name="UVMap").uv.foreach_set("vector", uvs.astype(np.float32).ravel())
    for k in range(1, UV_SETS):   # a blended surface's other layers' UV sets
        if g["xuv"][:, k - 1].any():
            xs = g["xuv"][:, k - 1][idx]
            xs[:, 1] = 1.0 - xs[:, 1]
            me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", xs.astype(np.float32).ravel())
    if (g["lm"] > 0).any():
        lmuvs = g["lmuv"][idx]
        lmuvs[:, 1] = 1.0 - lmuvs[:, 1]
        me.uv_layers.new(name="Lightmap").uv.foreach_set("vector", lmuvs.astype(np.float32).ravel())
        me.attributes.new("graywolf_lightmap", "INT", "POINT").data.foreach_set("value", g["lm"].astype(np.int32))
        if g["npl"].any():
            me.attributes.new("graywolf_no_primary", "INT", "POINT").data.foreach_set("value", g["npl"].astype(np.int32))
    me.uv_layers.active_index = 0
    c = g["col"]
    if (c != 255).any() or any(wants_vertex_alpha(SIDECAR.get(DOC["materials"][int(m)].get("name", ""))) for m in mats if m >= 0):
        me.color_attributes.new("Col", "BYTE_COLOR", "POINT").data.foreach_set(
            "color_srgb", (c.astype(np.float32) / 255.0).ravel())
    w = g["wts"]
    # all white too where a material weighs a layer by them: Blender reads a missing attribute as 0, not 1
    used = {str(Ly["weight"]) for m in mats if m >= 0
            for Ly in (SIDECAR.get(DOC["materials"][int(m)].get("name", "")) or {}).get("layers") or [] if "weight" in Ly}
    if (w != 255).any() or any(not k.endswith("1") for k in used):
        # the bytes as they are (float: a Color Attribute node reads them unconverted, the layers'
        # weights in the materials)
        me.color_attributes.new("LayerWeights", "FLOAT_COLOR", "POINT").data.foreach_set(
            "color", (w.astype(np.float32) / 255.0).ravel())
    w = g["wts1"]
    if any(k.endswith("1") for k in used):
        me.color_attributes.new("LayerWeights1", "FLOAT_COLOR", "POINT").data.foreach_set(
            "color", (w.astype(np.float32) / 255.0).ravel())
    L = g["lgt"]
    if L.any():
        me.color_attributes.new("BakedLight", "FLOAT_COLOR", "POINT").data.foreach_set(
            "color", np.concatenate([L, np.ones((len(L), 1), np.float32)], axis=1).ravel())
    for m in mats:
        me.materials.append(material(int(m)))
    me.validate(clean_customdata=False)   # duplicate faces and the like
    me.update()
    if hasattr(me, "use_auto_smooth"):   # before 4.1, custom normals show only with it
        me.use_auto_smooth = True
    me.normals_split_custom_set_from_vertices(g["nrm"])
    return me


def build_mesh(index):
    return make_mesh(DOC["meshes"][index].get("name", "mesh"), gather(index))


def collection(name, parent):
    c = bpy.data.collections.new(name)
    parent.children.link(c)
    return c


scene = bpy.context.scene
top = collection(os.path.splitext(GLB)[0], scene.collection)
world_col = collection("world", top)
props_col = collection("props", top)       # Geometry Nodes placements, one object per map cell
placed_col = collection("placements", top)
lights_col = collection("lights", top)     # hidden in the viewport (its eye shows them)
models_col = collection("models", top)   # one collection per placed model, instanced; excluded
effects_col = None   # "effect lights" under lights: the effects' lamps (EFFECT_LAMPS: object, colour, radius m, state)
EFFECT_LAMPS = []
users = {}
for n in nodes:
    if "mesh" in n:
        users[n["mesh"]] = users.get(n["mesh"], 0) + 1
MESHES, PROTOS = {}, {}


def mesh(index):
    if index not in MESHES:
        t = time.time()
        MESHES[index] = build_mesh(index)
        SPENT["meshes"] += time.time() - t
    return MESHES[index]


def proto(index):
    """The model's collection under 'models'. Its name starts with its number, zero-padded: the
    Collection Info node lists the children by name, and the cells pick a model by that number."""
    if index not in PROTOS:
        me = mesh(index)
        k = len(PROTOS)
        c = collection("%05d %s" % (k, me.name), models_col)
        c["greyhoundx_index"] = k
        c.objects.link(bpy.data.objects.new(me.name, me))
        PROTOS[index] = c
    return PROTOS[index]


def sky_surface(index):
    """a world surface drawn with a sky technique (IW's sky dome is world geometry, wc_sky)"""
)PY"
R"PY(    for p in DOC["meshes"][index]["primitives"]:
        m = p.get("material", -1)
        d = SIDECAR.get(DOC["materials"][m].get("name", ""), {}) if m >= 0 else {}
        if "sky" not in str(d.get("techset", "")).lower():
            return False
    return True


LIGHTS = DOC.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
# the lamps in the game's own unit (extras.light_units): as bright beside the sun lamp, at its usual 3 W/m2, as the
# game's lamps are beside its sun; without a sun, as the game's shaders add them (a white surface lit by 1 shows 1:
# a lamp's E shows as E / pi). None: the intensities are rough ones
LIGHT_UNITS = DOC.get("scenes", [{}])[0].get("extras", {}).get("light_units")
LAMP_SCALE = None
# Black Ops III's deferred pass adds the sun, the lamps and the baked light in one unit and multiplies their sum by
# one exposure, 0.18 / A (EXPOSURE "local"): the sun's is the global probe's, as the sky's, a lamp's that of the
# placed model nearest to it. The game takes A at the camera
ONE_EXPOSURE = bool(LIGHT_UNITS and LOCAL_EXPOSURE and BAKED_LIGHT and BAKED["exposure"].get("default"))
EXPOSED_AT = None   # the placed models' probe exposures, by place: a KDTree and their exposure_scale
if ONE_EXPOSURE:
    LAMP_SCALE = math.pi
    at = [e for e in (n.get("extras", {}).get("baked_light_exposure") for n in nodes) if e and len(e) == 4]
    if at:
        from mathutils.kdtree import KDTree
        EXPOSED_AT = KDTree(len(at)), exposure_scale([e[0] for e in at], [e[1:4] for e in at])
        for k, e in enumerate(at):
            EXPOSED_AT[0].insert(e[1:4], k)
        EXPOSED_AT[0].balance()
    print("GrayWolf: the sun and the lamps under the game's exposure, as the baked light")
elif LIGHT_UNITS:
    LAMP_SCALE = 3.0 / LIGHT_UNITS["sun"] if LIGHT_UNITS.get("sun", 0) > 0 else math.pi
    print("GrayWolf: lamps in the game's own unit, its sun %g: %.4g W/m2 for 1" % (LIGHT_UNITS.get("sun", 0), LAMP_SCALE))
counts = {"objects": 0, "instances": 0, "empties": 0, "lights": 0, "cells": 0, "world": 0}
GN_POINTS = {}   # the props' placements by mesh ("fast" and "objects")
GN_CUBES = {}    # their baked light (map_lighting), 18 floats each (zeros: none)


def open_exposure():
    """0.18 / A at the global probe: the open air's, away from the volumes"""
    e = BAKED["exposure"]
    lo, hi = 0.18 * 2.0 ** (e["evmin"] - 3), 0.18 * 2.0 ** (e["evmax"] - 3)
    return 0.18 / max(lo, min(hi, e["default"] * 2.0 ** e["evcmp"]))


def lamp_exposure(place):
    """what a lamp at PLACE (Blender's space) is exposed by, 1 but under ONE_EXPOSURE"""
    if not ONE_EXPOSURE:
        return 1.0
    return float(EXPOSED_AT[1][EXPOSED_AT[0].find(place / SCALE)[1]]) if EXPOSED_AT else open_exposure()


def cube_of(n):
    c = n.get("extras", {}).get("baked_light_cube")
    if not c or len(c) != 18:
        return UNREAD_CUBE
    e = n.get("extras", {}).get("baked_light_exposure")   # L, then where it was taken (game units)
    if LOCAL_EXPOSURE and e and len(e) == 4:
        s = float(exposure_scale([e[0]], [e[1:4]])[0])
        c = [x * s for x in c]
    return c


def set_cube(ob, n):
    """a placed model's baked light (an ambient cube: +X, -X, +Y, -Y, +Z, -Z) as its properties"""
    c = cube_of(n)
    if c:
        for k, f in enumerate(BAKED_FACES):
            ob[f] = c[k * 3:k * 3 + 3]


# Black Ops II's distance fade (a light's extras "falloff" and "d_attenuation", game units), as the
# game's PC light shaders apply it, in Cycles' light nodes: smoothstep(sat(t a_in + b_in) *
# sat(t a_out + b_out)) * sat(d_attenuation / d^2), t a spot's depth along its axis (an omni light's
# distance d), the fade in from falloff[0] to falloff[2], out from falloff[3] to falloff[1] (Black Ops'
# renderer's packing). The lamp's own 1/d^2 is undone (Light Falloff, Constant): within its reach
# the light gives what the plain lamp gives at 1 m; with the game's own unit (LAMP_SCALE, Black Ops III) it is the
# plain lamp's light held at its value at sqrt(d_attenuation), nearer than that. EEVEE ignores a light's nodes: there the
# lamp's power is its held_light (a choice), undone in the nodes.
# GAME_FALLOFF = False keeps the plain lamps.
GAME_FALLOFF = globals().get("GAME_FALLOFF", True)
FALLOFF_GROUP = None


def falloff_group():
    """the node group computing the game's fade from the light path (shared by the lights)"""
    global FALLOFF_GROUP
    if FALLOFF_GROUP:
        return FALLOFF_GROUP
    g = bpy.data.node_groups.new("GrayWolf Light Falloff", "ShaderNodeTree")
    for s in ("a_in", "b_in", "a_out", "b_out", "d_attenuation", "spot"):
        g.interface.new_socket(s, in_out="INPUT", socket_type="NodeSocketFloat")
    g.interface.new_socket("Strength", in_out="OUTPUT", socket_type="NodeSocketFloat")
    N, Lk = g.nodes, g.links
    gi, go = N.new("NodeGroupInput"), N.new("NodeGroupOutput")

    def op(kind, a, b=None, c=None, clamp=False):
        m = N.new("ShaderNodeMath")
        m.operation, m.use_clamp = kind, clamp
        for k, v in enumerate((a, b, c)):
            if v is None:
                continue
            if isinstance(v, (int, float)):
                m.inputs[k].default_value = v
            else:
                Lk.new(v, m.inputs[k])
        return m.outputs[0]

    d = op("MULTIPLY", N.new("ShaderNodeLightPath").outputs["Ray Length"], 1.0 / 0.0254)   # inches
    # a spot's axis is its local -Z; Normal (object space) is the direction from the light
    sep = N.new("ShaderNodeSeparateXYZ")
    Lk.new(N.new("ShaderNodeTexCoord").outputs["Normal"], sep.inputs[0])
    along = op("MAXIMUM", op("MULTIPLY", sep.outputs["Z"], -1.0), 0.0)
    cosine = op("ADD", op("MULTIPLY", gi.outputs["spot"], op("SUBTRACT", along, 1.0)), 1.0)
    t = op("MULTIPLY", d, cosine)
    fade_in = op("MULTIPLY_ADD", t, gi.outputs["a_in"], gi.outputs["b_in"], clamp=True)
    fade_out = op("MULTIPLY_ADD", t, gi.outputs["a_out"], gi.outputs["b_out"], clamp=True)
    p = op("MULTIPLY", fade_in, fade_out)
    smooth = op("MULTIPLY", op("MULTIPLY", p, p), op("MULTIPLY_ADD", p, -2.0, 3.0))
    inv = op("DIVIDE", gi.outputs["d_attenuation"], op("MAXIMUM", op("MULTIPLY", d, d), 1e-6), clamp=True)
    Lk.new(op("MULTIPLY", smooth, inv), go.inputs["Strength"])
    FALLOFF_GROUP = g
    return g


def lamp_highlight(ld):
    """The highlight of a lamp as the game caps it. The Infinity Ward games of a Phong gloss (CoD4 to MW3,
    CoD Online, Ghosts: the sidecar's gloss_bias 30) light a highlight min(exp((R.L - 0.99925) p), 1) with
    p = 2^(9.3775 g) + 7: never above the reflectance times the light, whatever the gloss g. The GGX lobe
    of the same width peaks (2^(2 + 9.3775 g) + 30) / 8 times higher, 4 at g 0 and 336 at g 1: a faint
    reflection turned into white sparkles on every bump. A lamp has one factor for every material: the
    glossiest's, so that no highlight passes the game's cap (a matte one is fainter than the game's).
    What reflects the world is left as it is."""
    tops = [2.0 ** d["gloss_range"][1] + 30.0 for d in SIDECAR.values() if d.get("gloss_bias") == 30.0 and d.get("gloss_range")]
    if tops:
        ld.specular_factor = 8.0 / max(tops)


def held_light(extras, reach):
    """What EEVEE, whose lamps always fall by 1 / d^2, is to draw of a lamp whose game light is held nearer than
    D = sqrt(d_attenuation): the share of its power that sheds, within its reach R (inches), the same light in all
    as the game's min(1 / d^2, 1 / D^2): 1 - 2 D / 3 R, or R^2 / 3 D^2 when it is held over its whole reach."""
    d = math.sqrt(max(float(extras.get("d_attenuation") or 0.0), 0.0))
    if not LAMP_SCALE or not GAME_FALLOFF or not extras.get("falloff") or d <= 0 or reach <= 0:
        return 1.0
    return 1.0 - 2.0 * d / (3.0 * reach) if d < reach else reach * reach / (3.0 * d * d)


def game_falloff(ld, spot, extras, held=1.0):
    """a light's game fade (falloff_group) in its nodes, when its extras give it; False: none"""
    f, w = extras.get("falloff"), extras.get("d_attenuation")
    if not GAME_FALLOFF or not f or len(f) != 4 or w is None:
        return False
    f0, f1, f2, f3 = (float(x) for x in f)
    a_in, b_in = (1.0, -f0) if f0 == f2 else (1.0 / (f2 - f0), -f0 / (f2 - f0))
    a_out, b_out = (-1.0, f1) if f3 == f1 else (1.0 / (f3 - f1), -f1 / (f3 - f1))
    if hasattr(ld, "use_nodes"):
        ld.use_nodes = True
    nt = ld.node_tree
    em = next((n for n in nt.nodes if n.bl_idname == "ShaderNodeEmission"), None)
    if em is None:
        return False
    grp = nt.nodes.new("ShaderNodeGroup")
    grp.node_tree = falloff_group()
    for k, v in (("a_in", a_in), ("b_in", b_in), ("a_out", a_out), ("b_out", b_out), ("d_attenuation", float(w)), ("spot", 1.0 if spot else 0.0)):
        grp.inputs[k].default_value = v
    lf = nt.nodes.new("ShaderNodeLightFalloff")
    out = grp.outputs["Strength"]
    if LAMP_SCALE and w > 0:
        scale = nt.nodes.new("ShaderNodeMath")
        scale.operation = "MULTIPLY"
        scale.inputs[1].default_value = 1.0 / (held * float(w) * 0.0254 ** 2)   # min(1 / d^2, 1 / D^2), in metres
        nt.links.new(out, scale.inputs[0])
        out = scale.outputs[0]
    nt.links.new(out, lf.inputs["Strength"])
    nt.links.new(lf.outputs["Constant"], em.inputs["Strength"])
    return True


OBJ_NAMES = {}   # their node names ("objects")
WORLD = []   # the world surfaces (models placed once, at the origin), split by map cell below
GROUP_COLS, HIDDEN_COLS = [], []   # a collection per group node (a scriptable, its states); those drawn hidden


def add_group(i, parent_m, parent_col, path):
    """A group node (extras.kind "scriptable" or "state": a scriptable's states, one shown, the others
    with extras.hidden): a collection under 'scriptables' (its path in the name: Blender's collection
    names are global), its models one object each (linked duplicates), a hidden state's collection
    hidden (its eye shows it)."""
    global scriptables_col
    n = nodes[i]
    gm = parent_m @ local_matrix(n)
    if parent_col is None and n.get("extras", {}).get("kind") == "hidden":
        parent_col = top   # what the game's scripts hide as the level starts (Call of Duty 1 and 2's wrecks)
    if parent_col is None:
        if scriptables_col is None:
            scriptables_col = collection("scriptables", top)
        parent_col = scriptables_col
    name = path + "/" + n.get("name", "group") if path else n.get("name", "group")
    col = collection(name, parent_col)
    GROUP_COLS.append(col)
    extras = n.get("extras", {})
    if extras.get("hidden"):
        HIDDEN_COLS.append(col)
        col.hide_render = True
    if extras.get("kind"):
        col["graywolf_kind"] = extras["kind"]
    for c in n.get("children", []):
        cn = nodes[c]
        if "children" in cn and "mesh" not in cn:
            add_group(c, gm, col, name)
        elif "mesh" in cn:
            ob = bpy.data.objects.new(mesh(cn["mesh"]).name, mesh(cn["mesh"]))
            ob["placement"] = cn.get("name", "node")
            ob.matrix_world = placement(cn, gm)
            set_cube(ob, cn)
            col.objects.link(ob)
            counts["objects"] += 1
        else:
            ob = bpy.data.objects.new(cn.get("name", "node"), None)
            ob.empty_display_size = 0.25
            ob.matrix_world = placement(cn, gm)
            col.objects.link(ob)
            counts["empties"] += 1


scriptables_col = None   # made with the first group
content = root["children"] if root else range(len(nodes))
for i in content:
    n = nodes[i]
    name = n.get("name", "node")
    if "children" in n and "mesh" not in n:
        add_group(i, Matrix.Identity(4), None, "")
        continue
    m = placement(n)
    if "mesh" in n and INSTANCES in ("geometry_nodes", "objects") and users[n["mesh"]] > 1:
        GN_POINTS.setdefault(n["mesh"], []).append(m)
        GN_CUBES.setdefault(n["mesh"], []).append(cube_of(n) or [0.0] * 18)
        if INSTANCES == "objects":
)PY"
R"PY(            OBJ_NAMES.setdefault(n["mesh"], []).append(name)
        continue
    if "mesh" in n and INSTANCES == "collection" and users[n["mesh"]] > 1:
        ob = bpy.data.objects.new(name, None)
        ob.instance_type = "COLLECTION"
        ob.instance_collection = proto(n["mesh"])
        ob.empty_display_size = 0.25
        set_cube(ob, n)
        placed_col.objects.link(ob)
        counts["instances"] += 1
    elif "mesh" in n:
        world = users[n["mesh"]] == 1 and m == Matrix.Identity(4)
        if world and not name.startswith("sky_") and not sky_surface(n["mesh"]):
            WORLD.append(n["mesh"])
            continue
        # a model placed once is named after it (the placement's name, smodel_<n>, as a property)
        ob = bpy.data.objects.new(name if world else mesh(n["mesh"]).name, mesh(n["mesh"]))
        if not world:
            ob["placement"] = name
            set_cube(ob, n)
        elif sky_surface(n["mesh"]):
            ob.hide_select = True   # a sky dome over the map: any box selection would take it
            ob.visible_shadow = False   # nor does it stand between the sun lamp and the map (as make_sky's)
        (world_col if world else placed_col).objects.link(ob)
        counts["objects"] += 1
    elif "KHR_lights_punctual" in n.get("extensions", {}):
        L = LIGHTS[n["extensions"]["KHR_lights_punctual"]["light"]]
        kind = {"directional": "SUN", "point": "POINT", "spot": "SPOT"}[L["type"]]
        # the map's sun is the sun lamp (sun_and_atmosphere, SUN_STRENGTH): not a second one here
        # (either way along SUN: the games do not all point their light the same way)
        if kind == "SUN" and SUN and abs((m.to_3x3() @ Vector((0, 0, 1))).normalized().dot(Vector(SUN).normalized())) > 0.99:
            continue
        ld = bpy.data.lights.new(L.get("name", name), kind)
        ld.color = L.get("color", (1, 1, 1))
        # the glTF importer's photometric conversion, or the game's own unit (LAMP_SCALE)
        power = L.get("intensity", 1.0) * (LAMP_SCALE or 1 / 683.0) * lamp_exposure(m.translation)
        ld.energy = power if kind == "SUN" else power * 4 * math.pi
        if kind == "SPOT":
            # the game's cones: its full-intensity inner cone as the blend (as Blender's glTF
            # importer does; inner 0, the game keeping none, fades over the whole cone)
            outer = L.get("spot", {}).get("outerConeAngle", math.pi / 4)
            inner = L.get("spot", {}).get("innerConeAngle", 0.0)
            ld.spot_size = 2 * outer
            ld.spot_blend = min(1.0, max(0.0, 1.0 - inner / outer)) if outer > 0 else 1.0
        if kind != "SUN" and L.get("range"):
            ld.use_custom_distance = True
            ld.cutoff_distance = L["range"]   # metres, as the glTF spec gives it
        held = held_light(L.get("extras", {}), L.get("range", 0.0) / 0.0254) if kind != "SUN" else 1.0
        ld.energy *= held
        if kind != "SUN" and game_falloff(ld, kind == "SPOT", L.get("extras", {}), held):
            counts["falloff"] = counts.get("falloff", 0) + 1
        if L.get("extras", {}).get("shadows") is False:
            ld.use_shadow = False   # the game casts no shadow from it
        ld.shadow_soft_size = 0
        lamp_highlight(ld)
        ob = bpy.data.objects.new(name, ld)
        eff = L.get("extras", {}).get("effect")
        if eff:   # an effect's light: colour (linear, as the game adds it), radius (inches), 1 placed / 2 scripted
            effects_col = effects_col or collection("effect lights", lights_col)
            effects_col.objects.link(ob)
            EFFECT_LAMPS.append((ob, tuple(eff[:3]), L.get("range") or 0.0, int(eff[4]) if len(eff) > 4 else 1))
        else:
            lights_col.objects.link(ob)
        counts["lights"] += 1
    else:
        ob = bpy.data.objects.new(name, None)
        ob.empty_display_size = 0.25
        placed_col.objects.link(ob)
        counts["empties"] += 1
    ob.matrix_world = m


def rotation_scale(m):
    """A placement as an Euler rotation and a scale (a mirror: the scale's x negated); its shear,
    which the game does not place, is lost."""
    r = m.to_3x3()
    s = Vector([c.length for c in r.col])
    if r.determinant() < 0:
        s.x = -s.x
    for k in range(3):
        if s[k] != 0:
            r.col[k] = r.col[k] / s[k]
    return r.to_euler(), s


def gn_group(models):
    """Instances every point of a cell: the model its 'model' attribute numbers (a child of the
    models collection), placed by its 'placement' matrix (Blender 4.2+) or 'rotation' and 'scale'."""
    g = bpy.data.node_groups.new("Greyhoundx placements", "GeometryNodeTree")
    g.interface.new_socket("Geometry", in_out="INPUT", socket_type="NodeSocketGeometry")
    g.interface.new_socket("Geometry", in_out="OUTPUT", socket_type="NodeSocketGeometry")
    N, L = g.nodes, g.links
    gi, go = N.new("NodeGroupInput"), N.new("NodeGroupOutput")
    info = N.new("GeometryNodeCollectionInfo")
    info.transform_space = "ORIGINAL"
    info.inputs["Collection"].default_value = models
    info.inputs["Separate Children"].default_value = True
    info.inputs["Reset Children"].default_value = True
    inst = N.new("GeometryNodeInstanceOnPoints")
    inst.inputs["Pick Instance"].default_value = True

    def attr(name, kind):
        a = N.new("GeometryNodeInputNamedAttribute")
        a.data_type = kind
        a.inputs["Name"].default_value = name
        return a.outputs["Attribute"]

    L.new(gi.outputs["Geometry"], inst.inputs["Points"])
    L.new(info.outputs[0], inst.inputs["Instance"])
    L.new(attr("model", "INT"), inst.inputs["Instance Index"])
    if MATRIX_ATTR:
        st = N.new("GeometryNodeSetInstanceTransform")
        L.new(inst.outputs[0], st.inputs["Instances"])
        L.new(attr("placement", "FLOAT4X4"), st.inputs["Transform"])
        L.new(st.outputs[0], go.inputs["Geometry"])
    else:
        rot = attr("rotation", "FLOAT_VECTOR")
        try:   # 4.0's rotation socket takes a rotation; the vector is an Euler
            e2r = N.new("FunctionNodeEulerToRotation")
            L.new(rot, e2r.inputs[0])
            rot = e2r.outputs[0]
        except RuntimeError:
            pass
        L.new(rot, inst.inputs["Rotation"])
        L.new(attr("scale", "FLOAT_VECTOR"), inst.inputs["Scale"])
        L.new(inst.outputs[0], go.inputs["Geometry"])
    return g


def grid_size(xy):
    """The map cell's side (m): about a sixteenth of the extent of xy (the props' positions, else
    the world's triangles), at least 16 m. The props and the world are cut by the same grid, so a
    box selection picks only the cells under it (one object per model or per material spread over
    the whole map: any box touching it took it all, and selecting it outlined every copy)."""
    xy = np.asarray(xy, np.float64)
    if len(xy) == 0:
        return 16.0
    lo, hi = np.percentile(xy, 2, axis=0), np.percentile(xy, 98, axis=0)
    return max(16.0, float(max(hi - lo)) / 16.0)


def cells(points, size):
    """The placements by map cell (x, y)"""
    xy = np.array([tuple(m.translation)[:2] for _, m in points], np.float64)
    keys = np.floor(xy / size).astype(np.int64)
    out = {}
    for (k, m), key in zip(points, map(tuple, keys)):
        out.setdefault(key, []).append((k, m))
    return out


_t = time.time()
WORLD_ARRAYS = [gather(i, True) for i in WORLD]
SPENT["meshes"] += time.time() - _t

WATER_TEXEL = 8.0        # game inches a texel of a water's depth image, coarser past WATER_TEXELS texels
WATER_TEXELS = 400000
WATER_TRIS = 3000000     # the most triangles of the beds


def bake_water_depth():
    """WATER_DEPTH: for each world water material fading by its depth (the sidecar's
    water.depth_fade), an image of the water's thickness along its normal, 1 at RANGE (opaque):
    rays from the water's surface down to the world and the props under it. The image is seen along
    the axis the material's triangles face most (a fall's is a wall), the topmost water where two lie
    over one another."""
    t0 = time.time()
    by_name, solid = {}, []
    for g in WORLD_ARRAYS:
        for m in np.unique(g["tmat"]):
            name = DOC["materials"][int(m)].get("name", "") if m >= 0 else ""
            d = SIDECAR.get(name) or {}
            tris = g["tris"][g["tmat"] == m]
            w = d.get("water")
            if w:
                if w.get("depth_fade"):
                    by_name.setdefault(name, (w, []))[1].append(g["pos"][tris])
            elif not (d.get("multiply") or d.get("additive") or normal_only(d) or "_sky" in str(d.get("techset", "")).lower()):
                solid.append((g["pos"], tris))
    if not by_name:
        return
    waters = {}
    for name, (w, parts) in by_name.items():
        P = np.concatenate(parts)
        reach = (6.0 if w.get("depth_curve") else 1.0) / w["depth_fade"] * SCALE
        waters[name] = (w, P, reach)
    boxes = [(P.reshape(-1, 3).min(0) - r, P.reshape(-1, 3).max(0) + r) for _, P, r in waters.values()]

    def near(T):
        """the triangles (n, 3, 3) whose box meets a water's, its reach around"""
        lo, hi = T.min(1), T.max(1)
        keep = np.zeros(len(T), bool)
        for a, b in boxes:
            keep |= ((hi >= a) & (lo <= b)).all(1)
        return T[keep]

    beds, count, left = [], 0, 0

    def add_bed(T):
        nonlocal count, left
        T = near(T)
        if count + len(T) > WATER_TRIS:
            left += len(T)
        elif len(T):
            beds.append(T)
            count += len(T)

    for pos, tris in solid:
        add_bed(pos[tris])
    # the props: placed meshes whose box meets a water's
    world, shapes = set(WORLD), {}
    for i in content:
        n = nodes[i]
        if "mesh" not in n or n["mesh"] in world or n.get("name", "").startswith("sky_"):
            continue
        mi = n["mesh"]
        acc = [DOC["accessors"][p["attributes"]["POSITION"]] for p in DOC["meshes"][mi]["primitives"]]
        if any("min" not in a for a in acc):
            continue
        lo = np.min([a["min"] for a in acc], axis=0) * SCALE
        hi = np.max([a["max"] for a in acc], axis=0) * SCALE
        M = np.array(placement(n), np.float64)
        corners = np.array([[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
        corners = corners @ M[:3, :3].T + M[:3, 3]
        if not any((corners.max(0) >= a).all() and (corners.min(0) <= b).all() for a, b in boxes):
            continue
        if mi not in shapes:
            g = gather(mi)
            solid_mat = [not (SIDECAR.get(DOC["materials"][int(m)].get("name", "")) or {}).get("water") if m >= 0 else True
                         for m in np.unique(g["tmat"])]
            keep = np.isin(g["tmat"], np.unique(g["tmat"])[np.array(solid_mat, bool)])
            shapes[mi] = g["pos"][g["tris"][keep]].astype(np.float64)
        add_bed((shapes[mi] @ M[:3, :3].T + M[:3, 3]).astype(np.float32))
    if not beds:
        return
    from mathutils.bvhtree import BVHTree

    def tree(T):
        return BVHTree.FromPolygons(T.reshape(-1, 3).tolist(), np.arange(len(T) * 3).reshape(-1, 3).tolist(), all_triangles=True)

    beds = np.concatenate(beds)
    bed = tree(beds)
    bed_lo, bed_hi = beds.min(1), beds.max(1)
    for name, (w, P, reach) in waters.items():
        face = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
        axis = int(np.abs(face).sum(0).argmax())
        side = 1.0 if axis == 2 or face[:, axis].sum() >= 0 else -1.0
        u, v = [a for a in range(3) if a != axis]
        lo, hi = P.reshape(-1, 3).min(0), P.reshape(-1, 3).max(0)
        # a sea runs to the horizon: its image covers where a bed comes near its surface (where that
        # is wide too, where most of these triangles are); past it, the water is deep
        cut = np.zeros((2, 2), bool)
        shore = ((bed_lo <= hi + (np.arange(3) == axis) * reach) & (bed_hi >= lo - (np.arange(3) == axis) * reach)).all(1)
)PY"
R"PY(        if (hi[u] - lo[u]) * (hi[v] - lo[v]) > WATER_TEXELS * (WATER_TEXEL * SCALE) ** 2 and shore.any():
            a, b = bed_lo[shore], bed_hi[shore]
            for q in (0, 2, 5):   # percent of the triangles left out at each end
                low, high = np.percentile(a, q, axis=0), np.percentile(b, 100 - q, axis=0)
                if (high[u] - low[u]) * (high[v] - low[v]) <= WATER_TEXELS * (2 * WATER_TEXEL * SCALE) ** 2:
                    break
            for i, k in enumerate((u, v)):
                cut[i] = low[k] > lo[k], high[k] < hi[k]
                lo[k], hi[k] = max(lo[k], low[k]), min(hi[k], high[k])
        su, sv = max(hi[u] - lo[u], SCALE), max(hi[v] - lo[v], SCALE)
        step = max(WATER_TEXEL * SCALE, (su * sv / WATER_TEXELS) ** 0.5)
        W, H = (int(min(max(math.ceil(s / step), 4), 4096)) for s in (su, sv))
        water = tree(P)
        D = np.full((H, W), -1.0, np.float32)
        start, down = [0.0, 0.0, 0.0], [0.0, 0.0, 0.0]
        start[axis] = float(hi[axis] if side > 0 else lo[axis]) + side * 0.01
        down[axis] = -side
        down = Vector(down)
        for y in range(H):
            start[v] = float(lo[v] + (y + 0.5) * sv / H)
            for x in range(W):
                start[u] = float(lo[u] + (x + 0.5) * su / W)
                at, n, _, _ = water.ray_cast(start, down)
                if at is None:
                    continue
                if n.dot(down) > 0:
                    n = -n
                hit = bed.ray_cast(at - n * 0.001, -n, reach)
                if hit[0] is None:   # the shore, above the water or flush with it (seen from under it): its neighbours', not deep
                    over = bed.ray_cast(at - n * 0.001, n, reach)
                    if over[0] is not None and over[1].dot(n) > 0:
                        continue
                D[y, x] = 1.0 if hit[0] is None else min(1.0, (hit[3] + 0.001) / reach)
        for _ in range(3):   # the texels past the water's edge take their neighbours'
            E = np.pad(D, 1, constant_values=-1.0)
            N = np.stack([E[:-2, 1:-1], E[2:, 1:-1], E[1:-1, :-2], E[1:-1, 2:]])
            ok = N >= 0
            mean = np.where(ok, N, 0).sum(0) / np.maximum(ok.sum(0), 1)
            D = np.where((D < 0) & ok.any(0), mean, D).astype(np.float32)
        shown = D[D >= 0]
        D = np.where(D < 0, 1.0, D)
        for edge, at in zip(cut.ravel(), ((slice(None), 0), (slice(None), -1), (0, slice(None)), (-1, slice(None)))):
            if edge:   # the image's edge goes on past it
                D[at] = 1.0
        # (a ramp tells the first inches apart: 8 bits would not)
        img = bpy.data.images.new("water depth %s" % name, W, H, alpha=False, is_data=True, float_buffer=bool(w.get("ramp")))
        px = np.ones((H * W, 4), np.float32)
        px[:, :3] = D.reshape(-1, 1)
        img.pixels.foreach_set(px.ravel())
        img.update()
        img.pack()
        WATER_DEPTH[name] = {"image": img, "axes": (u, v), "low": (float(lo[u]), float(lo[v])), "size": (float(su), float(sv)), "range": float(reach)}
        print("GrayWolf: water %s: depth %dx%d texels of %.1f inches, opaque at %.0f inches, %.0f%% of it deeper" % (
            name, W, H, step / SCALE, reach / SCALE, 100.0 * float((shown >= 1.0).mean()) if len(shown) else 0.0))
    print("GrayWolf: water depth: %d materials over %d triangles in %.1f s%s" % (
        len(waters), count, time.time() - t0, ", %d left out" % left if left else ""))


bake_water_depth()
if GN_POINTS:
    CELL = grid_size([tuple(m.translation)[:2] for ms in GN_POINTS.values() for m in ms])
else:
    CELL = grid_size(np.concatenate([g["pos"][g["tris"][::7, 0], :2] for g in WORLD_ARRAYS])
                     if WORLD_ARRAYS else [])
OBJECTS_WARN = 5000   # "objects" past this many placements: a warning (the viewport slows down)
if GN_POINTS and INSTANCES == "objects":
    _n = sum(len(v) for v in GN_POINTS.values())
    if _n > OBJECTS_WARN:
        print("GrayWolf: WARNING: PROPS = \"objects\" makes %d objects (one per placed prop): Blender's viewport "
              "and selection get slow past a few thousand. PROPS = \"fast\" keeps them in map cells." % _n)
    _by_cell = {}
    for mi in sorted(GN_POINTS):
        xy = np.floor(np.array([tuple(m.translation)[:2] for m in GN_POINTS[mi]], np.float64) / CELL).astype(np.int64)
        for m, nm, cb, key in zip(GN_POINTS[mi], OBJ_NAMES[mi], GN_CUBES[mi], map(tuple, xy)):
            _by_cell.setdefault(key, []).append((mi, nm, m, cb))
    for (cx, cy), cp in sorted(_by_cell.items()):
        cc = collection("props_%d_%d" % (cx, cy), props_col)   # a collection per map cell
        for mi, nm, m, cb in cp:
            me = mesh(mi)
            ob = bpy.data.objects.new(me.name, me)   # linked duplicates: one mesh per model
            ob["placement"] = nm
            if any(cb):
                set_cube(ob, {"extras": {"baked_light_cube": cb}})
            ob.matrix_world = m
            cc.objects.link(ob)
        counts["instances"] += len(cp)
        counts["cells"] += 1
    GN_POINTS = {}   # done: no Geometry Nodes cells
elif GN_POINTS:
    pts_all, cubes_all = [], []
    for mi in sorted(GN_POINTS):
        k = proto(mi)["greyhoundx_index"]
        pts_all += [(k, m) for m in GN_POINTS[mi]]
        cubes_all += GN_CUBES[mi]
    CUBE_AT = {}   # a placement's cube by its point (its model and matrix), for the cells
    for (k, m), cb in zip(pts_all, cubes_all):
        CUBE_AT[(k, tuple(map(tuple, m)))] = cb
    group = gn_group(models_col)
    cell_size = CELL
    by_cell = cells(pts_all, cell_size)
    for (cx, cy), cp in sorted(by_cell.items()):
        centre = Vector(((cx + 0.5) * cell_size, (cy + 0.5) * cell_size, 0.0))
        local = [Matrix.Translation(-centre) @ m for _, m in cp]
        me = bpy.data.meshes.new("props_%d_%d" % (cx, cy))
        me.vertices.add(len(cp))
        me.vertices.foreach_set("co", np.array([tuple(x.translation) for x in local], np.float32).ravel())
        me.attributes.new("model", "INT", "POINT").data.foreach_set("value", np.array([k for k, _ in cp], np.int32))
        if BAKED:   # each placement's ambient cube: the instances carry it to the shader (Attribute, Instancer)
            cb = np.array([CUBE_AT.get((k, tuple(map(tuple, m))), [0.0] * 18) for k, m in cp], np.float32)
            for f, name in enumerate(BAKED_FACES):
                me.attributes.new(name, "FLOAT_VECTOR", "POINT").data.foreach_set("vector", cb[:, f * 3:f * 3 + 3].ravel())
        if MATRIX_ATTR:
            me.attributes.new("placement", "FLOAT4X4", "POINT").data.foreach_set(
                "value", np.array([[x[r][c] for c in range(4) for r in range(4)] for x in local], np.float32).ravel())
        else:
            rs = [rotation_scale(x) for x in local]
            me.attributes.new("rotation", "FLOAT_VECTOR", "POINT").data.foreach_set(
                "vector", np.array([tuple(r) for r, _ in rs], np.float32).ravel())
            me.attributes.new("scale", "FLOAT_VECTOR", "POINT").data.foreach_set(
                "vector", np.array([tuple(s) for _, s in rs], np.float32).ravel())
        ob = bpy.data.objects.new(me.name, me)
        ob.location = centre
        md = ob.modifiers.new("placements", "NODES")
        md.node_group = group
        props_col.objects.link(ob)
        counts["instances"] += len(cp)
        counts["cells"] += 1


WORLD_CELL_TRIS = 5000   # a world cell bigger than the map cell holds at most this many triangles


def world_cells(arrays, size):
    """The world surfaces (one glTF mesh per material, each spanning the map) cut by map cell: each
    triangle goes to the cell of its centre, a cell is one object world_<x>_<y> (its origin the
    cell's centre) holding every material there; the materials stay shared. Sparse areas (distant
    scenery, a skybox's buildings) are cut coarser, as a quadtree: a square of 2^n cells stays one
    object world_<x>_<y>_x<2^n> while it holds at most WORLD_CELL_TRIS triangles (thousands of
    near-empty cells otherwise)."""
    arrays = [g for g in arrays if len(g["tris"])]
    if not arrays:
        return
    keys = [np.floor(g["pos"][g["tris"]].mean(axis=1)[:, :2] / size).astype(np.int64) for g in arrays]
    fine, inv, cnt = np.unique(np.concatenate(keys), axis=0, return_inverse=True, return_counts=True)
    inv = inv.ravel()
    top = int(max(fine.max(axis=0) - fine.min(axis=0))).bit_length()
    node = np.empty(len(fine), np.int64)
    nodes = []   # (level, x, y) in cells of that level
    stack = [(top, np.arange(len(fine)))]
    while stack:
        level, idx = stack.pop()
        k = np.floor_divide(fine[idx], 1 << level)
        uk, which = np.unique(k, axis=0, return_inverse=True)
        which = which.ravel()
        for j in range(len(uk)):
            members = idx[which == j]
            if level == 0 or cnt[members].sum() <= WORLD_CELL_TRIS:
                node[members] = len(nodes)
                nodes.append((level, int(uk[j][0]), int(uk[j][1])))
            else:
                stack.append((level - 1, members))
    by_cell = {}
    base = 0
    for g, kk in zip(arrays, keys):
        which = node[inv[base:base + len(kk)]]
        base += len(kk)
        for j in np.unique(which):
            by_cell.setdefault(int(j), []).append(subset(g, which == j))
    for j, parts in sorted(by_cell.items(), key=lambda e: nodes[e[0]]):
        level, cx, cy = nodes[j]
        side = size * (1 << level)
        t = time.time()
        origin = ((cx + 0.5) * side, (cy + 0.5) * side, 0.0)
        name = ("world_%d_%d" % (cx, cy) if level == 0 else
                "world_%d_%d_x%d" % (cx << level, cy << level, 1 << level))
        me = make_mesh(name, concat(parts), origin)
        SPENT["meshes"] += time.time() - t
        ob = bpy.data.objects.new(me.name, me)
        ob.location = origin
        ob["graywolf_world"] = True
        world_col.objects.link(ob)
        counts["world"] += 1


world_cells(WORLD_ARRAYS, CELL)


def baked_light_group(scale):
    """A shader group giving the level's baked light at a point: the world's BakedLight colour plus
    a placed model's ambient cube (its baked_* attributes, from the instancer) for the world normal
    (each axis' face by the normal's sign, weighted by its square), times scale. BAKED's normal "stored":
    the vertices' own on both sides of a face (Blender turns a back face's to the viewer)."""
    g = bpy.data.node_groups.new("GrayWolf baked light", "ShaderNodeTree")
    g.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
    N, L = g.nodes, g.links
    out = N.new("NodeGroupOutput")
    geo = N.new("ShaderNodeNewGeometry")
    sep = N.new("ShaderNodeSeparateXYZ")
    normal = geo.outputs["Normal"]
    if (BAKED or {}).get("normal") == "stored":
        side, stored = N.new("ShaderNodeMath"), N.new("ShaderNodeVectorMath")
        side.operation, stored.operation = "MULTIPLY_ADD", "SCALE"
        L.new(geo.outputs["Backfacing"], side.inputs[0])
        side.inputs[1].default_value, side.inputs[2].default_value = -2.0, 1.0
        L.new(normal, stored.inputs[0])
        L.new(side.outputs[0], stored.inputs["Scale"])
        normal = stored.outputs[0]
    L.new(normal, sep.inputs[0])
    va = N.new("ShaderNodeAttribute")
    va.attribute_type, va.attribute_name = "GEOMETRY", "BakedLight"
    total = va.outputs["Color"]
    for axis in range(3):
        comp = sep.outputs[axis]
        faces = []
        for f in (BAKED_FACES[axis * 2], BAKED_FACES[axis * 2 + 1]):
            a = N.new("ShaderNodeAttribute")
            a.attribute_type, a.attribute_name = "INSTANCER", f
            faces.append(a.outputs["Vector"])
        neg = N.new("ShaderNodeMath")
        neg.operation = "LESS_THAN"
        L.new(comp, neg.inputs[0])
        neg.inputs[1].default_value = 0.0
        mix = N.new("ShaderNodeMix")
        mix.data_type = "VECTOR"
)PY"
R"PY(        sock = lambda socks, ident: next(x for x in socks if x.identifier == ident)
        L.new(neg.outputs[0], sock(mix.inputs, "Factor_Float"))
        L.new(faces[0], sock(mix.inputs, "A_Vector"))
        L.new(faces[1], sock(mix.inputs, "B_Vector"))
        sq = N.new("ShaderNodeMath")
        sq.operation = "MULTIPLY"
        L.new(comp, sq.inputs[0])
        L.new(comp, sq.inputs[1])
        w = N.new("ShaderNodeVectorMath")
        w.operation = "SCALE"
        L.new(sock(mix.outputs, "Result_Vector"), w.inputs[0])
        L.new(sq.outputs[0], w.inputs["Scale"])
        add = N.new("ShaderNodeVectorMath")
        add.operation = "ADD"
        L.new(total, add.inputs[0])
        L.new(w.outputs[0], add.inputs[1])
        total = add.outputs[0]
    s = N.new("ShaderNodeVectorMath")
    s.operation = "SCALE"
    L.new(total, s.inputs[0])
    s.inputs["Scale"].default_value = scale
    L.new(s.outputs[0], out.inputs[0])
    return g


def wire_baked_light():
    """Each material's emission: its base colour times the baked light, exposed as EXPOSURE says
    (local: already in the light; median: 1 / the world's median light; off: as stored) times
    BAKED_LIGHT_SCALE, so the map shows the game's lighting without Blender's lights"""
    if EXPOSURE == "median":
        lum = [g["lgt"] @ np.array([0.2126, 0.7152, 0.0722], np.float32) for g in WORLD_ARRAYS if len(g["lgt"])]
        lum = np.concatenate(lum) if lum else np.zeros(0)
        lum = lum[lum > 0]
        scale = globals().get("BAKED_LIGHT_SCALE") or (1.0 / float(np.median(lum)) if len(lum) else 1.0)
    else:
        scale = float(globals().get("BAKED_LIGHT_SCALE") or 1.0)
    group = baked_light_group(scale)
    wired = 0
    for mat in MATERIALS_BY_INDEX.values():
        if mat is None or not mat.use_nodes:
            continue
        nt = mat.node_tree
        bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
        emit = bsdf and (bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission"))
        if emit is None or emit.is_linked:
            continue
        metal = bsdf.inputs["Metallic"]
        if not metal.is_linked and metal.default_value >= 1.0:   # all metal: no diffuse for the light to show on
            continue
        gn = nt.nodes.new("ShaderNodeGroup")
        gn.node_tree = group
        gn.location = (bsdf.location.x - 400, bsdf.location.y - 400)
        mul = nt.nodes.new("ShaderNodeVectorMath")
        mul.operation = "MULTIPLY"
        mul.location = (bsdf.location.x - 200, bsdf.location.y - 400)
        base = bsdf.inputs["Base Color"]
        if base.is_linked:
            nt.links.new(base.links[0].from_socket, mul.inputs[0])
        else:
            mul.inputs[0].default_value = base.default_value[:3]
        nt.links.new(gn.outputs[0], mul.inputs[1])
        nt.links.new(mul.outputs[0], emit)
        if "Emission Strength" in bsdf.inputs:
            bsdf.inputs["Emission Strength"].default_value = 1.0
        wired += 1
    print("GrayWolf: baked light (%s) shown as the emission of %d materials, exposure %s, scale %.4g (BAKED_LIGHT_SCALE)" % (
        BAKED.get("source", "map_lighting"), wired, EXPOSURE, scale))


# what lights the map: "baked" (map_lighting on every surface, Black Ops III), "lightmap_world"
# (lightmaps, a world-space direction: Black Ops II), "lightmap_tangent" (a tangent-space one: Black
# Ops), "none" (Blender's lights and the world only)
LIGHT_SOURCE = "none"
if BAKED_WORLD and BAKED_LIGHT:
    wire_baked_light()
    LIGHT_SOURCE = "baked"
del WORLD_ARRAYS


def game_sun():
    """the map's own sun and exposure (extras.lightmaps.sun), when its baked light is shown; None"""
    lm = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps")
    return lm.get("sun") if BAKED_LIGHT and SUN and lm else None


def sun_strength():
    """the sun lamp's strength. The lightmaps' light L shows as an emission L, a lamp's E as E / pi on
    a white surface facing it: the game's sun, in the lightmaps' unit, is a lamp of pi times it"""
    if SUN_STRENGTH is not None:
        return float(SUN_STRENGTH)
    if ONE_EXPOSURE:
        return math.pi * LIGHT_UNITS.get("sun", 0.0) * open_exposure()
    s = game_sun()
    return math.pi * max(s["light"]) * LIGHTMAP_EXPOSURE if s else 3.0


def lightmap_group(lm):
    """the node group 'GrayWolf Lightmap': the baked diffuse light at the shading point, as the
    game's shader decodes it (scene extras.lightmaps) with the material's normal map, of the
    lightmap the point's graywolf_lightmap names (0: black). Inputs: Normal, the shading normal
    (world space, normal-mapped); Slope, the normal map's slope (x, y) as the game reads it
    (materials.py normal_xy). A world-space direction (Black Ops II): ambient + highlight *
    max(dot(direction, Normal), 0). A tangent_slope one (Black Ops: d = rg * 4 - 2, n the Slope):
    ambient * (0.4 + 0.6 e^-|n|^2) + highlight * sat(w (1 + d.n)), w = (0.4 + 0.6 e^-|d|^2)
    (0.4 + 0.6 e^-|n|^2). A tangent_octahedral one (Modern Warfare II and III; n = normalize(Slope, 1)):
    ambient * (1 + n.z) / 2 + highlight * sat(n.l). The basis pages (Call of Duty 2) in the display's values, as the game adds
    them: (dot(basis, weights of the Slope) + sun_visibility * sun_light * max(0, sun . Normal)) ^ 2.2."""
    ng = bpy.data.node_groups.new("GrayWolf Lightmap", "ShaderNodeTree")
    if hasattr(ng, "interface"):   # 4.0+
        ng.interface.new_socket("Normal", in_out="INPUT", socket_type="NodeSocketVector")
        ng.interface.new_socket("Slope", in_out="INPUT", socket_type="NodeSocketVector")
        ng.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
        ng.interface.new_socket("Sunless", in_out="OUTPUT", socket_type="NodeSocketColor")   # the same without the sun
    else:
        ng.inputs.new("NodeSocketVector", "Normal")
        ng.inputs.new("NodeSocketVector", "Slope")
        ng.outputs.new("NodeSocketColor", "Light")
        ng.outputs.new("NodeSocketColor", "Sunless")
    N, L = ng.nodes, ng.links
    out = N.new("NodeGroupOutput")
    out.location = (1400, 0)
    gin = N.new("NodeGroupInput")
    gin.location = (-200, 300)
    uv = N.new("ShaderNodeUVMap")
    uv.uv_map = "Lightmap"
    which = N.new("ShaderNodeAttribute")
    which.attribute_name = "graywolf_lightmap"
    geo = N.new("NodeReroute")   # the shading normal (the group's Normal)
    L.new(gin.outputs["Normal"], geo.inputs[0])
    geo_normal = geo.outputs[0]
    slope_terms = {}

    def gauss(v, at):
        """0.4 + 0.6 exp(-|v|^2)"""
        d2 = node("ShaderNodeVectorMath", "DOT_PRODUCT", v, v, at=at)
        e = node("ShaderNodeMath", "EXPONENT", node("ShaderNodeMath", "MULTIPLY", d2.outputs["Value"], -1.0, at=at).outputs[0], at=at)
        return node("ShaderNodeMath", "MULTIPLY_ADD", e.outputs[0], 0.6, 0.4, at=at).outputs[0]

    def slope():
        """n (z 0) and its term 0.4 + 0.6 e^-|n|^2, made once"""
        if "n" not in slope_terms:
            n = node("ShaderNodeVectorMath", "MULTIPLY", gin.outputs["Slope"], (1.0, 1.0, 0.0), at=(300, 300)).outputs[0]
            slope_terms["n"], slope_terms["en"] = n, gauss(n, (500, 300))
        return slope_terms["n"], slope_terms["en"]

    def node(kind, op, *ins, at=(0, 0)):
        n = N.new(kind)
        n.operation = op
        n.location = at
        for k, v in enumerate(ins):
            if v is None:
                continue
            if isinstance(v, bpy.types.NodeSocket):
                L.new(v, n.inputs[k])
            else:
                n.inputs[k].default_value = v
        return n

    def math2(op, *ins, at=(0, 0), clamp=False):
        n = node("ShaderNodeMath", op, *ins, at=at)
        n.use_clamp = clamp
        return n.outputs[0]

    basis = {}

    def shown_as(v, at):
        g = N.new("ShaderNodeGamma")
        g.location = at
        g.inputs["Gamma"].default_value = 2.2
        L.new(v, g.inputs["Color"])
        return g

    def sun_over(m, tex, lit, shown, y, seen_by=None):
        """what the sun adds to a light lit (display values; shown, the same in linear light), where the lightmap sees it"""
        facing = node("ShaderNodeVectorMath", "DOT_PRODUCT", geo_normal, tuple(Vector(SUN).normalized()), at=(600, y - 900)).outputs["Value"]
        seen = math2("MULTIPLY", math2("MAXIMUM", facing, 0.0), tex("sun_visibility", True, -900).outputs["Color"], at=(800, y - 900))
        if seen_by is not None:
            seen = math2("MULTIPLY", seen, seen_by)
        more = node("ShaderNodeVectorMath", "SCALE", tuple(m["sun_light"]), at=(900, y - 900))
        L.new(seen, more.inputs["Scale"])
        both = shown_as(node("ShaderNodeVectorMath", "ADD", lit, more.outputs[0]).outputs[0], (1100, y - 900))
        own = node("ShaderNodeVectorMath", "SCALE", node("ShaderNodeVectorMath", "SUBTRACT", both.outputs[0], shown.outputs[0]).outputs[0], at=(1250, y - 900))
        L.new(node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5).outputs[0], own.inputs["Scale"])
        return own

    def no_primary():
        """1 but where graywolf_no_primary is 1: a neighbour's texels would light it"""
        none = N.new("ShaderNodeAttribute")
        none.attribute_name = "graywolf_no_primary"
        return node("ShaderNodeMath", "SUBTRACT", 1.0, none.outputs["Fac"], at=(900, 400)).outputs[0]

    def basis_light(m, tex, y, sun=False):
        """the basis pages' light at the Slope; with sun, what the sun adds to it"""
        if not basis:
            xyz = N.new("ShaderNodeSeparateXYZ")
            L.new(gin.outputs["Slope"], xyz.inputs[0])
            r2 = math2("ADD", math2("MULTIPLY", xyz.outputs[0], xyz.outputs[0]), math2("MULTIPLY", xyz.outputs[1], xyz.outputs[1]), clamp=True)
            z = math2("SQRT", math2("SUBTRACT", 1.0, r2))
            w0 = math2("SUBTRACT", 1.0, math2("MULTIPLY", math2("ARCCOSINE", z), 1.04677), clamp=True)
            t = math2("WRAP", math2("SUBTRACT", math2("MULTIPLY", math2("ARCTAN2", xyz.outputs[1], xyz.outputs[0]), 1.5 / math.pi), 0.75), 3.0, 0.0)
            rest = math2("SUBTRACT", 1.0, w0)
            near = [math2("MULTIPLY", rest, math2("SUBTRACT", 1.0, math2("ABSOLUTE", math2("SUBTRACT", t, float(k))), clamp=True)) for k in range(4)]
            rgb = N.new("ShaderNodeCombineXYZ")
            for k, w in enumerate((w0, math2("ADD", near[0], near[3]), near[1])):
                L.new(w, rgb.inputs[k])
            lit = N.new("ShaderNodeCombineXYZ")
            for k, page in enumerate(("basis_r", "basis_g", "basis_b")):
                p = tex(page, True, -250 * k)
                if p.image is not None:
                    p.image.alpha_mode = "CHANNEL_PACKED"
                dot = node("ShaderNodeVectorMath", "DOT_PRODUCT", p.outputs["Color"], rgb.outputs[0], at=(600, y - 250 * k)).outputs["Value"]
                L.new(math2("MULTIPLY_ADD", p.outputs["Alpha"], near[2], dot, at=(750, y - 250 * k)), lit.inputs[k])
            basis["lit"] = lit.outputs[0]
        shown = shown_as(basis["lit"], (1000, y))
        return sun_over(m, tex, basis["lit"], shown, y) if sun else shown

    total = drawn = sunlit = None
    for j, m in enumerate(lm.get("maps", [])):
        y = -j * 700

        def tex(page, data, dy):
            t = N.new("ShaderNodeTexImage")
            t.location = (200, y + dy)
            try:
                t.image = bpy.data.images.load(os.path.join(DIR, unquote(m[page])), check_existing=True)
                if data:
                    t.image.colorspace_settings.name = "Non-Color"
            except Exception as e:
                print("GrayWolf: lightmap %s: %s" % (m.get(page), e))
            L.new(uv.outputs["UV"], t.inputs["Vector"])
            return t
        amb = tex("ambient", False, 0) if "basis_r" not in m else None
        if amb is None:
            light = basis_light(m, tex, y)
            if sunlit is None and "sun_visibility" in m and SUN and LIGHTMAP_ONLY:
)PY"
R"PY(                sunlit = basis_light(m, tex, y, True)
        elif "highlight" in m and "direction" in m and m.get("direction_space") == "tangent_slope":
            hi, dt = tex("highlight", False, -250), tex("direction", True, -500)
            n, en = slope()
            d = node("ShaderNodeVectorMath", "MULTIPLY_ADD", dt.outputs["Color"], (4, 4, 0), (-2, -2, 0), at=(500, y - 500)).outputs[0]
            w = node("ShaderNodeMath", "MULTIPLY", gauss(d, (600, y - 600)), en, at=(700, y - 600)).outputs[0]
            dn = node("ShaderNodeVectorMath", "DOT_PRODUCT", d, n, at=(700, y - 500)).outputs["Value"]
            lit = node("ShaderNodeMath", "MULTIPLY_ADD", dn, w, w, at=(850, y - 500))
            lit.use_clamp = True
            spec = node("ShaderNodeVectorMath", "SCALE", hi.outputs["Color"], at=(900, y - 250))
            L.new(lit.outputs[0], spec.inputs["Scale"])
            base = node("ShaderNodeVectorMath", "SCALE", amb.outputs["Color"], at=(900, y))
            L.new(en, base.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", base.outputs[0], spec.outputs[0], at=(1050, y))
            if m.get("light_space") == "display":   # World at War: summed as the display's values
                lit = light.outputs[0]
                if "primary" in m:   # its lamps' light, baked on the surfaces they light
                    lit = node("ShaderNodeVectorMath", "ADD", lit, tex("primary", False, -750).outputs["Color"], at=(1100, y - 100)).outputs[0]
                light = shown_as(lit, (1150, y))
                if "sun_visibility" in m and SUN and LIGHTMAP_ONLY:
                    drawn = drawn or no_primary()
                    own = sun_over(m, tex, lit, light, y, drawn)
                    sunlit = own if sunlit is None else node("ShaderNodeVectorMath", "ADD", sunlit.outputs[0], own.outputs[0], at=(1300, y - 900))
        elif "highlight" in m and "direction" in m and m.get("direction_space") == "tangent_octahedral":
            hi, dt = tex("highlight", False, -250), tex("direction", True, -500)
            rg = N.new("ShaderNodeSeparateXYZ")
            L.new(dt.outputs["Color"], rg.inputs[0])
            lx = math2("SUBTRACT", math2("ADD", rg.outputs[0], rg.outputs[1]), 1.0, at=(500, y - 500))
            ly = math2("SUBTRACT", rg.outputs[0], rg.outputs[1], at=(500, y - 600))
            lz = math2("MAXIMUM", 0.0341, math2("SUBTRACT", 1.0, math2("ADD", math2("ABSOLUTE", lx), math2("ABSOLUTE", ly))), at=(500, y - 700))
            toward = N.new("ShaderNodeCombineXYZ")
            for k, v in enumerate((lx, ly, lz)):
                L.new(v, toward.inputs[k])
            if "unit" not in slope_terms:   # the tangent-space normal, made once
                flat = node("ShaderNodeVectorMath", "MULTIPLY_ADD", gin.outputs["Slope"], (1.0, 1.0, 0.0), (0.0, 0.0, 1.0), at=(300, 300)).outputs[0]
                slope_terms["unit"] = node("ShaderNodeVectorMath", "NORMALIZE", flat, at=(450, 300)).outputs[0]
                up = node("ShaderNodeVectorMath", "DOT_PRODUCT", slope_terms["unit"], (0.0, 0.0, 1.0), at=(600, 300)).outputs["Value"]
                slope_terms["open"] = math2("MULTIPLY_ADD", up, 0.5, 0.5, at=(750, 300))
            l = node("ShaderNodeVectorMath", "NORMALIZE", toward.outputs[0], at=(700, y - 500)).outputs[0]
            lit = math2("MAXIMUM", node("ShaderNodeVectorMath", "DOT_PRODUCT", l, slope_terms["unit"], at=(800, y - 500)).outputs["Value"], 0.0, at=(850, y - 500))
            spec = node("ShaderNodeVectorMath", "SCALE", hi.outputs["Color"], at=(900, y - 250))
            L.new(lit, spec.inputs["Scale"])
            base = node("ShaderNodeVectorMath", "SCALE", amb.outputs["Color"], at=(900, y))
            L.new(slope_terms["open"], base.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", base.outputs[0], spec.outputs[0], at=(1050, y))
        elif "highlight" in m and "direction" in m:
            hi, d = tex("highlight", False, -250), tex("direction", True, -500)
            dirv = node("ShaderNodeVectorMath", "MULTIPLY_ADD", d.outputs["Color"], (2, 2, 2), (-1, -1, -1), at=(500, y - 500))
            ndl = node("ShaderNodeVectorMath", "DOT_PRODUCT", dirv.outputs[0], geo_normal, at=(700, y - 500))
            lit = node("ShaderNodeMath", "MAXIMUM", ndl.outputs["Value"], 0.0, at=(900, y - 500))
            spec = node("ShaderNodeVectorMath", "SCALE", hi.outputs["Color"], at=(900, y - 250))
            L.new(lit.outputs[0], spec.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", amb.outputs["Color"], spec.outputs[0], at=(1050, y))
            if game_sun() and LIGHTMAP_ONLY:   # the sun where the direction page's alpha lets it through (no lamp lights these)
                if d.image is not None:
                    d.image.alpha_mode = "CHANNEL_PACKED"
                facing = node("ShaderNodeVectorMath", "DOT_PRODUCT", geo_normal, tuple(Vector(SUN).normalized()), at=(700, y - 350))
                seen = node("ShaderNodeMath", "MULTIPLY", node("ShaderNodeMath", "MAXIMUM", facing.outputs["Value"], 0.0, at=(800, y - 350)).outputs[0],
                            d.outputs["Alpha"], at=(900, y - 350))
                k = sun_strength() / (math.pi * LIGHTMAP_EXPOSURE) if LIGHTMAP_EXPOSURE else 0.0
                sun = node("ShaderNodeVectorMath", "SCALE", tuple(c * k for c in globals().get("SUN_COLOR") or (1.0, 1.0, 1.0)), at=(1000, y - 350))
                L.new(seen.outputs[0], sun.inputs["Scale"])
                own = node("ShaderNodeVectorMath", "SCALE", sun.outputs[0], at=(1100, y - 350))
                L.new(node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5, at=(1000, y - 450)).outputs[0], own.inputs["Scale"])
                sunlit = own if sunlit is None else node("ShaderNodeVectorMath", "ADD", sunlit.outputs[0], own.outputs[0], at=(1200, y - 350))
        else:   # an ambient page alone (a Black Ops export made before its pages were written)
            light = node("ShaderNodeVectorMath", "ADD", amb.outputs["Color"], (0, 0, 0), at=(1050, y))
        if "primary" in m and m.get("light_space") != "display":   # the primary lights the game draws over the lightmap (baked with the vertex normal)
            pr = tex("primary", False, -750)
            drawn = drawn or no_primary()
            own = node("ShaderNodeVectorMath", "SCALE", pr.outputs["Color"], at=(1050, y - 700))
            L.new(drawn, own.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", light.outputs[0], own.outputs[0], at=(1120, y - 100))
        mask = node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5, at=(1050, y + 200))
        masked = node("ShaderNodeVectorMath", "SCALE", light.outputs[0], at=(1200, y))
        L.new(mask.outputs[0], masked.inputs["Scale"])
        total = masked if total is None else node("ShaderNodeVectorMath", "ADD", total.outputs[0], masked.outputs[0], at=(1300, y))
    if total is not None:
        L.new(total.outputs[0], out.inputs["Sunless"])
        if sunlit is not None:
            total = node("ShaderNodeVectorMath", "ADD", total.outputs[0], sunlit.outputs[0], at=(1350, -200))
        L.new(total.outputs[0], out.inputs["Light"])
    return ng


def mapped_normal(nt, bsdf):
    """the material's shading normal (its Normal Map node's, else the geometry's) and the slope
    feeding that node (materials.py normal_out: normalize(x, y, 1) from normal_xy's slope), or None"""
    link = bsdf.inputs["Normal"].links[0] if bsdf.inputs["Normal"].is_linked else None
    if link is None:
        return nt.nodes.new("ShaderNodeNewGeometry").outputs["Normal"], None
    slope, nm = None, link.from_node
    if nm.type == "NORMAL_MAP" and nm.inputs["Color"].is_linked:
        enc = nm.inputs["Color"].links[0].from_node   # slope * (0.5, +-0.5, 0) + (0.5, 0.5, 1)
        if enc.type == "VECT_MATH" and enc.inputs[0].is_linked:
            slope = enc.inputs[0].links[0].from_socket
    return link.from_socket, slope


LIT = []   # the materials showing baked light, that light's socket (and the placed models'), no sun in it (sky_reflections)


def add_displayed(nt, light):
    """A lit additive layer (Call of Duty 2's light stains and snow) takes its light. The game adds
    display values, and a shader adds linear light without knowing what lies under: what it adds is
    right over ADD_OVER, a little off over darker and lighter ones"""
    glow = next(n for n in nt.nodes if n.type == "EMISSION" and n.inputs["Color"].is_linked)
    c = color_power(nt, vmath(nt, "MULTIPLY", glow.inputs["Color"].links[0].from_socket, light), 1 / 2.2)
    c = color_power(nt, vmath(nt, "ADD", c, (ADD_OVER,) * 3), 2.2)
    nt.links.new(vmath(nt, "SUBTRACT", c, (ADD_OVER ** 2.2,) * 3), glow.inputs["Color"])


def sun_highlight(mat, bsdf, normal, color, lm):
    """Call of Duty 2's highlight (lib/phong.hlsl, lib/lightmap.hlsl) added to a lightmapped surface's
    colour on display values: the sun's light x lerp(0.3, 1, the lightmap's sun) x the specular map's
    colour x (N.H)^p. p: the renderer's $specularity (gfx_d3d_mp_x86_s.dll 0x10029710) holds 0.1 at
    (180 - 175 a) / 4 degrees, a the map's alpha. Where no lightmap is (a placed model): 0.3."""
    nt, page = mat.node_tree, next((m for m in lm.get("maps", []) if "sun_visibility" in m), None)
    d = SIDECAR.get(mat.name) or {}
    spec = next((n for n in nt.nodes if n.type == "TEX_IMAGE" and n.image is not None
                 and n.get("graywolf_map") == (d.get("specular") or {}).get("path")), None)
    if page is None or spec is None or not SUN or not d.get("sun_highlight"):
        return color
    uv, lit, seen = (nt.nodes.new(t) for t in ("ShaderNodeUVMap", "ShaderNodeAttribute", "ShaderNodeTexImage"))
    uv.uv_map, lit.attribute_name = "Lightmap", "graywolf_lightmap"
    seen.image = bpy.data.images.load(os.path.join(DIR, unquote(page["sun_visibility"])), check_existing=True)
    seen.image.colorspace_settings.name = "Non-Color"
    nt.links.new(uv.outputs["UV"], seen.inputs["Vector"])
    on = fmath(nt, "GREATER_THAN", lit.outputs["Fac"], 0.5)
    sun = fmath(nt, "MULTIPLY_ADD", fmath(nt, "MULTIPLY", on, seen.outputs["Color"]), 0.7, 0.3)
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    half = vmath(nt, "NORMALIZE", vmath(nt, "ADD", geo.outputs["Incoming"], tuple(Vector(SUN).normalized())))
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    nt.links.new(half, dot.inputs[0])
    nt.links.new(normal, dot.inputs[1])
    angle = fmath(nt, "MULTIPLY_ADD", spec.outputs["Alpha"], -175.0 * math.pi / 720.0, math.pi / 4.0)
    power = fmath(nt, "DIVIDE", math.log(0.1), fmath(nt, "LOGARITHM", fmath(nt, "COSINE", angle), math.e))
    lobe = fmath(nt, "POWER", fmath(nt, "MAXIMUM", dot.outputs["Value"], 0.0), power)
    shown = spec.outputs["Color"] if spec.image.colorspace_settings.name == "Non-Color" else color_power(nt, spec.outputs["Color"], 1 / 2.2)
    more = vmath(nt, "SCALE", vmath(nt, "MULTIPLY", shown, tuple(page["sun_light"])), scale=fmath(nt, "MULTIPLY", sun, lobe))
    for link in list(bsdf.inputs["Specular IOR Level"].links) if "Specular IOR Level" in bsdf.inputs else ():
        nt.links.remove(link)
    if "Specular IOR Level" in bsdf.inputs:   # the lamps and the sky add none in the game
        bsdf.inputs["Specular IOR Level"].default_value = 0.0
    return color_power(nt, vmath(nt, "ADD", color_power(nt, color, 1 / 2.2), more), 2.2)


def diffuse_black(nt, base):
    for link in list(base.links):
        nt.links.remove(link)
    base.default_value = (0.0, 0.0, 0.0, 1.0)


def apply_lightmaps():
    """BAKED_LIGHT: the materials of the lightmapped world surfaces emit their base colour times the
    baked light (GrayWolf Lightmap) times LIGHTMAP_EXPOSURE; a surface without a lightmap (a prop
    sharing the material) emits nothing more"""
    lm = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps")
    if not lm:
)PY"
R"PY(        return 0
    group, done = lightmap_group(lm), 0
    cube = baked_light_group(1.0) if MODEL_LIGHT else None
    fx = effect_lights_group()
    mats = {s.material for ob in (o for c in [world_col] + GROUP_COLS for o in c.objects) if ob.type == "MESH" and "graywolf_lightmap" in ob.data.attributes
            for s in ob.material_slots if s.material is not None and s.material.use_nodes}
    for mat in mats:
        nt = mat.node_tree
        bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
        if bsdf is None:
            continue
        emit = bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission")
        base = bsdf.inputs["Base Color"]
        if emit is None or emit.is_linked:
            continue
        gn = nt.nodes.new("ShaderNodeGroup")
        gn.node_tree = group
        gn.location = (bsdf.location.x - 500, bsdf.location.y - 500)
        normal, slope = mapped_normal(nt, bsdf)
        nt.links.new(normal, gn.inputs["Normal"])
        if slope is not None:
            nt.links.new(slope, gn.inputs["Slope"])
        mul = nt.nodes.new("ShaderNodeVectorMath")
        mul.operation = "MULTIPLY"
        mul.location = (bsdf.location.x - 250, bsdf.location.y - 500)
        if base.is_linked:
            nt.links.new(base.links[0].from_socket, mul.inputs[0])
        else:
            mul.inputs[0].default_value = base.default_value[:3]
        light = gn.outputs[0]
        if fx is not None:   # the effects' lights over the lightmap, as the game draws them
            fn = nt.nodes.new("ShaderNodeGroup")
            fn.node_tree = fx
            fn.location = (bsdf.location.x - 500, bsdf.location.y - 850)
            nt.links.new(normal, fn.inputs["Normal"])
            fadd = nt.nodes.new("ShaderNodeVectorMath")
            fadd.operation = "ADD"
            fadd.location = (bsdf.location.x - 350, bsdf.location.y - 800)
            nt.links.new(light, fadd.inputs[0])
            nt.links.new(fn.outputs[0], fadd.inputs[1])
            light = fadd.outputs[0]
        if cube is not None:   # a placed model sharing the material: the light grid's light at it
            cn = nt.nodes.new("ShaderNodeGroup")
            cn.node_tree = cube
            cn.location = (bsdf.location.x - 500, bsdf.location.y - 700)
            add = nt.nodes.new("ShaderNodeVectorMath")
            add.operation = "ADD"
            add.location = (bsdf.location.x - 350, bsdf.location.y - 600)
            nt.links.new(light, add.inputs[0])
            nt.links.new(cn.outputs[0], add.inputs[1])
            light = add.outputs[0]
        nt.links.new(light, mul.inputs[1])
        nt.links.new(sun_highlight(mat, bsdf, normal, mul.outputs[0], lm), emit)
        if mat.get("graywolf_additive_lit"):
            add_displayed(nt, light)
        LIT.append((mat, gn.outputs["Sunless"], cn.outputs[0] if cube is not None else None))
        if cube is not None and BAKED.get("whole"):   # the models' light is all baked too: no lamp lights either
            diffuse_black(nt, base)
        elif LIGHTMAP_ONLY and not (game_sun() or {}).get("live"):   # a lightmapped texel's diffuse colour black: the lamps and the sky light it no more
            lit = nt.nodes.new("ShaderNodeAttribute")
            lit.attribute_name = "graywolf_lightmap"
            lit.location = (bsdf.location.x - 650, bsdf.location.y - 250)
            none = nt.nodes.new("ShaderNodeMath")
            none.operation = "LESS_THAN"
            none.inputs[1].default_value = 0.5
            none.location = (bsdf.location.x - 450, bsdf.location.y - 250)
            nt.links.new(lit.outputs["Fac"], none.inputs[0])
            keep = nt.nodes.new("ShaderNodeVectorMath")
            keep.operation = "SCALE"
            keep.location = (bsdf.location.x - 250, bsdf.location.y - 250)
            if base.is_linked:
                nt.links.new(base.links[0].from_socket, keep.inputs[0])
            else:
                keep.inputs[0].default_value = base.default_value[:3]
            nt.links.new(none.outputs[0], keep.inputs["Scale"])
            nt.links.new(keep.outputs[0], base)
        if "Emission Strength" in bsdf.inputs:
            bsdf.inputs["Emission Strength"].default_value = LIGHTMAP_EXPOSURE
        done += 1
    return done


def effect_lights_group():
    """the node group 'GrayWolf effect lights' (Normal -> Light): the effects' lights at the shading
    point, as Black Ops' omni light pass adds them over the lightmap (its pixel shader, read from
    zombie_theater: colour x (1 - min(1, d^2/r^2))^2 x sat(n.l)), in the lightmap's units; None
    without effect lights (or EFFECT_LIGHTS off)"""
    if not (EFFECT_LIGHTS and EFFECT_LAMPS):
        return None
    ng = bpy.data.node_groups.get("GrayWolf effect lights")
    if ng is not None:
        return ng
    ng = bpy.data.node_groups.new("GrayWolf effect lights", "ShaderNodeTree")
    if hasattr(ng, "interface"):
        ng.interface.new_socket("Normal", in_out="INPUT", socket_type="NodeSocketVector")
        ng.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
    else:
        ng.inputs.new("NodeSocketVector", "Normal")
        ng.outputs.new("NodeSocketColor", "Light")
    N, L = ng.nodes, ng.links
    gin, gout = N.new("NodeGroupInput"), N.new("NodeGroupOutput")
    geo = N.new("ShaderNodeNewGeometry")
    def vm(op, *ins):
        n = N.new("ShaderNodeVectorMath")
        n.operation = op
        for i, v in enumerate(ins):
            if isinstance(v, bpy.types.NodeSocket):
                L.new(v, n.inputs[i])
            elif v is not None:
                n.inputs[i].default_value = v
        return n
    def m(op, a, b=None, clamp=False):
        n = N.new("ShaderNodeMath")
        n.operation, n.use_clamp = op, clamp
        for i, v in enumerate((a, b)):
            if isinstance(v, bpy.types.NodeSocket):
                L.new(v, n.inputs[i])
            elif v is not None:
                n.inputs[i].default_value = v
        return n
    total = None
    for ob, col, r, _ in EFFECT_LAMPS:
        if r <= 0:
            continue
        d = vm("SUBTRACT", tuple(ob.matrix_world.translation), geo.outputs["Position"])
        d2 = vm("DOT_PRODUCT", d.outputs[0], d.outputs[0])
        f = m("SUBTRACT", 1.0, m("MULTIPLY", d2.outputs["Value"], 1.0 / (r * r), clamp=True).outputs[0])
        f2 = m("MULTIPLY", f.outputs[0], f.outputs[0])
        ndl = vm("DOT_PRODUCT", vm("NORMALIZE", d.outputs[0]).outputs[0], gin.outputs["Normal"])
        a = m("MULTIPLY", f2.outputs[0], ndl.outputs["Value"], clamp=True)
        c = vm("SCALE", tuple(col))
        L.new(a.outputs[0], c.inputs["Scale"])
        total = c if total is None else vm("ADD", total.outputs[0], c.outputs[0])
    if total is None:
        return None
    L.new(total.outputs[0], gout.inputs["Light"])
    for ob, _, _, _ in EFFECT_LAMPS:   # their light is the group's: the lamps stay for the viewport
        ob.hide_render = True
    return ng


def apply_model_light():
    """MODEL_LIGHT (Black Ops' light grid): a material only the placed models use emits its base
    colour times the grid's light at the model (its baked_* instance attributes: GrayWolf baked
    light), as the game lights its models; one the lightmapped world shares has it added to its
    lightmap (apply_lightmaps). Its diffuse colour stays: the map's lamps light the models in the
    game too (its primary lights, drawn at run time)"""
    world = {m for ob in world_col.objects if ob.type == "MESH" for m in ob.data.materials if m is not None}
    group, done = None, 0
    for me in bpy.data.meshes:
        if me.users == 0:
            continue
        for mat in me.materials:
            if mat is None or mat in world or not mat.use_nodes or mat.get("graywolf_model_light"):
                continue
            nt = mat.node_tree
            bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
            emit = bsdf and (bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission"))
            if emit is None or emit.is_linked:
                continue
            group = group or bpy.data.node_groups.get("GrayWolf baked light") or baked_light_group(1.0)
            gn = nt.nodes.new("ShaderNodeGroup")
            gn.node_tree = group
            gn.location = (bsdf.location.x - 400, bsdf.location.y - 400)
            mul = nt.nodes.new("ShaderNodeVectorMath")
            mul.operation = "MULTIPLY"
            mul.location = (bsdf.location.x - 200, bsdf.location.y - 400)
            base = bsdf.inputs["Base Color"]
            if base.is_linked:
                nt.links.new(base.links[0].from_socket, mul.inputs[0])
            else:
                mul.inputs[0].default_value = base.default_value[:3]
            light = gn.outputs[0]
            fx = effect_lights_group()
            if fx is not None:   # the effects' lights over the grid's, as on the world
                fn = nt.nodes.new("ShaderNodeGroup")
                fn.node_tree = fx
                fn.location = (bsdf.location.x - 400, bsdf.location.y - 600)
                nt.links.new(bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked
                             else nt.nodes.new("ShaderNodeNewGeometry").outputs["Normal"], fn.inputs["Normal"])
                fadd = nt.nodes.new("ShaderNodeVectorMath")
                fadd.operation = "ADD"
                nt.links.new(light, fadd.inputs[0])
                nt.links.new(fn.outputs[0], fadd.inputs[1])
                light = fadd.outputs[0]
            nt.links.new(light, mul.inputs[1])
            nt.links.new(mul.outputs[0], emit)
            if BAKED.get("whole"):   # the sun and the lights are in it (Call of Duty 1 and 2): no lamp twice
                diffuse_black(nt, base)
            LIT.append((mat, gn.outputs[0], None))
            if "Emission Strength" in bsdf.inputs:
                bsdf.inputs["Emission Strength"].default_value = LIGHTMAP_EXPOSURE
            mat["graywolf_model_light"] = True
            done += 1
    return done


LIGHTMAPS = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps")
if BAKED_LIGHT and LIGHTMAPS:
    _n = apply_lightmaps()
    print("GrayWolf: baked lightmaps on %d materials" % _n)
    if _n and LIGHT_SOURCE == "none":
        LIGHT_SOURCE = "lightmap_world" if any("direction" in m and not m.get("direction_space", "").startswith("tangent")
                                               for m in LIGHTMAPS.get("maps", [])) else "lightmap_tangent"
if BAKED_LIGHT and MODEL_LIGHT:
    print("GrayWolf: the light grid lights the placed models (%s): %d materials of theirs alone" % (
        BAKED.get("source", "light grid"), apply_model_light()))
if EFFECT_LAMPS:
    print("GrayWolf: %d effect lights (%d scripted) %s" % (
        len(EFFECT_LAMPS), sum(1 for e in EFFECT_LAMPS if e[3] == 2),
        "added to the baked light (GrayWolf effect lights; their lamps hidden in render)"
        if bpy.data.node_groups.get("GrayWolf effect lights") else "as lamps"))
# the model collections are only what the instances show; the lights (thousands on a big map) are
# hidden in the viewport and not selectable: their overlays (cones, lines to the ground) covered
# the map, a box selection took them too, and a viewport lit by them crawls. A render uses them.
for lc in bpy.context.view_layer.layer_collection.children[top.name].children:
    if lc.collection == models_col:
        lc.exclude = True
    elif lc.collection == lights_col and counts["lights"] > 0:
        lc.hide_viewport = True
lights_col.hide_select = True
if (game_sun() or {}).get("live"):   # the sun alone lights over this lightmap: the lamps are in it (inferred), and their strength here is not the game's
    lights_col.hide_render = True


def hide_layers(lc, hidden):
    """the eye of each of the hidden collections under the layer collection lc"""
    for c in lc.children:
        if c.collection in hidden:
)PY"
R"PY(            c.hide_viewport = True
        hide_layers(c, hidden)


if HIDDEN_COLS:
    hide_layers(bpy.context.view_layer.layer_collection, set(HIDDEN_COLS))


def sky_strength(node):
    """An HDR (BC6H) sky is stored at the game's exposure, far below 1 (zm_factory: mean 0.0007):
    its emission is scaled so that its mean reads 0.25; an 8-bit sky keeps 1."""
    img = getattr(node, "image", None)
    if img is None or not img.is_float or img.size[0] == 0:
        return 1.0
    small = img.copy()
    small.scale(256, 128)
    px = np.empty(256 * 128 * 4, np.float32)
    small.pixels.foreach_get(px)
    bpy.data.images.remove(small)
    mean = float(px.reshape(-1, 4)[:, :3].mean())
    return 0.25 / mean if mean > 1e-6 else 1.0


def sky_exposure(node):
    """what shows a panorama holding the map's own light: the exposure the game gives its global probe
    (the open air's, away from the volumes; EXPOSURE "local"), else sky_strength's"""
    e = (BAKED or {}).get("exposure")
    if not (LOCAL_EXPOSURE and e and e.get("default")):
        return sky_strength(node)
    return open_exposure()


def widen_sky_parts(me):
    """A sky model's small shells (a painted horizon a quarter of its dome's size) put just inside its dome:
    the same from its centre, and behind the map's own hills, as the game draws them"""
    n, sizes = len(me.vertices), {}
    P = np.empty(n * 3, np.float32)
    me.vertices.foreach_get("co", P)
    P = P.reshape(-1, 3)
    for k in range(len(me.materials)):
        used = np.unique([v for f in me.polygons if f.material_index == k for v in f.vertices]).astype(int)
        if len(used):
            sizes[k] = used, float(np.linalg.norm(P[used], axis=1).max())
    whole = max((s for _, s in sizes.values()), default=0.0)
    wide = min((s for _, s in sizes.values() if s >= whole / 2), default=0.0)
    for used, s in sizes.values():
        if 0.0 < s < whole / 2:
            P[used] *= 0.85 * wide / s
    me.vertices.foreach_set("co", P.ravel())
    me.update()


def make_sky(obs):
    """The game draws its sky model around the camera, far away: here it is centred on the world
    and scaled to enclose it, lit by itself (its colour as emission) and casting no shadow."""
    world = [o for o in world_col.objects if o.type == "MESH" and o not in obs]
    if not obs or not world:
        return
    pts = [o.matrix_world @ Vector(c) for o in world for c in o.bound_box]
    lo = Vector([min(p[i] for p in pts) for i in range(3)])
    hi = Vector([max(p[i] for p in pts) for i in range(3)])
    for ob in obs:
        # World at War's domes are low and opaque: at twice the world's size they cut its far hills
        low = any(m and (SIDECAR.get(m.name) or {}).get("techset") == "mc_sky_noncubemap" for m in ob.data.materials)
        if low:
            widen_sky_parts(ob.data)
        corners = [Vector(c) for c in ob.bound_box]
        radius = max(c.length for c in corners) or 1.0
        ob.scale = [(4.0 if low else 2.0) * max((hi - lo).length / 2, 100.0) / radius] * 3
        ob.location = ((lo + hi) / 2).to_tuple()
        ob.visible_shadow = False
        ob.hide_select = True   # around everything: any box selection would take it
        for slot in ob.data.materials:
            if slot is None or slot.get("greyhoundx_sky"):
                continue
            slot["greyhoundx_sky"] = True
            if (SIDECAR.get(slot.name) or {}).get("techset") == "mc_sky_noncubemap":
                slot.use_backface_culling = True   # as World at War's state asks: a view from above sees past the dome
            nt = slot.node_tree
            bsdf = nt.nodes.get("Principled BSDF")
            link = next((l for l in nt.links if l.to_node == bsdf and l.to_socket.name == "Base Color"), None)
            if link:
                nt.links.new(link.from_socket, bsdf.inputs["Emission Color"])
                bsdf.inputs["Emission Strength"].default_value = sky_strength(link.from_node)
                nt.links.remove(link)
            bsdf.inputs["Base Color"].default_value = (0, 0, 0, 1)


# the sky models: "sky_<n>", or a world node named after its sky material ("world/sky_day", Black Ops)
SKY_OBJECTS = [o for o in world_col.objects if o.name.rsplit("/", 1)[-1].startswith("sky_")]
make_sky(SKY_OBJECTS)


def sun_and_atmosphere():
    """The map's sun (SUN: toward it, game axes; Blender's are the same, Z up) as a sun lamp, and,
    when the game draws its sky by scattering (ATMOSPHERE: no texture exists), Blender's physical
    sky with that sun in place of the untextured sky model."""
    if not SUN:
        return
    d = Vector(SUN).normalized()
    if sun_strength() > 0:
        ld = bpy.data.lights.new("sun", "SUN")
        ld.color = globals().get("SUN_COLOR") or (1.0, 1.0, 1.0)
        ld.energy = sun_strength()
        ld.angle = math.radians(0.5)
        lamp_highlight(ld)
        ob = bpy.data.objects.new("sun", ld)
        ob.rotation_euler = (-d).to_track_quat("-Z", "Y").to_euler()
        top.objects.link(ob)   # the sun stays in view (the other lights are hidden)
    if not ATMOSPHERE:
        return
    w = scene.world or bpy.data.worlds.new("World")
    scene.world = w
    w.use_nodes = True
    nt = w.node_tree
    for nd in list(nt.nodes):
        nt.nodes.remove(nd)
    sky = nt.nodes.new("ShaderNodeTexSky")
    sky.sun_elevation = math.asin(max(-1.0, min(1.0, d.z)))
    sky.sun_rotation = math.atan2(d.x, d.y)   # Blender's sky: rotation 0 puts the sun toward +Y
    bg = nt.nodes.new("ShaderNodeBackground")
    bg.inputs["Strength"].default_value = 0.15
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(sky.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])
    for o in SKY_OBJECTS:   # the untextured sky model would hide the physical sky
        o.hide_render = o.hide_viewport = True


sun_and_atmosphere()

# the world's background: SKY, the sky cube made an equirectangular panorama (a linear .hdr in the
# game's axes, as Blender's environment texture reads them: no turn needed), else SKY_IMAGE, the
# sky's image as the game keeps it (a script written before SKY_IMAGE names it in SKY)
SKY_FILE = next((f for f in (SKY, globals().get("SKY_IMAGE", "")) if f and os.path.exists(os.path.join(DIR, f))), "")
if SKY_FILE:
    w = scene.world or bpy.data.worlds.new("World")
    scene.world = w
    w.use_nodes = True
    nt = w.node_tree
    for nd in list(nt.nodes):
        nt.nodes.remove(nd)
    bg = nt.nodes.new("ShaderNodeBackground")
    env = nt.nodes.new("ShaderNodeTexEnvironment")
    env.image = bpy.data.images.load(os.path.join(DIR, SKY_FILE))
    out = nt.nodes.new("ShaderNodeOutputWorld")
    nt.links.new(env.outputs["Color"], bg.inputs["Color"])
    nt.links.new(bg.outputs["Background"], out.inputs["Surface"])
    if SKY_FILE == SKY and LIGHT_UNITS and globals().get("SKY_HIDES_MODEL"):   # texels in the unit of the map's light (Black Ops III)
        bg.inputs["Strength"].default_value = sky_exposure(env)
        if LIGHT_SOURCE == "baked":   # the baked light holds the sky's: only the camera sees the panorama
            rest = nt.nodes.new("ShaderNodeBackground")   # Blender's own grey, as around a map without a panorama
            rest.inputs["Color"].default_value = (0.05, 0.05, 0.05, 1.0)
            path, seen = nt.nodes.new("ShaderNodeLightPath"), nt.nodes.new("ShaderNodeMixShader")
            nt.links.new(path.outputs["Is Camera Ray"], seen.inputs[0])
            nt.links.new(rest.outputs[0], seen.inputs[1])
            nt.links.new(bg.outputs[0], seen.inputs[2])
            nt.links.new(seen.outputs[0], out.inputs["Surface"])
    if SKY_FILE == SKY and globals().get("SKY_HIDES_MODEL"):   # the sky model drawing that cube (Black Ops) would hide it
        for o in SKY_OBJECTS:
            o.hide_render = o.hide_viewport = True


def setup_views():
    """Every 3D view framed on the map, its far clip beyond the map and its near clip at 10 cm
    (Blender's 1 cm to 1 km made coplanar surfaces z-fight in stripes seen from afar), the solid
    view showing the textures."""
    obs = [o for o in world_col.objects if o.type == "MESH" and o not in SKY_OBJECTS] + list(placed_col.objects)
    pts = [o.matrix_world @ Vector(c) for o in obs for c in o.bound_box]
    pts += [o.matrix_world.translation for o in props_col.objects]
    if not pts:
        return
    lo = Vector([min(p[i] for p in pts) for i in range(3)])
    hi = Vector([max(p[i] for p in pts) for i in range(3)])
    size = max((hi - lo).length, 10.0)
    for screen in bpy.data.screens:
        for area in screen.areas:
            for sp in area.spaces:
                if sp.type != "VIEW_3D":
                    continue
                sp.clip_start = 0.1
                sp.clip_end = max(sp.clip_end, 2.0 * size)
                sp.shading.color_type = "TEXTURE"
                if sp.region_3d is not None:
                    sp.region_3d.view_location = (lo + hi) / 2
                    sp.region_3d.view_distance = size * 0.6


setup_views()

SCENE_EXTRAS = DOC.get("scenes", [{}])[0].get("extras", {})


def fog_color(tree, lin, col, view):
    """the fog's colour along view (a direction socket): col, or drawn towards the fog's sun colour
    as the view nears the sun (extras.fog.linear: sun_color, sun_dir, sun_cos)"""
    N, L = tree.nodes, tree.links
    c0, c1 = lin["sun_cos"] if lin else (1.0, 1.0)
    mix = N.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    pick = lambda socks, ident: next(s for s in socks if s.identifier == ident)
    pick(mix.inputs, "A_Color").default_value = (*col, 1.0)
    pick(mix.inputs, "B_Color").default_value = (*([c * FOG_SCALE for c in lin["sun_color"]] if lin else col), 1.0)
    fac = pick(mix.inputs, "Factor_Float")
    fac.default_value = 0.0
    if abs(c0 - c1) > 1e-5:
        dot = N.new("ShaderNodeVectorMath")
        dot.operation = "DOT_PRODUCT"
        L.new(view, dot.inputs[0])
        dot.inputs[1].default_value = lin["sun_dir"]
        ramp = N.new("ShaderNodeMath")
        ramp.operation, ramp.use_clamp = "MULTIPLY_ADD", True
        L.new(dot.outputs["Value"], ramp.inputs[0])
        ramp.inputs[1].default_value, ramp.inputs[2].default_value = 1.0 / (c0 - c1), -c1 / (c0 - c1)
        L.new(ramp.outputs[0], fac)
    return pick(mix.outputs, "Result_Color")


def fog_sky(lin, col, start, half, hh):
    """The sky (the world's background) through the fog, as the game draws it: an infinite ray's
    opacity 1 - 2^(start / half - hh / (half sin(elevation))), whole below the horizon; the eye
    taken at base_height (the world's shader does not know its height)"""
    nt = scene.world.node_tree if scene.world is not None and scene.world.use_nodes else None
    bg = next((n for n in nt.nodes if n.type == "BACKGROUND" and n.inputs["Color"].is_linked), None) if nt else None
    if bg is None:
        return
    N, L = nt.nodes, nt.links
    src = bg.inputs["Color"].links[0].from_socket
    view = N.new("ShaderNodeTexCoord").outputs["Generated"]   # in a world: the ray's direction
    z = N.new("ShaderNodeSeparateXYZ")
    L.new(view, z.inputs[0])

    def m(op, *ins):
        n = N.new("ShaderNodeMath")
        n.operation = op
        for i, v in enumerate(ins):
            if isinstance(v, bpy.types.NodeSocket):
                L.new(v, n.inputs[i])
            else:
                n.inputs[i].default_value = v
        return n.outputs[0]

    depth = m("MAXIMUM", m("SUBTRACT", m("DIVIDE", hh / half, m("MAXIMUM", z.outputs[2], 1e-4)), start / half), 0.0)
    fac = m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", depth, -1.0)))
    mix = N.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    pick = lambda socks, ident: next(s for s in socks if s.identifier == ident)
    L.new(fac, pick(mix.inputs, "Factor_Float"))
    L.new(src, pick(mix.inputs, "A_Color"))
    L.new(fog_color(nt, lin, col, view), pick(mix.inputs, "B_Color"))
)PY"
R"PY(    L.new(pick(mix.outputs, "Result_Color"), bg.inputs["Color"])


def display_fog(nt, bsdf, fog, whole):
    """The fog (its group's node) on a lightmapped surface's emission, mixed as displayed; returns
    what the other surfaces sharing the material keep of the fog's own shader: 0 on a lightmapped one
    (and on all when whole)"""
    emit = bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission")
    light = emit.links[0].from_socket
    lit = nt.nodes.new("ShaderNodeAttribute")
    lit.attribute_name = "graywolf_lightmap"
    on = 1.0 if whole else fmath(nt, "GREATER_THAN", lit.outputs["Fac"], 0.5)
    c = color_power(nt, mix(nt, "RGBA", fog.outputs[0], color_power(nt, light, 1 / 2.2), color_power(nt, fog.outputs[1], 1 / 2.2)), 2.2)
    nt.links.new(mix(nt, "RGBA", on, light, c), emit)
    return fmath(nt, "SUBTRACT", 1.0, on)


def fade_multiply(nt, fog):
    """A multiply decal goes to white as the fog (its node group) covers what it darkens (Call of Duty
    2's lib/multiply_fog.hlsl: frame * (1 - (1 - colour) * fog factor), as displayed); what an
    additive one adds goes to nothing"""
    gn = nt.nodes.new("ShaderNodeGroup")
    gn.node_tree = fog
    glow = next((n for n in nt.nodes if n.type == "EMISSION" and n.inputs["Color"].is_linked), None)
    if glow is not None:
        clear = fmath(nt, "SUBTRACT", 1.0, gn.outputs[0])
        nt.links.new(vmath(nt, "SCALE", glow.inputs["Color"].links[0].from_socket, scale=clear), glow.inputs["Color"])
    tint = next((n for n in nt.nodes if n.type == "BSDF_TRANSPARENT" and n.inputs["Color"].is_linked), None)
    if tint is None:
        return
    c = color_power(nt, tint.inputs["Color"].links[0].from_socket, 1 / 2.2)
    nt.links.new(color_power(nt, mix(nt, "RGBA", gn.outputs[0], c, (1.0, 1.0, 1.0, 1.0)), 2.2), tint.inputs["Color"])


def apply_fog(f):
    """The game's height fog (extras.fog, game units) on every material but the sky's: a Mix
    Shader toward an emission of the fog colour (sRGB made linear, times FOG_SCALE) by the opacity
    max_opacity (1 - 2^-(max(0, d - start) / half_distance * density)), the density
    2^-((h - base_height) / half_height) averaged along the view ray (GrayWolf Fog); a see-through
    texel (its Principled alpha) is fogged as much as it shows. With extras.fog.linear (Black Ops),
    the game's own: a colour in linear light drawn towards the sun's, the opacity max_opacity
    (1 - min(1, 2^(start / half_distance - ln 2 d / half_distance * density))), and the sky's
    background fogged (fog_sky). With extras.fog.space "display" (Call of Duty 1, 2 and World at War):
    1 - 2^-((d - start) / half_distance) or (d - start) / (end - start), with a half_height Black
    Ops' opacity, the colours mixed as displayed
    (display_fog; a lit surface's, props the lamps light, in linear light: a near one). Returns the
    materials fogged."""
    u = SCALE
    start, half, hh, base, end = (float(f.get(k, 0.0)) * u for k in ("start", "half_distance", "half_height", "base_height", "end"))
    shown = f.get("space") == "display"
    if end <= start if shown and half <= 0 else half <= 0 or (hh <= 0 and not shown):
        return 0
    col = [((c + 0.055) / 1.055) ** 2.4 if c > 0.04045 else c / 12.92 for c in f.get("color", (0.5, 0.5, 0.5))]
    lin = f.get("linear")
    if shown:
        col = [c ** 2.2 for c in f["color"]]
    col = [c * FOG_SCALE for c in (lin["color"] if lin else col)]
    k = math.log(2.0) / hh if hh > 0 else 0.0
    g = bpy.data.node_groups.new("GrayWolf Fog", "ShaderNodeTree")
    g.interface.new_socket("Factor", in_out="OUTPUT", socket_type="NodeSocketFloat")
    N, L = g.nodes, g.links

    def m(op, a, b=None, c=None, clamp=False):
        n = N.new("ShaderNodeMath")
        n.operation, n.use_clamp = op, clamp
        for i, v in enumerate((a, b, c)):
            if v is None:
                continue
            if isinstance(v, bpy.types.NodeSocket):
                L.new(v, n.inputs[i])
            else:
                n.inputs[i].default_value = v
        return n.outputs[0]

    def z_of(v):
        n = N.new("ShaderNodeSeparateXYZ")
        L.new(v, n.inputs[0])
        return n.outputs[2]

    geo, camd = N.new("ShaderNodeNewGeometry"), N.new("ShaderNodeCameraData")
    d = camd.outputs["View Distance"]
    hp = z_of(geo.outputs["Position"])
    half = half or 1.0   # (a straight fog has none)
    hc = m("MULTIPLY_ADD", z_of(geo.outputs["Incoming"]), d, hp)   # the eye's height
    x = m("MULTIPLY", m("SUBTRACT", hp, hc), k)
    x = m("ADD", x, m("MULTIPLY", m("COMPARE", x, 0.0, 1e-3), 2e-3))   # (1 - e^-x) / x near 0
    mean = m("DIVIDE", m("SUBTRACT", 1.0, m("EXPONENT", m("MULTIPLY", x, -1.0))), x)
    dens = m("MULTIPLY", m("EXPONENT", m("MULTIPLY", m("SUBTRACT", hc, base), -k)), mean)
    if lin or shown:
        depth = m("MAXIMUM", m("MULTIPLY_ADD", m("MULTIPLY", d, math.log(2.0) / half), dens, -start / half), 0.0)
    else:
        depth = m("MULTIPLY", m("DIVIDE", m("MAXIMUM", m("SUBTRACT", d, start), 0.0), half), dens)
    fac = m("MULTIPLY", m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", depth, -1.0))), float(f.get("max_opacity", 1.0)), clamp=True)
    if shown and hh <= 0:
        fac = (m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", m("MAXIMUM", m("SUBTRACT", d, start), 0.0), -1.0 / half)), clamp=True) if end <= 0 else
               m("MULTIPLY_ADD", d, 1.0 / (end - start), -start / (end - start), clamp=True))
    go = N.new("NodeGroupOutput")
    L.new(fac, go.inputs[0])
    g.interface.new_socket("Color", in_out="OUTPUT", socket_type="NodeSocketColor")
    toward = N.new("ShaderNodeVectorMath")   # the view's direction: from the eye
    toward.operation = "SCALE"
    toward.inputs["Scale"].default_value = -1.0
    L.new(geo.outputs["Incoming"], toward.inputs[0])
    L.new(fog_color(g, lin, col, toward.outputs[0]), go.inputs[1])
    if lin:
        fog_sky(lin, col, start, half, hh)
    sky = {s.material for o in SKY_OBJECTS for s in o.material_slots if s.material is not None}
    done = 0
    lit = {row[0] for row in LIT}
    for mat in bpy.data.materials:
        # (a multiply decal: what it darkens is fogged already)
        if not mat.use_nodes or mat in sky or mat.get("greyhoundx_sky") or mat.get("graywolf_multiply"):
            if shown and mat.use_nodes and mat.get("graywolf_multiply"):
                fade_multiply(mat.node_tree, g)
            continue
        nt = mat.node_tree
        outs = [n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and (n.is_active_output or n.get("graywolf_reflection")) and n.inputs["Surface"].is_linked]
        if not outs:
            continue
        out = outs[0]
        gn = nt.nodes.new("ShaderNodeGroup")
        gn.node_tree = g
        gn.location = (out.location.x - 400, out.location.y - 300)
        em = nt.nodes.new("ShaderNodeEmission")
        nt.links.new(gn.outputs[1], em.inputs["Color"])
        em.location = (out.location.x - 400, out.location.y - 450)
        f_out = gn.outputs[0]
        bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
        a = bsdf.inputs["Alpha"] if bsdf is not None else None
        if a is not None and (a.is_linked or a.default_value < 1.0):
            mul = nt.nodes.new("ShaderNodeMath")
            mul.operation = "MULTIPLY"
            nt.links.new(f_out, mul.inputs[0])
            if a.is_linked:
                nt.links.new(a.links[0].from_socket, mul.inputs[1])
            else:
                mul.inputs[1].default_value = a.default_value
            f_out = mul.outputs[0]
        glow = next((n for n in nt.nodes if n.type == "EMISSION" and n is not em and n.inputs["Color"].is_linked), None)
        if shown and mat.get("graywolf_glow") and glow is not None:   # an unlit water: its colour fogged, as displayed
            c = color_power(nt, glow.inputs["Color"].links[0].from_socket, 1 / 2.2)
            nt.links.new(color_power(nt, mix(nt, "RGBA", gn.outputs[0], c, color_power(nt, gn.outputs[1], 1 / 2.2)), 2.2), glow.inputs["Color"])
            done += 1
            continue
        if shown and (mat in lit or mat.get("graywolf_unlit")):
            f_out = fmath(nt, "MULTIPLY", f_out, display_fog(nt, bsdf, gn, mat.get("graywolf_unlit") or MODEL_LIGHT and BAKED.get("whole")))
        for out in outs:   # (EEVEE's own output: sky_reflections)
            fogged = nt.nodes.new("ShaderNodeMixShader")
            fogged.location = (out.location.x - 200, out.location.y)
            nt.links.new(f_out, fogged.inputs[0])
            nt.links.new(out.inputs["Surface"].links[0].from_socket, fogged.inputs[1])
            nt.links.new(em.outputs[0], fogged.inputs[2])
            nt.links.new(fogged.outputs[0], out.inputs["Surface"])
        done += 1
    return done


def map_exposure_post(ev):
    """Black Ops II's display of a map's light in the compositor (Blender 5.0+), for the Standard view
    at 0 EV, as its post's pixel shader does (code_post_gfx): x = the linear scene colour x 2^ev, s =
    sqrt(x), above 0.75 s = 0.75 + 0.25 (1 - 2^(4.328085 - 5.77078 s)). Its bloom, and the colour table
    its vision set grades with, are left out. Returns whether it was made"""
    if not hasattr(scene, "compositing_node_group"):
        return False
    t = bpy.data.node_groups.new("GrayWolf exposure", "CompositorNodeTree")
    t.interface.new_socket("Image", in_out="OUTPUT", socket_type="NodeSocketColor")
    split, join = t.nodes.new("CompositorNodeSeparateColor"), t.nodes.new("CompositorNodeCombineColor")
    t.links.new(t.nodes.new("CompositorNodeRLayers").outputs["Image"], split.inputs["Image"])
    for k in range(3):
        s = fmath(t, "SQRT", fmath(t, "MULTIPLY", fmath(t, "MAXIMUM", split.outputs[k], 0.0), 2.0 ** ev))
        high = fmath(t, "MULTIPLY_ADD", fmath(t, "POWER", 2.0, fmath(t, "MULTIPLY_ADD", s, -5.77078, 4.328085)), -0.25, 1.0)
        over = fmath(t, "GREATER_THAN", s, 0.75)
        s = fmath(t, "MULTIPLY_ADD", fmath(t, "SUBTRACT", high, s), over, s)
        low = fmath(t, "MULTIPLY", s, 1.0 / 12.92)   # the display value made linear (sRGB) for the view
        curve = fmath(t, "POWER", fmath(t, "MULTIPLY_ADD", s, 1.0 / 1.055, 0.055 / 1.055), 2.4)
        t.links.new(fmath(t, "MULTIPLY_ADD", fmath(t, "SUBTRACT", curve, low), fmath(t, "GREATER_THAN", s, 0.04045), low), join.inputs[k])
    t.links.new(join.outputs["Image"], t.nodes.new("NodeGroupOutput").inputs[0])
    scene.compositing_node_group = t
    scene.render.use_compositing = True
    return True


def vision_post(post, name):
    """The vision set's post (extras.vision.post, the game's own passes as its reader computed them)
    in the compositor (Blender 5.0+, scene.compositing_node_group), for the Standard view at 0 EV:
    the tone curve on x = scale * the linear scene colour, y = sat(white * h(x)), the game's bloom
    (post.bloom: the frame blurred, remapped per channel, blurred again) added to x first; the film on that display value: per zone
    (dark, mid, light) c = lerp(y, 1 - l, bleach), sat(rows . (c, 1)), blended by l = luma . y;
    then the display value made linear (sRGB) for the view. Returns a summary, or None when this
    Blender's compositor is not the 5.0 one."""
    if not hasattr(scene, "compositing_node_group"):
        return None
    t = bpy.data.node_groups.new("GrayWolf vision", "CompositorNodeTree")
    t.interface.new_socket("Image", in_out="OUTPUT", socket_type="NodeSocketColor")
    N, L = t.nodes, t.links

    def m(op, a, b=None, c=None, clamp=False):
        n = N.new("ShaderNodeMath")
        n.operation, n.use_clamp = op, clamp
        for i, x in enumerate((a, b, c)):
            if x is None:
                continue
            if isinstance(x, bpy.types.NodeSocket):
                L.new(x, n.inputs[i])
            else:
                n.inputs[i].default_value = x
        return n.outputs[0]

    def channels(img):
        s = N.new("CompositorNodeSeparateColor")
        L.new(img, s.inputs["Image"])
)PY"
R"PY(        return [s.outputs[k] for k in range(3)]

    def combine(rgb):
        c = N.new("CompositorNodeCombineColor")
        for k in range(3):
            L.new(rgb[k], c.inputs[k]) if isinstance(rgb[k], bpy.types.NodeSocket) else None
        return c.outputs["Image"]

    def lerp(a, b, f):   # per channel
        return [m("MULTIPLY_ADD", m("SUBTRACT", b[k], a[k]), f, a[k]) for k in range(3)]

    def blur(img, sigma):
        """a Gaussian blur of sigma (a fraction of the frame's height): the node's size, its radius
        (3 sigma), follows the render's height through drivers"""
        b = N.new("CompositorNodeBlur")
        L.new(img, b.inputs["Image"])
        size = b.inputs["Size"]
        for k in range(2):
            try:
                fc = size.driver_add("default_value", k)
                d = fc.driver
                d.type = "SCRIPTED"
                for nm, path in (("h", "render.resolution_y"), ("p", "render.resolution_percentage")):
                    v = d.variables.new()
                    v.name, v.type = nm, "SINGLE_PROP"
                    v.targets[0].id_type, v.targets[0].id, v.targets[0].data_path = "SCENE", scene, path
                d.expression = "h * p / 100 * %.6g" % (3 * sigma)
            except (TypeError, AttributeError, RuntimeError):
                size.default_value[k] = scene.render.resolution_y * scene.render.resolution_percentage / 100 * 3 * sigma
        return b.outputs["Image"]

    img = N.new("CompositorNodeRLayers").outputs["Image"]
    y = channels(img)
    tone = post.get("tone")
    bloom = post.get("bloom") if tone else None
    if tone:   # the curve's input x = scale * the linear colour, the game's bloom added to it
        x = [m("MULTIPLY", m("MAXIMUM", y[k], 0.0), tone.get("scale", 1.0)) for k in range(3)]
        if bloom:
            pre = channels(blur(combine(x), bloom["pre_sigma"])) if bloom.get("pre_sigma", 0) > 0 else x
            r = []
            for k in range(3):
                b, v = bloom["break"][k], m("MULTIPLY", pre[k], bloom["input"], clamp=True)
                lo = m("POWER", m("MULTIPLY", v, 1.0 / b, clamp=True), bloom["lo_power"][k])
                hi = m("POWER", m("MULTIPLY_ADD", v, 1.0 / (1 - b), -b / (1 - b), clamp=True), bloom["hi_power"][k]) if b < 1 else 0.0
                r.append(m("MULTIPLY_ADD", lo, b, m("MULTIPLY", hi, 1 - b)) if b < 1 else m("MULTIPLY", lo, b))
            spread = channels(blur(combine(r), bloom["sigma"]))
            x = [m("MULTIPLY_ADD", spread[k], bloom["gain"][k], x[k]) for k in range(3)]
        A, B, C, D, E, F = tone["curve"]
        for k in range(3):
            num = m("MULTIPLY_ADD", x[k], m("MULTIPLY_ADD", x[k], A, C * B), D * E)
            den = m("MULTIPLY_ADD", x[k], m("MULTIPLY_ADD", x[k], A, B), D * F)
            y[k] = m("MULTIPLY", m("SUBTRACT", m("DIVIDE", num, den), E / F), tone.get("white", 1.0), clamp=True)
    elif "contrast" in (post.get("film") or {}):   # World at War: the display values its light was summed in
        y = [m("POWER", m("MAXIMUM", y[k], 0.0), 1 / 2.2, clamp=True) for k in range(3)]
    else:   # no curve: the buffer's own display value (the world shader's sqrt), clamped
        y = [m("SQRT", m("MAXIMUM", y[k], 0.0), clamp=True) for k in range(3)]
    film = post.get("film")
    if film and "contrast" in film:   # one ramp of tints by the luminance
        lw, c0, sat = film["luma"], film["contrast"], film["desaturation"]
        lum = m("MULTIPLY_ADD", y[2], lw[2], m("MULTIPLY_ADD", y[1], lw[1], m("MULTIPLY", y[0], lw[0])))
        tint = [m("MULTIPLY_ADD", lum, c0 * (film["light"][k] - film["dark"][k]), c0 * film["dark"][k]) for k in range(3)]
        y = [m("MULTIPLY_ADD", m("MULTIPLY_ADD", y[k], 1.0 - sat, m("MULTIPLY", lum, sat)), tint[k], film["bias"], clamp=True) for k in range(3)]
    elif film:
        lw = film.get("luma", [0.25, 0.5, 0.25])
        lum = m("MULTIPLY_ADD", y[2], lw[2], m("MULTIPLY_ADD", y[1], lw[1], m("MULTIPLY", y[0], lw[0])))
        inv = m("SUBTRACT", 1.0, lum)
        zones = []
        for z, rows in enumerate(film["rows"]):
            b = film.get("bleach", [0, 0, 0])[z]
            c = [m("MULTIPLY_ADD", m("SUBTRACT", inv, y[k]), b, y[k]) for k in range(3)] if b else y
            zones.append([m("MULTIPLY_ADD", c[2], r[2], m("MULTIPLY_ADD", c[1], r[1], m("MULTIPLY_ADD", c[0], r[0], r[3])), clamp=True)
                          for r in rows])
        zw = film["zones"]
        w_mid = m("MULTIPLY_ADD", lum, zw[0], zw[1], clamp=True)
        w_light = m("MULTIPLY_ADD", lum, zw[2], zw[3], clamp=True)
        y = lerp(lerp(zones[0], zones[1], w_mid), zones[2], w_light)
    out = combine(y)
    cs = N.new("CompositorNodeConvertColorSpace")   # the display value as the Standard view's linear
    try:
        cs.from_color_space, cs.to_color_space = "sRGB", "Linear Rec.709"
        L.new(out, cs.inputs["Image"])
        out = cs.outputs["Image"]
    except (TypeError, ValueError, KeyError):
        N.remove(cs)
        out = combine([m("POWER", s, 2.2) for s in channels(out)])
    L.new(out, N.new("NodeGroupOutput").inputs[0])
    scene.compositing_node_group = t
    scene.render.use_compositing = True
    return "vision %s: %s, %s, film %s" % (name, "bloom (gain %.3g)" % bloom["gain"][1] if bloom else "no bloom", "tone curve (white %.3g)" % tone.get("white", 1.0) if tone else "no tone curve",
                                              ("%d zones" % len(film["rows"]) if "rows" in film else "on") if film else "off")


# the defaults by what lights the map (LIGHT_SOURCE): the world's light in EEVEE and in Cycles, the
# exposure (EV; None: lightmap_ev), the view's look (VIEW_LOOK). Measured on Kino, mp_nuked,
# nuketown, zm_theater (2026-12-18): Black Ops III keeps its world (without it, zm_theater's interior
# went 25% to 60% near-black); the lightmapped games get AgX's contrast look (their own S-curve)
LOOK = {"baked": (1.0, 1.0, 0.0, None), "lightmap_world": (0.25, 0.0, None, "AgX - Punchy"),
        "lightmap_tangent": (0.25, 0.0, None, "AgX - Punchy"), "none": (1.0, 1.0, 0.0, None)}


def lightmap_ev():
    """half a metering of the lightmaps' median light: 0.5 * log2(1 / median), within -2 and 0 EV: a bright
    map is darkened (mp_nuked, median 1.44: -0.3; nuketown, 2.27: -0.6), a dark one is left dark (Kino,
    0.25: 0; +1 made its theatre a lit hall)"""
    median = lightmap_median()
    return round(max(-2.0, min(0.0, 0.5 * math.log2(1.0 / median))), 1) if median > 0 else 0.0


def world_light(k_eevee, k_cycles):
    """the world seen by the camera (and Cycles' reflections) as it is, lighting the rest k times
    as much: two World Output nodes, one for each engine"""
    w = scene.world
    nt = w.node_tree if w is not None and w.use_nodes else None
    out = next((n for n in nt.nodes if n.type == "OUTPUT_WORLD" and n.is_active_output), None) if nt else None
    if out is None or not out.inputs["Surface"].is_linked or (k_eevee >= 1 and k_cycles >= 1):
        return False
    src = out.inputs["Surface"].links[0].from_socket
    path = nt.nodes.new("ShaderNodeLightPath")
    black = nt.nodes.new("ShaderNodeBackground")
    black.inputs["Strength"].default_value = 0.0
    seen = nt.nodes.new("ShaderNodeMath")   # Cycles: the camera's and the reflections' rays
    seen.operation = "MAXIMUM"
    nt.links.new(path.outputs["Is Camera Ray"], seen.inputs[0])
    nt.links.new(path.outputs["Is Glossy Ray"], seen.inputs[1])
    for target, k, fac, o in (("CYCLES", k_cycles, seen.outputs[0], out), ("EEVEE", k_eevee, path.outputs["Is Camera Ray"], None)):
        dim = nt.nodes.new("ShaderNodeMixShader")   # k times the world
        dim.inputs[0].default_value = max(0.0, min(1.0, k))
        nt.links.new(black.outputs[0], dim.inputs[1])
        nt.links.new(src, dim.inputs[2])
        mix = nt.nodes.new("ShaderNodeMixShader")
        nt.links.new(fac, mix.inputs[0])
        nt.links.new(dim.outputs[0], mix.inputs[1])
        nt.links.new(src, mix.inputs[2])
        o = o or nt.nodes.new("ShaderNodeOutputWorld")
        o.target = target
        nt.links.new(mix.outputs[0], o.inputs["Surface"])
    return True


def link_baked_emitters():
    """Cycles light linking: a lightmapped surface's emission lights the props and what has no
    lightmap; a map baked on everything (baked) has its emission light nothing"""
    sky = set(SKY_OBJECTS)
    obs = [o for o in top.all_objects if o.type == "MESH" and o not in sky and o.name in bpy.context.view_layer.objects]
    if LIGHT_SOURCE == "baked":
        emitters, receivers = obs, []
    else:
        lit = [o for o in obs if o.users_collection and world_col in o.users_collection and "graywolf_lightmap" in o.data.attributes]
        emitters, receivers = lit, [o for o in obs if o not in set(lit)]
    rc = bpy.data.collections.new("GrayWolf baked light receivers")   # in no scene: only named by the linking
    for o in receivers:
        rc.objects.link(o)
    for o in emitters:
        o.light_linking.receiver_collection = rc
    return len(emitters), len(receivers)


def sky_levels():
    """the sky's panorama (SKY) as it is and averaged over 128 x 64 and 32 x 16 texels (the game reads
    its 128-texel cubes at level 4 - 4 gloss), and its mean brightness above the horizon; None without one"""
    if not SKY_FILE or SKY_FILE != SKY:
        return None
    src = bpy.data.images.load(os.path.join(DIR, SKY), check_existing=True)
    w, h = src.size
    if w < 128 or h < 64:
        return None
    px = np.empty(w * h * 4, np.float32)
    src.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)[:, :, :3]
    out = [src]
    for tw, th in ((128, 64), (32, 16)):
        ys, xs = np.arange(th) * h // th, np.arange(tw) * w // tw
        a = np.add.reduceat(np.add.reduceat(px, ys, 0), xs, 1)
        a /= (np.diff(np.append(ys, h))[:, None] * np.diff(np.append(xs, w))[None, :])[:, :, None]
        im = bpy.data.images.new("GrayWolf sky %d" % tw, tw, th, float_buffer=True)
        im.pixels.foreach_set(np.concatenate((a, np.ones((th, tw, 1), np.float32)), 2).astype(np.float32).ravel())
        im.pack()
        out.append(im)
    up = np.cos((np.arange(h) + 0.5) / h * np.pi - np.pi / 2) * (np.arange(h) >= h // 2)   # by solid angle, rows from the bottom
    mean = float((px @ np.array([0.2126, 0.7152, 0.0722], np.float32)).mean(1) @ up / up.sum())
    return out, max(mean, 1e-4)


def sky_reflection_group(levels, mean):
    """the node group 'GrayWolf sky reflection', as Black Ops II's lit shaders reflect their cube (g the
    gloss): cube x sat(F0 (0.75 + 0.25 g - a) + a), a = 1.0417 g min(2^(-9.28 n.v), 0.475 g) + 0.0182 g -
    0.0156, times the light at the surface over the cube's. The sky stands for the cubes captured
    nearby: above the horizon its mean is brought to theirs, 0.90 of their place's light, and below
    it a grey 0.42 of it stands for the ground they see (the means of four maps' medians, 85 cubes)"""
    ng = bpy.data.node_groups.new("GrayWolf sky reflection", "ShaderNodeTree")
    for name, kind in (("Normal", "Vector"), ("Roughness", "Float"), ("F0", "Color"), ("Light", "Color")):
        ng.interface.new_socket(name, in_out="INPUT", socket_type="NodeSocket" + kind)
    ng.interface.new_socket("Reflection", in_out="OUTPUT", socket_type="NodeSocketColor")
    gi, go = ng.nodes.new("NodeGroupInput"), ng.nodes.new("NodeGroupOutput")
    N, rough = gi.outputs["Normal"], fmath(ng, "MAXIMUM", gi.outputs["Roughness"], 0.05)
    # the gloss back from the roughness (materials.py's roughness_of: r^4 = 2 / (2^(13 g) + 2))
    g = fmath(ng, "MAXIMUM", fmath(ng, "SUBTRACT", fmath(ng, "DIVIDE", 2.0, fmath(ng, "POWER", rough, 4.0)), 2.0), 1.0)
    g = fmath(ng, "DIVIDE", fmath(ng, "LOGARITHM", g, 2.0), 13.0, clamp=True)
    dull = fmath(ng, "SUBTRACT", 1.0, g)
    eye = ng.nodes.new("ShaderNodeNewGeometry").outputs["Incoming"]
    toward = vmath(ng, "REFLECT", vmath(ng, "MULTIPLY", eye, (-1.0, -1.0, -1.0)), N)
    seen = []
)PY"
R"PY(    for im in levels:
        e = ng.nodes.new("ShaderNodeTexEnvironment")
        e.image = im
        ng.links.new(toward, e.inputs["Vector"])
        seen.append(e.outputs["Color"])
    c = mix(ng, "RGBA", fmath(ng, "MULTIPLY", dull, 2.0, clamp=True), seen[0], seen[1])
    c = mix(ng, "RGBA", fmath(ng, "MULTIPLY_ADD", dull, 2.0, -1.0, clamp=True), c, seen[2])
    c = vmath(ng, "SCALE", c, scale=0.90 / mean)
    z = ng.nodes.new("ShaderNodeSeparateXYZ")
    ng.links.new(toward, z.inputs[0])
    c = mix(ng, "RGBA", fmath(ng, "MULTIPLY_ADD", z.outputs["Z"], 10.0, 0.5, clamp=True), (0.42, 0.42, 0.42, 1.0), c)
    dot = ng.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    ng.links.new(eye, dot.inputs[0])
    ng.links.new(N, dot.inputs[1])
    nv = fmath(ng, "MAXIMUM", dot.outputs["Value"], 0.0)
    edge = fmath(ng, "MINIMUM", fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY", nv, -9.28)), fmath(ng, "MULTIPLY", g, 0.475))
    bias = fmath(ng, "MULTIPLY_ADD", fmath(ng, "MULTIPLY", g, 1.041667), edge, fmath(ng, "MULTIPLY_ADD", g, 0.018229, -0.015625))
    scale = fmath(ng, "SUBTRACT", fmath(ng, "MULTIPLY_ADD", g, 0.25, 0.75), bias)
    bw = ng.nodes.new("ShaderNodeRGBToBW")
    ng.links.new(gi.outputs["Light"], bw.inputs[0])
    f = vmath(ng, "ADD", vmath(ng, "SCALE", gi.outputs["F0"], scale=scale), vmath(ng, "SCALE", (1.0, 1.0, 1.0), scale=bias))
    f = vmath(ng, "MINIMUM", vmath(ng, "MAXIMUM", f, (0.0, 0.0, 0.0)), (1.0, 1.0, 1.0))
    ng.links.new(vmath(ng, "SCALE", vmath(ng, "MULTIPLY", c, f), scale=bw.outputs[0]), go.inputs[0])
    return ng


def sky_reflections():
    """EEVEE lights and mirrors with one capture of the world: dark, so as not to light what the
    lightmaps and the light grid light, it left glass, chrome and paint without a reflection. The
    sky's is added to each material showing baked light, on an output of EEVEE's own (Cycles'
    reflections see the world: world_light). Returns the materials done"""
    levels = sky_levels() if LIT else None
    if levels is None:
        return 0
    group, done = sky_reflection_group(*levels), 0
    for mat, light, placed in LIT:
        nt = mat.node_tree
        bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
        out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
        if bsdf is None or out is None or not out.inputs["Surface"].is_linked or mat.get("graywolf_multiply"):
            continue

        def value(name):
            s = bsdf.inputs[name]
            return s.links[0].from_socket if s.is_linked else s.default_value
        level = value("Specular IOR Level") if "Specular IOR Level" in bsdf.inputs else 0.5
        if isinstance(level, float) and level == 0.0:   # a water's: its own panorama is its whole reflection
            continue
        metal, alpha = value("Metallic"), value("Alpha")
        f0 = vmath(nt, "SCALE", (0.08, 0.08, 0.08), scale=level)
        if placed is not None:
            light = vmath(nt, "ADD", light, placed)
        if not isinstance(metal, float) or metal > 0:
            emit = (bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission")).links[0].from_node   # base x light
            base = emit.inputs[0]
            f0 = mix(nt, "RGBA", metal, f0, base.links[0].from_socket if base.is_linked else rgba(base.default_value))
        g = nt.nodes.new("ShaderNodeGroup")
        g.node_tree = group
        nt.links.new(mapped_normal(nt, bsdf)[0], g.inputs["Normal"])
        for name, v in (("Roughness", value("Roughness")), ("F0", f0), ("Light", light)):
            feed(nt, g.inputs[name], v)
        if mat.get("graywolf_film"):
            bsdf.inputs["Specular IOR Level"].default_value = 0.0
        em = nt.nodes.new("ShaderNodeEmission")
        nt.links.new(g.outputs[0], em.inputs["Color"])
        feed(nt, em.inputs["Strength"], alpha)
        add = nt.nodes.new("ShaderNodeAddShader")
        nt.links.new(out.inputs["Surface"].links[0].from_socket, add.inputs[0])
        nt.links.new(em.outputs[0], add.inputs[1])
        own = nt.nodes.new("ShaderNodeOutputMaterial")
        own.target = "EEVEE"
        own["graywolf_reflection"] = True
        own.location = (out.location.x, out.location.y - 250)
        nt.links.new(add.outputs[0], own.inputs["Surface"])
        for s in ("Displacement",):
            if out.inputs[s].is_linked:
                nt.links.new(out.inputs[s].links[0].from_socket, own.inputs[s])
        done += 1
    return done


def render_look():
    """the world's light (WORLD_LIGHT), Cycles' light linking and sampling, EEVEE's shadows, the
    exposure (EXPOSURE_EV) and the texture filtering (ANISOTROPIC); one summary line"""
    k_e, k_c, ev, look = LOOK.get(LIGHT_SOURCE, LOOK["none"])
    if MODEL_LIGHT and BAKED_LIGHT and LIGHT_SOURCE != "none":   # the light grid lights the props: the world's stand-in goes
        k_e = 0.0
        if WORLD_LIGHT is None and game_sun() and not game_sun().get("live"):   # Black Ops II: the formula and its scale are that game's
            print("GrayWolf: the sky reflected by %d materials (EEVEE)" % sky_reflections())
    if LIGHT_SOURCE != "none" and WORLD_LIGHT is not None:
        k_e, k_c = (tuple(WORLD_LIGHT) * 2)[:2] if isinstance(WORLD_LIGHT, (tuple, list)) else (WORLD_LIGHT, WORLD_LIGHT)
    if LIGHT_SOURCE == "none":
        k_e = k_c = 1.0
    world = world_light(float(k_e), float(k_c))
    linked = (link_baked_emitters() if LIGHTMAP_LIGHTS_PROPS and LIGHT_SOURCE != "none" and not (MODEL_LIGHT and BAKED_LIGHT)
              and "light_linking" in bpy.types.Object.bl_rna.properties else None)
    c = getattr(scene, "cycles", None)
    if c is not None:   # Cycles' sampling for many lights and emitters (the light tree), denoised
        c.use_light_tree = True
        c.use_adaptive_sampling = True
        c.adaptive_threshold = 0.02
        c.samples = 256
        c.use_denoising = True
        c.use_preview_denoising = True
    e = scene.eevee
    pool = None
    if "shadow_pool_size" in e.bl_rna.properties:   # 4.2+: the largest pool (5.2: 2 GB)
        pool = max((i.identifier for i in e.bl_rna.properties["shadow_pool_size"].enum_items), key=int)
        e.shadow_pool_size = pool
    shadowed = sum(1 for o in scene.objects if o.type == "LIGHT" and o.data.use_shadow)
    if hasattr(e, "shadow_resolution_scale"):   # many shadowed lights: coarser shadow maps fit the pool
        e.shadow_resolution_scale = 1.0 if shadowed <= 64 else 0.5 if shadowed <= 256 else 0.25
    fogged = apply_fog(SCENE_EXTRAS["fog"]) if FOG and SCENE_EXTRAS.get("fog") else 0
    vis = SCENE_EXTRAS.get("vision", {}).get("post") if VISION and SCENE_EXTRAS.get("vision") else None
    post = vision_post(vis, SCENE_EXTRAS["vision"].get("name", "")) if vis else None
    if vis and post is None:
        print("GrayWolf: the map's vision set (its tone curve and film) needs Blender 5.0's compositor: left out")
    if post:   # the game's own post on the scene's linear light: the Standard view shows its display values
        scene.view_settings.view_transform = "Standard"
        look, ev = "None", 0.0
    elif SCENE_EXTRAS.get("view_transform"):   # the game's own choice: lit in display space, it needs no tone curve
        scene.view_settings.view_transform = SCENE_EXTRAS["view_transform"]
        look, ev = "None", 0.0
    if ev is None and BAKED_LIGHT and LIGHT_SOURCE != "none" and "exposure" in (SCENE_EXTRAS.get("vision") or {}):
        ev = SCENE_EXTRAS["vision"]["exposure"]   # the map's own (Modern Warfare II and III: its vision file's middle EV)
        print("GrayWolf: the map's own exposure (its vision file), %+.2f EV" % ev)
    own = ev is None and game_sun()   # the game's own exposure of the map, else a metering
    if ev is None:
        ev = -own["exposure"] if own else lightmap_ev()
    ev = float(EXPOSURE_EV) if EXPOSURE_EV is not None else ev
    if own:
        scene.view_settings.view_transform, look = "Standard", "None"
        print("GrayWolf: the map's own exposure, %+.2f EV" % ev)
        if map_exposure_post(ev):
            ev = 0.0
    scene.view_settings.exposure = ev
    look = VIEW_LOOK if VIEW_LOOK is not None else look
    try:   # a look of the scene's view transform (AgX, Blender 4.0+); None, or one it lacks: left as it is
        if look is not None:
            scene.view_settings.look = look
    except (TypeError, ValueError):
        pass
    look = scene.view_settings.look
    sysp = bpy.context.preferences.system
    aniso = sysp.anisotropic_filter
    if aniso != "FILTER_16" and (ANISOTROPIC is True or (ANISOTROPIC == "auto" and bpy.app.background)):
        dirty = bpy.context.preferences.is_dirty
        sysp.anisotropic_filter = "FILTER_16"
        bpy.context.preferences.is_dirty = dirty   # for this session: not saved with the preferences
        aniso = "FILTER_16 (this session)"
    elif aniso != "FILTER_16":
        print("GrayWolf: textures seen at a grazing angle are blurred by Blender's anisotropic filtering (%s): "
              "Edit > Preferences > Viewport > Texture > Anisotropic Filtering 16x sharpens them" % aniso)
    print("GrayWolf: look: light %s, world light %s (EEVEE %.2g, Cycles %.2g), light linking %s, exposure %+.2g EV, "
          "view %s / %s, shadow pool %s MB, shadowed lights %d (resolution scale %s), anisotropic %s" % (
              LIGHT_SOURCE, "camera-only" if world else "unchanged", k_e, k_c,
              "%d emitters -> %d receivers" % linked if linked else "off", ev,
              scene.view_settings.view_transform, look, pool, shadowed,
              getattr(e, "shadow_resolution_scale", "-"), aniso))
    if fogged or vis:
        print("GrayWolf: look: fog on %d materials (colour x %.2g), %s" % (fogged, FOG_SCALE, post or "no vision post"))


render_look()


# ---- map cells made editable on demand (GN instances are not selectable one by one, a world cell
# holds every surface of its few metres): Object > GrayWolf: Make selection editable (props as one
# object per placement, world as one object per piece), Object > GrayWolf: Realize placements,
# greyhoundx_realize(); the text block greyhoundx_realize.py registers them when the .blend opens
# (if scripts may run).
REALIZE_CODE = r'''
import bpy
import numpy as np
from mathutils import Euler, Matrix, Vector


def is_scatter(ob):
    return (ob is not None and ob.type == "MESH" and "model" in ob.data.attributes
            and any(m.type == "NODES" for m in ob.modifiers))


def scatter_models(ob):
    """{number: model object}: the children of the models collection a cell's node group instances"""
    for m in ob.modifiers:
        if m.type == "NODES" and m.node_group and "Collection Info" in m.node_group.nodes:
            c = m.node_group.nodes["Collection Info"].inputs["Collection"].default_value
            if c is None:
                return {}
            return {ch["greyhoundx_index"]: ch.objects[0] for ch in c.children
                    if "greyhoundx_index" in ch and len(ch.objects)}
    return {}


def values(a, prop, width):
    v = np.empty(len(a.data) * width, np.float32 if prop != "value" or a.data_type != "INT" else np.int32)
    a.data.foreach_get(prop, v)
    return v.reshape(-1, width) if width > 1 else v


def placements(ob):
    """the cell's placements in world space, and each one's model number"""
    A = ob.data.attributes
    model = values(A["model"], "value", 1)
    if "placement" in A:
        local = [Matrix(m.reshape(4, 4).T.tolist()) for m in values(A["placement"], "value", 16)]
    else:   # Blender before 4.2: position, Euler rotation, scale
        co = np.empty(len(ob.data.vertices) * 3, np.float32)
        ob.data.vertices.foreach_get("co", co)
        local = [Matrix.LocRotScale(Vector(p), Euler(r), Vector(s)) for p, r, s in
                 zip(co.reshape(-1, 3), values(A["rotation"], "vector", 3), values(A["scale"], "vector", 3))]
)PY"
R"PY(    return [ob.matrix_world @ m for m in local], model


def keep_only(ob, keep):
    """the cell's points reduced to the indices in keep (the object removed when none is left)"""
    old = ob.data
    if not keep:
        bpy.data.objects.remove(ob)
        bpy.data.meshes.remove(old)
        return
    k = np.array(keep)
    co = np.empty(len(old.vertices) * 3, np.float32)
    old.vertices.foreach_get("co", co)
    new = bpy.data.meshes.new(old.name)
    new.vertices.add(len(k))
    new.vertices.foreach_set("co", co.reshape(-1, 3)[k].ravel())
    for a in old.attributes:
        if a.name.startswith(".") or a.name == "position" or a.domain != "POINT":
            continue
        prop, width = {"INT": ("value", 1), "FLOAT_VECTOR": ("vector", 3), "FLOAT4X4": ("value", 16)}.get(a.data_type, (None, 0))
        if prop:
            v = values(a, prop, width)
            new.attributes.new(a.name, a.data_type, "POINT").data.foreach_set(prop, v[k].ravel())
    ob.data = new
    bpy.data.meshes.remove(old)


def region_test(box=None, planes=None):
    """inside(points: N x 3, world space) -> bool mask: an axis-aligned box (min corner, max corner),
    or a view's clipping planes (a, b, c, d), inside where a x + b y + c z + d > 0 (Alt+B's region)"""
    if planes is not None:
        P = np.array([tuple(p) for p in planes if Vector(tuple(p)[:3]).length > 0], np.float64).reshape(-1, 4)
        return lambda pts: (np.asarray(pts, np.float64).reshape(-1, 3) @ P[:, :3].T + P[:, 3] > 0).all(axis=1)
    lo, hi = np.asarray(box[0], np.float64), np.asarray(box[1], np.float64)
    return lambda pts: ((np.asarray(pts, np.float64).reshape(-1, 3) >= lo) &
                        (np.asarray(pts, np.float64).reshape(-1, 3) <= hi)).all(axis=1)


def _target(ob, collection):
    """where the objects made from ob go: the named collection (made at the scene's root), else ob's own"""
    if collection is None:
        return ob.users_collection[0] if ob.users_collection else bpy.context.scene.collection
    out = bpy.data.collections.get(collection)
    if out is None:
        out = bpy.data.collections.new(collection)
        bpy.context.scene.collection.children.link(out)
    return out


def _realize_take(ob, inside):
    models = scatter_models(ob)
    if not models:
        return models, [], [], []
    mats, model = placements(ob)
    ok = np.array([int(k) in models for k in model], bool)
    if inside is not None and len(mats):
        ok &= inside(np.array([tuple(m.translation) for m in mats], np.float64))
    return models, mats, model, [int(i) for i in np.nonzero(ok)[0]]


def greyhoundx_realize(objects=None, box=None, collection=None, inside=None):
    """Real objects for GrayWolf's Geometry Nodes placements: every placement of the cells given
    (default: the selected ones), or, with box = (min corner, max corner) in world space or inside
    (a region_test), those of every cell inside it. They leave the cell (no double), share their
    model's mesh and go to the cell's collection (or the collection named). Returns the new objects."""
    scene = bpy.context.scene
    if box is not None and inside is None:
        inside = region_test(box=box)
    if objects is None:
        objects = ([o for o in scene.objects if is_scatter(o)] if inside is not None else
                   [o for o in bpy.context.selected_objects if is_scatter(o)])
    made = []
    for ob in [o for o in objects if is_scatter(o)]:
        models, mats, model, take = _realize_take(ob, inside)
        out = _target(ob, collection)
        for i in take:
            src = models[int(model[i])]
            r = bpy.data.objects.new(src.name, src.data)
            r.matrix_world = mats[i]
            r["graywolf_placement"] = True
            out.objects.link(r)
            made.append(r)
        if take:
            chosen = set(take)
            keep_only(ob, [i for i in range(len(mats)) if i not in chosen])
    return made


# ---- world cells (world_<x>_<y>) cut into pieces: each connected part of a cell's surfaces
# (inside the region, by the centre of its faces) one object, the materials shared
def is_world(ob):
    return ob is not None and ob.type == "MESH" and bool(ob.get("graywolf_world"))


_ATTR = {"FLOAT": ("value", 1, np.float32), "INT": ("value", 1, np.int32), "BOOLEAN": ("value", 1, bool),
         "INT8": ("value", 1, np.int8), "FLOAT_VECTOR": ("vector", 3, np.float32),
         "FLOAT2": ("vector", 2, np.float32), "FLOAT_COLOR": ("color", 4, np.float32),
         "BYTE_COLOR": ("color_srgb", 4, np.float32), "INT32_2D": ("value", 2, np.int32),
         "QUATERNION": ("value", 4, np.float32), "FLOAT4X4": ("value", 16, np.float32)}
_SKIP = {"position", "material_index", "custom_normal"}   # custom normals: set from the corners'


def read_mesh(ob):
    """ob's mesh as arrays (faces, corners, attributes, corner normals, centres in world space)"""
    me = ob.data
    nv, nl, nf = len(me.vertices), len(me.loops), len(me.polygons)
    d = {"me": me, "co": np.empty(nv * 3, np.float32), "vi": np.empty(nl, np.int32),
         "ls": np.empty(nf, np.int32), "lt": np.empty(nf, np.int32), "mi": np.empty(nf, np.int32)}
    me.vertices.foreach_get("co", d["co"])
    d["co"] = d["co"].reshape(-1, 3)
    me.loops.foreach_get("vertex_index", d["vi"])
    me.polygons.foreach_get("loop_start", d["ls"])
    me.polygons.foreach_get("loop_total", d["lt"])
    me.polygons.foreach_get("material_index", d["mi"])
    d["attrs"] = []
    for a in me.attributes:
        if a.name.startswith(".") or a.name in _SKIP or a.domain not in ("POINT", "CORNER", "FACE"):
            continue
        spec = _ATTR.get(a.data_type)
        if spec is None:
            continue
        prop, w, dt = spec
        v = np.empty(len(a.data) * w, dt)
        try:
            a.data.foreach_get(prop, v)
        except (AttributeError, TypeError, RuntimeError):
            if prop != "color_srgb":
                continue
            prop = "color"
            a.data.foreach_get(prop, v)
        d["attrs"].append((a.name, a.data_type, a.domain, prop, v.reshape(-1, w) if w > 1 else v))
    cn = np.empty(nl * 3, np.float32)
    if hasattr(me, "corner_normals"):   # 4.1+
        me.corner_normals.foreach_get("vector", cn)
    else:
        me.calc_normals_split()
        me.loops.foreach_get("normal", cn)
    d["cn"] = cn.reshape(-1, 3)
    d["custom"] = bool(me.has_custom_normals)
    mw = np.array(ob.matrix_world, np.float64)
    loops, starts = _corners(d, np.arange(nf))
    sums = np.add.reduceat(d["co"][d["vi"][loops]].astype(np.float64), starts) if nf else np.zeros((0, 3))
    d["world"] = (sums / np.maximum(d["lt"], 1)[:, None]) @ mw[:3, :3].T + mw[:3, 3]   # face centres
    return d


def _corners(d, faces):
    lt = d["lt"][faces]
    starts = np.cumsum(lt) - lt
    return np.repeat(d["ls"][faces] - starts, lt) + np.arange(int(lt.sum())), starts


def loose_parts(d, faces):
    """each face's part number (faces sharing a vertex are one part), for the faces given"""
    loops, starts = _corners(d, faces)
    a = np.repeat(d["vi"][d["ls"][faces]], d["lt"][faces])
    b = d["vi"][loops]
    parent = np.arange(len(d["co"]))
    while True:
        pa, pb = parent[a], parent[b]
        if (pa == pb).all():
            break
        low = np.minimum(pa, pb)
        np.minimum.at(parent, pa, low)
        np.minimum.at(parent, pb, low)
        while True:
            pp = parent[parent]
            if (pp == parent).all():
                break
            parent = pp
    _, part = np.unique(parent[d["vi"][d["ls"][faces]]], return_inverse=True)
    return part.ravel()


def build_part(d, faces, name, offset):
    """a new mesh of the faces given, its vertices moved by -offset"""
    loops, starts = _corners(d, faces)
    used, inv = np.unique(d["vi"][loops], return_inverse=True)
    me = bpy.data.meshes.new(name)
    me.vertices.add(len(used))
    me.vertices.foreach_set("co", (d["co"][used] - np.asarray(offset, np.float32)).astype(np.float32).ravel())
    me.loops.add(len(loops))
    me.loops.foreach_set("vertex_index", inv.ravel().astype(np.int32))
    me.polygons.add(len(faces))
    me.polygons.foreach_set("loop_start", starts.astype(np.int32))
    um, slot = np.unique(d["mi"][faces], return_inverse=True)
    src = d["me"].materials
    for m in um:
        me.materials.append(src[int(m)] if int(m) < len(src) else None)
    me.polygons.foreach_set("material_index", slot.ravel().astype(np.int32))
    for an, dtype, domain, prop, v in d["attrs"]:
        sel = {"POINT": used, "CORNER": loops, "FACE": faces}[domain]
        me.attributes.new(an, dtype, domain).data.foreach_set(prop, v[sel].ravel())
    me.update(calc_edges=True)
    if d["custom"]:
        if hasattr(me, "use_auto_smooth"):   # before 4.1
            me.use_auto_smooth = True
        me.normals_split_custom_set(d["cn"][loops])
    return me


SMALL_PART = 16   # faces: a part with fewer joins the others of its material


def split_world(ob, inside=None, collection=None, plan=False):
    """ob's faces inside the region (all without one) as one object per connected part (the small ones
    one per material), named after
    its material, its origin the part's centre; the rest stays in ob (removed when empty). With
    plan, only counts the parts. Returns the new objects (or the count)."""
    d = read_mesh(ob)
    nf = len(d["ls"])
    faces = np.arange(nf) if inside is None else np.nonzero(inside(d["world"]))[0]
    if len(faces) == 0:
        return 0 if plan else []
    part = loose_parts(d, faces)
    # the small parts (decals, trims: a few faces each, hundreds per cell) one object per material
    small = np.bincount(part)[part] < SMALL_PART
    if small.any():
        part = np.where(small, part.max() + 1 + d["mi"][faces], part)
        _, part = np.unique(part, return_inverse=True)
        part = part.ravel()
    if plan:
        return int(part.max()) + 1
    out = _target(ob, collection)
    made = []
    order = np.argsort(part, kind="stable")
    bounds = np.r_[0, np.nonzero(np.diff(part[order]))[0] + 1, len(order)]
    mw = ob.matrix_world
    for s, e in zip(bounds[:-1], bounds[1:]):
        f = faces[order[s:e]]
        loops, _ = _corners(d, f)
        pts = d["co"][d["vi"][loops]]
        centre = (pts.min(axis=0) + pts.max(axis=0)) / 2
        mat = d["me"].materials[int(d["mi"][f[0]])] if len(d["me"].materials) else None
        me = build_part(d, f, mat.name if mat else ob.name, centre)
        r = bpy.data.objects.new(me.name, me)
        r.matrix_world = mw @ Matrix.Translation(Vector(centre.tolist()))
        r["graywolf_piece"] = ob.name
        out.objects.link(r)
        made.append(r)
    rest = np.setdiff1d(np.arange(nf), faces)
    old = ob.data
    if len(rest) == 0:
        bpy.data.objects.remove(ob)
    else:
        ob.data = build_part(d, rest, old.name, (0.0, 0.0, 0.0))
    if old.users == 0:
        bpy.data.meshes.remove(old)
    return made


def make_editable(cells, inside=None, limit=5000, collection=None):
    """GrayWolf's map cells made editable: the props (props_<x>_<y>) as one object per placement,
    the world (world_<x>_<y>) as one object per connected piece, all of each cell or, with inside
    (a region_test), only what is in that region. Refused (ValueError) past limit new objects.
    Returns the new objects."""
    props = [o for o in cells if is_scatter(o)]
    world = [o for o in cells if is_world(o)]
    n = sum(len(_realize_take(o, inside)[3]) for o in props)
    n += sum(split_world(o, inside, plan=True) for o in world)
    if limit and n > limit:
        raise ValueError("%d objects would be made (limit %d): choose a smaller region" % (n, limit))
    made = greyhoundx_realize(objects=props, inside=inside, collection=collection) if props else []
    for o in world:
        made += split_world(o, inside, collection)
    return made


def view_clip_planes(context):
)PY"
R"PY(    """the Alt+B clipping region's planes of the 3D view (the one the operator runs in, else any)"""
    views = [getattr(context, "region_data", None)]
    for area in context.screen.areas if context.screen else []:
        for sp in area.spaces:
            if sp.type == "VIEW_3D":
                views.append(sp.region_3d)
    for rv in views:
        if rv is not None and getattr(rv, "use_clip_planes", False):
            return [tuple(p) for p in rv.clip_planes]
    return None


class GRAYWOLF_OT_make_editable(bpy.types.Operator):
    """Make the selected map cells editable: the props in them become one object per placed model
    (sharing its mesh), the world surfaces one object per connected piece. With an Alt+B clipping
    region, only what lies in that region, in any cell"""
    bl_idname = "graywolf.make_editable"
    bl_label = "GrayWolf: Make selection editable"
    bl_options = {"REGISTER", "UNDO"}
    region: bpy.props.EnumProperty(name="Region", items=[
        ("AUTO", "Automatic", "The Alt+B clipping region when the view has one, else the selected cells"),
        ("SELECTED", "Selected cells", "Everything in the selected cells (props_*, world_*)"),
        ("CLIP", "Clipping region (Alt+B)", "What lies inside the view's Alt+B region, in any cell"),
        ("BOUNDS", "Inside the selection's bounds", "What lies inside the bounds of the selected objects that are not cells (a cube)")])
    limit: bpy.props.IntProperty(name="Max new objects", default=5000, min=0,
                                 description="Refuse past this many new objects (0: no limit)")

    def execute(self, context):
        region = self.region
        planes = view_clip_planes(context) if region in ("AUTO", "CLIP") else None
        if region == "CLIP" and planes is None:
            self.report({"WARNING"}, "no clipping region in this view: Alt+B, then drag a box")
            return {"CANCELLED"}
        inside, cells = None, None
        if planes is not None:
            inside = region_test(planes=planes)
            cells = [o for o in context.visible_objects if is_scatter(o) or is_world(o)]
        elif region == "BOUNDS":
            boxes = [o for o in context.selected_objects if not (is_scatter(o) or is_world(o))]
            if not boxes:
                self.report({"WARNING"}, "select an object whose bounds enclose the region (a cube)")
                return {"CANCELLED"}
            pts = [o.matrix_world @ Vector(c) for o in boxes for c in o.bound_box]
            inside = region_test(box=([min(p[i] for p in pts) for i in range(3)], [max(p[i] for p in pts) for i in range(3)]))
            cells = [o for o in context.visible_objects if is_scatter(o) or is_world(o)]
        else:
            cells = [o for o in context.selected_objects if is_scatter(o) or is_world(o)]
            if not cells:
                self.report({"WARNING"}, "select map cells (props_*, world_*) first, e.g. with a box selection")
                return {"CANCELLED"}
        try:
            made = make_editable(cells, inside, self.limit)
        except ValueError as e:
            self.report({"ERROR"}, str(e))
            return {"CANCELLED"}
        for o in context.selected_objects:
            o.select_set(False)
        for o in made:
            o.select_set(True)
        if made:
            context.view_layer.objects.active = made[0]
        self.report({"INFO"}, "%d objects made editable" % len(made))
        return {"FINISHED"}


class GREYHOUNDX_OT_realize_placements(bpy.types.Operator):
    """Turn GrayWolf's Geometry Nodes placements into real, selectable objects: all those of the
    selected cells (props_<x>_<y>), or those inside the bounds of the other selected objects (a box)"""
    bl_idname = "greyhoundx.realize_placements"
    bl_label = "GrayWolf: Realize placements"
    bl_options = {"REGISTER", "UNDO"}
    mode: bpy.props.EnumProperty(items=[
        ("SELECTED", "Selected cells", "Every placement of the selected cells"),
        ("BOX", "Inside the selection's bounds", "Placements of any cell inside the bounds of the selected objects that are not cells")])

    def execute(self, context):
        if self.mode == "BOX":
            boxes = [o for o in context.selected_objects if not is_scatter(o)]
            if not boxes:
                self.report({"WARNING"}, "select an object whose bounds enclose the placements (a cube)")
                return {"CANCELLED"}
            pts = [o.matrix_world @ Vector(c) for o in boxes for c in o.bound_box]
            box = ([min(p[i] for p in pts) for i in range(3)], [max(p[i] for p in pts) for i in range(3)])
            made = greyhoundx_realize(box=box)
        else:
            made = greyhoundx_realize()
        for o in context.selected_objects:
            o.select_set(False)
        for o in made:
            o.select_set(True)
        self.report({"INFO"}, "%d placements realized" % len(made))
        return {"FINISHED"}


def _menu(self, context):
    self.layout.separator()
    self.layout.operator(GRAYWOLF_OT_make_editable.bl_idname, text="GrayWolf: Make selection editable")
    self.layout.operator_menu_enum(GREYHOUNDX_OT_realize_placements.bl_idname, "mode", text="GrayWolf: Realize placements")


def register():
    for cls in (GRAYWOLF_OT_make_editable, GREYHOUNDX_OT_realize_placements):
        try:
            bpy.utils.unregister_class(getattr(bpy.types, cls.__name__))
        except (AttributeError, RuntimeError):
            pass
        bpy.utils.register_class(cls)
    old = bpy.app.driver_namespace.get("greyhoundx_menu")
    if old:
        try:
            bpy.types.VIEW3D_MT_object.remove(old)
        except Exception:
            pass
    bpy.types.VIEW3D_MT_object.append(_menu)
    bpy.app.driver_namespace["greyhoundx_menu"] = _menu
    bpy.app.driver_namespace["greyhoundx_realize"] = greyhoundx_realize
    bpy.app.driver_namespace["graywolf_make_editable"] = make_editable


register()
'''
_txt = bpy.data.texts.get("greyhoundx_realize.py") or bpy.data.texts.new("greyhoundx_realize.py")
_txt.from_string(REALIZE_CODE)
_txt.use_module = True
_ns = {"__name__": "greyhoundx_realize"}
exec(compile(REALIZE_CODE, "greyhoundx_realize.py", "exec"), _ns)
greyhoundx_realize, make_editable, region_test = _ns["greyhoundx_realize"], _ns["make_editable"], _ns["region_test"]

HOWTO = """GrayWolf map - how to select a part of the map
1. Click picks one object; a box selection (drag, or B) picks only the map cells under it:
   world_<x>_<y> (walls, floors) and props_<x>_<y> (placed models), each a few metres wide.
2. Alt+B then drag a box: the view shows only that region (Alt+B again to show everything).
3. Numpad / (View > Local View): only the selected objects, / again to come back.
4. Object > GrayWolf: Make selection editable (or F3, "Make selection editable"): the props in
   the selected cells become one object per placed model, the world one object per piece, so each
   can be picked alone. With an Alt+B region, only what is inside it. Ctrl+Z undoes it.
5. The lights are hidden: the eye of the 'lights' collection shows them.
   A scriptable with states (an upgradable building's levels) is a collection under
   'scriptables', one per state: the highest level shown, the eye of another shows it.
   'hidden at start' holds what the game's scripts hide as the level starts (wrecks, rubble).
6. Python: greyhoundx_realize(box=((x0, y0, z0), (x1, y1, z1))) realizes the props in a box."""
_how = bpy.data.texts.get("GrayWolf map - how to") or bpy.data.texts.new("GrayWolf map - how to")
_how.from_string(HOWTO + "\n")

print("Greyhoundx: imported %s in %.1fs (meshes %.1fs, materials %.1fs): %d objects, %d world cells, %d instances "
      "of %d models in %d cells (%.0f m), %d lights (hidden in the viewport), %d empties, %d materials" % (
          GLB, time.time() - T0, SPENT["meshes"] - SPENT["materials"], SPENT["materials"], counts["objects"],
          counts["world"], counts["instances"], len(PROTOS), counts["cells"], CELL, counts["lights"],
          counts["empties"], len(MATERIALS_BY_INDEX)))
print(HOWTO)


def _report_howto():
    """the how-to's first line in the status bar and the Info editor (a script has no report of its own)"""
    class GRAYWOLF_OT_howto_report(bpy.types.Operator):
        bl_idname = "graywolf.howto_report"
        bl_label = "GrayWolf map how-to"
        bl_options = {"INTERNAL"}

        def execute(self, context):
            self.report({"INFO"}, "GrayWolf: map imported. Box select picks map cells; Alt+B clips a region; "
                                  "Object > GrayWolf: Make selection editable; Text Editor: 'GrayWolf map - how to'")
            return {"FINISHED"}
    try:
        bpy.utils.register_class(GRAYWOLF_OT_howto_report)
        bpy.ops.graywolf.howto_report()
    except Exception:
        pass


_report_howto()
)PY";
}
}
