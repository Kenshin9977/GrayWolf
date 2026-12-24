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
# The reflection probes <map>_look.json lists with their images (Black Ops III): each surface reflects the one that weighs
# the most where it is, by the game's formula (EEVEE; Cycles traces the map itself). False: not drawn.
PROBES = globals().get("PROBES")   # None: where they show for their cost (look_probes)
if "--probes" in _ARGS:
    PROBES = _ARGS[_ARGS.index("--probes") + 1] not in ("off", "0", "false")
# the map's vision set (extras.vision.post: the game's own tone curve and film, as its reader computed
# them) in the compositor, under the Standard view at 0 EV, with its bloom. False: none
VISION = globals().get("VISION", True)
if "--vision" in _ARGS[:-1]:
    VISION = _ARGS[_ARGS.index("--vision") + 1] not in ("off", "0", "false")
# 16x anisotropic filtering, a user preference: "auto" sets it in a command-line render (-b) only,
# True for this session (not saved), False never
ANISOTROPIC = globals().get("ANISOTROPIC", "auto")
from glob import glob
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


# ---- drafts: Blender updates a whole node tree at each link and value set from Python (1 to 3 ms each in a map's scene,
# where copying a finished material takes 3), and a map's 2,000 materials are some 200 graphs. While DRAFTS["on"], the
# builders below fill plain Python objects that answer as Blender's do; finish_draft then builds each graph once and copies
# it for the others, their own images and values set.
DRAFTS = {"on": False, "scratch": None, "specimens": {}, "built": {}, "copied": 0}


class DraftSocket:
    def __init__(self, node, real, index, out):
        self.node, self.real, self.index, self.is_output, self.links, self.value = node, real, index, out, [], None
        self.name, self.identifier, self.type = real.name, real.identifier, real.type

    @property
    def is_linked(self):
        return bool(self.links)

    @property
    def default_value(self):
        if self.value is None:
            v = self.real.default_value
            self.value = list(v) if hasattr(v, "__len__") and not isinstance(v, str) else v
        return self.value

    @default_value.setter
    def default_value(self, v):
        self.value = list(v) if hasattr(v, "__len__") and not isinstance(v, str) else v


class DraftSockets(list):
    def __getitem__(self, k):
        if isinstance(k, str):
            for s in self:
                if s.name == k:
                    return s
            raise KeyError(k)
        return list.__getitem__(self, k)

    def __contains__(self, k):
        return any(s.name == k for s in self) if isinstance(k, str) else list.__contains__(self, k)

    def get(self, k, default=None):
        return self[k] if k in self else default


class DraftLink:
    def __init__(self, a, b):
        self.from_socket, self.to_socket, self.from_node, self.to_node = a, b, a.node, b.node


class DraftProps:
    """A node's or a material's custom properties and attributes: what was set, else the specimen's."""
    def __init__(self, real):
        self.__dict__.update(real=real, attrs={}, props={})

    def __getattr__(self, k):
        if k.startswith("__"):
            raise AttributeError(k)
        a = self.__dict__["attrs"]
        return a[k] if k in a else getattr(self.__dict__["real"], k)

    def __setattr__(self, k, v):
        getattr(self.real, k)   # (one this Blender does not have is refused, as Blender does)
        if k == "location":
            v = Vector(v)
        self.attrs.pop(k, None)   # (kept in the order they were last set: a material's blend_method sets its surface_render_method too)
        self.attrs[k] = v

    def __getitem__(self, k):
        return self.props[k]

    def __setitem__(self, k, v):
        self.props[k] = v

    def __contains__(self, k):
        return k in self.props

    def get(self, k, default=None):
        return self.props.get(k, default)


class DraftNode(DraftProps):
    def __init__(self, kind, tree=None):
        DraftProps.__init__(self, None)
        self.__dict__["kind"] = kind
        self.sockets(tree)

    def sockets(self, tree):
        key = (self.kind, tree.name if tree is not None else "")
        if key not in DRAFTS["specimens"]:
            n = DRAFTS["scratch"].node_tree.nodes.new(self.kind)
            if tree is not None:
                n.node_tree = tree
            DRAFTS["specimens"][key] = n
        real = DRAFTS["specimens"][key]
        self.__dict__.update(real=real, inputs=DraftSockets(DraftSocket(self, s, i, False) for i, s in enumerate(real.inputs)),
                             outputs=DraftSockets(DraftSocket(self, s, i, True) for i, s in enumerate(real.outputs)))

    def __setattr__(self, k, v):
        DraftProps.__setattr__(self, k, v)
        if k == "node_tree":
            self.sockets(v)

    @property
    def name(self):   # Blender names it when it is made: finish_draft puts the name in place of the node
        return self


class DraftNodes(list):
    active = None

    def new(self, kind):
        self.append(DraftNode(kind))
)PY"
R"PY(        return self[-1]

    def get(self, name, default=None):   # (the two a new material holds)
        kind = {"Principled BSDF": "ShaderNodeBsdfPrincipled", "Material Output": "ShaderNodeOutputMaterial"}[name]
        return next((n for n in self if n.kind == kind), default)

    def remove(self, node):
        for s in node.inputs + node.outputs:
            for link in list(s.links):
                DraftLinks.remove(None, link)
        self[:] = [n for n in self if n is not node]
        node.__dict__["gone"] = True


class DraftLinks:
    def new(self, a, b):
        if b.is_output:
            a, b = b, a
        for link in list(b.links):
            self.remove(link)
        link = DraftLink(a, b)
        a.links.append(link)
        b.links.append(link)
        return link

    def remove(self, link):
        link.from_socket.links.remove(link)
        link.to_socket.links.remove(link)


class DraftTree:
    def __init__(self):
        self.nodes, self.links, self.props = DraftNodes(), DraftLinks(), {}

    def __setitem__(self, k, v):
        self.props[k] = v

    def get(self, k, default=None):
        return self.props.get(k, default)


class DraftMaterial(DraftProps):
    def __init__(self, name):
        if DRAFTS["scratch"] is None:
            DRAFTS["scratch"] = bpy.data.materials.new("graywolf_draft")
        DraftProps.__init__(self, DRAFTS["scratch"])
        nt = DraftTree()
        bsdf, out = nt.nodes.new("ShaderNodeBsdfPrincipled"), nt.nodes.new("ShaderNodeOutputMaterial")
        nt.links.new(bsdf.outputs[0], out.inputs[0])
        for n, real in zip((bsdf, out), ("Principled BSDF", "Material Output")):   # (placed as a new material places them)
            n.__dict__["real"] = self.real.node_tree.nodes[real]
        self.__dict__.update(name=name, node_tree=nt, first=(bsdf, out))


def draft_graph(d):
    """What two materials share when one can be a copy of the other: their nodes, how they are set, their links."""
    at = {id(n): i for i, n in enumerate(d.node_tree.nodes)}

    def own(p):
        return tuple(sorted((k, v if isinstance(v, (str, bool)) else v.name if k == "node_tree" else "") for k, v in p.attrs.items())), tuple(sorted(p.props))
    return (own(d), tuple(sorted(d.node_tree.props.items())), tuple("gone" in n.__dict__ for n in d.first), at.get(id(d.node_tree.nodes.active)),
            tuple((n.kind,) + own(n) for n in d.node_tree.nodes),
            tuple((at[id(k.from_node)], k.from_socket.index, i, s.index) for i, n in enumerate(d.node_tree.nodes) for s in n.inputs for k in s.links))


def draft_values(p):
    return {("attr", k): v for k, v in p.attrs.items()} | {("prop", k): v for k, v in p.props.items()}


def same_value(a, b):
    return type(a) is type(b) and (list(a) == list(b) if isinstance(a, (list, tuple, Vector)) else a == b)


def set_draft(mat, d, was=None):
    """D's own values on its material, all of them or those WAS (the draft it is a copy of) has otherwise."""
    nodes, draft = list(mat.node_tree.nodes), list(d.node_tree.nodes)

    def real(v):
        if isinstance(v, DraftNode):
            return nodes[next(i for i, n in enumerate(draft) if n is v)].name
        return {k: real(x) for k, x in v.items()} if isinstance(v, dict) else v
    for i, (to, p) in enumerate([(mat, d)] + list(zip(nodes, draft))):
        old = draft_values(was if i == 0 else was.node_tree.nodes[i - 1]) if was else {}
        for (kind, k), v in draft_values(p).items():
            if (kind, k) in old and same_value(old[kind, k], v):
                continue
            if kind == "prop":
                to[k] = real(v)
            else:
                setattr(to, k, v)
        if i == 0:
            continue
        for side in ("inputs", "outputs"):
            for j, s in enumerate(getattr(p, side)):
                o = getattr(was.node_tree.nodes[i - 1], side)[j].value if was else None
                if s.value is None and o is None or s.value is not None and same_value(s.value, o):
                    continue
                getattr(to, side)[j].default_value = s.value if s.value is not None else s.real.default_value


def finish_draft(d):
    """The material of a draft."""
    key = draft_graph(d)
    if key in DRAFTS["built"]:
        kept, was = DRAFTS["built"][key]
        mat = kept.copy()
        mat.name = d.name
        set_draft(mat, d, was)
        DRAFTS["copied"] += 1
        return mat
    mat = bpy.data.materials.new(d.name)
    if bpy.app.version < (5, 0, 0):
        mat.use_nodes = True
    nt = mat.node_tree
    for n, name in zip(d.first, ("Principled BSDF", "Material Output")):
        if "gone" in n.__dict__:
            nt.nodes.remove(nt.nodes[name])
    for n in d.node_tree.nodes:
        if not any(n is f for f in d.first):
            nt.nodes.new(n.kind)
    for k, v in d.node_tree.props.items():
        nt[k] = v
    nodes, at = list(nt.nodes), {id(n): i for i, n in enumerate(d.node_tree.nodes)}
    set_draft(mat, d)
    nt.links.clear()
    for i, n in enumerate(d.node_tree.nodes):
        for s in n.inputs:
            for k in s.links:
                nt.links.new(nodes[at[id(k.from_node)]].outputs[k.from_socket.index], nodes[i].inputs[s.index])
    if d.node_tree.nodes.active is not None:
        nt.nodes.active = nodes[at[id(d.node_tree.nodes.active)]]
    kept = mat.copy()   # (the passes after change the materials: the copies are made of this one)
    kept.name = "graywolf_draft"
    DRAFTS["built"][key] = kept, d
    return mat


def drafted(build):
    """The material BUILD() makes, by a draft; built node by node where a builder asks a draft for what it does not hold."""
    if not DRAFTS.get("use", True):
        return build()
    DRAFTS["on"] = True
    try:
        d = build()
    except (AttributeError, KeyError, TypeError, IndexError) as e:
        DRAFTS.setdefault("refused", {}).setdefault("%s: %s" % (type(e).__name__, e), 0)
        DRAFTS["refused"]["%s: %s" % (type(e).__name__, e)] += 1
        d = None
    finally:
        DRAFTS["on"] = False
    return finish_draft(d) if isinstance(d, DraftMaterial) else d if d is not None else build()


def end_drafts():
    """Removes what the drafts kept."""
    bpy.data.batch_remove([kept for kept, d in DRAFTS["built"].values()] + ([DRAFTS["scratch"]] if DRAFTS["scratch"] else []))
    if DRAFTS["copied"]:
        print("GrayWolf: %d materials built, %d copied from them%s" % (
            len(DRAFTS["built"]), DRAFTS["copied"], ", built node by node: %s" % DRAFTS["refused"] if DRAFTS.get("refused") else ""))
    DRAFTS.update(scratch=None, specimens={}, built={}, copied=0)


def new_material(name):
    if DRAFTS["on"]:
        mat = DraftMaterial(name)
        return mat, mat.node_tree, mat.first[0]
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
)PY"
R"PY(    export in that image format); None when there is none."""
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


PLACED = ("uv_scale", "uv_rotation", "uv_offset")   # where a map is sampled, in its own entry (placed_uv)


def is_placed(m):
    """Whether a map is sampled elsewhere than at the mesh's UVs."""
    return any(k in (m or {}) for k in PLACED)


def placed_uv(nt, uv, m, y):
    """(R(uv_rotation) (uv - 0.5) + 0.5) * "uv_scale" + "uv_offset" in the game's uv (a layer's turn: layer_uv);
    uv itself without any of them."""
    s, o, turn = m.get("uv_scale", [1, 1]), m.get("uv_offset", [0, 0]), m.get("uv_rotation", 0.0)
    if list(s) == [1, 1] and list(o) == [0, 0] and not turn:
        return uv
    if turn and list(o) == [0, 0]:
        return layer_uv(nt, uv, s, turn, y)
    if turn:
        uv = layer_uv(nt, uv, [1, 1], turn, y)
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
        # on the stored pair, as the shaders do, before z is made of it
        x, yy = (fmath(nt, "MULTIPLY", v, m.get("strength", 1.0), y=y) for v in (x, yy))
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
    # (a strength of 1 where the game gives none: EEVEE compiles each distinct graph, a quarter fewer in Black Ops 4)
    return vmath(nt, "SCALE", comb.outputs[0], y=y, scale=m.get("strength", 1.0)) if enc != "oct" else comb.outputs[0]


def normal_out(nt, bsdf, xy, flip_y, y):
    """Slopes (x, y) as Blender's tangent normal normalize(x, y, 1) (the node's normalise): OpenGL
    green (a DirectX map's y negated)."""
    c = vmath(nt, "MULTIPLY_ADD", xy, (0.5, 0.5 if flip_y else -0.5, 0.0), (0.5, 0.5, 1.0), y)
    nm = nt.nodes.new("ShaderNodeNormalMap")
    nm.location = (-100, y)
    nt.links.new(c, nm.inputs["Color"])
    nt.links.new(nm.outputs[0], bsdf.inputs["Normal"])


def roughness_of(nt, m, value, y, vec=None, gloss_range=None, gloss_bias=2.0, gloss_sqrt=False, span=None, over=None):
    """A roughness map's channel; through the game's gloss curve when its range is known, the gloss g
    the channel (invert) or 1 - it (g = 1 - sqrt(1 - g) when gloss_sqrt, power p = 2^(lo + g (hi - lo)),
    GGX alpha^2 = 2 / (p + bias), roughness alpha^(1/2): Materials::RoughnessFromSample); else a gloss
    (invert) as 1 - it; span: the roughness its 0..1 spans ("roughness_range"); no map: the value.
    over: what lies over the sample (the layers' own, over_value)."""
    r = tex_node(nt, m, False, y, vec)
    if r is None:
        return value
    out = channel(nt, r, m.get("channel", "r"), y)
    if over is not None:
        r["graywolf_layered"] = True   # (cover_maps leaves it)
        out = over(out)
    if gloss_range and gloss_range[0] >= 0:
        if not m.get("invert"):
            out = one_minus(nt, out, y)
        if gloss_sqrt:
            out = one_minus(nt, fmath(nt, "SQRT", one_minus(nt, out, y), y=y), y)
        return gloss_roughness(nt, out, gloss_range, gloss_bias, y)
    if m.get("invert"):
        out = one_minus(nt, out, y)
    return fmath(nt, "MULTIPLY_ADD", out, span[1] - span[0], span[0], y=y) if span else out


def varied(nt, r, v, base, detail, uv, duv, span, y):
    """The roughness r under the variance of the normals ("normal_variance": MaterialDescription.h's NormalVariance),
)PY"
R"PY(    base and detail their maps, sampled at uv (placed) and duv; span the range r's map was given."""
    def blue(m, k, vec):   # (k blue)^2 / 3, at most 1
        if not m or not k:
            return 0.0
        if "variance" in m:   # its file's blue is the normal's Z: the mean of the game's
            return min(m["variance"] * k * k, 1.0)
        t = tex_node(nt, m, False, y, vec)
        if t is None:
            return 0.0
        b = channel(nt, t, "b", y)
        return fmath(nt, "MINIMUM", fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY", b, b, y=y), k * k / 3.0, y=y), 1.0, y=y)
    k = v.get("damp", 0.0)
    a = blue(base, v.get("base", 1.0), placed_uv(nt, uv, base, y) if base and uv is not None else uv)
    a = a * (1.0 - k) + k if isinstance(a, float) else fmath(nt, "MULTIPLY_ADD", a, 1.0 - k, k, y=y) if k else a
    h = float(v.get("detail", 0.0))
    b = blue(detail, 1.0, duv) if h else 0.0
    b = b * h if isinstance(b, float) else fmath(nt, "MULTIPLY", b, h, y=y)
    if isinstance(a, float) and isinstance(b, float):
        a = max(a, b) if v.get("combine") == "max" else a + b
        if a < 1e-6:
            return r
    elif not isinstance(b, float) or b > 0.0:
        a = fmath(nt, "MAXIMUM" if v.get("combine") == "max" else "ADD", a, b, y=y)
    if v.get("model") == "gloss":
        r4 = fmath(nt, "MINIMUM", fmath(nt, "POWER", r, 4.0, y=y), 0.9999, y=y)
        q = fmath(nt, "ADD", fmath(nt, "DIVIDE", fmath(nt, "MULTIPLY", r4, 0.5, y=y), one_minus(nt, r4, y), y=y), a, y=y)
        q = fmath(nt, "MULTIPLY", q, 2.0, y=y)
        return fmath(nt, "POWER", fmath(nt, "DIVIDE", q, fmath(nt, "ADD", q, 1.0, y=y), y=y), 0.25, y=y)
    lo, hi = v.get("range") or span or (0.0, 1.0)
    if hi - lo < 1e-4:
        return r
    u = fmath(nt, "ADD", a, 1.0, y=y)
    u2 = fmath(nt, "MULTIPLY", u, u, y=y)
    q = fmath(nt, "DIVIDE", fmath(nt, "MULTIPLY", u, fmath(nt, "SUBTRACT", u2, 1.0, y=y), y=y), fmath(nt, "MULTIPLY_ADD", u2, 6.0, -2.0, y=y), y=y)
    m = fmath(nt, "DIVIDE", fmath(nt, "SUBTRACT", r, lo, y=y), hi - lo, y=y, clamp=True)
    m = fmath(nt, "POWER", fmath(nt, "ADD", fmath(nt, "POWER", m, 4.0, y=y), q, y=y), 0.25, y=y)
    return fmath(nt, "MULTIPLY_ADD", m, hi - lo, lo, y=y, clamp=True)


def gloss_roughness(nt, g, gloss_range, gloss_bias, y):
    e = fmath(nt, "MULTIPLY_ADD", g, gloss_range[1] - gloss_range[0], gloss_range[0], y=y)
    p = fmath(nt, "POWER", 2.0, e, y=y)
    a = fmath(nt, "DIVIDE", 2.0, fmath(nt, "ADD", p, gloss_bias, y=y), y=y)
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
    when it has no "mask". A mask whose image is missing paints nothing. "mode" soft_light: rgb goes to
    its soft light by the colour (over_object's, "branch" too), by the mask."""
    by = tuple(ct.get("color", [1, 1, 1])[:3])
    soft = soft_light(nt, color, by, ct.get("branch"), y) if ct.get("mode") == "soft_light" else None
    if ct.get("mask"):
        if vec is not None and is_placed(ct["mask"]):
            vec = placed_uv(nt, vec, ct["mask"], y)
        mt = tex_node(nt, ct["mask"], False, y, vec)
        if mt is None:
            return color
        m = channel(nt, mt, ct["mask"].get("channel", "r"), y)
        if soft is not None:
            return mix(nt, "VECTOR", m, color, soft, y)
        by = mix(nt, "RGBA", m, (1.0, 1.0, 1.0, 1.0), rgba(by), y)
    elif soft is not None:
        return soft
    return vmath(nt, "MULTIPLY", color, by, y=y)


def soft_light(nt, b, c, branch, y):
    """b under the soft light c: (1 - 2 c) b^2 + 2 c b, and with BRANCH, where c's mean is over 0.5,
    max(2 c - 1, 0) sqrt(b) + 2 b (1 - c)."""
    two = vmath(nt, "SCALE", c, y=y, scale=2.0)
    # b (b + 2 c (1 - b))
    out = vmath(nt, "MULTIPLY", b, vmath(nt, "MULTIPLY_ADD", two, vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), b, y=y), b, y), y=y)
    if branch:
        mean = vmath(nt, "DOT_PRODUCT", c, (1 / 3, 1 / 3, 1 / 3), y=y).node.outputs["Value"]
        root = vmath(nt, "MULTIPLY", vmath(nt, "MAXIMUM", vmath(nt, "SUBTRACT", two, (1.0, 1.0, 1.0), y=y), (0.0, 0.0, 0.0), y=y),
                     color_power(nt, b, 0.5, y), y=y)
        light = vmath(nt, "MULTIPLY_ADD", vmath(nt, "SCALE", b, y=y, scale=2.0), vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), c, y=y), root, y)
        out = mix(nt, "VECTOR", fmath(nt, "GREATER_THAN", mean, 0.5, y=y), out, light, y)
    return out


def over_object(nt, m, color, uv):
    """An object's own colour under a tiled detail (the sidecar's "object_color"), both linear: b the one below, c the
    one on top, the object's map below unless "over" (then it is the detail, COLOR the object's).
    mode multiply: c b; soft_light: soft_light(b, c), by its "branch". "amount": how much of it, over b
    (soft_light) or c (multiply)."""
    y = 1300
    t = tex_node(nt, m, True, y, placed_uv(nt, uv, m, y))
    if t is None:
        return color
    b, c = (color, t.outputs["Color"]) if m.get("over") else (t.outputs["Color"], color)
    amount = m.get("amount", 1.0)
    if m.get("mode") != "soft_light":
        by = t.outputs["Color"]
        if amount != 1.0:
            by = mix(nt, "RGBA", amount, (1.0, 1.0, 1.0, 1.0), by, y)
        return vmath(nt, "MULTIPLY", color, by, y=y)
    out = soft_light(nt, b, c, m.get("branch"), y)
    return out if amount == 1.0 else mix(nt, "VECTOR", amount, b, out, y)


def weathered(nt, w, uv, color, rough, n, flip):
    """The level's cover (the sidecar's "weather_cover": Black Ops III's volume_weathergrime, moss or snow on what
    faces one way) over the colour, the roughness and the normal's slopes N: by w = breakup x
    saturate((saturate(N . direction)^harshness - threshold) / (1 - threshold)), N the bumped normal."""
    y = 1700
    t = tex_node(nt, w, True, y, placed_uv(nt, uv, w, y))
    b = tex_node(nt, w.get("breakup"), False, y + 200, placed_uv(nt, uv, w["breakup"], y + 200)) if w.get("breakup") else None
    if t is None or b is None:
        return color, rough, n
    if n is None:
        geo = nt.nodes.new("ShaderNodeNewGeometry")
        world = geo.outputs["Normal"]
    else:
        c = vmath(nt, "MULTIPLY_ADD", n, (0.5, 0.5 if flip else -0.5, 0.0), (0.5, 0.5, 1.0), y)
        nm = nt.nodes.new("ShaderNodeNormalMap")
        nm.location = (-100, y)
        nt.links.new(c, nm.inputs["Color"])
        world = nm.outputs[0]
    dot = vmath(nt, "DOT_PRODUCT", world, tuple(w["direction"]), y=y).node.outputs["Value"]
    if w.get("harshness", 1.0) > 1e-4:
        facing = fmath(nt, "POWER", fmath(nt, "ADD", dot, 0.0, y=y, clamp=True), w.get("harshness", 1.0), y=y)
    else:   # 0^0 is no number to the shader: nothing where it faces away
        facing = fmath(nt, "GREATER_THAN", dot, 0.0, y=y)
    low = w.get("threshold", 0.0)
    m = fmath(nt, "DIVIDE", fmath(nt, "SUBTRACT", facing, low, y=y), max(1.0 - low, 1e-4), y=y, clamp=True)
    m = fmath(nt, "MULTIPLY", m, channel(nt, b, w["breakup"].get("channel", "r"), y + 200), y=y)
    color = mix(nt, "RGBA", m, color, vmath(nt, "MULTIPLY", t.outputs["Color"], tuple(w.get("tint", [1, 1, 1])), y=y), y)
    g = w.get("roughness")
    if g:
        r = roughness_of(nt, g, 0.6, y - 200, placed_uv(nt, uv, g, y - 200), gloss_range=w.get("gloss_range"))
        rough = mix(nt, "FLOAT", m, rough, r, y - 200)
    if w.get("normal"):
        over = normal_xy(nt, w["normal"], y - 400, placed_uv(nt, uv, w["normal"], y - 400))
        if over is not None:
            n = mix(nt, "VECTOR", m, (0.0, 0.0, 0.0) if n is None else n, over if n is None else vmath(nt, "ADD", n, over, y=y - 400), y - 400)
    return color, rough, n


def metal_mask(nt, m, y, vec=None):
    """A "specular" that is a metal's mask ("mask", "metal"): its channel, or 1 without a map."""
    t = tex_node(nt, m, False, y, vec)
    return 1.0 if t is None else channel(nt, t, m.get("channel", "r"), y)


def vertex_alpha(nt, y, c="a"):
    """The alpha of the mesh's vertex colours, or another channel of them, linear; its mesh needs its "Col" layer, all white or not (sidecar_material)."""
    col = nt.nodes.new("ShaderNodeVertexColor")
    col.layer_name = "Col"
    col.location = (-900, y)
    return channel(nt, col, c, y)


def layered(nt, d, uv, base_rough):
    """The layers: each colour tinted by its alpha, then by its own "color_tint" (painted), on its UV
    set ("uv_set"), an upper layer over what is below by its mask or its vertex weight ("weight"),
    detail normals adding their xy to the base normal's (the sidecar's "layers", described in
    GrayWolf's MaterialDescription.h)."""
    color = rough = det = first = None
    metal, metals = 0.0, False

    def under_object(i, color):   # an object's colour that lies over the first layers alone
        o = d.get("object_color") or {}
        return over_object(nt, o, color, uv) if o.get("layers") == i + 1 and not isinstance(color, tuple) else color
    for i, Ly in enumerate(d["layers"]):
        y = 900 - 700 * i
        own = uv
        if Ly.get("uv_set", 0) > 0:   # its own UV set (a blended surface's TEXCOORD_k)
            un = nt.nodes.new("ShaderNodeUVMap")
            un.uv_map = "UVMap%d" % Ly["uv_set"]
            un.location = (-1300, y)
            own = un.outputs["UV"]
        luv = placed_uv(nt, own, Ly, y) if "uv_offset" in Ly else layer_uv(nt, own, Ly.get("uv_scale", [1, 1]), Ly.get("uv_rotation", 0.0), y)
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
        r = roughness_of(nt, Ly.get("roughness"), rv if rv >= 0 else base_rough, y - 200, luv, gloss_range=Ly.get("gloss_range"),
                         gloss_bias=Ly.get("gloss_bias", 2.0), span=Ly.get("roughness_range"))
        if Ly.get("normal_variance"):
            r = varied(nt, r, Ly["normal_variance"], d.get("normal"), Ly.get("normal"), uv, luv, Ly.get("roughness_range"), y - 250)
        n = normal_xy(nt, Ly.get("normal"), y - 400, luv)
        n = (0.0, 0.0, 0.0) if n is None else vmath(nt, "SCALE", n, y=y - 400, scale=Ly.get("normal_scale", 1.0))
        sm = Ly.get("specular") or {}
        mv = 0.0
        if sm.get("metal"):   # a metal's mask, as the material's own "specular"
            mv = metal_mask(nt, sm, y - 600, luv)
            c = mix(nt, "RGBA", mv, c, rgba(sm.get("tint", [1, 1, 1])), y)
            metals = True
)PY"
R"PY(        if color is None or ("mask" not in Ly and "weight" not in Ly and not Ly.get("vertex_alpha")):
            color, rough, det, metal = c, r, n, mv
            color = under_object(i, color)
            continue
        if "weight" in Ly:   # the vertex's layer weight (LayerWeights G B A; "r1".."a1": LayerWeights1, layers 4 to 7)
            wt = str(Ly["weight"])
            wn = nt.nodes.new("ShaderNodeVertexColor")
            wn.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
            nt["graywolf_" + wn.layer_name] = True   # its mesh needs that layer, all white or not
            wn.location = (-700, y + 200)
            m = channel(nt, wn, wt[0], y + 200)
        elif "mask" not in Ly:
            m = vertex_alpha(nt, y + 200, Ly.get("vertex_channel", "a"))
        else:
            mk = Ly["mask"]
            if "uv_offset" in mk or "uv_rotation" in mk:
                muv = placed_uv(nt, uv, mk, y)
            else:
                muv = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, y), tuple(mk.get("uv_scale", [1, 1])) + (1.0,), y=y), y)
            mt = tex_node(nt, mk, False, y + 200, muv)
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
            if mt and Ly.get("vertex_alpha"):   # by the vertices' alpha too: a reveal curve over the mask, or times it
                va = vertex_alpha(nt, y + 250, Ly.get("vertex_channel", "a"))
                if Ly.get("reveal"):
                    m = revealed(nt, m, fmath(nt, "MULTIPLY_ADD", va, 0.998, 0.001, y=y + 250, clamp=True), *Ly["reveal"], y + 250)
                else:
                    m = fmath(nt, "MULTIPLY", m, va, y=y + 250)
        color = mix(nt, "RGBA", m, color, c, y)
        rough = mix(nt, "FLOAT", m, rough, r, y - 200)
        det = mix(nt, "VECTOR", m, det, n, y - 400)
        if metals:
            metal = mix(nt, "FLOAT", m, metal, mv, y - 600)
        color = under_object(i, color)
    return color, rough, det, first, metal if metals else None


