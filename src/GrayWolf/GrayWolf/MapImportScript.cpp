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
# map gives its sun (SUN): its direct light and shadows, which the baked light leaves out. 0: no sun lamp
SUN_STRENGTH = float(globals().get("SUN_STRENGTH", 3.0))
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
        ch = [px[:, :, c] / np.float32(255.0) if fmt == 61 else np.maximum(px[:, :, c].view(np.int8).astype(np.float32), -127.0) / 127.0
              for c in range(k)]
    signed = fmt != 61
)PY"
R"PY(    ch = [c * 0.5 + 0.5 if signed else c for c in ch]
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
    preview judges it (AlphaRule.h): 2% of the texels clear, 80% clear or opaque; read on a copy
    scaled down to 256 texels a side."""
    if img is None or img.channels < 4 or img.size[0] == 0:
        return False
    small = img.copy()
    try:
        small.scale(min(256, img.size[0]), min(256, img.size[1]))
        px = np.empty(small.size[0] * small.size[1] * 4, np.float32)
        small.pixels.foreach_get(px)
        a = px[3::4]
        clear, solid = (a < 0.1).sum(), (a > 0.9).sum()
        return clear * 50 >= a.size and (clear + solid) * 5 >= a.size * 4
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
    return comb.outputs[0]


def normal_out(nt, bsdf, xy, flip_y, y):
    """Slopes (x, y) as Blender's tangent normal normalize(x, y, 1) (the node's normalise): OpenGL
    green (a DirectX map's y negated)."""
    c = vmath(nt, "MULTIPLY_ADD", xy, (0.5, 0.5 if flip_y else -0.5, 0.0), (0.5, 0.5, 1.0), y)
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.location = (-100, y)
    nt.links.new(c, nm.inputs["Color"])
    nt.links.new(nm.outputs[0], bsdf.inputs["Normal"])


def roughness_of(nt, m, value, y, vec=None, gloss_range=None, gloss_bias=2.0, gloss_sqrt=False):
    """A roughness map's channel; through the game's gloss curve when its range is known, the gloss g
    the channel (invert) or 1 - it (g = 1 - sqrt(1 - g) when gloss_sqrt, power p = 2^(lo + g (hi - lo)),
    GGX alpha^2 = 2 / (p + bias), roughness alpha^(1/2): Materials::RoughnessFromSample); else a gloss
    (invert) as 1 - it; no map: the value."""
    r = tex_node(nt, m, False, y, vec)
    if r is None:
        return value
    out = channel(nt, r, m.get("channel", "r"), y)
    if gloss_range and gloss_range[0] >= 0:
        if not m.get("invert"):
            out = one_minus(nt, out, y)
        if gloss_sqrt:
            out = one_minus(nt, fmath(nt, "SQRT", one_minus(nt, out, y), y=y), y)
        e = fmath(nt, "MULTIPLY_ADD", out, gloss_range[1] - gloss_range[0], gloss_range[0], y=y)
        p = fmath(nt, "POWER", 2.0, e, y=y)
        a = fmath(nt, "DIVIDE", 2.0, fmath(nt, "ADD", p, gloss_bias, y=y), y=y)
        return fmath(nt, "POWER", a, 0.25, y=y)
    return one_minus(nt, out, y) if m.get("invert") else out


def layered(nt, d, uv, base_rough):
    """The layers: each colour tinted by its alpha, on its UV set ("uv_set"), an upper layer over
    what is below by its mask or its vertex weight ("weight"), detail normals adding their xy to the
    base normal's (the sidecar's "layers", described in GrayWolf's MaterialDescription.h)."""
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
)PY"
R"PY(            tint = mix(nt, "RGBA", a.outputs["Alpha"], (1.0, 1.0, 1.0, 1.0), rgba(Ly.get("tint", [1, 1, 1])), y)
            c = vmath(nt, "MULTIPLY", a.outputs["Color"], tint, y=y)
        rv = Ly.get("roughness_value", -1.0)
        r = roughness_of(nt, Ly.get("roughness"), rv if rv >= 0 else base_rough, y - 200, luv)
        n = normal_xy(nt, Ly.get("normal"), y - 400, luv)
        n = (0.0, 0.0, 0.0) if n is None else vmath(nt, "SCALE", n, y=y - 400, scale=Ly.get("normal_scale", 1.0))
        if color is None or ("mask" not in Ly and "weight" not in Ly):
            color, rough, det = c, r, n
            continue
        if "weight" in Ly:   # the vertex's layer weight (LayerWeights G B A; "r1".."a1": LayerWeights1, layers 4 to 7)
            wt = str(Ly["weight"])
            wn = nt.nodes.new("ShaderNodeVertexColor")
            wn.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
            wn.location = (-700, y + 200)
            m = channel(nt, wn, wt[0], y + 200)
        else:
            mk = Ly["mask"]
            muv = vmath(nt, "MULTIPLY", flip_v(nt, uv, y), tuple(mk.get("uv_scale", [1, 1])) + (1.0,), y=y)
            mt = tex_node(nt, mk, False, y + 200, flip_v(nt, muv, y))
            m = channel(nt, mt, mk.get("channel", "r"), y + 200) if mt else 0.0
        color = mix(nt, "RGBA", m, color, c, y)
        rough = mix(nt, "FLOAT", m, rough, r, y - 200)
        det = mix(nt, "VECTOR", m, det, n, y - 400)
    return color, rough, det, first


