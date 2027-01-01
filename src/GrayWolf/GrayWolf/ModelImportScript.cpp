#include "stdafx.h"

#include "ModelImportScript.h"

#include "ExportWriters.h"   // Claim
#include "SettingsManager.h"

#include <filesystem>
#include <fstream>
#include <sstream>

namespace Models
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
    Py << "# GrayWolf model import: run in Blender 4.0 or later (Scripting tab > Open this file > Run Script,\n"
          "# or blender --python this file, or GrayWolf's Open in Blender). Imports the model beside it\n"
          "# (Cast without any add-on, or glTF), armature kept, with every material built from its\n"
          "# .materials.json: colour, normal, roughness or gloss, metalness or specular, occlusion,\n"
          "# emission and alpha maps wired.\n"
          "MODELS = [";
    for (size_t i = 0; i < P.Models.size(); i++) Py << (i ? ", " : "") << Quoted(P.Models[i]);
    Py << "]\n"
          "MATERIALS = " << Quoted(P.Materials) << "\n"
          "# a Cast file's unit in metres (GrayWolf's unit setting: centimetres 0.01, inches 0.0254)\n"
          "SCALE = " << P.Scale << "\n";
    for (const char* C = Body; *C; C++)
        if (*C != '\r') Py << *C;
    return Py.str();
}

void WriteImportScript(const std::string& Base, bool Cast, bool Glb, bool Gltf)
{
    if ((!Cast && !Glb && !Gltf) || SettingsManager::GetSetting("export_blender_script", "true") != "true") return;
    const std::string Name = std::filesystem::path(Base).filename().string();
    ImportScriptParams P;
    if (Cast) P.Models.push_back(Name + ".cast");
    if (Glb) P.Models.push_back(Name + ".glb");
    if (Gltf) P.Models.push_back(Name + ".gltf");
    P.Materials = Name + ".materials.json";
    P.Scale = SettingsManager::GetSetting("unit", "Centimeter") == "Inch" ? 0.0254f : 0.01f;
    const std::string Text = ImportScript(P);
    const std::string Path = Base + "_import.py";
    // claimed before it exists; read first only when it may be there: already this text, not rewritten
    if (ExportWriters::Claim(Path))
    {
        std::ifstream In(Path, std::ios::binary | std::ios::ate);
        if (In && (uint64_t)In.tellg() == Text.size())
        {
            In.seekg(0);
            std::string Old(Text.size(), '\0');
            if (In.read(Old.data(), (std::streamsize)Old.size()) && Old == Text) return;
        }
    }
    std::ofstream Out(Path, std::ios::binary | std::ios::trunc);
    Out << Text;
}

namespace
{
// ---- the script body (tools/mapimport/model_import.py, embedded by embed.py: edit it there)
const char* const Body =
R"PY(import bpy, os, json, struct, time, re
import numpy as np
from mathutils import Matrix, Quaternion, Vector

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
        return self[-1]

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
)PY"
R"PY(    bpy.data.batch_remove([kept for kept, d in DRAFTS["built"].values()] + ([DRAFTS["scratch"]] if DRAFTS["scratch"] else []))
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
)PY"
R"PY(        r = nt.nodes.new("ShaderNodeVectorRotate")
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
    base and detail their maps, sampled at uv (placed) and duv; span the range r's map was given."""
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
)PY"
R"PY(            by = mix(nt, "RGBA", amount, (1.0, 1.0, 1.0, 1.0), by, y)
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
        if color is None or ("mask" not in Ly and "weight" not in Ly and not Ly.get("vertex_alpha")):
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
)PY"
R"PY(            nt["graywolf_" + wn.layer_name] = True   # its mesh needs that layer, all white or not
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
                alp = mix(nt, "FLOAT", f, alp, t.outputs["Alpha"], node.location.y - 50)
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
)PY"
R"PY(    z.location = (-300, y)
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
                cubes = [fmath(nt, "POWER", fmath(nt, "SUBTRACT", 1.0, x, y=y - 400, clamp=True), 3.0, y=y - 400) for x in (gloss, g)]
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
)PY"
R"PY(        if isinstance(cover, (int, float)):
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
    if after and color is not None and not isinstance(color, tuple):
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
)PY"
R"PY(            g.location = (-600, -900)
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
            nt.links.new(v, r.inputs["Value"])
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
)PY"
R"PY(    thin, add = nt.nodes.new("ShaderNodeBsdfTranslucent"), nt.nodes.new("ShaderNodeAddShader")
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
)PY"
R"PY(        a = albedo.outputs["Alpha"]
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
    turn.location = (-1300, y - 300)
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
)PY"
R"PY(    dot.operation = "DOT_PRODUCT"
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
    for k, (a, b) in enumerate(((fx * c, fx * s), (-fy * s, fy * c))):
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
)PY"
R"PY(        L.new(vmath(nt, "MULTIPLY_ADD", f.outputs["Color"], (2.0, 2.0, 0.0), (-1.0, -1.0, 0.0), -900), size.inputs[0])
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
)PY"
R"PY(        color = mix(nt, "RGBA", near, rgba(w.get("far", [0, 0, 0])), color, 300)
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