def revealed(nt, a, w, k, e, y):
    """Black Ops II's reveal: a layer's cover by its weight w, where its alpha a is highest first:
    saturate((a - lo) / (hi - lo)), lo = saturate(1 - w - k w^e), hi = saturate(1 - w + k (1 - w)^e)."""
    n = one_minus(nt, w, y)
    lo = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", w, e, y=y), -k, n, y=y, clamp=True)
    hi = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", n, e, y=y), k, n, y=y, clamp=True)
    span = fmath(nt, "MAXIMUM", fmath(nt, "SUBTRACT", hi, lo, y=y), 1e-4, y=y)   # Blender divides by 0 to 0
    return fmath(nt, "DIVIDE", fmath(nt, "SUBTRACT", a, lo, y=y), span, y=y, clamp=True)


def worn(nt, m, v, w, y):
    """The reveal of a decal or a layer by the value v of its map and the vertex's weight w: "reveal" [k, e] as
    revealed, or "sharp" k, the Infinity Ward engine's since Advanced Warfare: saturate((2 w^2 - v) k)."""
    if m.get("sharp"):
        w2 = fmath(nt, "MULTIPLY", w, w, y=y)
        return fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY_ADD", w2, 2.0, fmath(nt, "MULTIPLY", v, -1.0, y=y), y=y), m["sharp"], y=y, clamp=True)
    return revealed(nt, v, w, *m["reveal"], y)


def metal_part(nt, v, y):
    """The metal part of a linear reflectance (Materials::FromReflectance)"""
    return fmath(nt, "MULTIPLY_ADD", v, 1.0 / 0.9, -0.1 / 0.9, y=y, clamp=True)


def over_value(nt, covers, key, v, y, missing=None):
    """A value read of the base's map (its metalness, its gloss, its occlusion) under the layers': each layer's own
    ("key": a map and its channel, or "key_value"), else MISSING where it says so, by the layer's cover."""
    for Ly, f, own in covers:
        m = Ly.get(key)
        t = tex_node(nt, m, False, y - 150, own) if m else None
        if t is not None:
            to = channel(nt, t, m.get("channel", "r"), y - 150)
        elif key + "_value" in Ly:
            to = Ly[key + "_value"]
        elif missing is not None and Ly.get("blend") != "multiply":
            to = missing
        else:
            continue
        v = mix(nt, "FLOAT", f, v, to, y)
    return v


def blended_layers(nt, d, uv, color, srgb, power=0.0):
    """The layers after the first over the colour by their "blend" (GrayWolf's Materials::Layer::
    Blend), c and a a layer's colour and alpha on its UV set, w its vertex weight: alpha
    lerp(below, c, a w), multiply below * lerp(1, c, w), test c where a w >= 0.5, add below + c a w,
    cover lerp(below, c, w); a "reveal" replaces alpha's a w (revealed). "opacity_map": a is that map's, not
    the colour's; "reveal_map": a w is a times the map's reveal (worn); "multiply_alpha": multiply's w is a w.
    power: the colours are raised to it before they are mixed ("layers_linear").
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
        a = t.outputs["Alpha"]
        om = tex_node(nt, Ly.get("opacity_map"), False, y + 250, own)
        if om is not None:
            a = channel(nt, om, Ly["opacity_map"].get("channel", "r"), y + 250)
        rm = tex_node(nt, Ly.get("reveal_map"), False, y + 300, own)
        if rm is not None and (Ly.get("reveal") or Ly["reveal_map"].get("sharp")):
            shown = worn(nt, {"reveal": Ly.get("reveal"), "sharp": Ly["reveal_map"].get("sharp")}, channel(nt, rm, Ly["reveal_map"].get("channel", "r"), y + 300), w, y + 300)
            aw = fmath(nt, "MULTIPLY", a, shown, y=y + 100)
        else:
            rm = None
            aw = fmath(nt, "MULTIPLY", a, w, y=y + 100)
        c = t.outputs["Color"]
        if power:
            c = color_power(nt, c, power, y)
        cm = tex_node(nt, Ly.get("color_map"), False, y + 400, uv)
        if cm is not None or Ly.get("color_scale"):
            k = Ly.get("color_scale", 1.0)
            if isinstance(k, list):
                tinted_c = vmath(nt, "MULTIPLY", c, tuple(k), y=y + 50)
                # (a tint of the diffuse colour alone: not where the layer is metal, its colour's alpha)
                c, k = mix(nt, "RGBA", metal_part(nt, t.outputs["Alpha"], y + 50), tinted_c, c, y + 50) if Ly.get("metalness") else tinted_c, 1.0
            c = vmath(nt, "SCALE", c, y=y, scale=k if cm is None else fmath(nt, "MULTIPLY", channel(nt, cm, Ly["color_map"].get("channel", "r"), y + 400), k, y=y + 350))
        if mode == "multiply":
            w = aw if Ly.get("multiply_alpha") else w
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
            if mode == "alpha" and Ly.get("reveal") and rm is None:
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
        if (d.get("occlusion") or {}).get("reflections"):   # its own image, under the layers' own (over_value)
            of = tuple(k for k in of if k != "occlusion")
        base = {(d.get(k) or {}).get("path") for k in of} - {None, (d.get("albedo") or {}).get("path")}
        mine = [(Ly, f, own) for Ly, f, own in covers if (Ly.get(key) or {}).get("path") or key + "_value" in Ly]
        if not base or not mine:
            continue
        for node in [n for n in nt.nodes if n.type == "TEX_IMAGE" and n.get("graywolf_map") in base and not n.get("graywolf_layered")]:
            color = node.image is not None and node.image.colorspace_settings.name != "Non-Color"
            uses = [(o.name, l.to_socket) for o in (node.outputs["Color"], node.outputs["Alpha"]) for l in o.links]
            if not uses:
                continue
            col, alp = node.outputs["Color"], node.outputs["Alpha"]
            for Ly, f, own in mine:
                if key not in Ly:   # one texel all over, the alpha left
                    v = Ly[key + "_value"]
                    col = mix(nt, "RGBA", f, col, (v, v, v, 1.0), node.location.y)
                    continue
                t = tex_node(nt, Ly[key], color, node.location.y - 150, own)
                if t is None:
                    continue
                over = t.outputs["Color"]
                if key == "specular" and packed != bool((Ly.get("occlusion") or {}).get("path")):
                    over = (1.0, 1.0, 1.0, 1.0) if packed else (0.2, 0.2, 0.2, 1.0)
                col = mix(nt, "RGBA", f, col, over, node.location.y)
)PY"
R"PY(                alp = mix(nt, "FLOAT", f, alp, t.outputs["Alpha"], node.location.y - 50)
            for name, to in uses:
                nt.links.new(col if name == "Color" else alp, to)
            done += 1
    return done


def diffuse_tinted(nt, d, ct, albedo, color, vec=None):
    """COLOR under the tint CT; one of the diffuse colour alone ("diffuse"): not where the colour's alpha
    (a linear reflectance) makes it metal."""
    out = painted(nt, ct, color, 700, vec)
    if ct.get("diffuse") and albedo is not None and (d.get("metalness") or {}).get("path") == d["albedo"].get("path"):
        out = mix(nt, "RGBA", metal_part(nt, albedo.outputs["Alpha"], 700), out, color, 700)
    return out


def tinted(nt, d, color, uv, albedo=None):
    """color_tint (painted), then tint (rgb *= G(u, v), v the game's v moved by
    scale * (2 * offset - 1)), as the preview draws them."""
    if d.get("color_tint"):
        color = diffuse_tinted(nt, d, d["color_tint"], albedo, color, uv if is_placed(d["color_tint"].get("mask")) else None)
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


def detailed(nt, m, color, uv):
    """A detail map (Call of Duty 2's): its texel less a half added to the colour, both as displayed."""
    at = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, 1500), tuple(m.get("scale", [1, 1])) + (1.0,), y=1500), 1500)
    t = tex_node(nt, m, False, 1500, at)
    if t is None:
        return color
    c = vmath(nt, "ADD", display(nt, color, 1 / 2.2), vmath(nt, "SUBTRACT", t.outputs["Color"], (0.5, 0.5, 0.5), y=1500), y=1500)
    return display(nt, vmath(nt, "MAXIMUM", c, (0.0, 0.0, 0.0), y=1500), 2.2)


# ---- the layers of the modern Infinity Ward surfaces (the sidecar's "stack": GrayWolf's LayerStack.h says each value)

def times(nt, a, b, y=0):
    """a * b, no node where one of them is a number that needs none."""
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return a * b
    if a == 1.0 or b == 1.0:
        return b if a == 1.0 else a
    return fmath(nt, "MULTIPLY", a, b, y=y)


def ranged(nt, v, r, y=0):
    """v * r[0] + r[1]"""
    if isinstance(v, (int, float)):
        return v * r[0] + r[1]
    return v if list(r) == [1, 0] else fmath(nt, "MULTIPLY_ADD", v, r[0], r[1], y=y)


def stack_uv(nt, Ly, y):
    """A layer's UVs: its set's by the two rows of "uv", in the game's v."""
    un = nt.nodes.new("ShaderNodeUVMap")
    un.uv_map = "UVMap%d" % Ly["uv_set"] if Ly.get("uv_set") else "UVMap"
    un.location = (-1500, y)
    uv = un.outputs["UV"]
    if "uv" not in Ly:
        return uv
    a, b, ox, c, e, oy = Ly["uv"]
    if abs(b) < 1e-5 and abs(c) < 1e-5:   # v up: v' = 1 - (e (1 - v) + oy)
        return vmath(nt, "MULTIPLY_ADD", uv, (a, e, 0.0), (ox, 1.0 - e - oy, 0.0), y=y)
    g = flip_v(nt, uv, y)
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    comb.location = (-1000, y)
    for k, row in enumerate(((a, b, 0.0), (c, e, 0.0))):
        nt.links.new(vmath(nt, "DOT_PRODUCT", g, row, y=y).node.outputs["Value"], comb.inputs[k])
    return flip_v(nt, vmath(nt, "ADD", comb.outputs[0], (ox, oy, 0.0), y=y), y)


def stack_weight(nt, Ly, y):
    """The vertex's weight of a layer: its colour's alpha, or a component of its layer weights; 1 without one."""
    wt = Ly.get("weight")
    if wt is None:
        return 1.0
    n = nt.nodes.new("ShaderNodeVertexColor")
    n.location = (-900, y)
    if wt == "vertex_alpha":
        n.layer_name = "Col"
        return n.outputs["Alpha"]
    n.layer_name = "LayerWeights1" if wt.endswith("1") else "LayerWeights"
    nt["graywolf_" + n.layer_name] = True   # its mesh needs that layer, all white or not
    return channel(nt, n, wt[0], y)


def stack_cover(nt, Ly, uv, y):
    """How much of a layer shows: weight (or the reveal map by it) x opacity x mask."""
    w = stack_weight(nt, Ly, y)
    rv = Ly.get("reveal")
    t = tex_node(nt, rv, False, y, uv) if rv else None
    if t is not None:
        r = channel(nt, t, rv.get("channel", "r"), y)
        if rv.get("plain"):
            w = times(nt, w, r, y)
        else:
            w = revealed(nt, r, fmath(nt, "MULTIPLY", w, 1.0, y=y, clamp=True), rv.get("soft", 0.0), rv.get("ramp", 0.5), y)
    for key, at in (("opacity", uv), ("mask", None)):
        m = Ly.get(key)
        t = tex_node(nt, m, False, y - 50, at) if m else None
        if t is not None:
            v = channel(nt, t, m.get("channel", "r"), y - 50)
            w = times(nt, fmath(nt, "GREATER_THAN", v, m["step"], y=y - 50) if "step" in m else v, w, y - 50)
    return w


def stack_normal(nt, nog, k, y):
    """A nog's unit normal (x, y, 0), its pair scaled by k before it is unfolded."""
    sep = nt.nodes.new("ShaderNodeSeparateColor")
    sep.location = (-450, y)
    nt.links.new(nog.outputs["Color"], sep.inputs[0])
    g, a = sep.outputs[1], nog.outputs["Alpha"]
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    comb.location = (-350, y)
    nt.links.new(fmath(nt, "MULTIPLY_ADD", fmath(nt, "ADD", g, a, y=y), k, -k, y=y), comb.inputs[0])
    nt.links.new(fmath(nt, "MULTIPLY", fmath(nt, "SUBTRACT", g, a, y=y), k, y=y), comb.inputs[1])
    size = vmath(nt, "DOT_PRODUCT", vmath(nt, "ABSOLUTE", comb.outputs[0], y=y), (1.0, 1.0, 0.0), y=y).node.outputs["Value"]
    z = nt.nodes.new("ShaderNodeCombineXYZ")
    z.location = (-300, y)
    nt.links.new(fmath(nt, "SUBTRACT", 1.0, size, y=y), z.inputs[2])
    unit = vmath(nt, "NORMALIZE", vmath(nt, "ADD", comb.outputs[0], z.outputs[0], y=y), y=y)
    return vmath(nt, "MULTIPLY", unit, (1.0, 1.0, 0.0), y=y), sep


def stack_waves(nt, Ly, uv, y):
    """A water's waves: the nog at each one's scale, its normal, gloss and occlusion times its strength, added."""
    out = [None, None, None]
    for k, (strength, scale) in enumerate(Ly["waves"]):
        if not strength:
            continue
        at = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, y), (scale, scale, 1.0), y=y), y)
        p, sep = stack_normal(nt, tex_node(nt, Ly["nog"], False, y - 100 * k, at), Ly.get("normal_scale", 1.0), y - 100 * k)
        own = (vmath(nt, "SCALE", p, scale=strength, y=y), times(nt, ranged(nt, sep.outputs[0], Ly.get("gloss", [1, 0]), y), strength, y),
               times(nt, sep.outputs[2], strength, y))
        out = [v if o is None else vmath(nt, "ADD", o, v, y=y) if i == 0 else fmath(nt, "ADD", o, v, y=y) for i, (o, v) in enumerate(zip(out, own))]
    out[2] = fmath(nt, "MINIMUM", out[2], 1.0, y=y)
    return out


def paint_over(nt, Ly, c, m, y):
    """A layer's colour c under its paint where m (LayerStack.h's Overlay and Curve), on its square root."""
    by = tuple(Ly["paint"])
    s = color_power(nt, c, 0.5, y)
    if Ly["paint_mode"] == "curve":
        k = tuple(Ly["contrast"])
        s = vmath(nt, "MULTIPLY_ADD", s, k, tuple(b - p * q for b, p, q in zip(by, Ly["pivot"], k)), y=y)
        s = vmath(nt, "MINIMUM", vmath(nt, "MAXIMUM", s, (0.0, 0.0, 0.0), y=y), (1.0, 1.0, 1.0), y=y)
        return mix(nt, "RGBA", m, c, vmath(nt, "MULTIPLY", s, s, y=y), y)
    o = vmath(nt, "SCALE", mix(nt, "RGBA", m, (0.5, 0.5, 0.5, 1.0), rgba([b ** 0.5 for b in by]), y), scale=2.0, y=y)
    s = vmath(nt, "MULTIPLY", s, vmath(nt, "MULTIPLY_ADD", s, vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), o, y=y), o, y=y), y=y)
    return vmath(nt, "MULTIPLY", s, s, y=y)


def stacked(nt, d):
    """The stack's colour, reflectance v, gloss, occlusion, normal (x, y, 0), cover and first colour map."""
    st = d["stack"]
    color = v = gloss = occ = xy = cover = first = None
    for i, Ly in enumerate(st["layers"]):
        y = 900 - 900 * i
        uv = stack_uv(nt, Ly, y)
        t = tex_node(nt, Ly.get("albedo"), True, y, uv)
        n = tex_node(nt, Ly.get("nog"), False, y - 300, uv)
        if i and t is None and n is None and Ly.get("albedo"):
            continue   # its images are missing
        w = stack_cover(nt, Ly, uv, y - 500) if i or st.get("covers") else 1.0
        value = Ly.get("value", 0.5 if Ly.get("albedo") else 1.0)
        c = t.outputs["Color"] if t is not None else (value,) * 3
        m = Ly.get("paint_mask")
        mt = tex_node(nt, m, False, y - 150, uv) if m else None
        pm = 1.0 if m is None else 0.0 if mt is None else channel(nt, mt, m.get("channel", "r"), y - 150)   # where it is painted
        if "paint" in Ly and pm != 0.0:
            by = tuple(Ly["paint"])
            if Ly.get("paint_mode"):
                c = paint_over(nt, Ly, as_rgba(c), pm, y)
            else:
                if mt is not None:
                    by = mix(nt, "RGBA", pm, (1.0, 1.0, 1.0, 1.0), rgba(by), y - 150)
                c = vmath(nt, "MULTIPLY", c, by, y=y)
        r = ranged(nt, t.outputs["Alpha"] if t is not None else 1.0, Ly.get("reflect", [1, 0]), y)
        p, sep = stack_normal(nt, n, Ly.get("normal_scale", 1.0), y - 300) if n is not None else (None, None)
        g = ranged(nt, sep.outputs[0], Ly.get("gloss", [1, 0]), y - 300) if n is not None else None
        if g is not None and "gloss_curve" in Ly and pm != 0.0:
            k, pivot, add = Ly["gloss_curve"]
            g = mix(nt, "FLOAT", pm, g, fmath(nt, "MULTIPLY_ADD", g, k, add - k * pivot, y=y - 300, clamp=True), y - 300)
        o = sep.outputs[2] if n is not None else None
        if Ly.get("waves") and n is not None:
            p, g, o = stack_waves(nt, Ly, uv, y - 300)
        if color is None:
            first, color, v, gloss, occ, xy, cover = t, c, r, g, o, p, w
            continue
        if st.get("covers"):
            cover = fmath(nt, "MAXIMUM", cover, w, y=y - 500)
        mode, bump = Ly.get("color", "lerp"), Ly.get("bump", "replace")
        if mode == "lerp":
            color, v = mix(nt, "RGBA", w, as_rgba(color), as_rgba(c), y), mix(nt, "FLOAT", w, v, r, y)
        elif mode == "multiply":
            color = vmath(nt, "MULTIPLY", color, mix(nt, "RGBA", w, (1.0, 1.0, 1.0, 1.0), as_rgba(c), y), y=y)
        elif mode == "overlay":   # b (2 s + b (1 - 2 s)), s the layer's display value
            s2 = vmath(nt, "SCALE", mix(nt, "RGBA", w, (0.5, 0.5, 0.5, 1.0), shown(nt, c, y), y), scale=2.0, y=y)
            color = vmath(nt, "MULTIPLY", color, vmath(nt, "MULTIPLY_ADD", color, vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), s2, y=y), s2, y=y), y=y)
        if bump == "none" or n is None:
            continue
        wn, wo, wg = Ly.get("writes", [True, True, True])
        if wn:
            if bump == "add":
                xy = vmath(nt, "ADD", xy if xy is not None else (0.0, 0.0, 0.0), vmath(nt, "SCALE", p, scale=w, y=y - 300), y=y - 300)
            else:
                xy = mix(nt, "VECTOR", w, xy if xy is not None else (0.0, 0.0, 0.0), p, y - 300)
        if wo:
            under = occ if occ is not None else 1.0
            occ = mix(nt, "FLOAT", w, under, fmath(nt, "MINIMUM", under, o, y=y - 350) if Ly.get("darker") else o, y - 350)
        if wg:
            if Ly.get("rougher") and gloss is not None:   # the two roughnesses together
)PY"
R"PY(                cubes = [fmath(nt, "POWER", fmath(nt, "SUBTRACT", 1.0, x, y=y - 400, clamp=True), 3.0, y=y - 400) for x in (gloss, g)]
                g = one_minus(nt, fmath(nt, "POWER", fmath(nt, "ADD", *cubes, y=y - 400), 1.0 / 3.0, y=y - 400), y - 400)
            gloss = mix(nt, "FLOAT", w, gloss, g, y - 400) if gloss is not None else g
    return color, v, gloss, occ, xy, cover, first


def as_rgba(c):
    return rgba(c) if isinstance(c, tuple) else c


def shown(nt, c, y=0):
    """A colour's sRGB display value: 12.92 c under 0.00313, else 1.055 c^(1 / 2.4) - 0.055."""
    if isinstance(c, tuple):
        return rgba([12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055 for x in c])
    return vmath(nt, "MAXIMUM", vmath(nt, "MULTIPLY_ADD", color_power(nt, c, 1 / 2.4, y), (1.055,) * 3, (-0.055,) * 3, y=y), (0.0, 0.0, 0.0), y=y)


def sea_slopes(nt, wave, y):
    """A sea's generated waves on the world's xy (the stack's "sea"), as slopes."""
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, y)
    k = wave["scale"] / INCH
    c, s = wave.get("turn", [1.0, 0.0])
    comb = nt.nodes.new("ShaderNodeCombineXYZ")
    comb.location = (-1000, y)
    for i, row in enumerate(((c * k, s * k, 0.0), (-s * k, c * k, 0.0))):
        nt.links.new(vmath(nt, "DOT_PRODUCT", geo.outputs["Position"], row, y=y).node.outputs["Value"], comb.inputs[i])
    n = tex_node(nt, {"path": wave["path"]}, False, y, comb.outputs[0])
    if n is None:
        return None
    xy, sep = stack_normal(nt, n, 1.0, y)
    z = fmath(nt, "SQRT", fmath(nt, "MAXIMUM", one_minus(nt, vmath(nt, "DOT_PRODUCT", xy, xy, y=y).node.outputs["Value"], y), 0.01, y=y), y=y)
    return vmath(nt, "SCALE", xy, scale=fmath(nt, "DIVIDE", wave["strength"], z, y=y), y=y)


def glass_pane(mat, nt, bsdf, color, v, cover):
    """A pane (Modern Warfare 2019's "bar" sets): its lit colour times its cover and its reflection, over what lies
    behind it times 1 - F, F = f0 + (1 - f0)(1 - n.v)^5."""
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    if cover != 1.0:
        for link in list(bsdf.inputs["Base Color"].links):
            nt.links.remove(link)
        nt.links.new(vmath(nt, "SCALE", color, scale=cover, y=1000), bsdf.inputs["Base Color"])
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    n = bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"]
    nv = fmath(nt, "ABSOLUTE", vmath(nt, "DOT_PRODUCT", n, geo.outputs["Incoming"], y=700).node.outputs["Value"], y=700)
    f0 = min(v, 0.1) if isinstance(v, (int, float)) else fmath(nt, "MINIMUM", v, 0.1, y=700)
    grazing = fmath(nt, "POWER", fmath(nt, "SUBTRACT", 1.0, nv, y=700, clamp=True), 5.0, y=700)
    through = one_minus(nt, mix(nt, "FLOAT", grazing, f0, 1.0, 700), 700)
    clear, add = nt.nodes.new("ShaderNodeBsdfTransparent"), nt.nodes.new("ShaderNodeAddShader")
    nt.links.new(vmath(nt, "SCALE", (1.0, 1.0, 1.0), scale=through, y=700), clear.inputs["Color"])
    nt.links.new(bsdf.outputs[0], add.inputs[0])
    nt.links.new(clear.outputs[0], add.inputs[1])
    nt.links.new(add.outputs[0], out.inputs["Surface"])
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "BLENDED"


def stack_material(name, d, src):
    """A material of the sidecar's "stack", its emission, its opacity and its blend."""
    mat, nt, bsdf = new_material(name)
    color, v, gloss, occ, xy, cover, first = stacked(nt, d)
    if d["stack"].get("vertex_color"):
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 1100)
        color = vmath(nt, "MULTIPLY", color, col.outputs["Color"], y=1100)
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    if occ is not None:   # (Principled has no occlusion input)
        color = vmath(nt, "SCALE", color, scale=occ, y=1000)
    feed(nt, bsdf.inputs["Base Color"], as_rgba(color))
    # v over 0.1 a metal's share, under it a non-metal's F0 (Specular IOR Level: F0 = 0.08 level)
    if isinstance(v, (int, float)):
        bsdf.inputs["Metallic"].default_value = min(max((v - 0.1) / 0.9, 0.0), 1.0)
        level = 12.5 * min(max(v, 0.0), 0.1)
    else:
        nt.links.new(fmath(nt, "MULTIPLY_ADD", v, 1.0 / 0.9, -0.1 / 0.9, y=-900, clamp=True), bsdf.inputs["Metallic"])
        level = fmath(nt, "MULTIPLY", fmath(nt, "MINIMUM", v, 0.1, y=-1000), 12.5, y=-1000)
    if "Specular IOR Level" in bsdf.inputs:
        feed(nt, bsdf.inputs["Specular IOR Level"], level)
    rough = d.get("roughness_value", 0.6)
    if gloss is not None:
        g = fmath(nt, "MULTIPLY", gloss, 1.0, y=0, clamp=True)
        if d.get("gloss_range"):
            if d.get("gloss_decode") == "sqrt":
                g = one_minus(nt, fmath(nt, "SQRT", one_minus(nt, g, 0), y=0), 0)
            rough = gloss_roughness(nt, g, d["gloss_range"], d.get("gloss_bias", 2.0), 0)
        else:
            rough = one_minus(nt, g, 0)
    feed(nt, bsdf.inputs["Roughness"], rough)
    if xy is not None:   # its shaders' z: 1 - 0.6 (x^2 + y^2)
        z = fmath(nt, "MULTIPLY_ADD", vmath(nt, "DOT_PRODUCT", xy, xy, y=-300).node.outputs["Value"], -0.6, 1.0, y=-300)
        slopes = vmath(nt, "SCALE", xy, scale=fmath(nt, "DIVIDE", 1.0, fmath(nt, "MAXIMUM", z, 0.1, y=-300), y=-300), y=-300)
        for k, wave in enumerate(d["stack"].get("sea") or []):
            own = sea_slopes(nt, wave, -1500 - 300 * k)
            slopes = slopes if own is None else vmath(nt, "ADD", slopes, own, y=-300)
        normal_out(nt, bsdf, slopes,
                   (d.get("normal") or {}).get("flip_y", False), -300)
    e = tex_node(nt, d.get("emissive"), True, -600)
    if e is not None:
        ec = d["emissive"].get("color")
        feed(nt, bsdf.inputs["Emission Color"], vmath(nt, "MULTIPLY", e.outputs["Color"], tuple(ec), y=-600) if ec else e.outputs["Color"])
        bsdf.inputs["Emission Strength"].default_value = glow_strength(d["emissive"])
    if first is not None:
        nt.nodes.active = first
    if d["stack"].get("glass"):
        glass_pane(mat, nt, bsdf, color, v, cover)
        return mat
    if src is None:   # a model's: the sidecar's alpha
        src = sidecar_alpha(d, None)
    if d["stack"].get("covers"):
        if isinstance(cover, (int, float)):
            one = nt.nodes.new("ShaderNodeValue")
            one.outputs[0].default_value = cover
            cover = one.outputs[0]
        if any(Ly.get("weight") == "vertex_alpha" for Ly in d["stack"]["layers"]):
            mat["graywolf_vertex_color"] = True
        if src.get("alphaMode", "OPAQUE") == "OPAQUE":
            src = sidecar_alpha(d, None)
        set_alpha(mat, nt, bsdf, None, src, cover)
    through = d.get("transmission")
    t = tex_node(nt, {"path": through["path"]}, through.get("srgb", False), -1700, stack_uv(nt, d["stack"]["layers"][0], -1700)) if through and through.get("path") else None
    if through and (t is not None or not through.get("path")):   # (its map is the colour let through, not times the albedo; none: white)
        light = 1.0 if t is None else t.outputs["Color"]
        if t is not None and not through.get("srgb"):   # one channel
            light = channel(nt, t, through.get("channel", "r"), -1700)
        if through.get("hue"):   # times the albedo over its brightest channel
            sep = nt.nodes.new("ShaderNodeSeparateColor")
            feed(nt, sep.inputs[0], as_rgba(color))
            top = fmath(nt, "MAXIMUM", fmath(nt, "MAXIMUM", sep.outputs[0], sep.outputs[1], y=-1900), fmath(nt, "MAXIMUM", sep.outputs[2], 1e-3, y=-1900), y=-1900)
            hue = vmath(nt, "SCALE", color, y=-1900, scale=fmath(nt, "DIVIDE", 1.0, top, y=-1900))
            light = vmath(nt, "SCALE", hue, y=-1900, scale=light) if not through.get("srgb") else vmath(nt, "MULTIPLY", hue, light, y=-1900)
        elif not through.get("srgb"):
            light = vmath(nt, "SCALE", (1.0, 1.0, 1.0), y=-1900, scale=light)
        light_through(nt, bsdf, {"color": through.get("color", [1, 1, 1])}, light)
    return mat