def blended_layers(nt, d, uv, color, srgb):
    """The layers after the first over the colour by their "blend" (GrayWolf's Materials::Layer::
    Blend), c and a a layer's colour and alpha on its UV set, w its vertex weight: alpha
    lerp(below, c, a w), multiply below * lerp(1, c, w), test c where a w >= 0.5, add below + c a w.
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
        t = tex_node(nt, Ly.get("albedo"), srgb, y, own)
        if t is None:
            continue
        w = 1.0
        if "weight" in Ly:
            wt = str(Ly["weight"])
            wn = nt.nodes.new("ShaderNodeVertexColor")
            wn.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
            wn.location = (-700, y + 200)
            w = channel(nt, wn, wt[0], y + 200)
        aw = fmath(nt, "MULTIPLY", t.outputs["Alpha"], w, y=y + 100)
        c = t.outputs["Color"]
        if mode == "multiply":
            color = vmath(nt, "MULTIPLY", color, mix(nt, "RGBA", w, (1.0, 1.0, 1.0, 1.0), c, y), y=y)
            f = w
        elif mode == "add":
            color = vmath(nt, "ADD", color, vmath(nt, "SCALE", c, y=y, scale=aw), y=y)
            f = aw
        elif mode == "test":
            f = fmath(nt, "GREATER_THAN", aw, 0.4999, y=y + 100)
            color = mix(nt, "RGBA", f, color, c, y)
        else:   # alpha (and lerp: by the weight alone)
            f = aw if mode == "alpha" else w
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
        base = {(d.get(k) or {}).get("path") for k in of} - {None}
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
    """color_tint (rgb *= lerp(1, color, mask)), then tint (rgb *= G(u, v), v the game's v moved
    by scale * (2 * offset - 1)), as the preview draws them."""
    ct = d.get("color_tint")
    mt = tex_node(nt, ct.get("mask"), False, 700) if ct else None
    if mt is not None:
        m = channel(nt, mt, ct["mask"].get("channel", "r"), 700)
        color = vmath(nt, "MULTIPLY", color, mix(nt, "RGBA", m, (1.0, 1.0, 1.0, 1.0), rgba(ct.get("color", [1, 1, 1])), 700), y=700)
    t = d.get("tint")
    if not t or not t.get("path") or uv is None:
        return color
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(uv, sep.inputs[0])
    v = one_minus(nt, sep.outputs[1], 1100)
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


def sidecar_material(name, d, src):
    mat, nt, bsdf = new_material(name)
    L = nt.links
    base_rough = d.get("roughness_value", 0.6)
    bsdf.inputs["Roughness"].default_value = base_rough
    bsdf.inputs["Metallic"].default_value = d.get("metalness_value", 0.0)
    uv = None
    if d.get("layers") or d.get("tint") or d.get("alpha_map"):
        uvn = nt.nodes.new("ShaderNodeUVMap")
        uvn.location = (-1300, 0)
        uv = uvn.outputs["UV"]
    gamma = (d.get("albedo") or {}).get("gamma", 0.0)
    # a colour map that is not sRGB (Black Ops, BO2: c^2) is read as data and raised to its gamma
    albedo = tex_node(nt, d.get("albedo"), not gamma, 300)
    color = albedo.outputs["Color"] if albedo else None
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
    # the occlusion darkens the colour (Principled has no occlusion input)
    o = tex_node(nt, d.get("occlusion"), False, 500)
    if o is not None and color is not None and not isinstance(color, tuple):
        ao = channel(nt, o, d["occlusion"].get("channel", "r"), 500)
        color = mix(nt, "RGBA", ao, (0.0, 0.0, 0.0, 1.0), color, 500)
    if color is not None:
        feed(nt, bsdf.inputs["Base Color"], color)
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
        scale = d["specular"].get("scale", 1.0) if d["specular"].get("legacy") else 1.0
        feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MULTIPLY", bw.outputs[0], 12.5 * scale, y=-900, clamp=False))
)PY"
R"PY(    n = normal_xy(nt, d["normal"], -300) if d.get("normal") else None
    if det is not None and not isinstance(det, tuple):
        n = vmath(nt, "ADD", (0.0, 0.0, 0.0) if n is None else n, det, y=-300)
    if n is not None:
        normal_out(nt, bsdf, n, d.get("normal", {}).get("flip_y", False), -300)
    if rough is None:
        rough = roughness_of(nt, d.get("roughness"), base_rough, 0, gloss_range=d.get("gloss_range"),
                             gloss_bias=d.get("gloss_bias", 2.0), gloss_sqrt=d.get("gloss_decode") == "sqrt")
    feed(nt, bsdf.inputs["Roughness"], rough)
    e = tex_node(nt, d.get("emissive"), True, -600)
    if e:
        ec = d["emissive"].get("color")
        feed(nt, bsdf.inputs["Emission Color"], vmath(nt, "MULTIPLY", e.outputs["Color"], tuple(ec), y=-600) if ec else e.outputs["Color"])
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
            r = nt.nodes.new("ShaderNodeMapRange")
            r.location = (-450, -1200)
            r.clamp = True
            nt.links.new(channel(nt, at, am.get("channel", "r"), -1200), r.inputs["Value"])
            r.inputs["From Min"].default_value = am.get("low", 0.0)
            r.inputs["From Max"].default_value = am.get("high", 1.0)
            alpha = r.outputs["Result"]
    if src is None:   # a model's: the sidecar's alpha
        src = sidecar_alpha(d, albedo)
        if alpha is not None and src["alphaMode"] == "OPAQUE":
            src = {"alphaMode": "MASK", "alphaCutoff": d.get("alpha_cutoff", 0.5)}
    set_alpha(mat, nt, bsdf, albedo, src, alpha)
    if covers:
        cover_maps(nt, d, covers)
    if d.get("multiply") and albedo is not None:
        multiply_decal(mat, nt, albedo, src)
    return mat


def multiply_decal(mat, nt, albedo, src):
    """A multiply decal (Black Ops' unlitdecalblend_multiply: dirt, a truck's lettering) darkens what
    lies under it by its colour and takes no light: a Transparent BSDF of its colour (clear where its
    alpha cuts it out), in place of the lit surface that turned black once the world lit nothing"""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    if out is None:
        return
    tint = nt.nodes.new("ShaderNodeBsdfTransparent")
    tint.location = (out.location.x - 200, out.location.y + 300)
    nt.links.new(albedo.outputs["Color"], tint.inputs["Color"])
    surface = tint.outputs[0]
    if src.get("alphaMode", "OPAQUE") != "OPAQUE":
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
    change the gloss and the normals of what lies under them, not its colour)."""
    a, n = d.get("albedo") or {}, d.get("normal") or {}
    return bool(d.get("decal") or "decal" in str(d.get("techset", "")).lower()) and bool(a.get("path")) and a.get("path") == n.get("path")