DIR = script_dir(MODELS)
T0 = time.time()
MODEL = next(n for n in MODELS if os.path.isfile(os.path.join(DIR, n)))
NAME = os.path.splitext(MODEL)[0]

# ---- materials: the sidecar's, by name (the model file's own material is kept for a name it lacks)
SIDECAR = {}
try:
    with open(os.path.join(DIR, MATERIALS), encoding="utf-8") as f:
        SIDECAR = {m["name"]: m for m in json.load(f).get("materials", [])}
except Exception as e:
    print("GrayWolf: %s: %s (the model keeps its file's materials)" % (MATERIALS, e))
BUILT = {}


def model_material(name):
    """The material built from the sidecar for NAME (a ".001" Blender added left out), else None."""
    base = re.sub(r"\.\d{3}$", "", name)
    if base not in BUILT:
        d = SIDECAR.get(base)
        BUILT[base] = None if d is None else invisible_material(base, d) if normal_only(d) else sidecar_material(base, d, None)
    return BUILT[base]


# ---- Cast (github.com/dtzxporter/cast), read here: no add-on needed
CAST_TYPES = {0x62: (np.uint8, 1), 0x68: (np.uint16, 1), 0x69: (np.uint32, 1), 0x6C: (np.uint64, 1),
              0x66: (np.float32, 1), 0x64: (np.float64, 1), 0x7632: (np.float32, 2), 0x7633: (np.float32, 3),
              0x7634: (np.float32, 4)}
ID = {"model": 0x6C646F6D, "mesh": 0x6873656D, "blend": 0x68736C62, "skeleton": 0x6C656B73, "bone": 0x656E6F62,
      "material": 0x6C74616D}


class CastNode:
    def __init__(self, ident, hash_):
        self.id, self.hash, self.props, self.children = ident, hash_, {}, []

    def of(self, kind):
        return [c for c in self.children if c.id == ID[kind]]

    def one(self, name, default=None):
        v = self.props.get(name)
        return default if v is None else v if isinstance(v, str) else v[0]


def read_node(data, off):
    ident, size, hash_, nprops, nchildren = struct.unpack_from("<IIQII", data, off)
    node = CastNode(ident, hash_)
    p = off + 24
    for _ in range(nprops):
        pid, nlen, count = struct.unpack_from("<HHI", data, p)
        p += 8
        name = data[p:p + nlen].decode("utf-8", "replace")
        p += nlen
        if pid == 0x73:   # strings, each ended by a zero
            vals = []
            for _ in range(count):
                e = data.index(b"\0", p)
                vals.append(data[p:e].decode("utf-8", "replace"))
                p = e + 1
            node.props[name] = vals[0] if count == 1 else vals
            continue
        dt, w = CAST_TYPES[pid]
        arr = np.frombuffer(data, dt, count * w, p)
        p += arr.nbytes
        node.props[name] = arr.reshape(-1, w) if w > 1 else arr
    for _ in range(nchildren):
        child, p = read_node(data, p)
        node.children.append(child)
    return node, off + size


def read_cast(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, _, roots, _ = struct.unpack_from("<4I", data, 0)
    if magic != 0x74736163:
        raise ValueError("%s is not a Cast file" % path)
    off, nodes = 16, []
    for _ in range(roots):
        n, off = read_node(data, off)
        nodes.append(n)
    return nodes


def build_armature(skel, col):
    bones = skel.of("bone") if skel else []
    if not bones:
        return None, []
    arm = bpy.data.armatures.new(NAME)
    ob = bpy.data.objects.new(NAME, arm)
    col.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode="EDIT")
    names, made = [], []
    for b in bones:
        eb = arm.edit_bones.new(b.one("n", "bone"))
        eb.tail = (0.0, 0.03, 0.0)   # the bone along its joint's y axis
        q = b.props.get("wr")
        t = b.props.get("wp")
        m = Matrix.Translation(Vector(t[0]) * SCALE) if t is not None else Matrix.Identity(4)
        if q is not None:
            x, y, z, w = (float(v) for v in q[0])
            m = m @ Quaternion((w, x, y, z)).to_matrix().to_4x4()
        eb.matrix = m
        made.append(eb)
        names.append(eb.name)
    for b, eb in zip(bones, made):
        parent = int(b.one("p", 0xFFFFFFFF))   # an unsigned 32-bit, -1 for a root
        if 0 <= parent < len(made):
            eb.parent = made[parent]
    bpy.ops.object.mode_set(mode="OBJECT")
    return ob, names