def sidecar_material(name, d, src):
    if d.get("stack"):
        return stack_material(name, d, src)
    mat, nt, bsdf = new_material(name)
    L = nt.links
    base_rough = d.get("roughness_value", 0.6)
    bsdf.inputs["Roughness"].default_value = base_rough
    bsdf.inputs["Metallic"].default_value = d.get("metalness_value", 0.0)
    uv = None
    placed = is_placed(d.get("albedo"))
    tiled = [k for k in ("roughness", "occlusion", "specular", "metalness", "normal") if is_placed(d.get(k))]
    if (d.get("layers") or d.get("tint") or d.get("alpha_map") or d.get("detail") or placed or "uv_scale" in (d.get("emissive") or {})
            or tiled or d.get("object_color") or d.get("detail_normal") or is_placed((d.get("color_tint") or {}).get("mask"))
            or d.get("weather_cover")):
        uvn = nt.nodes.new("ShaderNodeUVMap")
        uvn.location = (-1300, 0)
        uv = uvn.outputs["UV"]

    def at(key, y):   # the UVs one of the maps is sampled at (none: the mesh's)
        return placed_uv(nt, uv, d[key], y) if key in tiled else None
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
        if gamma and d.get("layers_linear"):
            color = color_power(nt, color, gamma, 300)
        ct = d["layers"][0].get("color_tint")   # the first layer's own (the base's, under the others)
        if ct:
            color = diffuse_tinted(nt, d, ct, albedo, color)
        color, covers = blended_layers(nt, d, uv, color, not gamma, gamma if d.get("layers_linear") else 0.0)
        if gamma and d.get("layers_linear"):
            gamma = 0.0
    if color is not None and gamma:
        g = nt.nodes.new("ShaderNodeGamma")
        g.location = (-450, 300)
        g.inputs["Gamma"].default_value = gamma
        nt.links.new(color, g.inputs["Color"])
        color = g.outputs[0]
    rough = det = None

    def own_rough():
        r = roughness_of(nt, d.get("roughness"), base_rough, 0, at("roughness", 0), gloss_range=d.get("gloss_range"),
                         gloss_bias=d.get("gloss_bias", 2.0), gloss_sqrt=d.get("gloss_decode") == "sqrt", span=d.get("roughness_range"),
                         over=(lambda v: over_value(nt, covers, "roughness", v, 0)) if any("roughness" in Ly for Ly, f, own in covers) else None)
        if d.get("normal_variance"):
            dn = d.get("detail_normal")
            r = varied(nt, r, d["normal_variance"], d.get("normal"), dn, uv, placed_uv(nt, uv, dn, -100) if dn and uv is not None else uv,
                       d.get("roughness_range"), -100)
        return r
    if d.get("layers") and not over:
        color, rough, det, first, layers_metal = layered(nt, d, uv, base_rough)
        if any(Ly.get("vertex_alpha") for Ly in d["layers"]):
            mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
        if layers_metal is not None:
            feed(nt, bsdf.inputs["Metallic"], layers_metal)
        albedo = albedo or first
    after = bool((d.get("object_color") or {}).get("tint_after"))   # the tint over the object's colour too
)PY"
R"PY(    if after and color is not None and not isinstance(color, tuple):
        color = over_object(nt, d["object_color"], color, uv)
    if color is not None and not isinstance(color, tuple) and (d.get("tint") or d.get("color_tint")):
        color = tinted(nt, d, color, uv, albedo)
    if color is not None and not isinstance(color, tuple) and d.get("object_color") and not after and not d["object_color"].get("layers"):
        color = over_object(nt, d["object_color"], color, uv)
    if color is not None and not isinstance(color, tuple) and d.get("top_cover"):
        color = top_covered(nt, d["top_cover"], color)
    if color is not None and not isinstance(color, tuple) and d.get("detail"):
        color = detailed(nt, d["detail"], color, uv)
    if color is not None and not isinstance(color, tuple) and d.get("vertex_color"):   # times the vertices' (Call of Duty 4's lit surfaces)
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 750)
        color = vmath(nt, "MULTIPLY", color, color_power(nt, col.outputs["Color"], 1 / 2.2, 750) if d.get("vertex_color_linear") else col.outputs["Color"], y=750)
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    leaf = color   # what a leaf's light through is times (light_through)
    # the occlusion darkens the colour (Principled has no occlusion input)
    o = tex_node(nt, d.get("occlusion"), False, 500, at("occlusion", 500))
    ao = mirrored = None
    if o is not None:
        ao = channel(nt, o, d["occlusion"].get("channel", "r"), 500)
        if d["occlusion"].get("reflections"):
            o["graywolf_layered"] = True   # (cover_maps leaves it)
            ao = over_value(nt, covers, "occlusion", ao, 500, 1.0) if covers else ao
            mirrored = fmath(nt, "POWER", ao, d["occlusion"].get("gamma", 1.0), y=500)
    if ao is not None and mirrored is None and color is not None and not isinstance(color, tuple):
        if "gamma" in d["occlusion"]:
            ao = fmath(nt, "ADD", fmath(nt, "POWER", ao, d["occlusion"]["gamma"], y=500), d["occlusion"].get("bias", 0.0), y=500, clamp=True)
        mat["graywolf_occlusion"] = {"node": ao.node.name, "output": list(ao.node.outputs).index(ao)}   # (map_import's reflections take it too)
        color = mix(nt, "RGBA", ao, (0.0, 0.0, 0.0, 1.0), color, 500)
    # a metal's mask (Treyarch's: diffuse c (1 - m), F0 lerp(0.04, tint, m)): Metallic m, Base Color lerp(c, tint, m)
    metal = (d.get("specular") or {}).get("metal") and not d.get("metalness")
    if metal and color is not None:
        mv = metal_mask(nt, d["specular"], -900, at("specular", -900))
        color = mix(nt, "RGBA", mv, color, rgba(d["specular"].get("tint", [1, 1, 1])), 400)
        feed(nt, bsdf.inputs["Metallic"], mv)
        if "Specular IOR Level" in bsdf.inputs:
            bsdf.inputs["Specular IOR Level"].default_value = 0.5   # the 0.04 of what is not metal
    if color is not None:
        feed(nt, bsdf.inputs["Base Color"], color)
    elif film is not None:
        bsdf.inputs["Base Color"].default_value = (0.0, 0.0, 0.0, 1.0)
    elif d.get("base_color"):   # no colour map: its flat colour
        bsdf.inputs["Base Color"].default_value = rgba(d["base_color"])
    # metal workflow: the metalness map; else a specular map, its F0 as Specular IOR Level
    # (F0 = 0.08 * level), a pre-PBR one's colour times its scale
    mt = tex_node(nt, d.get("metalness"), False, -900, at("metalness", -900))
    if mt is not None:
        mv = channel(nt, mt, d["metalness"].get("channel", "r"), -900)
        if any("metalness" in Ly or "metalness_value" in Ly for Ly, f, own in covers):
            mt["graywolf_layered"] = True   # (cover_maps leaves it)
            mv = over_value(nt, covers, "metalness", mv, -900)
        enc = d["metalness"].get("encoding")
        if enc in ("reflectance", "reflectance_linear"):
            # a reflectance (Materials::FromReflectance): v (WWII: squared), metal (v - 0.1) / 0.9,
            # a non-metal's F0 min(v, 0.1) as Specular IOR Level (F0 = 0.08 * level)
            if "range" in d["metalness"]:   # the map's value under a scale and a bias
                mv = fmath(nt, "MULTIPLY_ADD", mv, *d["metalness"]["range"], y=-900)
            v = fmath(nt, "MULTIPLY", mv, mv, y=-900) if enc == "reflectance" else mv
            if "Specular IOR Level" in bsdf.inputs:
                feed(nt, bsdf.inputs["Specular IOR Level"], fmath(nt, "MULTIPLY", fmath(nt, "MINIMUM", v, 0.1, y=-1000), 12.5, y=-1000))
            mv = fmath(nt, "MULTIPLY_ADD", v, 1.0 / 0.9, -0.1 / 0.9, y=-900, clamp=True)
        elif d["metalness"].get("invert"):   # Black Ops' paint: a metal where it is 0
            mv = fmath(nt, "SUBTRACT", 1.0, mv, y=-900)
            mat["graywolf_paint"] = True   # map_import's baked light on it leaves the metal's diffuse out
        feed(nt, bsdf.inputs["Metallic"], mv)
        if mirrored is not None and bsdf.inputs["Base Color"].is_linked:   # a metal's reflection is its colour
            c = bsdf.inputs["Base Color"].links[0].from_socket
            feed(nt, bsdf.inputs["Base Color"], vmath(nt, "SCALE", c, y=500, scale=mix(nt, "FLOAT", mv, 1.0, mirrored, 500)))
    # a specular map not sRGB (MW2 to Ghosts: map^2) read as data and raised to its gamma
    sgamma = (d.get("specular") or {}).get("gamma", 0.0)
    smask = (d.get("specular") or {}).get("mask", False)
    sp = tex_node(nt, d.get("specular"), not sgamma and not smask, -900, at("specular", -900)) if mt is None and not metal else None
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
    if mirrored is not None and "Specular IOR Level" in bsdf.inputs:   # the occlusion of the reflections alone
        s = bsdf.inputs["Specular IOR Level"]
        feed(nt, s, fmath(nt, "MULTIPLY", s.links[0].from_socket if s.is_linked else s.default_value, mirrored, y=-900))
    n = normal_xy(nt, d["normal"], -300, at("normal", -300)) if d.get("normal") else None
    if d.get("detail_normal"):   # a tiled normal added to the base's
        dn = normal_xy(nt, d["detail_normal"], -450, placed_uv(nt, uv, d["detail_normal"], -450))
        if dn is not None:
            n = dn if n is None else vmath(nt, "ADD", n, dn, y=-400)
    if det is not None and not isinstance(det, tuple):
        n = vmath(nt, "ADD", (0.0, 0.0, 0.0) if n is None else n, det, y=-300)
    if d.get("weather_cover") and bsdf.inputs["Base Color"].is_linked:
        if rough is None:
            rough = own_rough()
        color, rough, n = weathered(nt, d["weather_cover"], uv, bsdf.inputs["Base Color"].links[0].from_socket, rough, n, d.get("normal", {}).get("flip_y", False))
        feed(nt, bsdf.inputs["Base Color"], color)
    if n is not None:
        normal_out(nt, bsdf, n, d.get("normal", {}).get("flip_y", False), -300)
    if d.get("canopy"):
        nt.links.new(canopy_normal(nt, d["canopy"]), bsdf.inputs["Normal"])
        mat["graywolf_canopy"] = {k: v if isinstance(v, list) else float(v) for k, v in d["canopy"].items()}   # its light: map_import's model_light
    if d.get("reflect"):
        mat["graywolf_reflect"] = [float(x) for x in d["reflect"]]   # its share by the view's angle: map_import's probe_reflection_group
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
        rough = own_rough()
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
        elif d["emissive"].get("times_alpha"):
            lit = vmath(nt, "SCALE", lit, y=-600, scale=e.outputs["Alpha"])
        if d["emissive"].get("falloff"):   # by the view's angle: n.v to a power, or 1 - n.v
            lit = vmath(nt, "SCALE", lit, y=-600, scale=view_falloff(nt, bsdf, d["emissive"]["falloff"], d["emissive"].get("falloff_invert", False)))
        feed(nt, bsdf.inputs["Emission Color"], lit)
        bsdf.inputs["Emission Strength"].default_value = glow_strength(d["emissive"])
    if albedo is not None:
        nt.nodes.active = albedo   # the solid view's Texture colour: the albedo, not the last map made
    # a map setting the alpha in place of the colour map's: saturate((v - low) / (high - low)) at
    # uv * uv_scale (a reveal map's soft edge)
    alpha = None
    am = d.get("alpha_map")
    if am and uv is not None:
        if "uv_offset" in am or "uv_rotation" in am:
            muv = placed_uv(nt, uv, am, -1200)
        else:
            muv = flip_v(nt, vmath(nt, "MULTIPLY", flip_v(nt, uv, -1200), tuple(am.get("uv_scale", [1, 1])) + (1.0,), y=-1200), -1200)
        at = tex_node(nt, am, False, -1200, muv)
        if at is not None:
            v = channel(nt, at, am.get("channel", "r"), -1200)
            if am.get("invert"):
                v = one_minus(nt, v, -1200)
            if am.get("reveal") or am.get("sharp"):   # by the vertex alpha, as a decal's shader does
                col = nt.nodes.new("ShaderNodeVertexColor")
                col.layer_name = "Col"
                col.location = (-900, -1400)
                w = fmath(nt, "MULTIPLY_ADD", col.outputs["Alpha"], 0.998, 0.001, y=-1400, clamp=True) if am.get("reveal") else col.outputs["Alpha"]
                alpha = worn(nt, am, v, w, -1400)
                mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
        if at is not None and alpha is None:
            r = nt.nodes.new("ShaderNodeMapRange")
            r.location = (-450, -1200)
            r.clamp = True
)PY"
R"PY(            nt.links.new(v, r.inputs["Value"])
            r.inputs["From Min"].default_value = am.get("low", 0.0)
            r.inputs["From Max"].default_value = am.get("high", 1.0)
            alpha = r.outputs["Result"]
        by = am.get("times")   # times another map's channel (the decal's own opacity under its reveal)
        bt = tex_node(nt, by, False, -1500, muv) if by and alpha is not None else None
        if bt is not None:
            alpha = fmath(nt, "MULTIPLY", alpha, channel(nt, bt, by.get("channel", "r"), -1500), y=-1400)
    if film is not None:
        value = nt.nodes.new("ShaderNodeValue")
        value.location = (-450, 600)
        value.outputs[0].default_value = film
        alpha = value.outputs[0]
    if d.get("weight_alpha"):
        wn = nt.nodes.new("ShaderNodeVertexColor")
        wn.layer_name = "LayerWeights"
        wn.location = (-900, -1400)
        nt["graywolf_LayerWeights"] = True   # its mesh needs that layer, all white or not
        alpha = channel(nt, wn, "r", -1400)
    if src is None:   # a model's: the sidecar's alpha
        src = sidecar_alpha(d, albedo)
        if alpha is not None and src["alphaMode"] == "OPAQUE":
            src = {"alphaMode": "MASK", "alphaCutoff": d.get("alpha_cutoff", 0.5)}
    if d.get("layers_alpha") is not None and albedo is not None:   # the screens' layers together
        alpha = fmath(nt, "MULTIPLY", albedo.outputs["Alpha"], d["layers_alpha"], y=600)
        for Ly, f, own in covers:
            alpha = fmath(nt, "ADD", alpha, f, y=600, clamp=True)
        alpha = fmath(nt, "SQRT", alpha, y=600)
    if d.get("vertex_alpha") and (alpha is not None or albedo is not None):
        col = nt.nodes.new("ShaderNodeVertexColor")
        col.layer_name = "Col"
        col.location = (-700, 600)
        alpha = fmath(nt, "MULTIPLY", alpha if alpha is not None else albedo.outputs["Alpha"], col.outputs["Alpha"], y=600)
        mat["graywolf_vertex_color"] = True   # its mesh needs its "Col" layer, all white or not
    if d.get("alpha_power") and (alpha is not None or albedo is not None):   # the shader writes a power of it
        alpha = fmath(nt, "POWER", alpha if alpha is not None else albedo.outputs["Alpha"], d["alpha_power"], y=600)
    if glow is not None:
        base = alpha if alpha is not None else albedo.outputs["Alpha"] if albedo is not None else 0.0
        alpha = fmath(nt, "ADD", base, glow, y=600, clamp=True)
    set_alpha(mat, nt, bsdf, albedo, src, alpha)
    if covers:
        cover_maps(nt, d, covers)
    if d.get("multiply"):
        multiply_decal(mat, nt, albedo, src, d.get("multiply_fades", False), d.get("multiply_display", False), d.get("multiply_frame", 0))
    elif d.get("additive"):
        additive_layer(mat, nt, albedo, color, d.get("additive_lit", False), d.get("additive_solid", False), d.get("facing_fade"))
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
    if d.get("transmission"):
        light_through(nt, bsdf, d["transmission"], leaf, uv)
    if d.get("glass"):
        glass_over(mat, nt, bsdf, d["glass"], alpha if alpha is not None else albedo.outputs["Alpha"] if albedo is not None else None, uv)
    return mat


# a game's unit of light in the scene's radiance (map_import sets it when the map says its sun's): what an emission's
# "scale" is times; None: not known (a model alone)
GLOW_UNIT = None


def glow_strength(em):
    """How strong an emission is: its "scale" in the unit of the game's light, as its lamps; one the game draws
    relative to the frame's own exposure ("relative"), or a model alone, is a display's: no more than 1."""
    k = em.get("scale")
    if k is None:
        return 1.0
    return min(k, 1.0) if em.get("relative") or GLOW_UNIT is None else k * GLOW_UNIT


def view_falloff(nt, bsdf, power, invert):
    """saturate(n.v)^power, or (1 - n.v)^power"""
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, -900)
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, -900)
    nt.links.new(geo.outputs["Normal"], dot.inputs[0])
    nt.links.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "MULTIPLY", dot.outputs["Value"], 1.0, y=-900, clamp=True)
    return fmath(nt, "POWER", one_minus(nt, nv, -900) if invert else nv, power, y=-900)


def light_through(nt, bsdf, t, color, uv=None):
    """The light a thin surface lets through (the sidecar's "transmission": leaves, cloth, paper): a Translucent
    BSDF beside the lit one, of color^power (the albedo; power 0: white) x "color" x the map's channel (a
    thickness: 1 - it), where the surface is not cut out."""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    if out is None or not out.inputs["Surface"].is_linked:
        return
    y = -1700
    c = tuple(t.get("color", [1.0, 1.0, 1.0]))
    p = t.get("power", 1.0)
    if p and color is not None:
        c = vmath(nt, "MULTIPLY", color if p == 1.0 else color_power(nt, color, p, y), c, y=y)
    m = tex_node(nt, t, t.get("srgb", False), y) if t.get("path") else None
    if m is not None:
        v = channel(nt, m, t.get("channel", "r"), y)
        c = vmath(nt, "SCALE", c, y=y, scale=one_minus(nt, v, y) if t.get("invert") else v)
    a = bsdf.inputs["Alpha"]
    if a.is_linked:
        c = vmath(nt, "SCALE", c, y=y, scale=a.links[0].from_socket)
    thin, add = nt.nodes.new("ShaderNodeBsdfTranslucent"), nt.nodes.new("ShaderNodeAddShader")
    thin.location, add.location = (out.location.x - 400, out.location.y - 200), (out.location.x - 200, out.location.y)
    feed(nt, thin.inputs["Color"], c if not isinstance(c, tuple) else c + (1.0,))
    if bsdf.inputs["Normal"].is_linked:
        nt.links.new(bsdf.inputs["Normal"].links[0].from_socket, thin.inputs["Normal"])
    nt.links.new(out.inputs["Surface"].links[0].from_socket, add.inputs[0])
    nt.links.new(thin.outputs[0], add.inputs[1])
    nt.links.new(add.outputs[0], out.inputs["Surface"])


def glass_over(mat, nt, bsdf, g, alpha, uv=None):
    """A pane over what lies behind it (the sidecar's "glass"), as the games' glass shaders write it: its opacity a
    ("opacity", else the colour map's alpha) carried to 1 at a grazing view, a' = a + (1 - a)(1 - n.v)^power, its
    body's colour lit times a', what lies behind times (1 - a') T, and its reflection whole, not times a'.
    T: 1, or a thick pane's 1 + a' (transmit e^(-absorb thickness / n.v) - 1). The lit surface's alpha is
    1 - (1 - a') min(T), so that the fog finds it there. Left out: the refraction and its blur."""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    if out is None:
        return
    y = 1500
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, y)
    normal = bsdf.inputs["Normal"].links[0].from_socket if bsdf.inputs["Normal"].is_linked else geo.outputs["Normal"]
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, y)
    nt.links.new(normal, dot.inputs[0])
    nt.links.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "ABSOLUTE", dot.outputs["Value"], y=y)
    flat = one_minus(nt, fmath(nt, "MINIMUM", nv, 1.0, y=y), y)
    a = g["opacity"] if "opacity" in g else alpha if alpha is not None else 1.0
    over = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", flat, g.get("power", 3.4), y=y), one_minus(nt, a, y), a, y=y, clamp=True)
    clear = one_minus(nt, over, y)
    whole = over
    if "absorb" in g:
        deep = fmath(nt, "DIVIDE", 1.0, fmath(nt, "MAXIMUM", nv, 0.05, y=y), y=y)
        m = tex_node(nt, g.get("thickness"), False, y + 300, uv)
        if m is not None:
            deep = fmath(nt, "MULTIPLY", deep, channel(nt, m, g["thickness"].get("channel", "r"), y + 300), y=y)
        through = nt.nodes.new("ShaderNodeCombineXYZ")
        through.location = (-300, y)
        for i, k in enumerate(g["absorb"]):
            feed(nt, through.inputs[i], fmath(nt, "MULTIPLY", fmath(nt, "EXPONENT", fmath(nt, "MULTIPLY", deep, -k, y=y), y=y), g.get("transmit", 1.0), y=y))
        kept = vmath(nt, "SCALE", mix(nt, "VECTOR", over, (1.0, 1.0, 1.0), through.outputs[0], y), y=y, scale=clear)
        sep = nt.nodes.new("ShaderNodeSeparateXYZ")
        sep.location = (-200, y)
        nt.links.new(kept, sep.inputs[0])
        least = fmath(nt, "MINIMUM", fmath(nt, "MINIMUM", sep.outputs[0], sep.outputs[1], y=y), sep.outputs[2], y=y)
        whole = fmath(nt, "MAXIMUM", one_minus(nt, least, y), 0.001, y=y)
        rest = nt.nodes.new("ShaderNodeBsdfTransparent")
        rest.location = (out.location.x - 400, 400)
        nt.links.new(vmath(nt, "SUBTRACT", kept, least, y=y), rest.inputs["Color"])
        add_shader(nt, out, rest.outputs[0])
    base = bsdf.inputs["Base Color"]
    if "body" in g:
        for link in list(base.links):
            nt.links.remove(link)
        base.default_value = rgba(g["body"])
        if whole is not over and any(g["body"]):
            nt.links.new(vmath(nt, "SCALE", tuple(g["body"]), y=y, scale=fmath(nt, "DIVIDE", over, whole, y=y)), base)
    for link in list(bsdf.inputs["Alpha"].links):
        nt.links.remove(link)
    feed(nt, bsdf.inputs["Alpha"], whole)
    if "Specular IOR Level" in bsdf.inputs:   # its reflection is the glossy part below
        for link in list(bsdf.inputs["Specular IOR Level"].links):
            nt.links.remove(link)
        bsdf.inputs["Specular IOR Level"].default_value = 0.0
    gloss = nt.nodes.new("ShaderNodeBsdfGlossy")
    gloss.location = (out.location.x - 400, 250)
    f0 = g.get("f0", 0.04)
    share = fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", flat, 5.0, y=y), 1.0 - f0, f0, y=y)
    nt.links.new(vmath(nt, "SCALE", (1.0, 1.0, 1.0), y=y, scale=share), gloss.inputs["Color"])
    rough = bsdf.inputs["Roughness"]
    feed(nt, gloss.inputs["Roughness"], rough.links[0].from_socket if rough.is_linked else rough.default_value)
    if bsdf.inputs["Normal"].is_linked:
        nt.links.new(normal, gloss.inputs["Normal"])
    add_shader(nt, out, gloss.outputs[0])
    if hasattr(mat, "surface_render_method"):   # Blender 4.2 and later
        mat.surface_render_method = "BLENDED"
    try:
        mat.blend_method = "BLEND"
    except (AttributeError, TypeError):
        pass


def add_shader(nt, out, shader):
    """SHADER added to what the material's output shows."""
    add = nt.nodes.new("ShaderNodeAddShader")
    add.location = (out.location.x - 200, out.location.y - 150)
    nt.links.new(out.inputs["Surface"].links[0].from_socket, add.inputs[0])
    nt.links.new(shader, add.inputs[1])
    nt.links.new(add.outputs[0], out.inputs["Surface"])


def glow_over(nt, em):
    """A glow map added to the lit surface (Black Ops II's phong_emissive: the map's colour, times its
    alpha, to its gamma, times "color"): an Emission of its own beside the surface, whose emission
    input the map's baked light takes."""
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL"), None)
    t = tex_node(nt, em, False, -600)
)PY"
R"PY(    if t is None or out is None or not out.inputs["Surface"].is_linked:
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


def additive_layer(mat, nt, albedo, color, lit=False, solid=False, facing=None):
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
        c = vmath(nt, "MULTIPLY", color, col.outputs["Color"], y=700)
        if facing:   # f (lerp(end, begin, f)), f = sat((n.v)^2 scale + bias), display values
            geo = nt.nodes.new("ShaderNodeNewGeometry")
            v = vmath(nt, "DOT_PRODUCT", geo.outputs["Normal"], geo.outputs["Incoming"], y=800).node.outputs["Value"]
            f = fmath(nt, "MULTIPLY_ADD", fmath(nt, "MULTIPLY", v, v, y=800), facing["scale"], facing["bias"], y=800, clamp=True)
            t = vmath(nt, "SCALE", mix(nt, "RGBA", f, rgba(facing["end"]), rgba(facing["begin"]), 800), y=800, scale=f)
            c = vmath(nt, "MULTIPLY", c, color_power(nt, t, 2.2, 800), y=700)
        nt.links.new(c, glow.inputs["Color"])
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


# ---- water (the sidecar's "water": seas, rivers and pools)


def canopy_normal(nt, c):
    """The normal a tree canopy's shader lights its leaves by (the sidecar's "canopy", Materials::Canopy): the
    vertex's, the same on both sides of a card, turned by "bend" toward the vertex's place in the model
    ("up": seen from that many inches under the model's origin)."""
    y = -1900
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, y)
    side = fmath(nt, "MULTIPLY_ADD", geo.outputs["Backfacing"], -2.0, 1.0, y=y)   # Blender turns a back face's
    stored = vmath(nt, "SCALE", geo.outputs["Normal"], y=y, scale=side)
    at = nt.nodes.new("ShaderNodeTexCoord")
    at.location = (-1500, y - 300)
    turn = nt.nodes.new("ShaderNodeVectorTransform")
)PY"
R"PY(    turn.location = (-1300, y - 300)
    turn.vector_type, turn.convert_from, turn.convert_to = "VECTOR", "OBJECT", "WORLD"
    nt.links.new(at.outputs["Object"], turn.inputs[0])
    out = vmath(nt, "NORMALIZE", vmath(nt, "ADD", turn.outputs[0], (0.0, 0.0, c.get("up", 0.0) * INCH), y=y), y=y)
    return vmath(nt, "NORMALIZE", mix(nt, "VECTOR", c.get("bend", 0.0), stored, out, y), y=y)