def invisible_material(name):
    """Drawn as nothing: a normal map as a colour covered the streets in lilac sheets."""
    mat, nt, bsdf = new_material(name)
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
    k = c.get("noise_uv_scale", 1.0)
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


# ---- water (the sidecar's "water": Black Ops' seas, rivers and pools)


def wants_vertex_alpha(d):
    """A material fading by the vertex colour's alpha: its mesh needs the colours, all white or not."""
    return bool(((d or {}).get("water") or {}).get("vertex_alpha"))


def water_material(name, d, inch):
    """A water surface: its colour (its own two, grazing and facing, or its colour map), its waves
    and a Fresnel reflection of its F0. INCH: a game inch in the scene's units (world_scale is in
    repeats per inch). The game fades it in over some 20 inches of depth and refracts what is under
    it; here it is as opaque as its deep water."""
    mat, nt, bsdf = new_material(name)
    w = d["water"]
    bsdf.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    bsdf.inputs["Metallic"].default_value = 0.0
    f0 = min(max(w.get("f0", 0.02), 0.0), 0.95) ** 0.5
    if "IOR" in bsdf.inputs:
        bsdf.inputs["IOR"].default_value = (1.0 + f0) / (1.0 - f0)
    uvn = nt.nodes.new("ShaderNodeUVMap")
    uvn.location = (-1300, 0)
    k = w.get("uv_scale", 1.0)
    uv = vmath(nt, "MULTIPLY", uvn.outputs["UV"], (k, k, 1.0), None, 0)
    color = None
    if d.get("albedo"):
        c = tex_node(nt, d["albedo"], False, 300, uv)   # the value as it is, not sRGB
        color = c.outputs["Color"] if c is not None else None
    else:
        facing = nt.nodes.new("ShaderNodeLayerWeight")   # 0 facing, 1 grazing
        facing.location = (-900, 300)
        color = mix(nt, "RGBA", facing.outputs["Facing"], rgba(w["facing"]), rgba(w["color"]), 300)
    if color is not None:
        # under the reflection: lerp(colour x light, reflection, F). The lightmap's light is an
        # emission, which the Principled shader does not take from
        fr = nt.nodes.new("ShaderNodeFresnel")
        fr.location = (-900, 500)
        fr.inputs["IOR"].default_value = (1.0 + f0) / (1.0 - f0)
        feed(nt, bsdf.inputs["Base Color"], vmath(nt, "SCALE", color, None, None, 300, one_minus(nt, fr.outputs[0], 500)))
    world = [s for s in w.get("world_scale", []) if s > 0]
    slopes = None
    if d.get("normal") and world:
        geo = nt.nodes.new("ShaderNodeNewGeometry")
        geo.location = (-1300, -500)
        for i, s in enumerate(world):
            at = vmath(nt, "MULTIPLY", geo.outputs["Position"], (s / inch, s / inch, 0.0), None, -500 - 250 * i)
            xy = normal_xy(nt, d["normal"], -500 - 250 * i, at)
            slopes = xy if slopes is None or xy is None else vmath(nt, "ADD", slopes, xy, None, -500)
    elif d.get("normal"):
        slopes = normal_xy(nt, d["normal"], -500, uv)
    if slopes is not None:
        k = w.get("strength", 1.0)
        normal_out(nt, bsdf, vmath(nt, "MULTIPLY", slopes, (k, k, 0.0), None, -500), bool(d["normal"].get("flip_y")), -500)
        if world:   # waves laid on the world's axes, not the UVs'
            bsdf.inputs["Normal"].links[0].from_node.space = "WORLD"
    alpha = w.get("opacity", 1.0)
    if w.get("vertex_alpha"):
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-450, 450)
        nt.links.new(fmath(nt, "MULTIPLY", col.outputs["Alpha"], alpha, y=450), bsdf.inputs["Alpha"])
    else:
        bsdf.inputs["Alpha"].default_value = alpha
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
# map_lighting: what the scene's extras say of its baked light (none: the map has none)
)PY"
R"PY(BAKED = (DOC.get("scenes") or [{}])[DOC.get("scene", 0)].get("extras", {}).get("baked_light")
BAKED_FACES = ("baked_px", "baked_nx", "baked_py", "baked_ny", "baked_pz", "baked_nz")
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