def cast_mesh(node, name, mat):
    P = np.asarray(node.props["vp"], np.float32) * SCALE
    N = node.props.get("vn")
    tris = np.asarray(node.props["f"], np.int64).reshape(-1, 3)
    # the winding Cast stores is CoD's: faces turned so their normal follows the vertices'
    if N is not None and len(tris):
        fn = np.cross(P[tris[:, 1]] - P[tris[:, 0]], P[tris[:, 2]] - P[tris[:, 0]])
        if (np.einsum("ij,ij->i", fn, N[tris].sum(axis=1)) < 0).sum() * 2 > len(tris):
            tris = tris[:, ::-1]
    keep = (tris[:, 0] != tris[:, 1]) & (tris[:, 1] != tris[:, 2]) & (tris[:, 0] != tris[:, 2])
    idx = np.ascontiguousarray(tris[keep]).ravel().astype(np.int32)
    me = bpy.data.meshes.new(name)
    me.vertices.add(len(P))
    me.vertices.foreach_set("co", P.ravel())
    me.loops.add(len(idx))
    me.loops.foreach_set("vertex_index", idx)
    me.polygons.add(len(idx) // 3)
    me.polygons.foreach_set("loop_start", np.arange(0, len(idx), 3, dtype=np.int32))
    first_uvs = None
    for layer in range(int(node.one("ul", 1))):
        u = node.props.get("u%d" % layer)
        if u is None:
            continue
        uvs = np.array(u, np.float32)[idx]
        uvs[:, 1] = 1.0 - uvs[:, 1]
        me.uv_layers.new(name="UVMap" if layer == 0 else "UVMap%d" % layer).uv.foreach_set("vector", uvs.ravel())
        first_uvs = uvs if layer == 0 else first_uvs
    c = node.props.get("c0")
    needed = mat is not None and bool(mat.get("graywolf_vertex_color"))
    d = (SIDECAR.get(re.sub(r"\.\d{3}$", "", mat.name)) or {}) if mat is not None else {}
    for k in {Ly.get("uv_set", 0) for Ly in (d.get("stack") or {}).get("layers") or []}:   # a set the file leaves out: the first
        if k and first_uvs is not None and "UVMap%d" % k not in me.uv_layers:
            me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", first_uvs.ravel())
    # a material whose upper layers (char, frost, rust: what the game lays over at run time) are weighed by vertex colours
    # the file does not hold, which a model file then writes all white ("exportvtxcolor" off, or a mesh without them): its
    # first layer alone, not the last one over all of it (Black Ops 6's Mangler came out charred). Where the game gives
    # the technique set, its folder says whether it reads them at all ("tmco/...")
    white = c is None or bool((np.asarray(c, np.uint32) == 0xffffffff).all())
    upper = ((d.get("stack") or {}).get("layers") or [])[1:]
    first = white and any("weight" in Ly for Ly in upper) and (
        "techset" not in d or "c" in str(d["techset"]).split("/")[0])
    faded = first and any(Ly.get("weight") == "vertex_alpha" for Ly in upper)   # (weighed by their alpha, else it stays full)
    if first or (c is None and needed):
        c = np.full(len(me.vertices), 0x00ffffff if faded else 0xffffffff, np.uint32) if needed else None
    if c is not None:
        c = np.asarray(c, np.uint32).view(np.uint8).reshape(-1, 4)
        if (c != 255).any() or needed:
            me.color_attributes.new("Col", "BYTE_COLOR", "POINT").data.foreach_set("color_srgb", (c.astype(np.float32) / 255.0).ravel())
    stack = (d.get("stack") or {}).get("layers") or []
    for k in {Ly.get("uv_set", 0) for Ly in stack} - {0}:   # a layer's own UV set the file does not hold: its first
        if "UVMap" in me.uv_layers and "UVMap%d" % k not in me.uv_layers:
            at = np.empty(len(me.loops) * 2, np.float32)
            me.uv_layers["UVMap"].uv.foreach_get("vector", at)
            me.uv_layers.new(name="UVMap%d" % k).uv.foreach_set("vector", at)
    for layer in ("LayerWeights", "LayerWeights1"):   # a model file holds no layer weights: full, where Blender would read 0
        if mat is not None and mat.node_tree is not None and mat.node_tree.get("graywolf_" + layer):
            w = np.full(len(me.vertices) * 4, 1.0, np.float32)
            for Ly in upper if first else []:   # (the first layer's own weight stays full: a cut out material's shape)
                wt = str(Ly.get("weight", ""))
                if wt[:1] in tuple("rgba") and wt != "vertex_alpha" and wt.endswith("1") == layer.endswith("1"):
                    w["rgba".index(wt[0])::4] = 0.0
            if c is None and layer == "LayerWeights":   # a layer laid whole over the others with nothing to show it by: those colours'
                for Ly in stack[1:]:
                    if "color" not in Ly and not any(q in Ly for q in ("opacity", "reveal", "mask")) and Ly.get("weight", "") in ("r", "g", "b", "a"):
                        w["rgba".index(Ly["weight"])::4] = 0.0
            if layer == "LayerWeights" and "stack" in d and c is not None and not first:
                w = c.astype(np.float32).ravel() / 255.0   # (its vertices' colours are those weights: Vanguard)
            me.color_attributes.new(layer, "FLOAT_COLOR", "POINT").data.foreach_set("color", w)
    if mat is not None:
        me.materials.append(mat)
    me.validate(clean_customdata=False)
    me.update()
    if N is not None:
        if hasattr(me, "use_auto_smooth"):   # before 4.1, custom normals show only with it
            me.use_auto_smooth = True
        me.normals_split_custom_set_from_vertices(np.asarray(N, np.float32))
    try:
)PY"
R"PY(        me.polygons.foreach_set("use_smooth", np.ones(len(me.polygons), bool))
    except (AttributeError, TypeError):
        pass
    return me