def wants_vertex_alpha(d):
    """A material fading by the vertex colour's alpha, or an additive one (times the vertices'
    colour): its mesh needs the colours, all white or not (a missing layer reads as black)."""
    d = d or {}
    w = d.get("water") or {}
    st = d.get("stack") or {}
    if st.get("vertex_color") or any(Ly.get("weight") == "vertex_alpha" for Ly in st.get("layers") or []):
        return True
    return bool(w.get("vertex_alpha") or w.get("vertex_color") or d.get("darken") or (d.get("canopy") or {}).get("occlusion") or (d.get("alpha_map") or {}).get("reveal") or (d.get("alpha_map") or {}).get("sharp") or any(d.get(k) for k in (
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


def world_waves(nt, bsdf, d, inch):
    """The waves a water lays on the world (the sidecar's water.waves: {scale x, y, c, s} a game unit, uv = (sx x c -
    sy y s, sx x s + sy y c)): the normal map's slopes, and those of the finer map twice, along the first's axes; fed
    to BSDF's normal, in the world's space. False without them."""
    w = d["water"]
    rows = w.get("waves") or []
    if not rows or not d.get("normal"):
        return False
    c, s = rows[0][2], rows[0][3]
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1700, -500)
    hi = w.get("waves_hi")
    fine = dict(hi, encoding="slope", slope={"x": "r", "y": "g", "scale": [hi["slope"][0]] * 2, "bias": [hi["slope"][1]] * 2}) if hi else None
    total = None
    for i, row in enumerate(rows):
        m = d["normal"] if i == 0 else fine
        if m is None:
            break
        sx, sy = row[0] / inch, row[1] / inch
        y = -500 - 300 * i
        sep = nt.nodes.new("ShaderNodeSeparateXYZ")
        sep.location = (-1500, y)
        nt.links.new(geo.outputs["Position"], sep.inputs[0])
        at = nt.nodes.new("ShaderNodeCombineXYZ")
        at.location = (-1100, y)
        for k, (a, b) in enumerate(((sx * c, -sy * s), (sx * s, sy * c))):
            nt.links.new(fmath(nt, "MULTIPLY_ADD", sep.outputs[0], a, fmath(nt, "MULTIPLY", sep.outputs[1], b, y=y), y=y), at.inputs[k])
        xy = normal_xy(nt, m, y, flip_v(nt, at.outputs[0], y))
        if xy is not None:
            total = xy if total is None else vmath(nt, "ADD", total, xy, None, y)
    if total is None:
        return False
    # the slopes run along the first waves' u and v on the world
    fx, fy = (1.0 if rows[0][0] >= 0 else -1.0), (1.0 if rows[0][1] >= 0 else -1.0)
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    sep.location = (-500, -500)
    nt.links.new(total, sep.inputs[0])
    out = nt.nodes.new("ShaderNodeCombineXYZ")
    out.location = (-350, -500)
)PY"
R"PY(    for k, (a, b) in enumerate(((fx * c, fx * s), (-fy * s, fy * c))):
        nt.links.new(fmath(nt, "MULTIPLY_ADD", sep.outputs[0], a, fmath(nt, "MULTIPLY", sep.outputs[1], b, y=-500), y=-500), out.inputs[k])
    normal_out(nt, bsdf, out.outputs[0], True, -500)
    bsdf.inputs["Normal"].links[0].from_node.space = "WORLD"
    return True


# the level's sea (extras.sea: what its water scatters and absorbs a game unit; map_import sets it), or, for one that
# says none, the values most levels of Black Ops 4 and Cold War hold
SEA = None
SEA_USUAL = {"scatter": [7.4484e-05, 2.4101e-04, 2.912e-04], "absorb": [8.0777e-03, 3.4919e-03, 3.6161e-03]}


def sea_water_material(name, d, inch, depth=None):
    """An open sea (Black Ops 4's, Cold War's), which has no colour of its own: what lies under it through d inches
    of the level's water, T = e^(-(absorb + scatter) d (1 + n.v)), the light the water scatters back in place of
    the rest, and the sky's reflection F = 0.02 + 0.98 (1 - n.v)^5. The game keeps the scattered light in a table it
    computes as it runs: here the reflectance of deep water, 0.33 scatter / (scatter + absorb), stands for it. Left
    out: the foam, the refraction, the waves' drift."""
    mat, nt, bsdf = new_material(name)
    L = nt.links
    w = d["water"]
    out = next(n for n in nt.nodes if n.type == "OUTPUT_MATERIAL")
    bsdf.inputs["Roughness"].default_value = d.get("roughness_value", 0.1)
    bsdf.inputs["Metallic"].default_value = 0.0
    if not world_waves(nt, bsdf, d, inch):   # (computed as the game runs: a swell in their place)
        swell, bump, geo0 = nt.nodes.new("ShaderNodeTexNoise"), nt.nodes.new("ShaderNodeBump"), nt.nodes.new("ShaderNodeNewGeometry")
        swell.inputs["Scale"].default_value = 0.35
        swell.inputs["Detail"].default_value = 6.0
        bump.inputs["Strength"].default_value = 0.35
        bump.inputs["Distance"].default_value = 0.35
        L.new(geo0.outputs["Position"], swell.inputs["Vector"])
        L.new(swell.outputs[0], bump.inputs["Height"])
        L.new(bump.outputs[0], bsdf.inputs["Normal"])
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    geo.location = (-1500, 700)
    dot = nt.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    dot.location = (-900, 700)
    L.new(bsdf.inputs["Normal"].links[0].from_socket, dot.inputs[0])
    L.new(geo.outputs["Incoming"], dot.inputs[1])
    nv = fmath(nt, "MULTIPLY", dot.outputs["Value"], 1.0, y=700, clamp=True)
    f0 = w.get("f0", 0.02)
    under = one_minus(nt, fmath(nt, "MULTIPLY_ADD", fmath(nt, "POWER", one_minus(nt, nv, 700), 5.0, y=700), 1.0 - f0, f0, y=700), 700)
    sea = SEA or SEA_USUAL
    most = w.get("sea_depth", 1500.0)
    x = water_fade(nt, dict(w, depth_fade=1.0 / most, depth_curve=False), depth, inch)
    gone = [a + s for a, s in zip(sea["absorb"], sea["scatter"])]
    through = nt.nodes.new("ShaderNodeCombineXYZ")
    through.location = (-500, 1200)
    path = most * 2.0 if x is None else fmath(nt, "MULTIPLY", fmath(nt, "MULTIPLY", x, most, y=1200), fmath(nt, "ADD", nv, 1.0, y=1200), y=1200)
    for i, k in enumerate(gone):
        feed(nt, through.inputs[i], math.exp(-k * path) if x is None else fmath(nt, "EXPONENT", fmath(nt, "MULTIPLY", path, -k, y=1200), y=1200))
    deep = tuple(0.33 * s / max(g, 1e-9) for s, g in zip(sea["scatter"], gone))
    body = vmath(nt, "MULTIPLY", vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), through.outputs[0], y=1000), deep, y=1000)
    clear = vmath(nt, "SCALE", through.outputs[0], None, None, 600, under)
    sep = nt.nodes.new("ShaderNodeSeparateXYZ")
    sep.location = (-200, 600)
    L.new(clear, sep.inputs[0])
    least = fmath(nt, "MINIMUM", fmath(nt, "MINIMUM", sep.outputs[0], sep.outputs[1], y=600), sep.outputs[2], y=600)
    alpha = fmath(nt, "MAXIMUM", one_minus(nt, least, 500), 0.001, y=500)
    feed(nt, bsdf.inputs["Alpha"], alpha)
    L.new(vmath(nt, "SCALE", body, None, None, 300, fmath(nt, "DIVIDE", under, alpha, y=400)), bsdf.inputs["Base Color"])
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
    mat.diffuse_color = tuple(4 * c for c in deep) + (1.0,)   # the solid view's colour
    return mat


def shore_water_material(name, d, inch=INCH):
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
    waved = world_waves(nt, bsdf, d, inch)
    slopes = normal_xy(nt, d["normal"], -500, water_uv(nt, w)) if d.get("normal") and not waved else None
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
        return shore_water_material(name, d, inch)
    if d["water"].get("sea"):
        return sea_water_material(name, d, inch, depth)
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
)PY"
R"PY(        normal_out(nt, bsdf, slopes, bool(world) or bool(d["normal"].get("flip_y")), -500)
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
    strip_at = nt.nodes.new("ShaderNodeCombineXYZ") if w.get("by_angle") else None
    if strip_at is not None:   # a strip by the view's angle, squared
        strip_at.location = (-900, 300)
        feed(nt, strip_at.inputs[0], fmath(nt, "POWER", one_minus(nt, nv, 300), 2.0, y=300))
        strip_at.inputs[1].default_value = 0.5
    by_angle = tex_node(nt, w["by_angle"], True, 300, strip_at.outputs[0]) if strip_at is not None else None
    if by_angle is not None:
        by_angle.extension = "EXTEND"
        color = vmath(nt, "SCALE", by_angle.outputs["Color"], None, None, 300, w["by_angle"].get("scale", 1.0))
    elif albedo is not None:
        color = albedo.outputs["Color"]
        if (d["albedo"].get("gamma") or 1.0) != 1.0:
            g = nt.nodes.new("ShaderNodeGamma")
            g.location = (-450, 300)
            g.inputs["Gamma"].default_value = d["albedo"]["gamma"]
            L.new(color, g.inputs["Color"])
            color = g.outputs[0]
        down = tex_node(nt, w.get("facing_map"), False, 150, uv)
        if down is not None:   # the colour map seen grazing, this one straight down
            color = mix(nt, "RGBA", nv, color, color_power(nt, down.outputs["Color"], d["albedo"].get("gamma") or 1.0, 150), 300)
        if w.get("body_scale"):
            color = vmath(nt, "SCALE", color, None, None, 300, w["body_scale"])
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
    if w.get("unlit"):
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
            lum.append(t[t > 1e-4] ** (2 if m.get("light_space") == "squared" else 1))
    lum = np.concatenate(lum) if lum else np.zeros(0)
    return float(np.median(lum)) if len(lum) else 0.0


# map_lighting: what the scene's extras say of its baked light (none: the map has none)
)PY"
R"PY(BAKED = (DOC.get("scenes") or [{}])[DOC.get("scene", 0)].get("extras", {}).get("baked_light")
BAKED_FACES = ("baked_px", "baked_nx", "baked_py", "baked_ny", "baked_pz", "baked_nz")
# the lightmaps hold the lamps' bounce only, the game draws the lamps over them (Modern Warfare 2019 on)
LAMPS_LIVE = (DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps") or {}).get("lamps") == "live"
# what else a placement carries (its node's "baked_extra": Maps::Instance::Extra): how much of the sun reaches it
# (x), the reflection probe it names (y)
REFLECTIONS = (DOC.get("scenes") or [{}])[DOC.get("scene", 0)].get("extras", {}).get("reflections")
if BAKED and (BAKED.get("sun") or REFLECTIONS):
    BAKED_FACES += ("baked_extra",)


def look_probes():
    """the reflection probes of <map>_look.json that have an image, as [(record, values)]; empty when nothing draws them"""
    name = os.path.join(DIR, os.path.splitext(os.path.basename(GLB))[0] + "_look.json")
    if PROBES is False or not BAKED or BAKED.get("models_only") or REFLECTIONS or not os.path.exists(name):
        return []
    with open(name, encoding="utf-8") as at:
        found = json.load(at).get("reflection_probes", [])
    # (Black Ops 4's, without attenuation boxes, change little and may ask for more memory than there is)
    if PROBES is None and not any(p.get("values", {}).get("attenuation") for p in found):
        return []
    return [(p, p.get("values", {})) for p in found
            if p.get("layout") == "panorama" and "slice" in p and os.path.exists(os.path.join(DIR, p["image"]))]


LOOK_PROBES = look_probes()
if LOOK_PROBES:
    BAKED_FACES += ("baked_probe",)   # a placement's: the probe it reflects + 1 (x), that probe's exposure as shown (y)


def box_weight(b, P):
    """how much an attenuation box of a probe holds the points P (game units): the product of its sides' fades"""
    D = (P - np.asarray(b["origin"], np.float32)) @ np.asarray(b["axis"], np.float32).reshape(3, 3).T
    if b.get("planes"):   # its own (normal, distance, fade), inside where n . p >= distance
        w = np.ones(len(P), np.float32)
        for nx, ny, nz, d, fade in b["planes"]:
            w *= np.clip((D @ np.array((nx, ny, nz), np.float32) + (0.0 if b.get("taken") else fade) - d) / max(fade, 0.1), 0.0, 1.0)
        return w
    lo, hi = np.maximum(b["fade"][:3], 0.01), np.maximum(b["fade"][3:], 0.01)
    return (np.clip((b["high"] + hi - D) / hi, 0.0, 1.0) * np.clip((b["low"] + lo + D) / lo, 0.0, 1.0)).prod(1).astype(np.float32)


def look_probe_at(P):
    """the probe (its place in LOOK_PROBES) each point P (game units) reflects: the game adds them by their weights, the
    overriding ones first and the level's own for what they leave; the heaviest is taken here. A probe without attenuation
    boxes holds the inside of its box (the smallest first)"""
    P = np.asarray(P, np.float32).reshape(-1, 3)
    own = next((i for i, (_, v) in enumerate(LOOK_PROBES) if v.get("global")), None)
    best, who = np.zeros(len(P), np.float32), np.full(len(P), -1, np.int32)
    total = np.zeros(len(P), np.float32)
    plain = np.full(len(P), np.inf, np.float32)
    if not len(P):
        return who
    least, most = P.min(0), P.max(0)
    order = sorted(range(len(LOOK_PROBES)), key=lambda i: not LOOK_PROBES[i][1].get("override"))
    taken = None
    for i in order:
        p, v = LOOK_PROBES[i]
        if i == own or v.get("disabled"):
            continue
        if taken is None and not v.get("override"):   # what the overriding ones leave to the others
            taken = total.copy()
        boxes = v.get("attenuation")
        if boxes:
            near = np.zeros(len(P), bool)
            for b in boxes:
                if "reach" not in b:   # its bounds in the world, its fades in
                    r = (np.maximum(np.add(b["low"], b["fade"][:3]), np.add(b["high"], b["fade"][3:])).clip(0) + 1.0) @ np.abs(
                        np.asarray(b["axis"], np.float32).reshape(3, 3))
                    r = np.inf if b.get("planes") else r
                    b["reach"] = np.subtract(b["origin"], r), np.add(b["origin"], r)
                lo, hi = b["reach"]
                if not b.get("taken") and (most >= lo).all() and (least <= hi).all():
                    near |= ((P >= lo) & (P <= hi)).all(1)
            at = np.nonzero(near)[0]
            if not len(at):
                continue
            w = np.zeros(len(at), np.float32)
            for k, b in enumerate(boxes):
                if k == 0 or not b.get("taken"):
                    w = np.maximum(w, box_weight(b, P[at]))
            for b in boxes[1:]:
                if b.get("taken"):
                    w *= 1.0 - box_weight(b, P[at])
            if not v.get("override"):
                w = np.clip(w - taken[at], 0.0, 1.0)
            total[at] += w
            more = w > best[at]
            best[at[more]], who[at[more]] = w[more], i
        elif p.get("box"):
            half = np.asarray(p["box"]["half"], np.float32)
            D = np.abs((P - np.asarray(p["box"]["center"], np.float32)) @ np.asarray(p["box"]["axis"], np.float32).reshape(3, 3).T)
            size = float(half.prod())
            more = (D <= half).all(1) & (size < plain)
            plain[more], best[more], who[more], total[more] = size, 1.0, i, 1.0
    if own is not None:
        who[(who < 0) | (1.0 - total > best)] = own
    return who


def look_probe_values(P, scale):
    """what a surface at P (game units), its light shown times scale, carries of its probe: its number + 1, its exposure
    so shown (0: the images hold the light itself)"""
    who = look_probe_at(P)
    e = np.array([v.get("exposure", 1.0) for _, v in LOOK_PROBES] + [0.0], np.float32)
    return np.stack((who + 1, e[who] * scale, np.zeros(len(who))), 1).astype(np.float32)
# a lightmap whose models' light was not read, on a map without lamps of its own in the render (its sun is live):
# the lightmap's median on every side of every placed model (a choice), not black models
UNREAD_CUBE = None
if BAKED is None and BAKED_LIGHT and ((((DOC.get("scenes") or [{}])[0].get("extras", {}).get("lightmaps") or {}).get("sun") or {}).get("live") or LAMPS_LIVE):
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
# (a stack's layer may ask for a UV set no mesh of the file has: gather gives its first)
UV_SETS = max([UV_SETS] + [1 + Ly.get("uv_set", 0) for d in SIDECAR.values() for Ly in (d.get("stack") or {}).get("layers", [])])
MATERIALS_BY_INDEX = {}
)PY"
R"PY(SEA = ((DOC.get("scenes") or [{}])[0].get("extras") or {}).get("sea")   # its water (materials.py: sea_water_material)
WATER_DEPTH = {}   # the water under each water material, by its name (bake_water_depth)


ADD_OVER = 0.3   # the displayed value an additive layer takes what lies under to have: a choice


def display_emission(mat, d):
    """An emission its game's shader writes to the frame as a display value (the sidecar's
    emissive.display): that much of the scene's light, over the exposure the map's post applies."""
    d = d or {}
    k = (d.get("emissive") or {}).get("display")
    game_light(mat, d)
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


def game_light(mat, d):
    """An unlit or additive colour worth "unlit_light" of the unit the game gives its
    sun and lamps in: beside the sun lamp, whose 3 W/m2 stand for the game's sun S (LAMP_SCALE = 3 / S), a white
    matte face shows 3 / pi where the game shows S, so 1 of it is LAMP_SCALE / pi. Without the map's unit: 1."""
    k = d.get("unlit_light")
    if not mat.node_tree or not k:
        return
    unit = GLOW_UNIT if GLOW_UNIT is not None else 1.0 / max(k, 1e-6)
    for n in mat.node_tree.nodes:
        if n.type == "BSDF_PRINCIPLED" and "Emission Strength" in n.inputs and not n.inputs["Emission Strength"].is_linked:
            n.inputs["Emission Strength"].default_value *= k * unit
        elif n.type == "EMISSION":
            s = n.inputs["Strength"]
            if s.is_linked:
                feed(mat.node_tree, s, fmath(mat.node_tree, "MULTIPLY", s.links[0].from_socket, k * unit))
            else:
                s.default_value *= k * unit


def add_to_frame(nt, k, unit):
    """An additive card whose game adds to the frame the square root of its light x (Black Ops II:
    frame^2 = light / unit): over a frame of ADD_OVER, the light added is x + 2 ADD_OVER sqrt(x unit)."""
    glow = next((n for n in nt.nodes if n.type == "EMISSION" and n.inputs["Color"].is_linked), None)
    if glow is None:
        return
    x, s = glow.inputs["Color"].links[0].from_socket, glow.inputs["Strength"]
    x = vmath(nt, "SCALE", x, scale=fmath(nt, "MULTIPLY", s.links[0].from_socket, k) if s.is_linked else k)
    more = vmath(nt, "SCALE", color_power(nt, x, 0.5), scale=2.0 * ADD_OVER * unit ** 0.5)
    for link in list(s.links):
        nt.links.remove(link)
    s.default_value = 1.0
    nt.links.new(vmath(nt, "ADD", x, more), glow.inputs["Color"])


def baked_light_node():
    """The group the materials take the baked light by, empty until baked_light_group fills it."""
    g = bpy.data.node_groups.get("GrayWolf baked light")
    if g is None:
        g = bpy.data.node_groups.new("GrayWolf baked light", "ShaderNodeTree")
        g.interface.new_socket("Light", in_out="OUTPUT", socket_type="NodeSocketColor")
    return g


def wire_baked_light(mat):
    """A material's emission: its base colour times the baked light, so the map shows the game's
    lighting without Blender's lights (wired as the material is made: DRAFTS)"""
    if mat is None or not mat.use_nodes:
        return
    nt = mat.node_tree
    bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
    emit = bsdf and (bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission"))
    if emit is None or emit.is_linked:
        return
    metal = bsdf.inputs["Metallic"]
    if not metal.is_linked and metal.default_value >= 1.0:   # all metal: no diffuse for the light to show on
        return
    gn = nt.nodes.new("ShaderNodeGroup")
    gn.node_tree = baked_light_node()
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


def lit_material(index):
    mat = made_material(index)
    if BAKED_WORLD and BAKED_LIGHT:
        wire_baked_light(mat)
    return mat


def made_material(index):
    name = DOC["materials"][index].get("name", "material")
    d = SIDECAR.get(name)
    if d is not None and d.get("water"):
        return water_material(name, d, SCALE, WATER_DEPTH.get(name))
    if d is not None and normal_only(d):
        return invisible_material(name, d)
    mat = sidecar_material(name, d, DOC["materials"][index]) if d is not None else gltf_material(index)
    display_emission(mat, d)
    return mat


def material(index):
    if index < 0:
        return None
    if index not in MATERIALS_BY_INDEX:
        t = time.time()
        MATERIALS_BY_INDEX[index] = drafted(lambda: lit_material(index))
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
ARRAYS = ("pos", "nrm", "uv", "xuv", "col", "wts", "wts1", "lgt", "lmuv", "lm", "npl", "prb", "shown")


def stack_uv_sets(m):
    """the UV sets after the first a material's "stack" is drawn by"""
    st = (SIDECAR.get(DOC["materials"][m].get("name", "")) or {}).get("stack") if m >= 0 else None
    return {k for k in (Ly.get("uv_set", 0) for Ly in (st or {}).get("layers", [])) if 0 < k < UV_SETS}


def gather(index, world=False):
    src = DOC["meshes"][index]
    pos, nrm, uv, xuv, col, wts, wts1, lgt, lmuv, lm, npl, idx, tmat, lift = [], [], [], [], [], [], [], [], [], [], [], [], [], []
    prb, shown = [], []
    base = 0
    for p in src["primitives"]:
        a = p["attributes"]
        P = accessor(a["POSITION"])
        pos.append(P)
        nrm.append(accessor(a["NORMAL"]) if "NORMAL" in a else np.zeros_like(P))
        uv.append(accessor(a["TEXCOORD_0"]) if "TEXCOORD_0" in a else np.zeros((len(P), 2), np.float32))
        # the other UV sets (TEXCOORD_1..), zero where a primitive has fewer, but its first where its material draws by them
        x = np.zeros((len(P), UV_SETS - 1, 2), np.float32)
        for k in stack_uv_sets(p.get("material", -1)):
            x[:, k - 1] = uv[-1]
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
            shown.append(exposure_scale(accessor(a["_PROBE_EXPOSURE"]), P))
            light = light * shown[-1][:, None]
        else:
            shown.append(np.ones(len(P), np.float32))
        lgt.append(light)
        # a baked lightmap's UV and its number + 1 (0: none)
        lit = "_LIGHTMAP_UV" in a and "lightmap" in p.get("extras", {})
        lmuv.append(accessor(a["_LIGHTMAP_UV"]) if lit else np.zeros((len(P), 2), np.float32))
        lm.append(np.full(len(P), p["extras"]["lightmap"] + 1 if lit else 0, np.int32))
        # 1 where the game draws no primary light (Black Ops: the lightmap's primary page is not theirs)
        npl.append(np.full(len(P), 1 if lit and p["extras"].get("primary_light") is False else 0, np.int32))
        # the reflection probe its surface names (0: none)
        prb.append(accessor(a["_REFLECTION_PROBE"]).ravel() if "_REFLECTION_PROBE" in a else np.zeros(len(P), np.float32))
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
         "lmuv": np.concatenate(lmuv), "lm": np.concatenate(lm), "npl": np.concatenate(npl), "prb": np.concatenate(prb).astype(np.float32), "shown": np.concatenate(shown)}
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
)PY"
R"PY(    return out


def concat(parts):
    if len(parts) == 1:
        return parts[0]
    out = {k: np.concatenate([p[k] for p in parts]) for k in ARRAYS + ("tmat",)}
    base = np.cumsum([0] + [len(p["pos"]) for p in parts[:-1]])
    out["tris"] = np.concatenate([p["tris"] + int(b) for p, b in zip(parts, base)])
    return out


def drawn_layers(d):
    """the layers a material is drawn by: its "stack"'s, else its "layers"""
    return ((d or {}).get("stack") or d or {}).get("layers") or []


def cull_twins(g, m, mat):
    """Backface culling for a cut-out drawn by its "stack" when 9 in 10 of its triangles lie on another's of it, reversed:
    a card modelled once a side, each side drawn from its front alone by the game. Blender's two-sided material draws both
    in one place, and black where one is cut out and the other is not."""
    t = g["tris"][g["tmat"] == m]
    p = g["pos"][t]
    n = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
    key = np.round(p * 1e4).astype(np.int64)
    key = np.take_along_axis(key, np.lexsort((key[:, :, 2], key[:, :, 1], key[:, :, 0]), axis=1)[:, :, None], axis=1).reshape(-1, 9)
    order = np.lexsort(key.T)
    key, n = key[order], n[order]
    same = (key[1:] == key[:-1]).all(axis=1) & (np.einsum("ij,ij->i", n[1:], n[:-1]) < 0)
    if (np.concatenate((same, [False])) | np.concatenate(([False], same))).mean() >= 0.9:
        mat.use_backface_culling = True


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
    asked = {Ly.get("uv_set", 0) for m in mats if m >= 0 for Ly in drawn_layers(SIDECAR.get(DOC["materials"][int(m)].get("name", "")))} - {0}
    sets = [k for k in range(1, UV_SETS) if g["xuv"][:, k - 1].any()]   # a blended surface's other layers' UV sets, a model's second
    room = 7 - int((g["lm"] > 0).any())   # a mesh holds eight UV maps, the lightmap's among them: the sets no material names go first
    if len(sets) > room:
        sets = sorted(sorted(sets, key=lambda k: (k not in asked, k))[:room])
    for k in sets:
        xs = g["xuv"][:, k - 1][idx]
        xs[:, 1] = 1.0 - xs[:, 1]
        me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", xs.astype(np.float32).ravel())
    for k in sorted(asked - set(sets))[:room - len(sets)]:   # its mesh has none: the first (Blender would read 0)
        me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", uvs.astype(np.float32).ravel())
    if (g["lm"] > 0).any():
        lmuvs = g["lmuv"][idx]
        lmuvs[:, 1] = 1.0 - lmuvs[:, 1]
        me.uv_layers.new(name="Lightmap").uv.foreach_set("vector", lmuvs.astype(np.float32).ravel())
        me.attributes.new("graywolf_lightmap", "INT", "POINT").data.foreach_set("value", g["lm"].astype(np.int32))
        if g["npl"].any():
            me.attributes.new("graywolf_no_primary", "INT", "POINT").data.foreach_set("value", g["npl"].astype(np.int32))
    if g["prb"].any():
        me.attributes.new("graywolf_probe", "FLOAT", "POINT").data.foreach_set("value", g["prb"])
    if LOOK_PROBES and g["lgt"].any():
        # the world's: a face names two probes at most, its corners', with their exposures; a corner says how much it is
        # the second's, and how its light is shown (look_reflection_group)
        who = look_probe_at(g["pos"] / SCALE)[g["tris"]]
        one, two = who[:, 0], np.where(who[:, 1] != who[:, 0], who[:, 1], who[:, 2])
        e = np.array([v.get("exposure", 1.0) for _, v in LOOK_PROBES] + [0.0], np.float32)
        me.attributes.new("look_probe", "FLOAT_COLOR", "FACE").data.foreach_set(
            "color", np.stack((one + 1, two + 1, e[one], e[two]), 1).astype(np.float32).ravel())
        second = (who == two[:, None]) & (one != two)[:, None]
        me.attributes.new("look_blend", "FLOAT_VECTOR", "CORNER").data.foreach_set("vector", np.stack(
            (second.ravel(), g["shown"][idx], np.zeros(len(idx))), 1).astype(np.float32).ravel())
    me.uv_layers.active_index = 0
    c = g["col"]
    if (c != 255).any() or any(wants_vertex_alpha(SIDECAR.get(DOC["materials"][int(m)].get("name", ""))) for m in mats if m >= 0):
        me.color_attributes.new("Col", "BYTE_COLOR", "POINT").data.foreach_set(
            "color_srgb", (c.astype(np.float32) / 255.0).ravel())
    w = g["wts"]
    # all white too where a material weighs a layer by them: Blender reads a missing attribute as 0, not 1
    used = {str(Ly["weight"]) for m in mats if m >= 0
            for Ly in drawn_layers(SIDECAR.get(DOC["materials"][int(m)].get("name", ""))) if "weight" in Ly} - {"vertex_alpha"}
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
        mat = material(int(m))
        me.materials.append(mat)
        d = SIDECAR.get(DOC["materials"][int(m)].get("name", "")) if m >= 0 else None
        if d and d.get("stack") and d.get("alpha") == "cutout" and mat is not None and not mat.use_backface_culling:
            cull_twins(g, m, mat)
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


def draws_sky_image(d):
    """the material (its sidecar entry) samples the image SKY was made of, the panorama standing for its dome"""
    stem = lambda path: os.path.splitext(os.path.basename(path))[0]
    return bool(SKY and globals().get("SKY_HIDES_MODEL")) and any(stem(s.get("path", "")) + "_sky" == stem(SKY) for s in d.get("sources", []))


def sky_surface(index):
    """a world surface drawn with a sky technique (IW's sky dome is world geometry, wc_sky), or with the
    sky's own image (Modern Warfare II's to 4's techniques are named by a hash)"""
    for p in DOC["meshes"][index]["primitives"]:
        m = p.get("material", -1)
        d = SIDECAR.get(DOC["materials"][m].get("name", ""), {}) if m >= 0 else {}
        if "sky" not in str(d.get("techset", "")).lower() and not draws_sky_image(d):
            return False
    return True


LIGHTS = DOC.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
# the lamps in the game's own unit (extras.light_units): as bright beside the sun lamp, at its usual 3 W/m2, as the
# game's lamps are beside its sun; without a sun, as the game's shaders add them (a white surface lit by 1 shows 1:
# a lamp's E shows as E / pi). None: the intensities are rough ones
LIGHT_UNITS = DOC.get("scenes", [{}])[0].get("extras", {}).get("light_units")
LAMP_SCALE = None
# the game's own exposure rule (extras.vision.post.metering: metered_exposure), or its fixed exposure
# (light_units.exposure, EV): every light then keeps the game's unit (a sun of 1 shows a white surface facing it at 1:
# a lamp of pi) and the exposure is the view's
METERING = (((DOC.get("scenes", [{}])[0].get("extras", {}).get("vision") or {}).get("post") or {}).get("metering")) if LIGHT_UNITS else None
GAME_UNITS = bool(LIGHT_UNITS and (METERING or "exposure" in LIGHT_UNITS))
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
elif GAME_UNITS or LIGHT_UNITS and BAKED_LIGHT and "sun" in (DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps") or {}):
    LAMP_SCALE = math.pi   # (beside a lightmap in the game's unit too)
    print("GrayWolf: the sun and the lamps in the game's own unit, its sun %g" % LIGHT_UNITS.get("sun", 0))
elif LIGHT_UNITS:
    LAMP_SCALE = 3.0 / LIGHT_UNITS["sun"] if LIGHT_UNITS.get("sun", 0) > 0 else math.pi
    if BAKED_LIGHT and (LAMPS_LIVE or any(m.get("direction_space") == "tangent_unit" for m in
                                          ((DOC.get("scenes") or [{}])[0].get("extras", {}).get("lightmaps") or {}).get("maps", []))):
        LAMP_SCALE = math.pi   # beside lightmaps in the same unit, the sun lamp too: pi times the light (sun_strength)
)PY"
R"PY(    print("GrayWolf: lamps in the game's own unit, its sun %g: %.4g W/m2 for 1" % (LIGHT_UNITS.get("sun", 0), LAMP_SCALE))
if LIGHT_UNITS and not ONE_EXPOSURE and (GAME_UNITS or LIGHT_UNITS.get("sun", 0) > 0):
    GLOW_UNIT = LAMP_SCALE / math.pi   # a white surface lit by 1 shows 1 in the game, 1 / pi in Blender (materials.py)
counts = {"objects": 0, "instances": 0, "empties": 0, "lights": 0, "cells": 0, "world": 0}
GN_POINTS = {}   # the props' placements by mesh ("fast" and "objects")
GN_CUBES = {}    # their baked light (map_lighting), 18 floats each (zeros: none)


def open_exposure():
    """0.18 / A at the global probe: the open air's, away from the volumes"""
    e = BAKED["exposure"]
    lo, hi = 0.18 * 2.0 ** (e["evmin"] - 3), 0.18 * 2.0 ** (e["evmax"] - 3)
    return 0.18 / max(lo, min(hi, e["default"] * 2.0 ** e["evcmp"]))