def material(index):
    if index < 0:
        return None
    if index not in MATERIALS_BY_INDEX:
        t = time.time()
        name = DOC["materials"][index].get("name", "material")
        d = SIDECAR.get(name)
        if d is not None and d.get("water"):
            MATERIALS_BY_INDEX[index] = water_material(name, d, SCALE)
        elif d is not None and normal_only(d):
            MATERIALS_BY_INDEX[index] = invisible_material(name)
        else:
            MATERIALS_BY_INDEX[index] = (sidecar_material(name, d, DOC["materials"][index])
                                         if d is not None else gltf_material(index))
        SPENT["materials"] += time.time() - t
    return MATERIALS_BY_INDEX[index]


# a decal (the sidecar's flag, or a decal technique set) lies on another surface: the game draws it
# with a depth bias, Blender would make the two z-fight in stripes; it is lifted by DECAL_LIFT (m)
DECAL_LIFT = 0.004


def is_decal(index):
    if index < 0:
        return False
    d = SIDECAR.get(DOC["materials"][index].get("name", ""), {})
    return bool(d.get("decal")) or "decal" in str(d.get("techset", "")).lower()


# ---- meshes: a glTF mesh read as arrays (every primitive, its triangles numbering their glTF
# material), then one Blender mesh with a material slot per material used
ARRAYS = ("pos", "nrm", "uv", "xuv", "col", "wts", "wts1", "lgt", "lmuv", "lm", "npl")