def skin(ob, node, arm, names):
    mi = int(node.one("mi", 0))
    if arm is None or mi == 0 or "wb" not in node.props:
        return
    n = len(node.props["vp"])
    b = np.asarray(node.props["wb"], np.int64)[:n * mi]
    w = np.asarray(node.props["wv"], np.float32)[:n * mi]
    v = np.repeat(np.arange(n), mi)
    keep = (w > 0) & (b < len(names))
    v, b, w = v[keep], b[keep], w[keep]
    order = np.lexsort((w, b))
    v, b, w = v[order], b[order], w[order]
    # one call per (bone, weight): rigid parts are whole groups at 1.0
    cut = np.flatnonzero((np.diff(b) != 0) | (np.diff(w) != 0)) + 1
    groups = {}
    for s, e in zip(np.concatenate(([0], cut)), np.concatenate((cut, [len(b)]))):
        if s == e:
            continue
        bone = int(b[s])
        if bone not in groups:
            groups[bone] = ob.vertex_groups.new(name=names[bone])
        groups[bone].add(v[s:e].tolist(), float(w[s]), "REPLACE")
    ob.parent = arm
    ob.modifiers.new("Armature", "ARMATURE").object = arm


def import_cast(path, col):
    counts = {"meshes": 0, "bones": 0, "shapes": 0}
    for root in read_cast(path):
        for model in root.of("model"):
            mats = {}
            for m in model.of("material"):
                name = m.one("n", "material")
                mats[m.hash] = model_material(name) or bpy.data.materials.new(name)
            skel = model.of("skeleton")
            arm, names = build_armature(skel[0] if skel else None, col)
            counts["bones"] += len(names)
            by_hash = {}
            for node in model.of("mesh"):
                mat = mats.get(int(node.one("m", 0)))
                me = cast_mesh(node, mat.name if mat else NAME, mat)
                ob = bpy.data.objects.new(me.name, me)
                col.objects.link(ob)
                skin(ob, node, arm, names)
                by_hash[node.hash] = (ob, node)
                counts["meshes"] += 1
            for bs in model.of("blend"):   # shape keys: the target's positions of the listed vertices
                base = by_hash.get(int(bs.one("b", 0)))
                if base is None or "vi" not in bs.props:
                    continue
                ob, node = base
                if ob.data.shape_keys is None:
                    ob.shape_key_add(name="Basis")
                co = np.asarray(node.props["vp"], np.float32) * SCALE
                co[np.asarray(bs.props["vi"], np.int64)] = np.asarray(bs.props["vp"], np.float32) * SCALE
                key = ob.shape_key_add(name=bs.one("n", "shape"), from_mix=False)
                key.data.foreach_set("co", co.ravel())
                key.value = 0.0   # Blender 5.2 adds a key at 1: every expression at once
                counts["shapes"] += 1
    return counts