if ONE_EXPOSURE:
    GLOW_UNIT = open_exposure()   # what is emitted (skies, fogs, glows) in the game's unit, under its exposure as the lamps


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
    if "baked_extra" in BAKED_FACES:
        c = list(c) + list(n["extras"].get("baked_extra") or [0.0] * 3)
    if LOOK_PROBES:
        c = list(c) + placed_probe(n, e)
    return c


PLACED_PROBES = {}


def placed_probe(n, e):
    """look_probe_values of a placement, by where its light was taken (all of the map's worked out at once)"""
    if not PLACED_PROBES:
        at = [x for x in (m.get("extras", {}).get("baked_light_exposure") for m in nodes) if x and len(x) == 4]
        P = np.array([x[1:4] for x in at] or [(0.0, 0.0, 0.0)], np.float32)
        s = exposure_scale([x[0] for x in at] or [1.0], P) if LOCAL_EXPOSURE else np.ones(len(P), np.float32)
        PLACED_PROBES.update(zip(map(tuple, P.tolist()), look_probe_values(P, s).tolist()))
    key = tuple(np.array(e[1:4], np.float32).tolist()) if e and len(e) == 4 else None
    return PLACED_PROBES.get(key, [0.0] * 3)


def set_values(ob, c):
    for k, f in enumerate(BAKED_FACES):
        ob[f] = c[k * 3:k * 3 + 3]


def set_cube(ob, n):
    """a placed model's baked light (an ambient cube: +X, -X, +Y, -Y, +Z, -Z) as its properties"""
    c = cube_of(n)
    if c:
        set_values(ob, c)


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


def extent(index):
    """the longest side of a mesh's box, in its own units"""
    ends = [DOC["accessors"][p["attributes"]["POSITION"]] for p in DOC["meshes"][index]["primitives"]]
    ends = [a for a in ends if "min" in a and "max" in a]
    return max((max(a["max"][k] for a in ends) - min(a["min"][k] for a in ends) for k in range(3)), default=0.0) if ends else 0.0


scriptables_col = None   # made with the first group
content = root["children"] if root else range(len(nodes))
# the world's longest surface: a model longer than that is scenery far off (mp_frontier's planet stands before the sun)
VAST = max((extent(nodes[i]["mesh"]) for i in content if "mesh" in nodes[i] and nodes[i].get("name", "").startswith("world/") and not sky_surface(nodes[i]["mesh"])), default=0.0) if GAME_UNITS else 0.0
for i in content:
    n = nodes[i]
    name = n.get("name", "node")
    if "children" in n and "mesh" not in n:
        add_group(i, Matrix.Identity(4), None, "")
        continue
    m = placement(n)
    if "mesh" in n and INSTANCES in ("geometry_nodes", "objects") and users[n["mesh"]] > 1:
        GN_POINTS.setdefault(n["mesh"], []).append(m)
)PY"
R"PY(        GN_CUBES.setdefault(n["mesh"], []).append(cube_of(n) or [0.0] * (3 * len(BAKED_FACES)))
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
        ob = bpy.data.objects.new(name if world else mesh(n["mesh"]).name, mesh(n["mesh"]))
        if not world:
            ob["placement"] = name
            set_cube(ob, n)
            if VAST > 0 and extent(n["mesh"]) * max(m.to_scale()) > VAST:
                ob.visible_shadow = False   # (a choice: the game's own flag for it is not read)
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
        # nor, in the game's own unit, the others the map lists: a surface has one primary light, so its suns never add up
        # (ten on mp_rust, seven on mp_prison_z)
        if kind == "SUN" and SUN and GAME_UNITS:
            counts["suns_left_out"] = counts.get("suns_left_out", 0) + 1
            continue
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
)PY"
R"PY(        face = np.cross(P[:, 1] - P[:, 0], P[:, 2] - P[:, 0])
        axis = int(np.abs(face).sum(0).argmax())
        side = 1.0 if axis == 2 or face[:, axis].sum() >= 0 else -1.0
        u, v = [a for a in range(3) if a != axis]
        lo, hi = P.reshape(-1, 3).min(0), P.reshape(-1, 3).max(0)
        # a sea runs to the horizon: its image covers where a bed comes near its surface (where that
        # is wide too, where most of these triangles are); past it, the water is deep
        cut = np.zeros((2, 2), bool)
        shore = ((bed_lo <= hi + (np.arange(3) == axis) * reach) & (bed_hi >= lo - (np.arange(3) == axis) * reach)).all(1)
        if (hi[u] - lo[u]) * (hi[v] - lo[v]) > WATER_TEXELS * (WATER_TEXEL * SCALE) ** 2 and shore.any():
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
                set_values(ob, cb)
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
            cb = np.array([CUBE_AT.get((k, tuple(map(tuple, m))), [0.0] * (3 * len(BAKED_FACES))) for k, m in cp], np.float32)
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
end_drafts()


def model_light_group():
    """The light of a placed model as Black Ops, Black Ops II and World at War's shaders take it (BAKED's normal
    "mapped"), toward the normal given: its ambient cube, no less than Floor, times Occlusion, plus the sun where
    the game's grid sees it (BAKED's "sun", its share the placement's baked_extra), sat(n.l) SunScale + SunBias, times SunTint;
    BAKED's "display": display values, made linear once summed. "Ambient": what a reflection takes: without that sun, Black Ops' the same all over the model."""
    g = bpy.data.node_groups.get("GrayWolf model light")
    if g is not None:
        return g
    g = bpy.data.node_groups.new("GrayWolf model light", "ShaderNodeTree")
    g.interface.new_socket("Normal", in_out="INPUT", socket_type="NodeSocketVector")
    for name, v in (("Occlusion", 1.0), ("Floor", 0.0), ("SunScale", 1.0), ("SunBias", 0.0)):
        g.interface.new_socket(name, in_out="INPUT", socket_type="NodeSocketFloat").default_value = v
    g.interface.new_socket("SunTint", in_out="INPUT", socket_type="NodeSocketColor").default_value = (1.0, 1.0, 1.0, 1.0)
    for name in ("Light", "Ambient"):
        g.interface.new_socket(name, in_out="OUTPUT", socket_type="NodeSocketColor")
    gi, go = g.nodes.new("NodeGroupInput"), g.nodes.new("NodeGroupOutput")
)PY"
R"PY(    n = vmath(g, "NORMALIZE", gi.outputs["Normal"])
    sep = g.nodes.new("ShaderNodeSeparateXYZ")
    g.links.new(n, sep.inputs[0])

    def carried(name):
        a = g.nodes.new("ShaderNodeAttribute")
        a.attribute_type, a.attribute_name = "INSTANCER", name
        return a.outputs["Vector"]

    total = None
    for axis in range(3):
        v = sep.outputs[axis]
        face = mix(g, "VECTOR", fmath(g, "LESS_THAN", v, 0.0), carried(BAKED_FACES[axis * 2]), carried(BAKED_FACES[axis * 2 + 1]))
        part = vmath(g, "SCALE", face, scale=fmath(g, "MULTIPLY", v, v))
        total = part if total is None else vmath(g, "ADD", total, part)
    low = g.nodes.new("ShaderNodeCombineXYZ")
    for k in range(3):
        g.links.new(gi.outputs["Floor"], low.inputs[k])
    total = vmath(g, "SCALE", vmath(g, "MAXIMUM", total, low.outputs[0]), scale=gi.outputs["Occlusion"])
    still = total
    if (REFLECTIONS or {}).get("formula") == "bo1":   # read at the middle of the model's 4 x 4 x 4 texels: the mean of its 56 samples
        still = carried(BAKED_FACES[0])
        for face in BAKED_FACES[1:]:
            still = vmath(g, "ADD", still, carried(face))
        still = vmath(g, "SCALE", still, scale=1.0 / 6.0)
    g.links.new(still, go.inputs["Ambient"])
    sun = BAKED.get("sun")
    if sun:
        share = g.nodes.new("ShaderNodeSeparateXYZ")
        g.links.new(carried("baked_extra"), share.inputs[0])
        facing = fmath(g, "MAXIMUM", vmath(g, "DOT_PRODUCT", n, tuple(sun["toward"])).node.outputs["Value"], 0.0)
        facing = fmath(g, "MULTIPLY_ADD", facing, gi.outputs["SunScale"], gi.outputs["SunBias"])
        lit = vmath(g, "SCALE", tuple(sun["light"]), scale=fmath(g, "MULTIPLY", facing, share.outputs[0]))
        total = vmath(g, "ADD", total, vmath(g, "MULTIPLY", lit, gi.outputs["SunTint"]))
    if BAKED.get("display"):
        total = color_power(g, vmath(g, "MAXIMUM", total, (0.0, 0.0, 0.0)), 2.2)
    g.links.new(total, go.inputs["Light"])
    return g


def bare_metal_unlit(nt, mat, bsdf, mul):
    """a metal under its paint (materials.py: metalness "invert") shows no baked light where it is bare: the colour
    of base x light times 1 - Metallic"""
    if mat.get("graywolf_paint") and mul.inputs[0].is_linked and bsdf.inputs["Metallic"].is_linked:
        bare = fmath(nt, "SUBTRACT", 1.0, bsdf.inputs["Metallic"].links[0].from_socket)
        nt.links.new(vmath(nt, "SCALE", mul.inputs[0].links[0].from_socket, scale=bare), mul.inputs[0])


def ambient_light(light):
    """a model_light socket's light without the sun"""
    return light if light is None else light.node.outputs.get("Ambient") or light


def model_light(nt, bsdf, mat):
    """The light grid's light on a placed model's material (its socket): the plain cube, or, BAKED's normal
    "mapped", toward the material's own normal, the same on both sides of a face, a tree canopy's its own way"""
    gn = nt.nodes.new("ShaderNodeGroup")
    gn.location = (bsdf.location.x - 500, bsdf.location.y - 700)
    if BAKED.get("normal") != "mapped":
        gn.node_tree = bpy.data.node_groups.get("GrayWolf baked light") or baked_light_group(1.0)
        return gn.outputs[0]
    gn.node_tree = model_light_group()
    n, c = mapped_normal(nt, bsdf)[0], mat.get("graywolf_canopy")
    if c is None:   # Blender turns a back face's normal to the viewer, the game's shaders do not
        geo = nt.nodes.new("ShaderNodeNewGeometry")
        n = vmath(nt, "SCALE", n, scale=fmath(nt, "MULTIPLY_ADD", geo.outputs["Backfacing"], -2.0, 1.0))
    else:
        gn.inputs["Floor"].default_value = c.get("floor", 0.0)
        gn.inputs["SunScale"].default_value, gn.inputs["SunBias"].default_value = c.get("sun_scale", 1.0), c.get("sun_bias", 0.0)
        if c.get("occlusion", 0.0) > 0.0:
            col = nt.nodes.new("ShaderNodeVertexColor")
            col.layer_name = "Col"
            o = fmath(nt, "MULTIPLY_ADD", col.outputs["Alpha"], c["occlusion"], 1.0 - c["occlusion"])
            nt.links.new(o, gn.inputs["Occlusion"])
            if c.get("occludes_sun"):
                for name in ("SunScale", "SunBias"):
                    nt.links.new(fmath(nt, "MULTIPLY", o, gn.inputs[name].default_value), gn.inputs[name])
        if "sun_through" in c:   # Black Ops: the sun x lerp(it, 1, 0.5 + 0.5 sign(n.v) sqrt|n.v|)
            nv = vmath(nt, "DOT_PRODUCT", vmath(nt, "NORMALIZE", n), nt.nodes.new("ShaderNodeNewGeometry").outputs["Incoming"]).node.outputs["Value"]
            root = fmath(nt, "MULTIPLY", fmath(nt, "SIGN", nv), fmath(nt, "SQRT", fmath(nt, "ABSOLUTE", nv)))
            nt.links.new(mix(nt, "RGBA", fmath(nt, "MULTIPLY_ADD", root, 0.5, 0.5), tuple(c["sun_through"]) + (1.0,), (1.0, 1.0, 1.0, 1.0)), gn.inputs["SunTint"])
    nt.links.new(n, gn.inputs["Normal"])
    return gn.outputs[0]


def canopy_lamps(nt, bsdf, mat):
    """A canopy's "scatter" (Black Ops II): a lamp lights its leaves from both sides, their colour times
    lerp(scatter, 1, (1 -+ n.v) / 2) on the side it lights, and on the other. After the baked light took the
    base colour."""
    c = mat.get("graywolf_canopy")
    out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
    base = bsdf.inputs["Base Color"]
    if c is None or "scatter" not in c or not base.is_linked or out is None or not out.inputs["Surface"].is_linked:
        return
    color, n = base.links[0].from_socket, bsdf.inputs["Normal"].links[0].from_socket
    eye = nt.nodes.new("ShaderNodeNewGeometry").outputs["Incoming"]
    nv = vmath(nt, "DOT_PRODUCT", n, eye).node.outputs["Value"]   # (under 0 seen from behind the normal: the sides trade)
    tint = tuple(c["scatter"]) + (1.0,)
    near = mix(nt, "RGBA", fmath(nt, "MULTIPLY_ADD", nv, -0.5, 0.5), tint, (1.0, 1.0, 1.0, 1.0))
    far = mix(nt, "RGBA", fmath(nt, "MULTIPLY_ADD", nv, 0.5, 0.5), tint, (1.0, 1.0, 1.0, 1.0))
    nt.links.new(vmath(nt, "MULTIPLY", color, near), base)
    far = vmath(nt, "MULTIPLY", color, far)
    if bsdf.inputs["Alpha"].is_linked:
        far = vmath(nt, "SCALE", far, scale=bsdf.inputs["Alpha"].links[0].from_socket)
    thin, add = nt.nodes.new("ShaderNodeBsdfTranslucent"), nt.nodes.new("ShaderNodeAddShader")
    nt.links.new(far, thin.inputs["Color"])
    nt.links.new(n, thin.inputs["Normal"])
    nt.links.new(out.inputs["Surface"].links[0].from_socket, add.inputs[0])
    nt.links.new(thin.outputs[0], add.inputs[1])
    nt.links.new(add.outputs[0], out.inputs["Surface"])


def baked_light_group(scale):
    """A shader group giving the level's baked light at a point: the world's BakedLight colour plus
    a placed model's ambient cube (its baked_* attributes, from the instancer) for the world normal
    (each axis' face by the normal's sign, weighted by its square), times scale. BAKED's normal "stored":
    the vertices' own on both sides of a face (Blender turns a back face's to the viewer)."""
    g = baked_light_node()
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


def show_baked_light():
    """The baked light the materials take, exposed as EXPOSURE says (local: already in the light;
    median: 1 / the world's median light; off: as stored) times BAKED_LIGHT_SCALE"""
    if EXPOSURE == "median":
        lum = [g["lgt"] @ np.array([0.2126, 0.7152, 0.0722], np.float32) for g in WORLD_ARRAYS if len(g["lgt"])]
        lum = np.concatenate(lum) if lum else np.zeros(0)
        lum = lum[lum > 0]
        scale = globals().get("BAKED_LIGHT_SCALE") or (1.0 / float(np.median(lum)) if len(lum) else 1.0)
    else:
        scale = float(globals().get("BAKED_LIGHT_SCALE") or 1.0)
    group = baked_light_group(scale)
    wired = sum(any(n.type == "GROUP" and n.node_tree == group for n in m.node_tree.nodes) for m in MATERIALS_BY_INDEX.values() if m is not None and m.use_nodes)
    print("GrayWolf: baked light (%s) shown as the emission of %d materials, exposure %s, scale %.4g (BAKED_LIGHT_SCALE)" % (
        BAKED.get("source", "map_lighting"), wired, EXPOSURE, scale))


# what lights the map: "baked" (map_lighting on every surface, Black Ops III), "lightmap_world"
# (lightmaps, a world-space direction: Black Ops II), "lightmap_tangent" (a tangent-space one: Black
# Ops), "none" (Blender's lights and the world only)
LIGHT_SOURCE = "none"
if BAKED_WORLD and BAKED_LIGHT:
    show_baked_light()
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
    if GAME_UNITS and not s:
        return math.pi * LIGHT_UNITS.get("sun", 0.0)
    return math.pi * max(s["light"]) * LIGHTMAP_EXPOSURE if s else 3.0


def lightmap_group(lm):
    """the node group 'GrayWolf Lightmap': the baked diffuse light at the shading point, as the
    game's shader decodes it (scene extras.lightmaps) with the material's normal map, of the
    lightmap the point's graywolf_lightmap names (0: black). Inputs: Normal, the shading normal
    (world space, normal-mapped); Slope, the normal map's slope (x, y) as the game reads it
    (materials.py normal_xy). A world-space direction (Black Ops II): ambient + highlight *
)PY"
R"PY(    max(dot(direction, Normal), 0). A tangent_slope one (Black Ops: d = rg * 4 - 2, n the Slope):
    ambient * (0.4 + 0.6 e^-|n|^2) + highlight * sat(w (1 + d.n)), w = (0.4 + 0.6 e^-|d|^2)
    (0.4 + 0.6 e^-|n|^2). A tangent_octahedral one (Modern Warfare II and III; n = normalize(Slope, 1)):
    ambient * (1 + n.z) / 2 + highlight * sat(n.l). A tangent_unit one (Infinity Ward's games from Modern Warfare 2 on,
    d = rg * 2 - 1, l = (d, sqrt(1 - |d|^2))): ambient (times n.z) + highlight * sat(n.l), squared or not, then the sun
    where sun_visibility lets it through. The basis pages (Call of Duty 2) in the display's values, as the game adds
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

    def unit_normal():
        """the tangent-space normal, normalize(Slope, 1), and its z, made once"""
        if "unit" not in slope_terms:
            flat = node("ShaderNodeVectorMath", "MULTIPLY_ADD", gin.outputs["Slope"], (1.0, 1.0, 0.0), (0.0, 0.0, 1.0), at=(300, 300)).outputs[0]
            slope_terms["unit"] = node("ShaderNodeVectorMath", "NORMALIZE", flat, at=(450, 300)).outputs[0]
            slope_terms["up"] = node("ShaderNodeVectorMath", "DOT_PRODUCT", slope_terms["unit"], (0.0, 0.0, 1.0), at=(600, 300)).outputs["Value"]
        return slope_terms["unit"], slope_terms["up"]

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

    total = drawn = sunlit = still = None
    flat = (REFLECTIONS or {}).get("formula") == "bo1"   # its reflections take the ambient page alone (no slope, no highlight, no primary light)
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
                sunlit = basis_light(m, tex, y, True)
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
        elif "highlight" in m and "direction" in m and m.get("direction_space") == "tangent_unit":
            hi, dt = tex("highlight", False, -250), tex("direction", True, -500)
            d = node("ShaderNodeVectorMath", "MULTIPLY_ADD", dt.outputs["Color"], (2.0, 2.0, 0.0), (-1.0, -1.0, 0.0), at=(500, y - 500)).outputs[0]
            dd = node("ShaderNodeVectorMath", "DOT_PRODUCT", d, d, at=(600, y - 600)).outputs["Value"]
            lift = N.new("ShaderNodeCombineXYZ")
            L.new(math2("SQRT", math2("SUBTRACT", 1.0, dd, clamp=True)), lift.inputs[2])
            toward = node("ShaderNodeVectorMath", "ADD", d, lift.outputs[0], at=(700, y - 500)).outputs[0]
            n, up = unit_normal()
            lit = math2("MAXIMUM", node("ShaderNodeVectorMath", "DOT_PRODUCT", toward, n, at=(800, y - 500)).outputs["Value"], 0.0, at=(850, y - 500))
            spec = node("ShaderNodeVectorMath", "SCALE", hi.outputs["Color"], at=(900, y - 250))
            L.new(lit, spec.inputs["Scale"])
            base = amb.outputs["Color"]
            if m.get("ambient_by") == "normal_z":
                base = node("ShaderNodeVectorMath", "SCALE", base, at=(900, y))
                L.new(up, base.inputs["Scale"])
                base = base.outputs[0]
            light = node("ShaderNodeVectorMath", "ADD", base, spec.outputs[0], at=(1050, y))
            if m.get("light_space") == "squared":
                light = node("ShaderNodeVectorMath", "MULTIPLY", light.outputs[0], light.outputs[0], at=(1100, y))
            if "primary" in m:   # its lamps' light, on the surfaces naming them
                light = node("ShaderNodeVectorMath", "ADD", light.outputs[0], tex("primary", False, -750).outputs["Color"], at=(1150, y))
            if "sun_visibility" in m and SUN and LIGHTMAP_ONLY:   # the sun, in linear light
                drawn = drawn or no_primary()
)PY"
R"PY(                facing = node("ShaderNodeVectorMath", "DOT_PRODUCT", geo_normal, tuple(Vector(SUN).normalized()), at=(600, y - 900)).outputs["Value"]
                seen = math2("MULTIPLY", math2("MAXIMUM", facing, 0.0), tex("sun_visibility", True, -900).outputs["Color"], at=(800, y - 900))
                here = node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5, at=(900, y - 1000)).outputs[0]
                own = node("ShaderNodeVectorMath", "SCALE", tuple(m["sun_light"]), at=(1000, y - 900))
                L.new(math2("MULTIPLY", math2("MULTIPLY", seen, drawn), here), own.inputs["Scale"])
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
            up = unit_normal()[1]
            if "open" not in slope_terms:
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
        if "primary" in m and m.get("light_space") != "display" and m.get("direction_space") != "tangent_unit":   # the primary lights the game draws over the lightmap (baked with the vertex normal)
            pr = tex("primary", False, -750)
            drawn = drawn or no_primary()
            own = node("ShaderNodeVectorMath", "SCALE", pr.outputs["Color"], at=(1050, y - 700))
            L.new(drawn, own.inputs["Scale"])
            light = node("ShaderNodeVectorMath", "ADD", light.outputs[0], own.outputs[0], at=(1120, y - 100))
        mask = node("ShaderNodeMath", "COMPARE", which.outputs["Fac"], float(m["index"] + 1), 0.5, at=(1050, y + 200))
        masked = node("ShaderNodeVectorMath", "SCALE", light.outputs[0], at=(1200, y))
        L.new(mask.outputs[0], masked.inputs["Scale"])
        total = masked if total is None else node("ShaderNodeVectorMath", "ADD", total.outputs[0], masked.outputs[0], at=(1300, y))
        if flat and amb is not None:
            page = node("ShaderNodeVectorMath", "SCALE", amb.outputs["Color"], at=(1200, y + 120))
            L.new(mask.outputs[0], page.inputs["Scale"])
            still = page if still is None else node("ShaderNodeVectorMath", "ADD", still.outputs[0], page.outputs[0], at=(1300, y + 120))
    if total is not None:
        L.new((still or total).outputs[0], out.inputs["Sunless"])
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


def lightmaps_of_materials():
    """the lightmaps (their index + 1) each material's faces lie on, by material: EEVEE draws no material
    of more than 32 textures (it comes out purple), and a map's lightmaps have up to five each"""
    out, seen = {}, set()
    for ob in (o for c in [world_col] + GROUP_COLS for o in c.objects):
        me = ob.data
        if ob.type != "MESH" or me.name in seen or "graywolf_lightmap" not in me.attributes or not len(me.polygons):
            continue
        seen.add(me.name)
        at = me.attributes["graywolf_lightmap"]
        lm, first, slot = np.empty(len(at.data), np.int32), np.empty(len(me.polygons), np.int32), np.empty(len(me.polygons), np.int32)
        at.data.foreach_get("value", lm)
        me.polygons.foreach_get("loop_start", first)
        me.polygons.foreach_get("material_index", slot)
        corner = np.empty(len(me.loops), np.int32)
        me.loops.foreach_get("vertex_index", corner)
        for k, n in np.unique(np.stack((slot, lm[corner[first]]), 1), axis=0):
            if n > 0 and k < len(ob.material_slots) and ob.material_slots[k].material is not None:
                out.setdefault(ob.material_slots[k].material, set()).add(int(n))
    return out


def apply_lightmaps():
    """BAKED_LIGHT: the materials of the lightmapped world surfaces emit their base colour times the
    baked light (GrayWolf Lightmap) times LIGHTMAP_EXPOSURE; a surface without a lightmap (a prop
)PY"
R"PY(    sharing the material) emits nothing more"""
    lm = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps")
    if not lm:
        return 0
    groups, on, done = {}, lightmaps_of_materials(), 0
    cube = None

    def group_of(mat):
        """the lightmaps its faces lie on alone"""
        mine = frozenset(on.get(mat, ()))
        maps = [m for m in lm.get("maps", []) if m["index"] + 1 in mine] or lm.get("maps", [])[:1]
        if mine not in groups:
            groups[mine] = lightmap_group(dict(lm, maps=maps))
        return groups[mine]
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
        gn.node_tree = group_of(mat)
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
        bare_metal_unlit(nt, mat, bsdf, mul)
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
        if MODEL_LIGHT:   # a placed model sharing the material: the light grid's light at it
            cube = model_light(nt, bsdf, mat)
            add = nt.nodes.new("ShaderNodeVectorMath")
            add.operation = "ADD"
            add.location = (bsdf.location.x - 350, bsdf.location.y - 600)
            nt.links.new(light, add.inputs[0])
            nt.links.new(cube, add.inputs[1])
            light = add.outputs[0]
        nt.links.new(light, mul.inputs[1])
        nt.links.new(sun_highlight(mat, bsdf, normal, mul.outputs[0], lm), emit)
        if mat.get("graywolf_additive_lit"):
            add_displayed(nt, light)
        LIT.append((mat, gn.outputs["Sunless"], ambient_light(cube)))
        if cube is not None and BAKED.get("whole"):   # the models' light is all baked too: no lamp lights either
            diffuse_black(nt, base)
        elif LIGHTMAP_ONLY and not LAMPS_LIVE and not (game_sun() or {}).get("live"):   # a lightmapped texel's diffuse colour black: the lamps and the sky light it no more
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
    done = 0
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
            grid = model_light(nt, bsdf, mat)
            mul = nt.nodes.new("ShaderNodeVectorMath")
            mul.operation = "MULTIPLY"
            mul.location = (bsdf.location.x - 200, bsdf.location.y - 400)
            base = bsdf.inputs["Base Color"]
            if base.is_linked:
                nt.links.new(base.links[0].from_socket, mul.inputs[0])
            else:
                mul.inputs[0].default_value = base.default_value[:3]
            bare_metal_unlit(nt, mat, bsdf, mul)
            light = grid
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
            canopy_lamps(nt, bsdf, mat)
            LIT.append((mat, ambient_light(grid), None))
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
)PY"
R"PY(if (game_sun() or {}).get("live") and not (LAMPS_LIVE or LIGHT_UNITS):   # the sun alone lights over this lightmap: the lamps are in it (inferred), and their strength here is not the game's
    lights_col.hide_render = True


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


def sky_exposure(node):
    """what shows a panorama holding the map's own light: the exposure the game gives its global probe
    (the open air's, away from the volumes; EXPOSURE "local"), else sky_strength's"""
    e = (BAKED or {}).get("exposure")
    if not (LOCAL_EXPOSURE and e and e.get("default")):
        return GLOW_UNIT if GLOW_UNIT is not None and not e else sky_strength(node)   # its texels in the unit of the map's light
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


# the sky models: "sky_<n>", or a world node named after its sky material ("world/sky_day", Black Ops), or drawing SKY's image
SKY_OBJECTS = [o for o in world_col.objects if o.name.rsplit("/", 1)[-1].startswith("sky_") or
               (o.type == "MESH" and o.data.materials and all(m and draws_sky_image(SIDECAR.get(m.name, {})) for m in o.data.materials))]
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
    if LIGHT_SOURCE == "baked":   # the baked light holds the sky's (Black Ops 4, Cold War): only the camera sees this one
        rest = nt.nodes.new("ShaderNodeBackground")
        rest.inputs["Color"].default_value = (0.05, 0.05, 0.05, 1.0)
        path, seen = nt.nodes.new("ShaderNodeLightPath"), nt.nodes.new("ShaderNodeMixShader")
        nt.links.new(path.outputs["Is Camera Ray"], seen.inputs[0])
        nt.links.new(rest.outputs["Background"], seen.inputs[1])
        nt.links.new(bg.outputs["Background"], seen.inputs[2])
        nt.links.new(seen.outputs["Shader"], out.inputs["Surface"])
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
    elif SKY_FILE == SKY and LIGHT_UNITS and LAMP_SCALE and "sky" in LIGHT_UNITS:
        # the game adds the sky and the sun in one unit: a sky of L lights as a sky lamp of L, a lamp's E shows as E / pi
        bg.inputs["Strength"].default_value = LIGHT_UNITS["sky"] * LAMP_SCALE / math.pi
        print("GrayWolf: the sky in the unit of the sun: panorama x %.4g" % bg.inputs["Strength"].default_value)
    if SKY_FILE == SKY and globals().get("SKY_HIDES_MODEL") and not {"baked_light", "lightmaps", "light_units", "vision"} & set((DOC.get("scenes") or [{}])[0].get("extras") or {}):
        # nothing of the game's light nor exposure is in the export (Black Ops 6, Black Ops 7, Modern Warfare 4) and
        # its texels are the light's own, 0.03 to 10: shown at one mean, and lighting the map unless black (an interior's)
        k = sky_strength(env)
        bg.inputs["Strength"].default_value = k
        if k == 1.0:
            nt.links.remove(bg.inputs["Color"].links[0])
            bg.inputs["Color"].default_value = (0.05, 0.05, 0.05, 1.0)   # Blender's own grey, as around a map without a panorama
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
)PY"
R"PY(    pick(mix.inputs, "A_Color").default_value = (*col, 1.0)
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