def gather(index):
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
        # layers 4 to 7's (a layered material of more than four layers), 0 elsewhere
        wts1.append(accessor(a["_LAYER_WEIGHTS_1"]) if "_LAYER_WEIGHTS_1" in a else np.zeros((len(P), 4), np.uint8))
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
        lift.append(np.full(len(P), DECAL_LIFT if is_decal(m) else 0.0, np.float32))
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
)PY"
R"PY(            me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", xs.astype(np.float32).ravel())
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
    if (w != 255).any():
        # the bytes as they are (float: a Color Attribute node reads them unconverted, the layers'
        # weights in the materials)
        me.color_attributes.new("LayerWeights", "FLOAT_COLOR", "POINT").data.foreach_set(
            "color", (w.astype(np.float32) / 255.0).ravel())
    w = g["wts1"]
    if w.any():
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
    for p in DOC["meshes"][index]["primitives"]:
        m = p.get("material", -1)
        d = SIDECAR.get(DOC["materials"][m].get("name", ""), {}) if m >= 0 else {}
        if "sky" not in str(d.get("techset", "")).lower():
            return False
    return True


LIGHTS = DOC.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
counts = {"objects": 0, "instances": 0, "empties": 0, "lights": 0, "cells": 0, "world": 0}
GN_POINTS = {}   # the props' placements by mesh ("fast" and "objects")
GN_CUBES = {}    # their baked light (map_lighting), 18 floats each (zeros: none)


def cube_of(n):
    c = n.get("extras", {}).get("baked_light_cube")
    if not c or len(c) != 18:
        return None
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
# the light gives what the plain lamp gives at 1 m. EEVEE ignores a light's nodes (the plain lamp).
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