def import_gltf(path, col):
    """Blender's own glTF importer, then each material replaced by the sidecar's."""
    before_obj, before_mat, before_img = set(bpy.data.objects), set(bpy.data.materials), set(bpy.data.images)
    bpy.ops.import_scene.gltf(filepath=path)
    new = [o for o in bpy.data.objects if o not in before_obj]
    # the importer's bone display shape (an icosphere) is no part of the model: left out of the scene
    shapes = {pb.custom_shape for o in new if o.type == "ARMATURE" for pb in o.pose.bones if pb.custom_shape}
    for o in new:
        for c in list(o.users_collection):
            c.objects.unlink(o)
        if o in shapes:
            continue
        col.objects.link(o)
        for slot in o.material_slots:
            if slot.material is not None:
                m = model_material(slot.material.name)
                if m is not None:
                    slot.material = m
    # the importer's materials and images replaced: removed (its DDS images it could not read too)
    for m in [m for m in bpy.data.materials if m not in before_mat and m.users == 0]:
        bpy.data.materials.remove(m)
    for i in [i for i in bpy.data.images if i not in before_img and i.users == 0]:
        bpy.data.images.remove(i)
    new = [o for o in new if o not in shapes]
    return {"meshes": sum(o.type == "MESH" for o in new),
            "bones": sum(len(o.data.bones) for o in new if o.type == "ARMATURE"), "shapes": 0}


def cull_doubled(objects):
    """A sheet whose two sides are two materials (a photo and its back) is two meshes in the same place,
    facing opposite ways: the game draws each from its front only, where Blender's two-sided materials
    show either. Backface culling for a material when 9 in 10 of its triangles lie on another's, reversed."""
    tris, normals, owner, mats = [], [], [], []
    for o in objects:
        me = o.data
        if not me.polygons or len(me.materials) == 0 or me.materials[0] is None:
            continue
        me.calc_loop_triangles()
        v = np.empty(len(me.loop_triangles) * 3, np.int32)
        me.loop_triangles.foreach_get("vertices", v)
        co = np.empty(len(me.vertices) * 3, np.float32)
        me.vertices.foreach_get("co", co)
        t = co.reshape(-1, 3)[v].reshape(-1, 3, 3)
        if me.materials[0] not in mats:
            mats.append(me.materials[0])
        tris.append(t)
        normals.append(np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0]))
        owner.append(np.full(len(t), mats.index(me.materials[0])))
    if len(mats) < 2:
        return
    tris, normals, owner = np.concatenate(tris), np.concatenate(normals), np.concatenate(owner)
    key = np.round(tris * 1e5).astype(np.int64)   # a hundredth of a millimetre
    key = np.take_along_axis(key, np.lexsort((key[:, :, 2], key[:, :, 1], key[:, :, 0]), axis=1)[:, :, None], axis=1)
    order = np.lexsort(key.reshape(-1, 9).T)
    key, normals, owner = key.reshape(-1, 9)[order], normals[order], owner[order]
    same = (key[1:] == key[:-1]).all(axis=1) & (owner[1:] != owner[:-1]) & (np.einsum("ij,ij->i", normals[1:], normals[:-1]) < 0)
    doubled = np.concatenate((same, [False])) | np.concatenate(([False], same))
    for i, m in enumerate(mats):
        if doubled[owner == i].mean() >= 0.9:
            m.use_backface_culling = True


if bpy.context.object is not None and bpy.context.object.mode != "OBJECT":
    bpy.ops.object.mode_set(mode="OBJECT")
COL = bpy.data.collections.new(NAME)
bpy.context.scene.collection.children.link(COL)
COUNTS = (import_cast if MODEL.lower().endswith(".cast") else import_gltf)(os.path.join(DIR, MODEL), COL)
cull_doubled([o for o in COL.objects if o.type == "MESH"])

made = [m for m in BUILT.values() if m is not None]
wired = sum(any(n.type == "TEX_IMAGE" and n.image for n in m.node_tree.nodes) for m in made)
print("GrayWolf: imported %s in %.1fs: %d meshes, %d bones, %d shape keys, %d materials from %s (%d with textures)" % (
    MODEL, time.time() - T0, COUNTS["meshes"], COUNTS["bones"], COUNTS["shapes"], len(made), MATERIALS, wired))
if UNREAD:
    print("GrayWolf: %d images Blender could not read (export the images as PNG, Settings > Image format, "
          "for the textures these materials leave out):" % len(UNREAD))
    for p, why in sorted(UNREAD.items()):
        print("    %s: %s" % (p, why))
)PY";
}
}