def sky_bands(bands):
    """What the game's sky shader lays on its panorama by the view (extras.sky_bands, Black Ops 4: clouds, far hills), on
    the world's background, under the fog: the formula is MapScene.h's SkyBand. Returns how many"""
    nt = scene.world.node_tree if scene.world is not None and scene.world.use_nodes else None
    bg = next((n for n in nt.nodes if n.type == "BACKGROUND" and n.inputs["Color"].is_linked), None) if nt else None
    if bg is None:
        return 0
    axis = nt.nodes.new("ShaderNodeSeparateXYZ")
    view = nt.nodes.new("ShaderNodeTexCoord").outputs["Generated"]
    nt.links.new(view, axis.inputs[0])
    under, done = bg.inputs["Color"].links[0].from_socket, 0
    for b in bands:
        files = [os.path.join(DIR, b[k]) if b.get(k) else "" for k in ("color", "alpha")]
        if not all(f and os.path.exists(f) for f in files):
            continue
        turned = fmath(nt, "SUBTRACT", fmath(nt, "ARCTAN2", axis.outputs[1], axis.outputs[0]), math.radians(b["turn"]))
        around = fmath(nt, "WRAP", turned, math.pi, -math.pi)
        rise = fmath(nt, "MULTIPLY", fmath(nt, "ADD", axis.outputs[2], b["offset"]), b["scale"])
        down = fmath(nt, "MULTIPLY_ADD", fmath(nt, "SUBTRACT", 1.0, rise), b["tile"], b["shift"][1])
        at = nt.nodes.new("ShaderNodeCombineXYZ")
        nt.links.new(fmath(nt, "MULTIPLY_ADD", around, -b["repeat"] / math.pi, b["shift"][0]), at.inputs[0])
        nt.links.new(one_minus(nt, down, 0), at.inputs[1])
        seen, sun = [], b.get("sun_lit")
        spaces = ["sRGB" if b.get("srgb") else "Non-Color", "Non-Color"]
        if sun:
            files, spaces = files + [os.path.join(DIR, sun["color"])], spaces + spaces[:1]
        for f, space in zip(files, spaces):
            tex = nt.nodes.new("ShaderNodeTexImage")
            tex.image = bpy.data.images.load(f, check_existing=True)
            tex.image.colorspace_settings.name = space
            tex.extension = "CLIP" if b.get("once") else "REPEAT"
            nt.links.new(at.outputs[0], tex.inputs[0])
            seen.append(tex.outputs["Color"])
        split = nt.nodes.new("ShaderNodeSeparateColor")
        nt.links.new(seen[1], split.inputs[0])
        alpha = split.outputs[0]
        color = seen[0]
        if sun:
            def lobe(toward, power):
                d = nt.nodes.new("ShaderNodeVectorMath")
                d.operation = "DOT_PRODUCT"
                nt.links.new(view, d.inputs[0])
                d.inputs[1].default_value = toward
                return fmath(nt, "POWER", fmath(nt, "MULTIPLY", d.outputs["Value"], 1.0, clamp=True), power)
            color = mix(nt, "RGBA", lobe(sun["sun"], sun["lobe"]), color, seen[2])
        color = vmath(nt, "MULTIPLY", color, tuple(b["tint"]))
        if sun:
            grey = nt.nodes.new("ShaderNodeVectorMath")
            grey.operation = "DOT_PRODUCT"
            nt.links.new(color, grey.inputs[0])
            grey.inputs[1].default_value = [k * sun["glow_gain"] for k in (0.3, 0.6, 0.1)]
            color = mix(nt, "RGBA", lobe(sun["glow"], sun["glow_lobe"]), color, fmath(nt, "POWER", grey.outputs["Value"], sun["glow_curve"]))
        color = vmath(nt, "SCALE", color, scale=b["unit"])
        cover = fmath(nt, "MULTIPLY", fmath(nt, "POWER", alpha, b["power"]), b["opacity"])
        if b.get("laid"):
            color = vmath(nt, "ADD", color, vmath(nt, "SCALE", under, scale=one_minus(nt, alpha, 0)))
            cover = fmath(nt, "MULTIPLY", cover, fmath(nt, "MULTIPLY", down, 10.0, clamp=True))   # gone straight up
        cover = fmath(nt, "MULTIPLY", cover, fmath(nt, "MULTIPLY", fmath(nt, "GREATER_THAN", rise, 0.0), fmath(nt, "LESS_THAN", rise, 1.0)))
        under, done = mix(nt, "RGBA", cover, under, color), done + 1
    if done:
        nt.links.new(under, bg.inputs["Color"])
        print("GrayWolf: the sky: %d pictures laid on its panorama (clouds, far hills)" % done)
    return done


def fog_near(tree, lin, view):
    """the share of the fog's sun colour in a view: sat((cos - sun_cos[1]) / (sun_cos[0] - sun_cos[1]))"""
    c0, c1 = lin["sun_cos"]
    cos = vmath(tree, "DOT_PRODUCT", view, tuple(lin["sun_dir"])).node.outputs["Value"]
    return fmath(tree, "MULTIPLY_ADD", cos, 1.0 / (c0 - c1), -c1 / (c0 - c1), clamp=True)


def fog_most(tree, f, lin, view):
    """the fog's most opacity in a view: max_opacity, drawn to linear.sun_opacity near its sun"""
    most, sun = float(f.get("max_opacity", 1.0)), lin.get("sun_opacity", f.get("max_opacity", 1.0))
    if abs(sun - most) < 1e-6 or abs(lin["sun_cos"][0] - lin["sun_cos"][1]) < 1e-5:
        return most
    return fmath(tree, "MULTIPLY_ADD", fog_near(tree, lin, view), sun - most, most)


def eye_height():
    """the height (game units) a sky's shader takes the eye at, as it does not know it: the lamps' middle one"""
    heights = sorted(o.matrix_world.translation.z for o in scene.objects if o.type == "LIGHT") or [0.0]
    return heights[len(heights) // 2] / SCALE


def fog_sky(lin, col, start, half, hh, most=1.0, caps=False, base=0.0, whole=None):
    """The sky (the world's background) through the fog, as the game draws it: an infinite ray's
    opacity 1 - 2^(start / half - hh / (half sin(elevation))), whole below the horizon (times MOST: the
    sky's own max_opacity, or CAPS stopped at it); the eye taken at base_height (the world's shader does not know its height).
    With linear.sky.rise (Black Ops III), the sky is a ray that long, the eye at the lamps' height (WHOLE: the fog)"""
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

    far = (lin.get("sky") or {}).get("rise", 0.0) * SCALE
    if far > 0:
        k = math.log(2.0) / hh
        x = m("MULTIPLY", z.outputs[2], far * k)
        x = m("MAXIMUM", m("ADD", x, m("MULTIPLY", m("COMPARE", x, 0.0, 1e-3), 2e-3)), -60.0)
        mean = m("DIVIDE", m("SUBTRACT", 1.0, m("EXPONENT", m("MULTIPLY", x, -1.0))), x)
        dense = math.exp(max(-60.0, min(60.0, -k * (eye_height() * SCALE - base))))
        depth = m("MAXIMUM", m("SUBTRACT", m("MULTIPLY", mean, far * math.log(2.0) / half * dense), start / half), 0.0)
        most = fog_most(nt, whole, lin, view)
    else:
        depth = m("MAXIMUM", m("SUBTRACT", m("DIVIDE", hh / half, m("MAXIMUM", z.outputs[2], 1e-4)), start / half), 0.0)
    fac = m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", depth, -1.0)))
    if not isinstance(most, float) or most < 1.0:
        fac = m("MINIMUM" if caps else "MULTIPLY", fac, most)
    if lin.get("unit") == "light":   # the panorama's texels are in the game's unit too, the background's strength theirs
        k = max(bg.inputs["Strength"].default_value, 1e-9)
        lin, col = dict(lin, sun_color=[c / k for c in lin["sun_color"]]), [c / k for c in col]
    mix = N.new("ShaderNodeMix")
    mix.data_type = "RGBA"
    pick = lambda socks, ident: next(s for s in socks if s.identifier == ident)
    L.new(fac, pick(mix.inputs, "Factor_Float"))
    L.new(src, pick(mix.inputs, "A_Color"))
    L.new(fog_color(nt, lin, col, view), pick(mix.inputs, "B_Color"))
    L.new(pick(mix.outputs, "Result_Color"), bg.inputs["Color"])


def ray_sun(tree, sun, view):
    """how much a view (a direction socket) is in the fog's sun colour: sat((cos - end) / (begin - end))"""
    dot = tree.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    tree.links.new(view, dot.inputs[0])
    dot.inputs[1].default_value = sun["dir"]
    begin, end = sun["cos"]
    k = 1.0 / max(begin - end, 1e-4)
    return fmath(tree, "MULTIPLY_ADD", dot.outputs["Value"], k, -end * k, clamp=True)


def ray_color(tree, ray, col, near):
    """the fog's colour, drawn towards its sun's by near (a socket; None: no sun fog)"""
    if near is None:
        rgb = tree.nodes.new("ShaderNodeRGB")
        rgb.outputs[0].default_value = (*col, 1.0)
        return rgb.outputs[0]
    return mix(tree, "RGBA", near, (*col, 1.0), (*[c * FOG_SCALE for c in ray["sun"]["linear"]], 1.0))


def ray_sky(ray, col):
    """the sky through that fog, as the game's sky shaders draw it: sat((a - min) / (max - min)) of its intensity, a the
    angle from straight up taken as (1 - sin(elevation)) 90 degrees"""
    sky = ray.get("sky")
    nt = scene.world.node_tree if scene.world is not None and scene.world.use_nodes else None
    bg = next((n for n in nt.nodes if n.type == "BACKGROUND" and n.inputs["Color"].is_linked), None) if nt else None
    if not sky or not sky.get("intensity") or bg is None:
        return
    view = nt.nodes.new("ShaderNodeTexCoord").outputs["Generated"]   # in a world: the ray's direction
    z = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(view, z.inputs[0])
    k = 90.0 / ((sky["max_angle"] - sky["min_angle"]) or 1e-3)
    fac = fmath(nt, "MULTIPLY_ADD", fmath(nt, "SUBTRACT", 1.0, z.outputs[2]), k, -sky["min_angle"] / 90.0 * k, clamp=True)
    fac = fmath(nt, "MULTIPLY", fac, sky["intensity"], clamp=True)
    near = ray_sun(nt, ray["sun"], view) if ray.get("sun") else None
    # (the background's strength is the light's unit: the fog's colour is in it already)
    k = max(bg.inputs["Strength"].default_value, 1e-6)
    color = vmath(nt, "SCALE", ray_color(nt, ray, col, near), scale=1.0 / k)
    nt.links.new(mix(nt, "RGBA", fac, bg.inputs["Color"].links[0].from_socket, color), bg.inputs["Color"])


def haze_light(tree, f, view, far=None):
    """what the haze (extras.fog, model "atmosphere") sheds along a view (a direction socket), before the share of the ray
    it takes: in_scatter (3 / (16 pi) (1 + cos^2) air + (1 - g^2) / (4 pi (1 + g cos)^2) haze). Black Ops III (air_phase):
    the air's cos no less than 0 toward the sun, or its light the same all around; the haze coming in with the distance FAR"""
    dot = tree.nodes.new("ShaderNodeVectorMath")
    dot.operation = "DOT_PRODUCT"
    tree.links.new(view, dot.inputs[0])
    dot.inputs[1].default_value = f["sun_dir"]
    c, g = dot.outputs["Value"], f["haze_g"]
    up = fmath(tree, "MAXIMUM", fmath(tree, "MULTIPLY", c, -1.0), 0.0) if f.get("air_phase") == "toward" else c
    air = 1.0 if f.get("air_phase") == "even" else fmath(tree, "MULTIPLY", fmath(tree, "MULTIPLY_ADD", up, up, 1.0), 3 / (16 * math.pi))
    near = fmath(tree, "MULTIPLY_ADD", c, g, 1.0)
    haze = fmath(tree, "DIVIDE", (1 - g * g) / (4 * math.pi), fmath(tree, "MULTIPLY", near, near))
    if far is not None and "haze_start" in f:
        k = 1.0 / (f["haze_fade"] + 1e-4)
)PY"
R"PY(        haze = fmath(tree, "MULTIPLY", haze, max(0.0, min(1.0, (far - f["haze_start"]) * k)) if isinstance(far, float) else
                     fmath(tree, "MULTIPLY_ADD", far, k, -f["haze_start"] * k, clamp=True))
    side = [[a * s * FOG_SCALE for a, s in zip(f[k], f["in_scatter"])] for k in ("air", "haze")]
    return vmath(tree, "ADD", vmath(tree, "SCALE", side[0], scale=air), vmath(tree, "SCALE", side[1], scale=haze))


def haze_through(tree, f, depth):
    """what a depth (the ray's units weighed by the height: a socket) lets through, a colour"""
    strength = f["max_opacity"]
    left = tree.nodes.new("ShaderNodeCombineXYZ")
    for k in range(3):
        t = fmath(tree, "POWER", math.e, fmath(tree, "MULTIPLY", depth, -f["extinction"][k]))
        tree.links.new(fmath(tree, "MULTIPLY_ADD", t, strength, 1.0 - strength, clamp=True), left.inputs[k])
    return left.outputs[0]


def haze_height(tree, f, rise):
    """the haze's mean density along a ray that rises by rise units (a socket), over the one at the eye"""
    half = f.get("half_height", 0.0)
    if half <= 0:
        return 1.0
    x = fmath(tree, "MULTIPLY", rise, math.log(2.0) / half)
    x = fmath(tree, "ADD", x, fmath(tree, "MULTIPLY", fmath(tree, "COMPARE", x, 0.0, 1e-3), 2e-3))
    x = fmath(tree, "MAXIMUM", x, -60.0)
    return fmath(tree, "DIVIDE", fmath(tree, "SUBTRACT", 1.0, fmath(tree, "POWER", math.e, fmath(tree, "MULTIPLY", x, -1.0))), x)


def haze_sky(f):
    """the sky through the haze: sky_distance of it (its start and scale left out), less where sky_fade says; the eye
    taken at the height of the lamps' middle one (a world's shader does not know the camera's)"""
    nt = scene.world.node_tree if scene.world is not None and scene.world.use_nodes else None
    bg = next((n for n in nt.nodes if n.type == "BACKGROUND" and n.inputs["Color"].is_linked), None) if nt else None
    if bg is None:
        return
    view = nt.nodes.new("ShaderNodeTexCoord").outputs["Generated"]   # in a world: the ray's direction
    z = nt.nodes.new("ShaderNodeSeparateXYZ")
    nt.links.new(view, z.inputs[0])
    own = f.get("sky") or {}   # Black Ops III: a ray that long, a half height of its own
    far, half = f["sky_distance"], own.get("half_height", f.get("half_height", 0.0))
    over = eye_height() - f["base_height"]
    if not f.get("below_base"):
        over = max(0.0, over)
    dense = 2.0 ** max(-60.0, min(60.0, -over / half)) if half > 0 else 1.0
    depth = fmath(nt, "MULTIPLY", haze_height(nt, dict(f, half_height=half), fmath(nt, "MULTIPLY", z.outputs[2], own.get("rise", far))), far * dense)
    t = haze_through(nt, f, depth)
    k, b = f["sky_fade"]
    if k > 0:
        up = fmath(nt, "ARCSINE", z.outputs[2]) if f.get("sky_fade_over") == "elevation" else z.outputs[2]
        t = mix(nt, "RGBA", fmath(nt, "MULTIPLY_ADD", up, k, b, clamp=True), t, (1.0, 1.0, 1.0, 1.0))
    # (the background's strength is the light's unit: the haze's light is in it already)
    added = vmath(nt, "MULTIPLY", vmath(nt, "SUBTRACT", (1.0, 1.0, 1.0), t), haze_light(nt, f, view, own.get("rise")))
    added = vmath(nt, "SCALE", added, scale=1.0 / max(bg.inputs["Strength"].default_value, 1e-6))
    c = vmath(nt, "ADD", vmath(nt, "MULTIPLY", bg.inputs["Color"].links[0].from_socket, t), added)
    nt.links.new(c, bg.inputs["Color"])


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


def fogged_group(fog):
    """the node group 'GrayWolf Fogged': a surface's shader behind the group FOG (Factor, Color), as much as its alpha shows"""
    w = bpy.data.node_groups.new("GrayWolf Fogged", "ShaderNodeTree")
    w.interface.new_socket("Shader", in_out="INPUT", socket_type="NodeSocketShader")
    w.interface.new_socket("Alpha", in_out="INPUT", socket_type="NodeSocketFloat").default_value = 1.0
    w.interface.new_socket("Shader", in_out="OUTPUT", socket_type="NodeSocketShader")
    gi, go, gn, em, over = (w.nodes.new(k) for k in ("NodeGroupInput", "NodeGroupOutput", "ShaderNodeGroup", "ShaderNodeEmission", "ShaderNodeMixShader"))
    gn.node_tree = fog
    w.links.new(gn.outputs[1], em.inputs["Color"])
    w.links.new(fmath(w, "MULTIPLY", gn.outputs[0], gi.outputs["Alpha"]), over.inputs[0])
    w.links.new(gi.outputs["Shader"], over.inputs[1])
    w.links.new(em.outputs[0], over.inputs[2])
    w.links.new(over.outputs[0], go.inputs[0])
    return w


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
    global FOG_SCALE
    if (f.get("linear") or f.get("model") in ("ray", "atmosphere")) and LAMP_SCALE:
        glow = isinstance(f.get("linear"), dict) and f["linear"].get("unit") == "light" or f.get("unit") == "light"   # (a ray's is its colour)
        FOG_SCALE *= GLOW_UNIT if glow and GLOW_UNIT is not None else LAMP_SCALE / math.pi   # a fog in the unit of the game's lights, as they are drawn here
    u = SCALE
    start, half, hh, base, end = (float(f.get(k, 0.0)) * u for k in ("start", "half_distance", "half_height", "base_height", "end"))
    shown = f.get("space") == "display"
    ray = f if f.get("model") == "ray" else None
    air = f if f.get("model") == "atmosphere" else None
    if ray or air:
        hh = 1.0
    if air:
        half = 1.0
    if end <= start if shown and half <= 0 else half <= 0 or (hh <= 0 and not shown):
        return 0
    col = [((c + 0.055) / 1.055) ** 2.4 if c > 0.04045 else c / 12.92 for c in f.get("color", (0.5, 0.5, 0.5))]
    lin = None if ray else f.get("linear")
    caps = str((lin or {}).get("opacity", "")).startswith("min")
    if shown:
        col = [c ** 2.2 for c in f["color"]]
    col = [c * FOG_SCALE for c in (ray["linear"] if ray else lin["color"] if lin else col)]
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
    toward = N.new("ShaderNodeVectorMath")   # the view's direction: from the eye
    toward.operation = "SCALE"
    toward.inputs["Scale"].default_value = -1.0
    L.new(geo.outputs["Incoming"], toward.inputs[0])
    most = fog_most(g, f, lin, toward.outputs[0]) if lin and "sun_opacity" in lin else float(f.get("max_opacity", 1.0))
    fac = m("MINIMUM" if caps else "MULTIPLY", m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", depth, -1.0))), most, clamp=True)
    if shown and hh <= 0:
        fac = (m("SUBTRACT", 1.0, m("POWER", 2.0, m("MULTIPLY", m("MAXIMUM", m("SUBTRACT", d, start), 0.0), -1.0 / half)), clamp=True) if end <= 0 else
               m("MULTIPLY_ADD", d, 1.0 / (end - start), -start / (end - start), clamp=True))
    near = None
    if ray:   # the Infinity Ward games': even at every height, clamped at its opacity, another density and colour near the sun
        def through(h):
            return m("MAXIMUM", m("POWER", 2.0, m("MULTIPLY", m("MAXIMUM", m("SUBTRACT", d, start), 0.0), -1.0 / h)), 1.0 - ray.get("max_opacity", 1.0))
        col = [c * FOG_SCALE for c in ray["linear"]]
        seen = through(half)
        if ray.get("sun"):
            near = ray_sun(g, ray["sun"], toward.outputs[0])
            seen = m("MULTIPLY_ADD", m("SUBTRACT", through(ray["sun"]["half_distance"] * u), seen), near, seen)
        fac = m("SUBTRACT", 1.0, seen, clamp=True)
        ray_sky(ray, col)
    if air:   # their haze: a part of the surface's light let through (a mean of the channels': a mix has one), its own added
        rise = m("DIVIDE", m("MULTIPLY", z_of(toward.outputs[0]), d), u)
        dense = haze_height(g, air, rise)
        if air.get("half_height", 0.0) > 0:
            above = m("SUBTRACT", m("DIVIDE", hc, u), air["base_height"])
            if not air.get("below_base"):
                above = m("MAXIMUM", above, 0.0)
            dense = m("MULTIPLY", dense, m("POWER", 2.0, m("DIVIDE", above, -air["half_height"])))
)PY"
R"PY(        away = m("MULTIPLY_ADD", d, air["distance_scale"] / u, -air["start"])
        if air.get("max_distance", 0.0) > 0:
            away = m("MINIMUM", away, air["max_distance"])
        t = haze_through(g, air, m("MULTIPLY", away, dense))
        taken = vmath(g, "SUBTRACT", (1.0, 1.0, 1.0), t)
        grey = N.new("ShaderNodeVectorMath")
        grey.operation = "DOT_PRODUCT"
        L.new(taken, grey.inputs[0])
        grey.inputs[1].default_value = (0.2126, 0.7152, 0.0722)
        fac = grey.outputs["Value"]
        added = vmath(g, "SCALE", vmath(g, "MULTIPLY", taken, haze_light(g, air, toward.outputs[0], m("DIVIDE", d, u))), scale=m("DIVIDE", 1.0, m("MAXIMUM", fac, 1e-5)))
        haze_sky(air)
    go = N.new("NodeGroupOutput")
    L.new(fac, go.inputs[0])
    g.interface.new_socket("Color", in_out="OUTPUT", socket_type="NodeSocketColor")
    L.new(added if air else ray_color(g, ray, col, near) if ray else fog_color(g, lin, col, toward.outputs[0]), go.inputs[1])
    if lin:
        own = lin.get("sky") or {}
        fog_sky(lin, col, start, half, own.get("half_height", hh / u) * u, own.get("max_opacity", 1.0), caps, base, f)
    sky = {s.material for o in SKY_OBJECTS for s in o.material_slots if s.material is not None}
    done = 0
    lit = {row[0] for row in LIT}
    whole = None if shown else fogged_group(g)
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
        if whole is not None:   # (one node and two links a surface: a link made is what an import's time goes to)
            a = next((n.inputs["Alpha"] for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
            for out in outs:
                fogged = nt.nodes.new("ShaderNodeGroup")
                fogged.node_tree = whole
                fogged.location = (out.location.x - 200, out.location.y)
                nt.links.new(out.inputs["Surface"].links[0].from_socket, fogged.inputs["Shader"])
                if a is not None and a.is_linked:
                    nt.links.new(a.links[0].from_socket, fogged.inputs["Alpha"])
                elif a is not None and a.default_value < 1.0:
                    fogged.inputs["Alpha"].default_value = a.default_value
                nt.links.new(fogged.outputs[0], out.inputs["Surface"])
            done += 1
            continue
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


def exposure_key(m, avg, lib=math):
    """The game's exposure rule (Advanced Warfare's logaccumfinish compute shader, unchanged up to Infinite Warfare
    and World War II): what the frame's mean light avg (exp of the mean log) is multiplied by, 1 shown at the tone
    curve's 1. m: extras.vision.post.metering. Its light is avg / unit cd/m^2 (unit 0: avg x 1000), an EV is
    2^(EV - 2.84) cd/m^2; three EVs and their adjustments give the key by a curve in display light"""
    if "target" in m:   # Ghosts' iris
        return min(m["most"], max(m["least"], m["target"] / avg))
    nits = 1.0 / m["unit"] if m.get("unit", 0) > 0 else 1000.0
    of = lambda ev: 2.0 ** (ev - 2.84) / nits
    if not m.get("auto", True):
        gain = 1.0 / of(m["exposure"])
    elif m.get("lock"):
        gain = 2.0 ** m.get("auto_adjust", 0.0) / avg
    else:
        dark, mid, light = m["ev"]
        kd, km, kl = ((0.18 * 2.0 ** a) ** (1 / 2.2) for a in m["adjust"])
        p = math.log((km - kd) / (kl - kd)) / math.log((mid - dark) / (light - dark)) if kd < km < kl and dark < mid < light else 1.0
        x = max(0.0, math.log2(avg / of(dark)) / (light - dark))
        key = (kd + (kl - kd) * x ** p) ** 2.2
        gain = min(0.18 * 2.0 ** m["max_adjust"], max(0.18 * 2.0 ** m["min_adjust"], key)) / 0.18 / avg
    gain *= 2.0 ** m.get("exposure_adjust", 0.0)
    return min(gain, 1.0 / of(m["max_exposure"])) if m.get("max_exposure") is not None else gain


def tone_segment(tone, x):
    """the filmic curve of these games: (a x + b) / (c x + d), one set of four under the crossover, one over it"""
    if "curve" in tone:
        A, B, C, D, E, F = tone["curve"]
        return max(1e-4, ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F) - E / F) * tone.get("white", 1.0))
    a, b, c, d = tone["low"] if x < tone["crossover"] else tone["high"]
    return min(1.0, max(0.0, (a * x + b) / max(c * x + d, 1e-9)))


def metered_ev(post):
    """an exposure for the view alone (the compositor, where it runs, does the game's own metering of the frame): the
    game's rule on a light a view of the map would have (a choice): two thirds ground, of an albedo of 0.2, under the
    lightmaps' median, else the sun over a third of it and the sky; a third sky"""
    sky = sky_levels()
    seen = sky[1] * LIGHT_UNITS.get("sky", 1.0) if sky else 0.0
    lit = lightmap_median() if LIGHT_SOURCE != "none" else 0.0
    if lit <= 0:
        lit = LIGHT_UNITS.get("sun", 0.0) * (0.35 * max(0.0, Vector(SUN).normalized().z) if SUN else 0.0) + seen
    ground = max(0.2 * lit, 1e-4)
    avg = ground ** (2 / 3) * max(seen, ground * 0.1) ** (1 / 3)
    gain = exposure_key(post["metering"], avg)
    tone = post.get("tone") or {}
    at = post["metering"].get("target", 1.0)   # where the curve is read: what the rule exposes a mean light to
    return round(math.log2(gain * (tone_segment(tone, at) / at if tone else 1.0)), 2)