def game_falloff(ld, spot, extras):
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
    nt.links.new(grp.outputs["Strength"], lf.inputs["Strength"])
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
            OBJ_NAMES.setdefault(n["mesh"], []).append(name)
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
)PY"
R"PY(        ob = bpy.data.objects.new(name if world else mesh(n["mesh"]).name, mesh(n["mesh"]))
        if not world:
            ob["placement"] = name
            set_cube(ob, n)
        elif sky_surface(n["mesh"]):
            ob.hide_select = True   # a sky dome over the map: any box selection would take it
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
        power = L.get("intensity", 1.0) / 683.0   # the glTF importer's photometric conversion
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
        if kind != "SUN" and game_falloff(ld, kind == "SPOT", L.get("extras", {})):
            counts["falloff"] = counts.get("falloff", 0) + 1
        if L.get("extras", {}).get("shadows") is False:
            ld.use_shadow = False   # the game casts no shadow from it
        ld.shadow_soft_size = 0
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
WORLD_ARRAYS = [gather(i) for i in WORLD]
SPENT["meshes"] += time.time() - _t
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
)PY"
R"PY(        which = node[inv[base:base + len(kk)]]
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
    (each axis' face by the normal's sign, weighted by its square), times scale."""
    g = bpy.data.node_groups.new("GrayWolf baked light", "ShaderNodeTree")
    g.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
    N, L = g.nodes, g.links
    out = N.new("NodeGroupOutput")
    geo = N.new("ShaderNodeNewGeometry")
    sep = N.new("ShaderNodeSeparateXYZ")
    L.new(geo.outputs["Normal"], sep.inputs[0])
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
        sock = lambda socks, ident: next(x for x in socks if x.identifier == ident)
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


def lightmap_group(lm):
    """the node group 'GrayWolf Lightmap': the baked diffuse light at the shading point, as the
    game's shader decodes it (scene extras.lightmaps) with the material's normal map, of the
    lightmap the point's graywolf_lightmap names (0: black). Inputs: Normal, the shading normal
    (world space, normal-mapped); Slope, the normal map's slope (x, y) as the game reads it
    (materials.py normal_xy). A world-space direction (Black Ops II): ambient + highlight *
    max(dot(direction, Normal), 0). A tangent_slope one (Black Ops: d = rg * 4 - 2, n the Slope):
    ambient * (0.4 + 0.6 e^-|n|^2) + highlight * sat(w (1 + d.n)), w = (0.4 + 0.6 e^-|d|^2)
    (0.4 + 0.6 e^-|n|^2)."""
    ng = bpy.data.node_groups.new("GrayWolf Lightmap", "ShaderNodeTree")
    if hasattr(ng, "interface"):   # 4.0+
        ng.interface.new_socket("Normal", in_out="INPUT", socket_type="NodeSocketVector")
        ng.interface.new_socket("Slope", in_out="INPUT", socket_type="NodeSocketVector")
        ng.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
    else:
        ng.inputs.new("NodeSocketVector", "Normal")
        ng.inputs.new("NodeSocketVector", "Slope")
        ng.outputs.new("NodeSocketColor", "Light")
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
        if not slope_terms:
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

    total = drawn = None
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
        amb = tex("ambient", False, 0)
        if "highlight" in m and "direction" in m and m.get("direction_space") == "tangent_slope":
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
        elif "highlight" in m and "direction" in m:
            hi, d = tex("highlight", False, -250), tex("direction", True, -500)
            dirv = node("ShaderNodeVectorMath", "MULTIPLY_ADD", d.outputs["Color"], (2, 2, 2), (-1, -1, -1), at=(500, y - 500))
            ndl = node("ShaderNodeVectorMath", "DOT_PRODUCT", dirv.outputs[0], geo_normal, at=(700, y - 500))
            lit = node("ShaderNodeMath", "MAXIMUM", ndl.outputs["Value"], 0.0, at=(900, y - 500))
            spec = node("ShaderNodeVectorMath", "SCALE", hi.outputs["Color"], at=(900, y - 250))
            L.new(lit.outputs[0], spec.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", amb.outputs["Color"], spec.outputs[0], at=(1050, y))
        else:   # an ambient page alone (a Black Ops export made before its pages were written)
            light = node("ShaderNodeVectorMath", "ADD", amb.outputs["Color"], (0, 0, 0), at=(1050, y))
        if "primary" in m:   # the primary lights the game draws over the lightmap (baked with the vertex normal)
            pr = tex("primary", False, -750)
            if drawn is None:   # 1 but where graywolf_no_primary is 1: a neighbour's texels would light it
                none = N.new("ShaderNodeAttribute")
                none.attribute_name = "graywolf_no_primary"
                drawn = node("ShaderNodeMath", "SUBTRACT", 1.0, none.outputs["Fac"], at=(900, 400)).outputs[0]
            own = node("ShaderNodeVectorMath", "SCALE", pr.outputs["Color"], at=(1050, y - 700))
            L.new(drawn, own.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", light.outputs[0], own.outputs[0], at=(1120, y - 100))
        mask = node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5, at=(1050, y + 200))
        masked = node("ShaderNodeVectorMath", "SCALE", light.outputs[0], at=(1200, y))
)PY"
R"PY(        L.new(mask.outputs[0], masked.inputs["Scale"])
        total = masked if total is None else node("ShaderNodeVectorMath", "ADD", total.outputs[0], masked.outputs[0], at=(1300, y))
    if total is not None:
        L.new(total.outputs[0], out.inputs[0])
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


def apply_lightmaps():
    """BAKED_LIGHT: the materials of the lightmapped world surfaces emit their base colour times the
    baked light (GrayWolf Lightmap) times LIGHTMAP_EXPOSURE; a surface without a lightmap (a prop
    sharing the material) emits nothing more"""
    lm = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps")
    if not lm:
        return 0
    group, done = lightmap_group(lm), 0
    cube = baked_light_group(1.0) if MODEL_LIGHT else None
    fx = effect_lights_group()
    mats = {s.material for ob in world_col.objects if ob.type == "MESH" and "graywolf_lightmap" in ob.data.attributes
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
        nt.links.new(mul.outputs[0], emit)
        if LIGHTMAP_ONLY:   # a lightmapped texel's diffuse colour black: the lamps and the sky light it no more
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
        LIGHT_SOURCE = "lightmap_world" if any("direction" in m and m.get("direction_space") != "tangent_slope"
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
)PY"
R"PY(# hidden in the viewport and not selectable: their overlays (cones, lines to the ground) covered
# the map, a box selection took them too, and a viewport lit by them crawls. A render uses them.
for lc in bpy.context.view_layer.layer_collection.children[top.name].children:
    if lc.collection == models_col:
        lc.exclude = True
    elif lc.collection == lights_col and counts["lights"] > 0:
        lc.hide_viewport = True
lights_col.hide_select = True


def hide_layers(lc, hidden):
    """the eye of each of the hidden collections under the layer collection lc"""
    for c in lc.children:
        if c.collection in hidden:
            c.hide_viewport = True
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
        corners = [Vector(c) for c in ob.bound_box]
        radius = max(c.length for c in corners) or 1.0
        ob.scale = [2.0 * max((hi - lo).length / 2, 100.0) / radius] * 3
        ob.location = ((lo + hi) / 2).to_tuple()
        ob.visible_shadow = False
        ob.hide_select = True   # around everything: any box selection would take it
        for slot in ob.data.materials:
            if slot is None or slot.get("greyhoundx_sky"):
                continue
            slot["greyhoundx_sky"] = True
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
    if SUN_STRENGTH > 0:
        ld = bpy.data.lights.new("sun", "SUN")
        ld.color = globals().get("SUN_COLOR") or (1.0, 1.0, 1.0)
        ld.energy = SUN_STRENGTH
        ld.angle = math.radians(0.5)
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
    L.new(pick(mix.outputs, "Result_Color"), bg.inputs["Color"])


def apply_fog(f):
    """The game's height fog (extras.fog, game units) on every material but the sky's: a Mix
    Shader toward an emission of the fog colour (sRGB made linear, times FOG_SCALE) by the opacity
    max_opacity (1 - 2^-(max(0, d - start) / half_distance * density)), the density
    2^-((h - base_height) / half_height) averaged along the view ray (GrayWolf Fog); a see-through
    texel (its Principled alpha) is fogged as much as it shows. With extras.fog.linear (Black Ops),
    the game's own: a colour in linear light drawn towards the sun's, the opacity max_opacity
    (1 - min(1, 2^(start / half_distance - ln 2 d / half_distance * density))), and the sky's
    background fogged (fog_sky). Returns the materials fogged."""
    u = SCALE
    start, half, hh, base = (float(f[k]) * u for k in ("start", "half_distance", "half_height", "base_height"))
    if half <= 0 or hh <= 0:
        return 0
    col = [((c + 0.055) / 1.055) ** 2.4 if c > 0.04045 else c / 12.92 for c in f.get("color", (0.5, 0.5, 0.5))]
    lin = f.get("linear")
    col = [c * FOG_SCALE for c in (lin["color"] if lin else col)]
    k = math.log(2.0) / hh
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
)PY"
R"PY(    hp = z_of(geo.outputs["Position"])
    hc = m("MULTIPLY_ADD", z_of(geo.outputs["Incoming"]), d, hp)   # the eye's height
    x = m("MULTIPLY", m("SUBTRACT", hp, hc), k)
    x = m("ADD", x, m("MULTIPLY", m("COMPARE", x, 0.0, 1e-3), 2e-3))   # (1 - e^-x) / x near 0
    mean = m("DIVIDE", m("SUBTRACT", 1.0, m("EXPONENT", m("MULTIPLY", x, -1.0))), x)
    dens = m("MULTIPLY", m("EXPONENT", m("MULTIPLY", m("SUBTRACT", hc, base), -k)), mean)
    if lin:
        depth = m("MAXIMUM", m("MULTIPLY_ADD", m("MULTIPLY", d, math.log(2.0) / half), dens, -start / half), 0.0)
    else:
        depth = m("MULTIPLY", m("DIVIDE", m("MAXIMUM", m("SUBTRACT", d, start), 0.0), half), dens)
    fac = m("MULTIPLY", m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", depth, -1.0))), float(f.get("max_opacity", 1.0)), clamp=True)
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
    for mat in bpy.data.materials:
        # (a multiply decal: what it darkens is fogged already)
        if not mat.use_nodes or mat in sky or mat.get("greyhoundx_sky") or mat.get("graywolf_multiply"):
            continue
        nt = mat.node_tree
        out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
        if out is None or not out.inputs["Surface"].is_linked:
            continue
        src = out.inputs["Surface"].links[0].from_socket
        gn = nt.nodes.new("ShaderNodeGroup")
        gn.node_tree = g
        gn.location = (out.location.x - 400, out.location.y - 300)
        em = nt.nodes.new("ShaderNodeEmission")
        nt.links.new(gn.outputs[1], em.inputs["Color"])
        em.location = (out.location.x - 400, out.location.y - 450)
        mix = nt.nodes.new("ShaderNodeMixShader")
        mix.location = (out.location.x - 200, out.location.y)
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
        nt.links.new(f_out, mix.inputs[0])
        nt.links.new(src, mix.inputs[1])
        nt.links.new(em.outputs[0], mix.inputs[2])
        nt.links.new(mix.outputs[0], out.inputs["Surface"])
        done += 1
    return done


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
        return [s.outputs[k] for k in range(3)]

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
    else:   # no curve: the buffer's own display value (the world shader's sqrt), clamped
        y = [m("SQRT", m("MAXIMUM", y[k], 0.0), clamp=True) for k in range(3)]
    film = post.get("film")
    if film:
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
                                              "%d zones" % len(film["rows"]) if film else "off")


# the defaults by what lights the map (LIGHT_SOURCE): the world's light in EEVEE and in Cycles, the
# exposure (EV; None: lightmap_ev), the view's look (VIEW_LOOK). Measured on Kino, mp_nuked,
# nuketown, zm_theater (2026-12-18): Black Ops III keeps its world (without it, zm_theater's interior
# went 25% to 60% near-black); the lightmapped games get AgX's contrast look (their own S-curve)
LOOK = {"baked": (1.0, 1.0, 0.0, None), "lightmap_world": (0.25, 0.0, None, "AgX - Punchy"),
        "lightmap_tangent": (0.25, 0.0, None, "AgX - Punchy"), "none": (1.0, 1.0, 0.0, None)}


def lightmap_ev():
    """half a metering of the lightmaps' median light (ambient + 0.6 highlight, lit texels): 0.5 *
    log2(1 / median), within -2 and 0 EV: a bright map is darkened (mp_nuked, median 1.44: -0.3;
    nuketown, 2.27: -0.6), a dark one is left dark (Kino, 0.25: 0; +1 made its theatre a lit hall)"""
    lum = []
    for m in (LIGHTMAPS or {}).get("maps", []):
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
    return round(max(-2.0, min(0.0, 0.5 * math.log2(1.0 / float(np.median(lum))))), 1) if len(lum) else 0.0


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
)PY"
R"PY(    seen = nt.nodes.new("ShaderNodeMath")   # Cycles: the camera's and the reflections' rays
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


def render_look():
    """the world's light (WORLD_LIGHT), Cycles' light linking and sampling, EEVEE's shadows, the
    exposure (EXPOSURE_EV) and the texture filtering (ANISOTROPIC); one summary line"""
    k_e, k_c, ev, look = LOOK.get(LIGHT_SOURCE, LOOK["none"])
    if MODEL_LIGHT and BAKED_LIGHT and LIGHT_SOURCE != "none":   # the light grid lights the props: the world's stand-in goes
        k_e = 0.0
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
    ev = float(EXPOSURE_EV) if EXPOSURE_EV is not None else (ev if ev is not None else lightmap_ev())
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
    return [ob.matrix_world @ m for m in local], model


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
)PY"
R"PY(            made.append(r)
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
    """the Alt+B clipping region's planes of the 3D view (the one the operator runs in, else any)"""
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
)PY"
R"PY(    bl_options = {"REGISTER", "UNDO"}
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