def vision_post(post, name, ev=0.0):
    """The vision set's post (extras.vision.post, the game's own passes as its reader computed them)
    in the compositor (Blender 5.0+, scene.compositing_node_group), for the Standard view at 0 EV:
    the tone curve on x = scale * the linear scene colour, y = sat(white * h(x)), the game's bloom
    (post.bloom: the frame blurred, remapped per channel, blurred again) added to x first; the film on that display value: per zone
    (dark, mid, light) c = lerp(y, 1 - l, bleach), sat(rows . (c, 1)), blended by l = luma . y;
    then the display value made linear (sRGB) for the view. A metering (post.metering, the game's own exposure rule:
    exposure_key) exposes the frame by its own mean log light, as the game does. ev: the view's exposure, which the
    result undoes (the view shows it without the compositor). Returns a summary, or None when this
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

    def display(img, back=False):
        """linear light as its sRGB display value, or back"""
        cs = N.new("CompositorNodeConvertColorSpace")
        cs.from_color_space, cs.to_color_space = ("sRGB", "Linear Rec.709") if back else ("Linear Rec.709", "sRGB")
)PY"
R"PY(        L.new(img, cs.inputs["Image"])
        return cs.outputs["Image"]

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
    tone, meter = post.get("tone"), post.get("metering")
    if meter:
        lum = m("MULTIPLY_ADD", y[2], 0.0722, m("MULTIPLY_ADD", y[1], 0.7152, m("MULTIPLY", y[0], 0.2126)))
        lum = m("LOGARITHM", m("MINIMUM", m("MAXIMUM", lum, 6.1e-5), 65504.0), 2.0)
        levels = N.new("CompositorNodeLevels")
        L.new(combine([lum] * 3), levels.inputs["Image"])
        mean = levels.outputs["Mean"]   # log2 of the frame's mean light
        nits = 1.0 / meter["unit"] if meter.get("unit", 0) > 0 else 1000.0
        if "target" in meter:   # Ghosts' iris
            gain = m("MINIMUM", m("MAXIMUM", m("MULTIPLY", m("POWER", 2.0, m("MULTIPLY", mean, -1.0)), meter["target"]), meter["least"]), meter["most"])
        elif not meter.get("auto", True):
            gain = exposure_key(meter, 1.0)
        elif meter.get("lock"):
            gain = m("POWER", 2.0, m("SUBTRACT", meter.get("auto_adjust", 0.0) + meter.get("exposure_adjust", 0.0), mean))
        else:   # exposure_key, in nodes
            dark, mid, light = meter["ev"]
            kd, km, kl = ((0.18 * 2.0 ** a) ** (1 / 2.2) for a in meter["adjust"])
            p = math.log((km - kd) / (kl - kd)) / math.log((mid - dark) / (light - dark)) if kd < km < kl and dark < mid < light else 1.0
            at = m("MAXIMUM", m("MULTIPLY_ADD", mean, 1.0 / (light - dark), (math.log2(nits) + 2.84 - dark) / (light - dark)), 0.0)
            key = m("POWER", m("MULTIPLY_ADD", m("POWER", at, p), kl - kd, kd), 2.2)
            key = m("MINIMUM", m("MAXIMUM", key, 0.18 * 2.0 ** meter["min_adjust"]), 0.18 * 2.0 ** meter["max_adjust"])
            gain = m("MULTIPLY", m("MULTIPLY", key, 2.0 ** meter.get("exposure_adjust", 0.0) / 0.18), m("POWER", 2.0, m("MULTIPLY", mean, -1.0)))
        if meter.get("max_exposure") is not None:
            gain = m("MINIMUM", gain, nits / 2.0 ** (meter["max_exposure"] - 2.84))
        y = [m("MULTIPLY", c, gain) for c in y]
    if tone and "crossover" in tone:   # their filmic curve, then the display value the film reads
        for k in range(3):
            x = m("MAXIMUM", y[k], 0.0)
            under, seg = m("LESS_THAN", x, tone["crossover"]), []
            for a, b, c, d in (tone["low"], tone["high"]):
                seg.append(m("DIVIDE", m("MULTIPLY_ADD", x, a, b), m("MULTIPLY_ADD", x, c, d)))
            y[k] = m("MULTIPLY_ADD", m("SUBTRACT", seg[0], seg[1]), under, seg[1], clamp=True)
        y = channels(display(combine(y)))
        tone = None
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
        if meter:   # (its curve gives linear light)
            y = channels(display(combine(y)))
    elif meter or post.get("srgb"):   # (the curve above, or display values as the frame's sRGB write made them)
        if post.get("srgb"):
            y = channels(display(combine([m("MULTIPLY", c, 1.0, clamp=True) for c in y])))
    elif "contrast" in (post.get("film") or {}):   # World at War: the display values its light was summed in
        y = [m("POWER", m("MAXIMUM", y[k], 0.0), 1 / 2.2, clamp=True) for k in range(3)]
    else:   # no curve: the buffer's own display value (the world shader's sqrt), clamped
        y = [m("SQRT", m("MAXIMUM", y[k], 0.0), clamp=True) for k in range(3)]
    film = post.get("film")
    if film and "mid" in film:   # three tints, a curve through them (the Infinity Ward games from Modern Warfare 2 on)
        lw, c0 = film["luma"], film["contrast"]
        lum = m("MULTIPLY_ADD", y[2], lw[2], m("MULTIPLY_ADD", y[1], lw[1], m("MULTIPLY", y[0], lw[0])))
        grey = m("MULTIPLY_ADD", lum, film["desaturation"] - film["desaturation_dark"], film["desaturation_dark"])
        done = []
        for k in range(3):
            d, mid, li = film["dark"][k], film["mid"][k], film["light"][k]
            tint = m("MULTIPLY_ADD", m("MULTIPLY_ADD", lum, c0 * (li + d - 2 * mid), 2 * c0 * (mid - d)), lum, c0 * d)
            done.append(m("MULTIPLY_ADD", m("MULTIPLY_ADD", m("SUBTRACT", lum, y[k]), grey, y[k]), tint, film["bias"], clamp=True))
        y = done
    elif film and "contrast" in film:   # one ramp of tints by the luminance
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
    if ev:
        out = combine([m("MULTIPLY", s, 2.0 ** -ev) for s in channels(out)])
    L.new(out, N.new("NodeGroupOutput").inputs[0])
    scene.compositing_node_group = t
    scene.render.use_compositing = True
    return "vision %s: %s, %s, film %s" % (name, "bloom (gain %.3g)" % bloom["gain"][1] if bloom else "no bloom", "the game's metering and curve" if meter else "tone curve (white %.3g)" % tone.get("white", 1.0) if tone else "no tone curve",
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
)PY"
R"PY(        lit = [o for o in obs if o.users_collection and world_col in o.users_collection and "graywolf_lightmap" in o.data.attributes]
        emitters, receivers = lit, [o for o in obs if o not in set(lit)]
    rc = bpy.data.collections.new("GrayWolf baked light receivers")   # in no scene: only named by the linking
    for o in receivers:
        rc.objects.link(o)
    for o in emitters:
        o.light_linking.receiver_collection = rc
    return len(emitters), len(receivers)


def sun_spares_lightmaps():
    """the sun lamp kept off the lightmapped world, by light linking: its lightmaps' own mask says where the sun reaches
    (sun_visibility), and its diffuse colour is kept for the lamps (LAMPS_LIVE: WWII, Infinite Warfare)"""
    lm = DOC.get("scenes", [{}])[0].get("extras", {}).get("lightmaps") or {}
    sun = next((o for o in top.objects if o.type == "LIGHT" and o.data.type == "SUN"), None)
    if not (BAKED_LIGHT and LAMPS_LIVE and LIGHTMAP_ONLY and sun) or not any("sun_visibility" in m for m in lm.get("maps", [])):
        return
    if "light_linking" not in bpy.types.Object.bl_rna.properties:
        return
    rc = bpy.data.collections.new("GrayWolf sun receivers")   # in no scene: only named by the linking
    for o in top.all_objects:
        if o.type == "MESH" and "graywolf_lightmap" not in o.data.attributes:
            rc.objects.link(o)
    sun.light_linking.receiver_collection = rc
    print("GrayWolf: the sun lamp lights %d objects, not the lightmapped world (its mask holds the sun)" % len(rc.objects))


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
    for im in levels:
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


def probe_levels():
    """The probes' panoramas (the .glb's "reflections": one under the other), as light, whole and averaged over
    32 x 16 and 8 x 4 texels a probe, and, with their harmonics (Black Ops II), the light each was captured in
    toward a normal; None without them. The images' first row is the last probe's lowest."""
    if not REFLECTIONS or not os.path.exists(os.path.join(DIR, REFLECTIONS["file"])):
        return None
    src = bpy.data.images.load(os.path.join(DIR, REFLECTIONS["file"]), check_existing=True)
    w, h = src.size
    n = max(int(REFLECTIONS["count"]), 1)
    if w < 32 or h % n or h // n * 2 != w:
        return None
    px = np.empty(w * h * 4, np.float32)
    src.pixels.foreach_get(px)
    px = px.reshape(h, w, 4)[:, :, :3]
    if REFLECTIONS["formula"] == "bo1":   # its shaders square the texel, times 8
        px = px * px * 8.0

    def packed(name, a):
        im = bpy.data.images.new("GrayWolf " + name, a.shape[1], a.shape[0], float_buffer=True)
        im.pixels.foreach_set(np.concatenate((a, np.ones(a.shape[:2] + (1,), np.float32)), 2).astype(np.float32).ravel())
        im.pack()
        return im
    out = [packed("probes", px)]
    for step in (4, 16):
        out.append(packed("probes %d" % (w // step), px.reshape(h // step, step, w // step, step, 3).mean((1, 3))))
    sh = REFLECTIONS.get("harmonics")
    if sh:   # c.rgb x (dot(b, (n, 1)) + dot(d, (xz, yz, xy, x^2 - y^2)) + c.w z^2), no less than 0.1
        c = np.array(sh, np.float32).reshape(n, 3, 4)
        el, az = ((np.arange(16) + 0.5) / 16 - 0.5) * np.pi, (0.5 - (np.arange(32) + 0.5) / 32) * 2 * np.pi
        x, y, z = np.cos(el)[:, None] * np.cos(az), np.cos(el)[:, None] * np.sin(az), np.repeat(np.sin(el)[:, None], 32, 1)
        one = np.ones_like(x)
        rows = []
        for k in range(n):
            s = sum(c[k, 1, i] * v for i, v in enumerate((x, y, z, one))) + sum(c[k, 2, i] * v for i, v in enumerate((x * z, y * z, x * y, x * x - y * y)))
            rows.append(np.maximum((s + c[k, 0, 3] * z * z)[:, :, None] * c[k, 0, :3], 0.1))
        out.append(packed("probes' light", np.concatenate(rows[::-1], 0).astype(np.float32)))
    return out


GUTTER = 1   # texels each side of a panorama of the atlas, the other side's: it reads across its seam


def look_atlas():
    """Every panorama of LOOK_PROBES in one image (a material has few to spare), each whole and averaged over 64 x 32 and
    16 x 8 texels a probe, side by side; as many columns of probes as 16384 rows need. (image, columns, rows of probes,
    the three widths, the probes' walls: a row a probe, the point it was taken from (alpha 1; 0 for the level's own, which
    has no walls) then six (normal, distance from that point))"""
    w = 256
    rows = min(len(LOOK_PROBES), 16384 // (w // 2))
    cols = -(-len(LOOK_PROBES) // rows)
    widths = (w, w // 4, w // 16)
    across = sum(widths) + 2 * GUTTER * len(widths)
    out = np.ones((rows * w // 2, cols * across, 4), np.float32)
    pages = {}
    walls = np.zeros((len(LOOK_PROBES), 7, 4), np.float32)
    walls[:, 1:, 3] = -65504.0
    el, az = (np.arange(w // 2) + 0.5) / (w // 2) * np.pi, (0.5 - (np.arange(w) + 0.5) / w) * 2 * np.pi
    ways = np.stack((np.sin(el)[:, None] * np.cos(az), np.sin(el)[:, None] * np.sin(az), np.repeat(np.cos(el)[:, None], w, 1)), 2)
    for i, (p, v) in enumerate(LOOK_PROBES):
        pages.setdefault((p["image"], p["slices"]), []).append((p["slice"], i))
        if v.get("global") or "box" not in p:
            continue
        axis, half, at = (np.asarray(p["box"][k], np.float64) for k in ("axis", "half", "center"))
        cuts = v.get("walls") or [(*(s * a), s * (a @ at) - h) for a, h in zip(axis.reshape(3, 3), half) for s in (1.0, -1.0)]
        walls[i, 0] = (*p["origin"], 1.0)
        for k, (*n, d) in enumerate(cuts):
            walls[i, k + 1] = (*n, d - np.dot(n, p["origin"]))
    for (name, slices), mine in pages.items():
        src = bpy.data.images.load(os.path.join(DIR, name), check_existing=False)
        sw, sh = src.size
        px = np.empty(sw * sh * 4, np.float32)
        src.pixels.foreach_get(px)
        bpy.data.images.remove(src)
        px = px.reshape(sh, sw, 4)[::-1, :, :3]   # from the top
        for k, i in mine:
            one = px[k * sh // slices:(k + 1) * sh // slices]
            if sw != w:   # another game's size: the nearest texels
                one = one[np.arange(w // 2) * one.shape[0] // (w // 2)][:, np.arange(w) * sw // w]
            axis = np.asarray(p.get("box", {}).get("axis") or np.eye(3), np.float32).reshape(3, 3)
            if "exposure" in p["values"] and np.abs(axis - np.eye(3)).max() > 1e-3:   # taken along the probe's own axes: turned to the world's
                d = ways @ axis.T
                a, b = (0.5 - np.arctan2(d[..., 1], d[..., 0]) / (2 * np.pi)) * w - 0.5, np.arccos(np.clip(d[..., 2], -1.0, 1.0)) / np.pi * (w // 2) - 0.5
                l, t = np.floor(a).astype(int), np.floor(b).astype(int)
                fa, fb = (a - l)[..., None], (b - t)[..., None]
                t, u = np.clip(t, 0, w // 2 - 1), np.clip(t + 1, 0, w // 2 - 1)
                one = (one[t, l % w] * (1 - fa) + one[t, (l + 1) % w] * fa) * (1 - fb) + (one[u, l % w] * (1 - fa) + one[u, (l + 1) % w] * fa) * fb
            x = i // rows * across
            for j, wide in enumerate(widths):
                s = w // wide
                a = one.reshape(wide // 2, s, wide, s, 3).mean((1, 3)) if s > 1 else one
                y = i % rows * (wide // 2)
                out[y:y + wide // 2, x:x + wide + 2 * GUTTER, :3] = np.concatenate((a[:, -GUTTER:], a, a[:, :GUTTER]), 1)
                x += wide + 2 * GUTTER
    im = bpy.data.images.new("GrayWolf reflection probes", out.shape[1], out.shape[0], float_buffer=True)
    im.colorspace_settings.name = "Non-Color"
    im.pixels.foreach_set(out[::-1].ravel())
    im.pack()
)PY"
R"PY(    rooms = bpy.data.images.new("GrayWolf reflection probes' walls", 7, len(LOOK_PROBES), float_buffer=True)
    rooms.colorspace_settings.name = "Non-Color"
    rooms.use_half_precision, rooms.alpha_mode = False, "CHANNEL_PACKED"   # numbers, not a see-through colour
    rooms.pixels.foreach_set(walls.ravel())
    rooms.pack()
    return im, cols, rows, widths, rooms


def two_channels(path):
    """an image of two channels of 8 bits: Blender opens no such DDS, its first level is read here"""
    if not path.lower().endswith(".dds"):
        return file_image("../images/" + os.path.basename(path), False)
    with open(path, "rb") as at:
        b = at.read()
    h, w = np.frombuffer(b, "<u4", 2, 12)
    start = 148 if b[84:88] == b"DX10" else 128
    if len(b) < start + w * h * 2:
        return None
    a = np.ones((h, w, 4), np.float32)
    a[..., 2] = 0.0
    a[..., :2] = np.frombuffer(b, np.uint8, w * h * 2, start).reshape(h, w, 2)[::-1] / 255.0
    im = bpy.data.images.new(os.path.splitext(os.path.basename(path))[0], int(w), int(h), float_buffer=True)
    im.colorspace_settings.name = "Non-Color"
    im.pixels.foreach_set(a.ravel())
    im.pack()
    return im


def look_reflection_group(atlas):
    """the node group 'GrayWolf probe reflection': what a surface reflects of its probe, as Black Ops III's light shaders
    add it (g the gloss, s = 1 - g, r^4 = 2 / (2^(17 g) + 2)): c x sat(ao + (n.v + ao)^(r^2) - 1) x (F0 a + (1 - F0) b), a and
    b the game's own table over (n.v, g) ($env_brdf_generic: green and red; not exported: its fit as Black Ops II's shaders
    have it, inferred). c, of the light D there (its luminance):
    - a probe's: S = its cube x exposure, toward where the mirrored view meets its walls (t away, q from where the cube was
      taken) at level 5 s + sqrt(2 t / |q|) - 0.8448, and c = S k D / (k D + lum S), k = max(9.13681 n.v 2^(6.85741 - 10 s),
      9.70809 n.v 2^(7.085 - 5 s - 10.079525 s^2), 1.26816)
    - the level's own, where no other is: its cube toward the mirrored view, level 5 s, x lerp(D, exposure, g).
    It takes the surface's shader and gives it with its reflection"""
    im, cols, rows, widths, rooms = atlas
    found = glob(os.path.join(DIR, "..", "images", "*env_brdf_generic.*"))
    table = two_channels(found[0]) if found else None
    ng = bpy.data.node_groups.new("GrayWolf probe reflection", "ShaderNodeTree")
    for name, sort, v in (("Shader", "Shader", None), ("Normal", "Vector", None), ("Roughness", "Float", 0.5), ("Level", "Float", 0.5),
                          ("Metallic", "Float", 0.0), ("Base", "Color", (0.0, 0.0, 0.0, 1.0)), ("Light", "Color", (0.0, 0.0, 0.0, 1.0)),
                          ("Placed", "Color", (0.0, 0.0, 0.0, 1.0)), ("Occlusion", "Float", 1.0), ("Alpha", "Float", 1.0)):
        s = ng.interface.new_socket(name, in_out="INPUT", socket_type="NodeSocket" + sort)
        if v is not None:
            s.default_value = v
    ng.interface.new_socket("Shader", in_out="OUTPUT", socket_type="NodeSocketShader")
    gi, go = ng.nodes.new("NodeGroupInput"), ng.nodes.new("NodeGroupOutput")
    N = gi.outputs["Normal"]
    f0 = mix(ng, "RGBA", gi.outputs["Metallic"], vmath(ng, "SCALE", (0.08, 0.08, 0.08), scale=gi.outputs["Level"]), gi.outputs["Base"])
    square = fmath(ng, "POWER", fmath(ng, "MAXIMUM", gi.outputs["Roughness"], 0.05), 2.0)
    p = fmath(ng, "MAXIMUM", fmath(ng, "SUBTRACT", fmath(ng, "DIVIDE", 2.0, fmath(ng, "MULTIPLY", square, square)), 2.0), 1.0)
    g = fmath(ng, "DIVIDE", fmath(ng, "LOGARITHM", p, 2.0), 17.0, clamp=True)
    eye = ng.nodes.new("ShaderNodeNewGeometry").outputs["Incoming"]
    toward = vmath(ng, "REFLECT", vmath(ng, "MULTIPLY", eye, (-1.0, -1.0, -1.0)), N)

    def carried(sort, name):
        at, xyz = ng.nodes.new("ShaderNodeAttribute"), ng.nodes.new("ShaderNodeSeparateXYZ")
        at.attribute_type, at.attribute_name = sort, name
        ng.links.new(at.outputs["Vector"], xyz.inputs[0])
        return [*xyz.outputs, at.outputs["Alpha"]]
    face, corner, placed = carried("GEOMETRY", "look_probe"), carried("GEOMETRY", "look_blend"), carried("INSTANCER", "baked_probe")
    # where a face goes from a probe to another, each sample of a pixel takes one of the two, as many as its share
    dice = ng.nodes.new("ShaderNodeTexWhiteNoise")
    ng.links.new(vmath(ng, "SCALE", ng.nodes.new("ShaderNodeNewGeometry").outputs["Position"], scale=977.0), dice.inputs["Vector"])
    second = fmath(ng, "LESS_THAN", dice.outputs["Value"], fmath(ng, "MULTIPLY_ADD", corner[0], 1.002, -0.001))
    number = fmath(ng, "ADD", mix(ng, "FLOAT", second, face[0], face[1]), placed[0])
    exposed = fmath(ng, "MULTIPLY_ADD", mix(ng, "FLOAT", second, face[2], face[3]), corner[1], placed[1])
    number = fmath(ng, "SUBTRACT", fmath(ng, "ROUND", number), 1.0)
    there = fmath(ng, "GREATER_THAN", number, -0.5)
    column = fmath(ng, "FLOOR", fmath(ng, "DIVIDE", fmath(ng, "ADD", number, 0.5), float(rows)))
    row = fmath(ng, "MULTIPLY_ADD", column, -float(rows), number)

    def wall(k):
        comb, tex = ng.nodes.new("ShaderNodeCombineXYZ"), ng.nodes.new("ShaderNodeTexImage")
        comb.inputs[0].default_value = (k + 0.5) / 7
        ng.links.new(fmath(ng, "DIVIDE", fmath(ng, "ADD", number, 0.5), float(len(LOOK_PROBES))), comb.inputs[1])
        tex.image, tex.interpolation, tex.extension = rooms, "Closest", "EXTEND"
        ng.links.new(comb.outputs[0], tex.inputs["Vector"])
        return tex.outputs["Color"], tex.outputs["Alpha"]
    s = fmath(ng, "SUBTRACT", 1.0, g)
    toward = vmath(ng, "NORMALIZE", toward)
    taken, own = wall(0)
    at = vmath(ng, "SUBTRACT", vmath(ng, "SCALE", ng.nodes.new("ShaderNodeNewGeometry").outputs["Position"], scale=1.0 / SCALE), taken)
    least, t = fmath(ng, "MAXIMUM", fmath(ng, "MULTIPLY_ADD", s, 200.0, -100.0), 1e-3), 131072.0
    for k in range(1, 7):
        n, d = wall(k)
        away = fmath(ng, "MAXIMUM", fmath(ng, "ABSOLUTE", fmath(ng, "SUBTRACT", vmath(ng, "DOT_PRODUCT", at, n).node.outputs["Value"], d)), least)
        into = fmath(ng, "MAXIMUM", fmath(ng, "MULTIPLY", vmath(ng, "DOT_PRODUCT", toward, n).node.outputs["Value"], -1.0), 1e-9)
        t = fmath(ng, "MINIMUM", t, fmath(ng, "DIVIDE", away, into))
    q = vmath(ng, "ADD", at, vmath(ng, "SCALE", toward, scale=t))
    far = vmath(ng, "LENGTH", q).node.outputs["Value"]
    further = fmath(ng, "MULTIPLY", fmath(ng, "ADD", fmath(ng, "SQRT", fmath(ng, "DIVIDE", fmath(ng, "MULTIPLY", t, 2.0), far)), -0.8448), own)
    toward = mix(ng, "VECTOR", own, toward, q)
    way = ng.nodes.new("ShaderNodeSeparateXYZ")
    ng.links.new(vmath(ng, "NORMALIZE", toward), way.inputs[0])
    u = fmath(ng, "MULTIPLY_ADD", fmath(ng, "ARCTAN2", way.outputs[1], way.outputs[0]), -0.5 / math.pi, 0.5)
    down = fmath(ng, "MULTIPLY", fmath(ng, "ARCCOSINE", fmath(ng, "MINIMUM", fmath(ng, "MAXIMUM", way.outputs[2], -1.0), 1.0)), 1.0 / math.pi)
    seen, x = [], 0
    across = sum(widths) + 2 * GUTTER * len(widths)
    for wide in widths:
        high = wide // 2
        v = fmath(ng, "MINIMUM", fmath(ng, "MAXIMUM", down, 0.5 / high), 1.0 - 0.5 / high)
        px = fmath(ng, "ADD", fmath(ng, "MULTIPLY_ADD", u, float(wide), float(x + GUTTER)), fmath(ng, "MULTIPLY", column, float(across)))
        comb = ng.nodes.new("ShaderNodeCombineXYZ")
        ng.links.new(fmath(ng, "DIVIDE", px, float(cols * across)), comb.inputs[0])
        ng.links.new(fmath(ng, "MULTIPLY_ADD", fmath(ng, "ADD", row, v), -high / im.size[1], 1.0), comb.inputs[1])
        tex = ng.nodes.new("ShaderNodeTexImage")
        tex.image = im
        ng.links.new(comb.outputs[0], tex.inputs["Vector"])
        seen.append(tex.outputs["Color"])
        x += wide + 2 * GUTTER
    # the images start at the cubes' level of 64 texels a face, 2 of the game's 256-texel ones, then 4 and 6
    level = fmath(ng, "MULTIPLY_ADD", further, 0.5, fmath(ng, "MULTIPLY_ADD", g, -2.5, 1.5))
    c = mix(ng, "RGBA", fmath(ng, "ADD", level, 0.0, clamp=True), seen[0], seen[1])
    c = mix(ng, "RGBA", fmath(ng, "SUBTRACT", level, 1.0, clamp=True), c, seen[2])
    bw = ng.nodes.new("ShaderNodeVectorMath")
    bw.operation = "DOT_PRODUCT"
    ng.links.new(vmath(ng, "ADD", gi.outputs["Light"], gi.outputs["Placed"]), bw.inputs[0])
    bw.inputs[1].default_value = (0.2126, 0.7152, 0.0722)
    there_lit = bw.outputs["Value"]
    nv = fmath(ng, "MAXIMUM", vmath(ng, "DOT_PRODUCT", eye, N).node.outputs["Value"], 0.0)
    k1 = fmath(ng, "MULTIPLY", fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY_ADD", s, -10.0, 6.85741)), 9.13681)
    k2 = fmath(ng, "MULTIPLY", fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY_ADD", fmath(ng, "MULTIPLY_ADD", s, -10.079525, -5.0), s, 7.085)), 9.70809)
    most = fmath(ng, "MULTIPLY", fmath(ng, "MAXIMUM", fmath(ng, "MULTIPLY", fmath(ng, "MAXIMUM", k1, k2), nv), 1.26816), there_lit)
    seen_lum = ng.nodes.new("ShaderNodeVectorMath")
    seen_lum.operation = "DOT_PRODUCT"
    ng.links.new(c, seen_lum.inputs[0])
    seen_lum.inputs[1].default_value = (0.2126, 0.7152, 0.0722)
    held = fmath(ng, "DIVIDE", most, fmath(ng, "MAXIMUM", fmath(ng, "MULTIPLY_ADD", seen_lum.outputs["Value"], exposed, most), 1e-9))
    lit = mix(ng, "FLOAT", own, fmath(ng, "MULTIPLY_ADD", fmath(ng, "SUBTRACT", exposed, there_lit), g, there_lit), fmath(ng, "MULTIPLY", exposed, held))
    ao = gi.outputs["Occlusion"]
    clear = fmath(ng, "ADD", fmath(ng, "POWER", fmath(ng, "ADD", nv, ao), square), fmath(ng, "SUBTRACT", ao, 1.0), clamp=True)
    if table is not None:
        at, tex, two = ng.nodes.new("ShaderNodeCombineXYZ"), ng.nodes.new("ShaderNodeTexImage"), ng.nodes.new("ShaderNodeSeparateColor")
        ng.links.new(fmath(ng, "MULTIPLY_ADD", nv, 0.984375, 0.0078125), at.inputs[0])
        ng.links.new(fmath(ng, "MULTIPLY_ADD", g, -0.984375, 0.9921875), at.inputs[1])
        tex.image, tex.extension = table, "EXTEND"
        ng.links.new(at.outputs[0], tex.inputs["Vector"])
        ng.links.new(tex.outputs["Color"], two.inputs[0])
        more = two.outputs[0]
        scale = fmath(ng, "SUBTRACT", two.outputs[1], more)
    else:
        edge = fmath(ng, "MINIMUM", fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY", nv, -9.28)), fmath(ng, "MULTIPLY", g, 0.475))
        more = fmath(ng, "MULTIPLY_ADD", fmath(ng, "MULTIPLY", g, 1.041667), edge, fmath(ng, "MULTIPLY_ADD", g, 0.018229, -0.015625))
        scale = fmath(ng, "SUBTRACT", fmath(ng, "MULTIPLY_ADD", g, 0.25, 0.75), more)
    f = vmath(ng, "ADD", vmath(ng, "SCALE", f0, scale=scale), vmath(ng, "SCALE", (1.0, 1.0, 1.0), scale=more))
    f = vmath(ng, "MINIMUM", vmath(ng, "MAXIMUM", f, (0.0, 0.0, 0.0)), (1.0, 1.0, 1.0))
    ng.links.new(vmath(ng, "SCALE", vmath(ng, "MULTIPLY", c, f), scale=fmath(ng, "MULTIPLY", fmath(ng, "MULTIPLY", lit, clear), there)), (em := ng.nodes.new("ShaderNodeEmission")).inputs["Color"])
    ng.links.new(gi.outputs["Alpha"], em.inputs["Strength"])
    add = ng.nodes.new("ShaderNodeAddShader")
    ng.links.new(gi.outputs["Shader"], add.inputs[0])
    ng.links.new(em.outputs[0], add.inputs[1])
    ng.links.new(add.outputs[0], go.inputs[0])
    return ng


def look_reflections():
    """LOOK_PROBES on every material the baked light shows on, the bare metals too (sky_reflections). Returns them counted"""
    light, sky = baked_light_node(), {s.material for o in SKY_OBJECTS for s in o.material_slots}
    for mat in bpy.data.materials:
        if not mat.use_nodes or mat.node_tree is None or mat in sky or mat.get("greyhoundx_sky") or mat.get("graywolf_unlit"):
            continue
        nt = mat.node_tree
        gn = next((n for n in nt.nodes if n.type == "GROUP" and n.node_tree == light), None)
        if gn is None:
            bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
            if bsdf is None or bsdf.inputs["Metallic"].is_linked or bsdf.inputs["Metallic"].default_value < 1.0:
                continue
            gn = nt.nodes.new("ShaderNodeGroup")
            gn.node_tree = light
)PY"
R"PY(        LIT.append((mat, gn.outputs[0], None))
    return sky_reflections()


def probe_reflection_group(levels):
    """the node group 'GrayWolf probe reflection': what a lit surface reflects of the probe it names, as its game's
    pixel shaders add it (g the gloss back from the roughness, r^4 = 2 / (p + bias)):
    waw: probe x specular x (x + y 2^(z |n.v|)), a display value over the lit one's, the cube's mip 6 - 8 g;
    bo1: probe x (F0 + (1 - F0) (1 - n.v)^3 / (1 + 3.5 (1 - g))) x occlusion x the ambient light x its x, mip 8 - 8 g;
    bo2: probe x sat(F0 (0.75 + 0.25 g - a) + a) x the light over the probe's own toward the normal, mip 4 - 4 g."""
    kind, n = REFLECTIONS["formula"], max(int(REFLECTIONS["count"]), 1)
    ng = bpy.data.node_groups.new("GrayWolf probe reflection", "ShaderNodeTree")
    for name, sort in (("Normal", "Vector"), ("Roughness", "Float"), ("F0", "Color"), ("Light", "Color"), ("Shown", "Color"), ("Angle", "Vector"), ("Occlusion", "Float")):
        ng.interface.new_socket(name, in_out="INPUT", socket_type="NodeSocket" + sort)
    ng.interface.new_socket("Reflection", in_out="OUTPUT", socket_type="NodeSocketColor")
    gi, go = ng.nodes.new("NodeGroupInput"), ng.nodes.new("NodeGroupOutput")
    N = gi.outputs["Normal"]
    bias, low, span = (30.0, 2.0, 9.3775) if kind == "waw" else (2.0, 0.0, 13.0)
    rough = fmath(ng, "MAXIMUM", gi.outputs["Roughness"], 0.05)
    p = fmath(ng, "MAXIMUM", fmath(ng, "SUBTRACT", fmath(ng, "DIVIDE", 2.0, fmath(ng, "POWER", rough, 4.0)), bias), 1.0)
    g = fmath(ng, "DIVIDE", fmath(ng, "SUBTRACT", fmath(ng, "LOGARITHM", p, 2.0), low), span, clamp=True)
    eye = ng.nodes.new("ShaderNodeNewGeometry").outputs["Incoming"]
    toward = vmath(ng, "REFLECT", vmath(ng, "MULTIPLY", eye, (-1.0, -1.0, -1.0)), N)
    probe = None
    for sort, name, part in (("GEOMETRY", "graywolf_probe", None), ("INSTANCER", "baked_extra", 1)):
        at = ng.nodes.new("ShaderNodeAttribute")
        at.attribute_type, at.attribute_name = sort, name
        v = at.outputs["Fac"]
        if part is not None:
            sep = ng.nodes.new("ShaderNodeSeparateXYZ")
            ng.links.new(at.outputs["Vector"], sep.inputs[0])
            v = sep.outputs[part]
        probe = v if probe is None else fmath(ng, "ADD", probe, v)
    probe = fmath(ng, "ROUND", probe)

    def look(im, way):
        """that probe's panorama in one of the images, toward a direction"""
        rows = im.size[1] // n
        sep = ng.nodes.new("ShaderNodeSeparateXYZ")
        ng.links.new(vmath(ng, "NORMALIZE", way), sep.inputs[0])
        u = fmath(ng, "MULTIPLY_ADD", fmath(ng, "ARCTAN2", sep.outputs[1], sep.outputs[0]), -0.5 / math.pi, 0.5)
        v = fmath(ng, "MULTIPLY", fmath(ng, "ARCCOSINE", fmath(ng, "MINIMUM", fmath(ng, "MAXIMUM", sep.outputs[2], -1.0), 1.0)), 1.0 / math.pi)
        v = fmath(ng, "MINIMUM", fmath(ng, "MAXIMUM", v, 0.5 / rows), 1.0 - 0.5 / rows)
        comb = ng.nodes.new("ShaderNodeCombineXYZ")
        ng.links.new(u, comb.inputs[0])
        ng.links.new(fmath(ng, "MULTIPLY_ADD", fmath(ng, "ADD", probe, v), -1.0 / n, 1.0), comb.inputs[1])
        t = ng.nodes.new("ShaderNodeTexImage")
        t.image = im
        ng.links.new(comb.outputs[0], t.inputs["Vector"])
        return t.outputs["Color"]

    # the mip, from the 32-texel faces' (their games' cubes: 64, 256, 128 texels) to one of 8 and of 2
    a, b = {"waw": (2.5, -4.0), "bo1": (2.5, -4.0), "bo2": (1.0, -2.0)}[kind]
    level = fmath(ng, "MULTIPLY_ADD", g, b, a)
    c = mix(ng, "RGBA", fmath(ng, "ADD", level, 0.0, clamp=True), look(levels[0], toward), look(levels[1], toward))
    c = mix(ng, "RGBA", fmath(ng, "SUBTRACT", level, 1.0, clamp=True), c, look(levels[2], toward))
    nv = vmath(ng, "DOT_PRODUCT", eye, N).node.outputs["Value"]
    f0 = gi.outputs["F0"]
    if kind == "waw":
        ang = ng.nodes.new("ShaderNodeSeparateXYZ")
        ng.links.new(gi.outputs["Angle"], ang.inputs[0])
        k = fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY", fmath(ng, "ABSOLUTE", nv), ang.outputs[2]))
        k = fmath(ng, "MULTIPLY_ADD", k, ang.outputs[1], ang.outputs[0])
        r = vmath(ng, "SCALE", vmath(ng, "MULTIPLY", c, color_power(ng, vmath(ng, "SCALE", f0, scale=5.0), 1 / 2.2)), scale=k)   # (F0: 0.2 of the map, made linear)
        shown = gi.outputs["Shown"]
        whole = color_power(ng, vmath(ng, "ADD", color_power(ng, shown, 1 / 2.2), r), 2.2)
        ng.links.new(vmath(ng, "SUBTRACT", whole, shown), go.inputs[0])
        return ng
    nv = fmath(ng, "MAXIMUM", nv, 0.0)
    if kind == "bo1":
        k = fmath(ng, "DIVIDE", fmath(ng, "POWER", fmath(ng, "SUBTRACT", 1.0, nv), 3.0), fmath(ng, "MULTIPLY_ADD", g, -3.5, 4.5))
        f = vmath(ng, "ADD", vmath(ng, "SCALE", f0, scale=fmath(ng, "SUBTRACT", 1.0, k)), vmath(ng, "SCALE", (1.0, 1.0, 1.0), scale=k))
        ang = ng.nodes.new("ShaderNodeSeparateXYZ")
        ng.links.new(gi.outputs["Angle"], ang.inputs[0])
        c = vmath(ng, "SCALE", c, scale=fmath(ng, "MULTIPLY", gi.outputs["Occlusion"], ang.outputs[0]))
    else:
        edge = fmath(ng, "MINIMUM", fmath(ng, "POWER", 2.0, fmath(ng, "MULTIPLY", nv, -9.28)), fmath(ng, "MULTIPLY", g, 0.475))
        more = fmath(ng, "MULTIPLY_ADD", fmath(ng, "MULTIPLY", g, 1.041667), edge, fmath(ng, "MULTIPLY_ADD", g, 0.018229, -0.015625))
        scale = fmath(ng, "SUBTRACT", fmath(ng, "MULTIPLY_ADD", g, 0.25, 0.75), more)
        f = vmath(ng, "ADD", vmath(ng, "SCALE", f0, scale=scale), vmath(ng, "SCALE", (1.0, 1.0, 1.0), scale=more))
        f = vmath(ng, "MINIMUM", vmath(ng, "MAXIMUM", f, (0.0, 0.0, 0.0)), (1.0, 1.0, 1.0))
        if len(levels) > 3:
            c = vmath(ng, "DIVIDE", c, look(levels[3], N))
        c = vmath(ng, "SCALE", c, scale=gi.outputs["Occlusion"])
    ng.links.new(vmath(ng, "MULTIPLY", vmath(ng, "MULTIPLY", c, f), gi.outputs["Light"]), go.inputs[0])
    return ng


def reflecting_output(nt, out, surface, adding):
    """an output of EEVEE's own beside OUT, for its SURFACE through ADDING"""
    own = nt.nodes.new("ShaderNodeOutputMaterial")
    own.target = "EEVEE"
    own["graywolf_reflection"] = True
    own.location = (out.location.x, out.location.y - 250)
    nt.links.new(surface, adding.inputs[0])
    nt.links.new(adding.outputs[0], own.inputs["Surface"])
    if out.inputs["Displacement"].is_linked:
        nt.links.new(out.inputs["Displacement"].links[0].from_socket, own.inputs["Displacement"])


def sky_reflections():
    """EEVEE lights and mirrors with one capture of the world: dark, so as not to light what the
    lightmaps and the light grid light, it left glass, chrome and paint without a reflection. The
    sky's is added to each material showing baked light, on an output of EEVEE's own (Cycles'
    reflections see the world: world_light). Returns the materials done"""
    probes = probe_levels() if LIT and not LOOK_PROBES else None
    levels = sky_levels() if LIT and probes is None and not LOOK_PROBES else None
    if levels is None and probes is None and not (LIT and LOOK_PROBES):
        return 0
    group = look_reflection_group(look_atlas()) if LOOK_PROBES else None
    group = group or (sky_reflection_group(*levels) if probes is None else probe_reflection_group(probes))
    done = 0
    for mat, light, placed in LIT:
        nt = mat.node_tree
        bsdf = next((n for n in nt.nodes if n.type == "BSDF_PRINCIPLED"), None)
        out = next((n for n in nt.nodes if n.type == "OUTPUT_MATERIAL" and n.is_active_output), None)
        if bsdf is None or out is None or not out.inputs["Surface"].is_linked or mat.get("graywolf_multiply") or mat.get("graywolf_canopy"):   # (no canopy shader samples a probe)
            continue

        def value(name):
            s = bsdf.inputs[name]
            return s.links[0].from_socket if s.is_linked else s.default_value
        level = value("Specular IOR Level") if "Specular IOR Level" in bsdf.inputs else 0.5
        if isinstance(level, float) and level == 0.0:   # a water's: its own panorama is its whole reflection
            continue
        metal, alpha = value("Metallic"), value("Alpha")
        base = None
        if not isinstance(metal, float) or metal > 0:
            emit = bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission")
            base = emit.links[0].from_node.inputs[0] if emit.is_linked and emit.links[0].from_node.type == "VECT_MATH" else bsdf.inputs["Base Color"]   # base x light
            base = bsdf.inputs["Base Color"] if mat.get("graywolf_paint") and bsdf.inputs["Base Color"].is_linked else base
            base = base.links[0].from_socket if base.is_linked else rgba(base.default_value)
        g = nt.nodes.new("ShaderNodeGroup")
        g.node_tree = group
        occluded = mat.get("graywolf_occlusion")
        occluded = nt.nodes[occluded["node"]].outputs[int(occluded["output"])] if occluded else 1.0
        if LOOK_PROBES:   # one node, whatever is even left as its value: a link made is what an import's time goes to
            for name, v in (("Normal", mapped_normal(nt, bsdf)[0]), ("Roughness", value("Roughness")), ("Level", level), ("Metallic", metal), ("Base", base),
                            ("Light", light), ("Placed", placed), ("Occlusion", occluded), ("Alpha", alpha)):
                if v is not None:
                    feed(nt, g.inputs[name], v)
            if mat.get("graywolf_film"):
                bsdf.inputs["Specular IOR Level"].default_value = 0.0
            reflecting_output(nt, out, out.inputs["Surface"].links[0].from_socket, g)
            done += 1
            continue
        f0 = vmath(nt, "SCALE", (0.08, 0.08, 0.08), scale=level)
        if placed is not None:
            light = vmath(nt, "ADD", light, placed)
        if base is not None:
            f0 = mix(nt, "RGBA", metal, f0, base)
        nt.links.new(mapped_normal(nt, bsdf)[0], g.inputs["Normal"])
        for name, v in (("Roughness", value("Roughness")), ("F0", f0), ("Light", light)):
            feed(nt, g.inputs[name], v)
        if probes is not None:
            emit = bsdf.inputs.get("Emission Color") or bsdf.inputs.get("Emission")
            feed(nt, g.inputs["Shown"], emit.links[0].from_socket if emit.is_linked else (0.0, 0.0, 0.0, 1.0))
            g.inputs["Angle"].default_value = tuple(mat.get("graywolf_reflect") or ((0.8, 3.2, -4.25) if REFLECTIONS["formula"] == "waw" else (1.0, 0.0, 0.0)))
            feed(nt, g.inputs["Occlusion"], occluded)
        if mat.get("graywolf_film"):
            bsdf.inputs["Specular IOR Level"].default_value = 0.0
        em = nt.nodes.new("ShaderNodeEmission")
        nt.links.new(g.outputs[0], em.inputs["Color"])
        feed(nt, em.inputs["Strength"], alpha)
        add = nt.nodes.new("ShaderNodeAddShader")
        nt.links.new(em.outputs[0], add.inputs[1])
        reflecting_output(nt, out, out.inputs["Surface"].links[0].from_socket, add)
        done += 1
    return done


def map_look():
    """<map>_look.json, the light and the post as the game stores them (doc/maps.md), {} without it"""
    try:
        with open(os.path.join(DIR, os.path.splitext(GLB)[0] + "_look.json"), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def color_table(grading):
    """The map's colour table (color_grading.file, a .cube) as an image for table_nodes: its side N, and N x N wide, N
    high, a square a blue, red across and green up; None without one"""
    try:
        with open(os.path.join(DIR, grading["file"]), encoding="utf-8") as f:
            rows = [r.split() for r in f if r.strip() and r.lstrip()[0] in "-.0123456789"]
        t = np.asarray(rows, np.float32)
        n = round(len(t) ** (1 / 3))
        t = t.reshape(n, n, n, 3)   # blue, green, red
    except (KeyError, OSError, ValueError):
        return None
    img = bpy.data.images.new("GrayWolf colour table", n * n, n, alpha=False, float_buffer=True)
    img.colorspace_settings.name = "Non-Color"
)PY"
R"PY(    px = np.ones((n, n * n, 4), np.float32)
    px[:, :, :3] = t.transpose(1, 0, 2, 3).reshape(n, n * n, 3)
    img.pixels.foreach_set(px.ravel())
    img.update()
    img.pack()   # kept in the .blend
    return n, img


def table_nodes(t, table, rgb):
    """the three channels RGB (0 to 1) through a colour table, as a GPU reads a volume: the eight nearest entries mixed
    (Map UV's bilinear read of the two nearest blues' squares, then between the two)"""
    n, img = table
    at = [fmath(t, "MULTIPLY", fmath(t, "MULTIPLY", c, 1.0, clamp=True), n - 1.0) for c in rgb]
    low = fmath(t, "MINIMUM", fmath(t, "FLOOR", at[2]), n - 2.0)
    src = t.nodes.new("CompositorNodeImage")
    src.image = img
    v = fmath(t, "MULTIPLY_ADD", at[1], 1.0 / n, 0.5 / n)
    read = []
    for k in range(2):
        u = fmath(t, "MULTIPLY_ADD", fmath(t, "ADD", low, float(k)), 1.0 / n, fmath(t, "MULTIPLY_ADD", at[0], 1.0 / (n * n), 0.5 / (n * n)))
        uv, mapped = t.nodes.new("CompositorNodeCombineColor"), t.nodes.new("CompositorNodeMapUV")
        t.links.new(u, uv.inputs[0])
        t.links.new(v, uv.inputs[1])
        uv.inputs[2].default_value = 1.0
        mapped.inputs["Interpolation"].default_value = "Bilinear"
        t.links.new(src.outputs["Image"], mapped.inputs["Image"])
        t.links.new(uv.outputs["Image"], mapped.inputs["UV"])
        split = t.nodes.new("CompositorNodeSeparateColor")
        t.links.new(mapped.outputs["Image"], split.inputs["Image"])
        read.append([split.outputs[c] for c in range(3)])
    part = fmath(t, "SUBTRACT", at[2], low)
    return [fmath(t, "MULTIPLY_ADD", fmath(t, "SUBTRACT", b, a), part, a) for a, b in zip(*read)]


# a colour's linear values to a signal and back: (slope, offset, power, linear part's slope, where it ends)
SIGNALS = {"srgb": (1.055, 0.055, 2.4, 12.92, 0.0031308), "bt709": (1.099, 0.099, 1 / 0.45, 4.5, 0.018)}


def signal_nodes(t, c, kind, back=False):
    """a channel's linear light as the signal of KIND (SIGNALS), or BACK; another kind: unchanged"""
    if kind not in SIGNALS:
        return c
    a, b, p, slope, end = SIGNALS[kind]
    if back:
        curve = fmath(t, "POWER", fmath(t, "MAXIMUM", fmath(t, "MULTIPLY_ADD", c, 1 / a, b / a), 0.0), p)
        line, over = fmath(t, "MULTIPLY", c, 1 / slope), fmath(t, "GREATER_THAN", c, end * slope)
    else:
        curve = fmath(t, "MULTIPLY_ADD", fmath(t, "POWER", fmath(t, "MAXIMUM", c, 0.0), 1 / p), a, -b)
        line, over = fmath(t, "MULTIPLY", c, slope), fmath(t, "GREATER_THAN", c, end)
    return fmath(t, "MULTIPLY_ADD", fmath(t, "SUBTRACT", curve, line), over, line)


TO_2020 = ((0.627404, 0.329283, 0.043313), (0.069097, 0.919540, 0.011362), (0.016391, 0.088013, 0.895595))
FROM_2020 = ((1.660491, -0.587641, -0.072850), (-0.124550, 1.132900, -0.008349), (-0.018151, -0.100579, 1.118730))


def look_post(look, ev=None):
    """The game's own display of the frame, off <map>_look.json, in the compositor (Blender 5.0+) for the Standard view at
    0 EV: its metering of the frame (exposure.metering, on a scene under its probes' exposure: ONE_EXPOSURE), or EV; its
    film curve (color_grading.values.film_log, film_poly); its colour table. A table alone (no film values) reads what the
    view shows. Returns a summary, None when nothing was made"""
    if not hasattr(scene, "compositing_node_group"):
        return None
    grading = look.get("color_grading") or {}
    e, film = (look.get("exposure") or {}).get("values") or {}, grading.get("values") or {}
    has_film = ONE_EXPOSURE and "film_log" in film and "film_poly" in film
    table = color_table(grading)
    if not has_film and table is None:
        return None
    t, done = scene.compositing_node_group, []
    after = t is not None   # the game's own post drew the display values: the table goes after it
    if after:
        out = next(n for n in t.nodes if n.type == "GROUP_OUTPUT")
        image = out.inputs[0].links[0].from_socket
    else:
        t = bpy.data.node_groups.new("GrayWolf look", "CompositorNodeTree")
        t.interface.new_socket("Image", in_out="OUTPUT", socket_type="NodeSocketColor")
        out, image = t.nodes.new("NodeGroupOutput"), t.nodes.new("CompositorNodeRLayers").outputs["Image"]

    def split(img):
        s = t.nodes.new("CompositorNodeSeparateColor")
        t.links.new(img, s.inputs["Image"])
        return [s.outputs[k] for k in range(3)]

    def join(rgb):
        c = t.nodes.new("CompositorNodeCombineColor")
        for k in range(3):
            t.links.new(rgb[k], c.inputs[k])
        return c.outputs["Image"]

    def rows(m, c):
        return [fmath(t, "MULTIPLY_ADD", c[2], r[2], fmath(t, "MULTIPLY_ADD", c[1], r[1], fmath(t, "MULTIPLY", c[0], r[0]))) for r in m]

    c = split(image)
    gain = None
    if ev is not None or after:   # (after: the view's exposure, which that post undid)
        gain = 2.0 ** (ev if ev is not None else scene.view_settings.exposure)
    elif has_film and e.get("metering") == "treyarch_log_average":
        # the light the probe at the camera says, taken as the level's own (the camera is not known here): the frame is
        # already times 0.18 / A; the mean light seen moves that by metering_range EV at most, inside the map's limits
        base = 3.0 - math.log2(open_exposure())
        reach = float(e.get("metering_range", 1.0))
        lum = fmath(t, "MULTIPLY_ADD", c[2], 0.0722, fmath(t, "MULTIPLY_ADD", c[1], 0.7152, fmath(t, "MULTIPLY", c[0], 0.2126)))
        levels = t.nodes.new("CompositorNodeLevels")
        t.links.new(join([fmath(t, "LOGARITHM", fmath(t, "MAXIMUM", lum, 1e-3), 2.0)] * 3), levels.inputs["Image"])
        over = fmath(t, "ADD", levels.outputs["Mean"], e.get("evcmp", 0.0) - math.log2(0.18))
        over = fmath(t, "MINIMUM", fmath(t, "MAXIMUM", over, max(-reach, e["evmin"] - base)), min(reach, e["evmax"] - base))
        gain = fmath(t, "POWER", 2.0, fmath(t, "MULTIPLY", over, -1.0))
        done.append("metered within %+.2f and %+.2f EV" % (-min(reach, e["evmax"] - base), -max(-reach, e["evmin"] - base)))
    if gain is not None:
        c = [fmath(t, "MULTIPLY", v, gain) for v in c]
    if has_film:
        wide = film.get("film_primaries") == "rec2020"
        (add, slope, off), poly = film["film_log"], film["film_poly"]
        for k, v in enumerate(rows(TO_2020, c) if wide else c):
            x = fmath(t, "MULTIPLY_ADD", fmath(t, "LOGARITHM", fmath(t, "ADD", fmath(t, "MAXIMUM", v, 0.0), add), 2.0), slope, off, clamp=True)
            y = poly[0]
            for i, p in enumerate(poly[1:]):
                y = fmath(t, "MULTIPLY_ADD", y, x, p, clamp=i == len(poly) - 2)
            c[k] = signal_nodes(t, y, "bt709", back=True)
        if wide:
            c = rows(FROM_2020, c)
        done.append("the game's film curve")
    c = [fmath(t, "MULTIPLY", v, 1.0, clamp=True) for v in c]
    shown = "bt709" if has_film else "srgb"
    if table is not None:
        c = [signal_nodes(t, v, grading.get("input") if grading.get("input") in ("bt709", "srgb", "linear") else shown) for v in c]
        c = table_nodes(t, table, c)
        if grading.get("output") == "linear":
            c = [signal_nodes(t, v, "srgb") for v in c]
        done.append("its colour table %s" % grading.get("name", ""))
    else:
        c = [signal_nodes(t, v, shown) for v in c]
    c = [signal_nodes(t, v, "srgb", back=True) for v in c]   # the display value as the Standard view's linear
    if after:
        c = [fmath(t, "MULTIPLY", v, 1.0 / gain) for v in c]
    t.links.new(join(c), out.inputs[0])
    if not after:
        scene.compositing_node_group = t
    scene.render.use_compositing = True
    return ", ".join(done)


def render_look():
    """the world's light (WORLD_LIGHT), Cycles' light linking and sampling, EEVEE's shadows, the
    exposure (EXPOSURE_EV) and the texture filtering (ANISOTROPIC); one summary line"""
    k_e, k_c, ev, look = LOOK.get(LIGHT_SOURCE, LOOK["none"])
    if MODEL_LIGHT and BAKED_LIGHT and LIGHT_SOURCE != "none":   # the light grid lights the props: the world's stand-in goes
        k_e = 0.0
        if WORLD_LIGHT is None and (REFLECTIONS or game_sun() and not game_sun().get("live")):   # Black Ops II's formula and scale when no probe is there
            print("GrayWolf: %s reflected by %d materials (EEVEE)" % ("their probes" if REFLECTIONS else "the sky", sky_reflections()))
    if LOOK_PROBES and BAKED_LIGHT:
        began = time.time()
        done = look_reflections()
        print("GrayWolf: %d reflection probes on %d materials (EEVEE), %.1f s" % (len(LOOK_PROBES), done, time.time() - began))
    if LAMPS_LIVE and BAKED_LIGHT and LIGHT_SOURCE != "none":   # its surfaces keep their diffuse colour for the lamps: the sky is in the lightmap
        k_e = k_c = 0.0
    if LIGHT_SOURCE != "none" and WORLD_LIGHT is not None:
        k_e, k_c = (tuple(WORLD_LIGHT) * 2)[:2] if isinstance(WORLD_LIGHT, (tuple, list)) else (WORLD_LIGHT, WORLD_LIGHT)
    if LIGHT_SOURCE == "none":
        k_e = k_c = 1.0
    world = world_light(float(k_e), float(k_c))
    sun_spares_lightmaps()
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
    if SCENE_EXTRAS.get("sky_bands"):
        sky_bands(SCENE_EXTRAS["sky_bands"])
    fogged = apply_fog(SCENE_EXTRAS["fog"]) if FOG and SCENE_EXTRAS.get("fog") else 0
    vis = SCENE_EXTRAS.get("vision", {}).get("post") if VISION and SCENE_EXTRAS.get("vision") else None
    own_ev = metered_ev(vis) if vis and METERING else LIGHT_UNITS["exposure"] if GAME_UNITS and "exposure" in LIGHT_UNITS else 0.0
    if EXPOSURE_EV is not None and GAME_UNITS:
        own_ev = 0.0
    post = vision_post(vis, SCENE_EXTRAS["vision"].get("name", ""), own_ev) if vis else None
    if vis and post is None:
        print("GrayWolf: the map's vision set (its tone curve and film) needs Blender 5.0's compositor: left out")
    if post:   # the game's own post on the scene's linear light: the Standard view shows its display values
        scene.view_settings.view_transform = "Standard"
        look, ev = "None", own_ev
    elif GAME_UNITS and LIGHT_UNITS.get("exposure") is not None and not game_sun():   # display values, no post here
        scene.view_settings.view_transform = "Standard"
        look, ev = "None", own_ev
    elif GAME_UNITS and METERING:   # (an older Blender, or --vision off)
        ev = metered_ev(SCENE_EXTRAS["vision"]["post"])
    elif SCENE_EXTRAS.get("view_transform"):   # the game's own choice: lit in display space, it needs no tone curve
        scene.view_settings.view_transform = SCENE_EXTRAS["view_transform"]
        look, ev = "None", 0.0
    if ev is None and BAKED_LIGHT and LIGHT_SOURCE != "none" and "exposure" in (SCENE_EXTRAS.get("vision") or {}):
        ev = SCENE_EXTRAS["vision"]["exposure"]   # the map's own (Modern Warfare II and III: its vision file's middle EV)
        print("GrayWolf: the map's own exposure (its vision file), %+.2f EV" % ev)
)PY"
R"PY(    own = ev is None and game_sun()   # the game's own exposure of the map, else a metering
    if own and own.get("exposure") is None:
        own = None
    if ev is None:
        ev = -own["exposure"] if own else lightmap_ev()
    ev = float(EXPOSURE_EV) if EXPOSURE_EV is not None else ev
    if own:
        scene.view_settings.view_transform, look = "Standard", "None"
        print("GrayWolf: the map's own exposure, %+.2f EV" % ev)
        if map_exposure_post(ev):
            ev = 0.0
    scene.view_settings.exposure = ev
    shown = None
    if VISION:
        had = scene.compositing_node_group is not None if hasattr(scene, "compositing_node_group") else False
        shown = look_post(map_look(), None if had else float(EXPOSURE_EV) if EXPOSURE_EV is not None else None if ONE_EXPOSURE else ev)
        if shown:
            print("GrayWolf: the game's display: %s" % shown)
            if not had:
                scene.view_settings.view_transform, look = "Standard", "None"
                scene.view_settings.exposure = ev = 0.0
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


SAMPLERS = 30, 22   # the images EEVEE leaves an opaque material and a blended one: past 32 with its own, it draws purple


def drawn_images(tree):
    """the image nodes a node tree draws, those of its groups included"""
    out = []
    for n in tree.nodes:
        if not any(o.is_linked for o in n.outputs):
            continue
        if n.type == "GROUP" and n.node_tree is not None:
            out += drawn_images(n.node_tree)
        elif n.type in ("TEX_IMAGE", "TEX_ENVIRONMENT") and n.image is not None:
            out.append(n)
    return out


def fit_samplers():
    """A material asking for more images than EEVEE draws: its least seen ones, each made its mean: the
    roughnesses, the masks of a value, then the normals, the last layers' first; never a colour. Returns
    the materials changed"""
    done, means = 0, {}

    def key(n):
        return n.image.name, n.interpolation, getattr(n, "extension", "")

    def mean(img):
        if img.name not in means:
            small = img.copy()
            small.scale(8, 8)
            px = np.empty(8 * 8 * 4, np.float32)
            small.pixels.foreach_get(px)
            bpy.data.images.remove(small)
            means[img.name] = tuple(float(v) for v in px.reshape(-1, 4).mean(0))
        return means[img.name]
    for mat in bpy.data.materials:
        if not mat.use_nodes or mat.node_tree is None:
            continue
        nt = mat.node_tree
        room = SAMPLERS[getattr(mat, "surface_render_method", "DITHERED") == "BLENDED"]
        over = len({key(n) for n in drawn_images(nt)}) - room
        if over <= 0:
            continue
        d = SIDECAR.get(mat.name) or {}
        kinds = {}
        for Ly in [d] + list(drawn_layers(d)):
            for k, v in Ly.items():
                if isinstance(v, dict) and v.get("path"):
                    kinds.setdefault(v["path"], set()).add(k)
        mine = {}
        for n in nt.nodes:
            if n.type == "TEX_IMAGE" and n.image is not None and n.get("graywolf_map") and any(o.is_linked for o in n.outputs):
                mine.setdefault(key(n), []).append(n)

        def rank(k):
            what = kinds.get(mine[k][0]["graywolf_map"], set())
            if not what or not what <= {"roughness", "occlusion", "metalness", "specular", "detail_normal", "normal"}:
                return 3
            return 2 if "normal" in what else 1 if "detail_normal" in what else 0
        order = sorted((k for k in mine if rank(k) < 3 and mine[k][0].image.colorspace_settings.name == "Non-Color"),
                       key=lambda k: (rank(k), -list(mine).index(k)))
        for k in order[:over]:
            for n in mine[k]:
                m = mean(n.image)
                for name, v in (("Color", m[:3] + (1.0,)), ("Alpha", m[3])):
                    to = [l.to_socket for l in n.outputs[name].links]
                    if not to:
                        continue
                    c = nt.nodes.new("ShaderNodeRGB" if name == "Color" else "ShaderNodeValue")
                    c.location = n.location
                    c.outputs[0].default_value = v
                    for t in to:
                        nt.links.new(c.outputs[0], t)
                nt.nodes.remove(n)
        done += 1
        if len(order) < over:
            print("GrayWolf: %s asks for %d textures more than EEVEE draws: it may come out purple" % (mat.name, over - len(order)))
    if done:
        print("GrayWolf: %d materials asked for more textures than EEVEE draws: their least seen maps made even" % done)
    return done


end_drafts()   # (those of a material made since)
render_look()
fit_samplers()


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
)PY"
R"PY(        out = _target(ob, collection)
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
)PY"
R"PY(    """Turn GrayWolf's Geometry Nodes placements into real, selectable objects: all those of the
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
