#pragma once

// A level, the same for every game: what a game's map reader fills (Exports(Kind::Map, ...)) and
// the one writer (MapGlbWriter.h) turns into a .glb. Taken from C2M's CoDMap, which held 26
// games: world meshes, models placed by static, dynamic and splined instances, lights, materials
// by name and the images they use, the sky, the ambient colour and the entity string. Positions
// stay in the game's space (Z up, inches); triangles keep the game's winding.

#include "MapLook.h"
#include "MapSky.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace Maps
{
    struct Vertex
    {
        float Pos[3] = { 0, 0, 0 };
        float Normal[3] = { 0, 0, 1 };
        float Uv[2] = { 0, 0 };
        uint8_t Color[4] = { 255, 255, 255, 255 };

        // A D3DCOLOR: blue, green, red, alpha in memory. The type the Direct3D 9 Infinity Ward
        // engines and World at War declare for the world vertex's colour: their stream table's row
        // {0, 0, FLOAT4} {0, 16, D3DCOLOR} {0, 20, FLOAT4} {0, 36, UBYTE4} {0, 40, UBYTE4}.
        void SetD3dColor(uint32_t Bgra)
        {
            Color[0] = (uint8_t)(Bgra >> 16), Color[1] = (uint8_t)(Bgra >> 8), Color[2] = (uint8_t)Bgra, Color[3] = (uint8_t)(Bgra >> 24);
        }
    };

    // Triangles of one material.
    struct Surface
    {
        std::string Material;
        std::vector<Vertex> Vertices;
        std::vector<uint32_t> Indices;   // three per triangle, into Vertices
        // the UV sets after each vertex's Uv (a blended surface's other layers: WWII), UvSets - 1
        // pairs per vertex in a row; empty when the surface has one set
        uint32_t UvSets = 1;
        std::vector<float> MoreUvs;
        // a blended surface of more than four layers: layers 4 to 7's weights (Vertex::Color holds
        // 0 to 3's), four bytes per vertex; empty when it has four or fewer
        std::vector<uint8_t> MoreWeights;
        // the level's baked light at each vertex (map_lighting: BakeLight), three linear floats a
        // vertex; empty when none
        std::vector<float> Light;
        // the probes' exposure at each vertex (map_lighting: BakeLight, BakedLight::Exposure), one
        // float a vertex; empty when none
        std::vector<float> Exposure;
        // the baked lightmap each vertex's triangles sample (a MapScene::Lightmaps entry's Index, -1:
        // none) and its UV in it (two floats per vertex, in one page); both empty when the game has none
        // NoPrimary added to an index: the game draws no primary light over those triangles (the
        // lightmap's Primary page, whose texels neighbouring surfaces share, is not theirs)
        static constexpr int16_t NoPrimary = 0x100;
        std::vector<int16_t> Lightmaps;
        std::vector<float> LightmapUvs;
        std::vector<float> Probes;   // the reflection probe each vertex's surface names (MapScene::Reflections), or empty
        // the game's surface each triangle is of (a MapScene::WorldSurfaces entry), or empty: not told
        std::vector<uint32_t> Sources;
        size_t Triangles() const { return Indices.size() / 3; }
    };

    // World geometry (in world space) or a model (in its own space, LOD 0).
    struct Mesh
    {
        std::string Name;
        std::vector<Surface> Surfaces;
        int Group = -1;   // world geometry: the MapScene::Groups node it sits under, -1 at the scene's root
    };

    // What a surface of the compiled world was in the map's source, when its game's compiler tells
    struct WorldSurface
    {
        enum class Kind : uint8_t { Patch, BrushFace, Decal };
        Kind Was = Kind::Patch;
        bool Collides = false;
        std::string DecalLayer;   // the decal layer it is sorted in, by the source's name ("" none)
        uint8_t LayersUnder = 0;  // the decal layers that one lies over
    };

    struct SplineBend;

    // A model placed in the world: Axis rows are its local X, Y and Z in world space.
    struct Instance
    {
        std::string Name;    // the node's name ("prop_12")
        std::string Model;   // a key of MapScene::Models
        float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        float Origin[3] = { 0, 0, 0 };
        float Scale = 1.0f;
        std::string Destroyed;   // a destructible's other model, when it has one
        int Group = -1;          // the MapScene::Groups node it sits under, -1 at the scene's root
        // the level's baked light around it (map_lighting: BakeLight) as an ambient cube: the light
        // reaching a surface facing +X, -X, +Y, -Y, +Z, -Z (world axes), three linear floats each;
        // empty when none
        std::vector<float> LightCube;
        // what else a placement carries to its shader (empty: nothing), three floats: how much of the sun
        // reaches it (BakedLight::SunAt), its reflection probe (MapScene::Reflections)
        std::vector<float> Extra;
        int Probe = -1;   // that probe, -1: none named
        // what the game says of that light, when it does (Black Ops II): where it takes it (world
        // space, three floats; empty: the model's bounds' centre), or its own light at each vertex of
        // the model's first level, in order (three linear floats each), which stands for the level's
        std::vector<float> LightAt, VertexLight;
        int64_t LightIndex = -1;   // the number the level's baked light knows it by (BakedLight::InstanceCube)
        // the probes' exposure there (BakedLight::Exposure) and where it was taken (world space):
        // four floats, empty when none
        std::vector<float> LightExposure;
        // a model the game bends along a curve (MapSplines.h): in SplinedInstances until its model is read, then empty
        std::shared_ptr<const SplineBend> Bend;
    };

    // A node grouping instances (a scriptable, one of its states): placed in world space like an
    // instance (its children keep their world placement: a writer with a hierarchy draws them
    // relative to it), under Parent (another group, -1 at the root). Hidden: drawn hidden by
    // default (a scriptable's other states: the glTF's extras.hidden, which the import script
    // applies; a writer without a hierarchy leaves its instances out).
    struct Group
    {
        std::string Name;
        int Parent = -1;
        float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        float Origin[3] = { 0, 0, 0 };
        bool Hidden = false;
        bool Kept = false;   // hidden, yet those writers place its instances (a level's wrecks, for who rebuilds it)
        std::string Kind;   // extras.kind ("scriptable", "state", "hidden")
    };

    // A placement given in a parent's space (LocalAxis rows, LocalOrigin) put in the parent's own
    // space: Axis and Origin (the parent's placement: PAxis rows, POrigin)
    inline void Compose(const float PAxis[9], const float POrigin[3], const float LocalAxis[9], const float LocalOrigin[3],
                        float Axis[9], float Origin[3])
    {
        float A[9], O[3];
        for (int I = 0; I < 3; I++)
        {
            O[I] = POrigin[I];
            for (int K = 0; K < 3; K++) O[I] += LocalOrigin[K] * PAxis[K * 3 + I];
            for (int R = 0; R < 3; R++)
            {
                A[R * 3 + I] = 0;
                for (int K = 0; K < 3; K++) A[R * 3 + I] += LocalAxis[R * 3 + K] * PAxis[K * 3 + I];
            }
        }
        for (int I = 0; I < 9; I++) Axis[I] = A[I];
        for (int I = 0; I < 3; I++) Origin[I] = O[I];
    }

    // Compose's inverse for a rigid parent (PAxis orthonormal): the placement Axis, Origin given in
    // the parent's space
    inline void Relative(const float PAxis[9], const float POrigin[3], const float Axis[9], const float Origin[3],
                         float LocalAxis[9], float LocalOrigin[3])
    {
        float A[9], O[3];
        for (int K = 0; K < 3; K++)
        {
            O[K] = 0;
            for (int I = 0; I < 3; I++) O[K] += (Origin[I] - POrigin[I]) * PAxis[K * 3 + I];
            for (int R = 0; R < 3; R++)
            {
                A[R * 3 + K] = 0;
                for (int I = 0; I < 3; I++) A[R * 3 + K] += Axis[R * 3 + I] * PAxis[K * 3 + I];
            }
        }
        for (int I = 0; I < 9; I++) LocalAxis[I] = A[I];
        for (int I = 0; I < 3; I++) LocalOrigin[I] = O[I];
    }

    // A lamp's colour given for the light at one inch, in candela (1 / 39.3701^2): what the 64-bit titles keep. Their
    // shaders light a surface by colour / inches^2 (Advanced Warfare, Modern Warfare Remastered and 2 Remastered:
    // 1 / (d^2 + 1)), and Advanced Warfare's colours are whole candela under it
    constexpr float CandelaAtOneInch = 1.0f / 1550.0031f;

    struct Light
    {
        enum class Type { Sun, Spot, Point };
        Type Kind = Type::Point;
        float Origin[3] = { 0, 0, 0 };
        // toward the light, as the games' ComPrimaryLight keeps it: a spot shines along -Dir, the sun
        // stands along Dir (seen on Black Ops, Black Ops II, Cold War, Ghosts, Advanced Warfare, Infinite
        // Warfare, Modern Warfare 2019 and III, Black Ops 6: what a spot's fixture hangs from lies along it)
        float Dir[3] = { 0, 0, 1 };
        float Color[3] = { 1, 1, 1 };   // as the game gives it (HDR: its brightness is its intensity)
        float Intensity = 0.0f;         // where the game keeps it apart from the colour (Modern Warfare II, III); 0 not read
        bool IntensityInColor = false;  // Color holds it already (BakedPages::LiveLights)
        float GivenAt = 1.0f;           // the distance (inches) its brightness is given at (MapScene::LampUnit)
        float Radius = 0.0f;
        float CosHalfFovOuter = 0.0f;
        // a spot's full-intensity cone: the cosine of its half angle (the game fades the light from it
        // to the outer cone); NoInner when the game keeps none (Black Ops 4 and Cold War have a feather, Black Ops III an inner edge)
        static constexpr float NoInner = 2.0f;
        float CosHalfFovInner = NoInner;
        bool HasInner() const { return CosHalfFovInner <= 1.0f; }
        // the inner cone comes from the spot's superellipse (Black Ops III): how the light looks, not its fov_inner key
        bool InnerFromShape = false;
        // whether the light casts shadows (the game's canUseShadowMap): -1 unknown
        int Shadows = -1;
        std::string Def;   // its light definition's name ("" none read)
        // an effect's light (map_effects): 0 the level's own, 1 a placed effect's, 2 a scripted effect's
        // (one the level's script plays later). The game draws it live over the baked light.
        int Effect = 0;
        // Black Ops II's and III's distance fade (HasFalloff): III's dAttenuation is GivenAt^2 (Radiant's
        // falloffdistance, where the inverse square starts; 2 x radius without one), II's as it keeps it ((2 x radius)^2 on
        // mp_nuketown_2020's 16 lights and 21 of haiti and karma's 22 scripted ones, the entity's
        // falloffdistance^2 on the other) and falloff (inches: its Radiant's cut_on, radius, near_edge,
        // far_edge: where the light starts, its radius, where its fade in ends, where its fade out
        // starts, as Black Ops' renderer reads the same four)
        bool HasFalloff = false;
        float Attenuation = 0.0f;
        float Falloff[4] = { 0, 0, 0, 0 };

        // a spot's cones as half angles (radians): the outer one, and the inner one within it (at most
        // the outer one; 0, glTF's default, a fade over the whole cone, when the game keeps none)
        float OuterHalfAngle() const { return std::acos(std::fmin(1.0f, std::fmax(-1.0f, CosHalfFovOuter))); }
        float InnerHalfAngle() const
        {
            if (!HasInner()) return 0.0f;
            return std::fmin(OuterHalfAngle(), std::acos(std::fmin(1.0f, std::fmax(-1.0f, CosHalfFovInner))));
        }
    };

    // A texture a material uses: the game's semantic hash (0 when it has none) and the image.
    struct Texture
    {
        uint32_t Semantic = 0;
        std::string Image;   // a key of MapScene::Images
    };

    // What the colour of a vertex drawn with a material holds: a colour (rgb multiplied into the
    // material's, alpha an opacity: a decal faded out, a tint), or the weights of the layers of a
    // layered world material the map compiler merged ("*<ids>...", LayeredWorldMaterial): G the
    // second layer's, B the third's, A the fourth's, R not a colour either. Weights are no colour:
    // a writer of colours (Radiant, XMODEL_EXPORT, glTF's COLOR_0) writes white for them (Tint).
    enum class VertexColors { Tint, LayerWeights };

    // A terrain's material layers by texel (Games/IW/IwTerrain): an index map of Size x Size texels
    // over the surface's UV (0..1, texel (r, c) at uv (c, r) / (Size - 1)) naming the layer drawn
    // there, each layer a material of the scene's ("" when unread) tiled at its UV scale (its UV the
    // surface's times Scale). What a writer without the blend (a Radiant .map) draws in place of
    // the baked colour map, which spans the whole terrain at a few texels per metre.
    struct TexelLayers
    {
        uint32_t Size = 0;
        std::vector<uint8_t> Index;   // Size * Size, row-major
        struct Layer
        {
            std::string Material;
            float Scale[2] = { 1, 1 };
        };
        std::vector<Layer> Layers;
        // the layer at uv (u, v), -1 when none with a material
        int At(float U, float V) const
        {
            if (Size < 2 || Index.size() < (size_t)Size * Size) return -1;
            const auto Texel = [this](float X) {
                const float T = std::round(X * (float)(Size - 1));
                return (uint32_t)(T < 0 ? 0.0f : T > (float)(Size - 1) ? (float)(Size - 1) : T);
            };
            const uint8_t K = Index[(size_t)Texel(V) * Size + Texel(U)];
            return K < Layers.size() && !Layers[K].Material.empty() ? (int)K : -1;
        }
    };

    // One of the materials a ground is laid with (Material::Ground), over those before it by the vertices' layer
    // weight of its place in the list: its maps on the mesh's UV set 1, scaled and turned (radians), its
    // colour times Tint, by its own alpha or, Whole, everywhere
    struct GroundLayer
    {
        std::string Material;
        float Scale = 1, Turn = 0, Tint[3] = { 1, 1, 1 };
        bool Whole = false;
    };

    struct Material
    {
        std::string Name;
        std::string AssetName;   // XMaterial_t's
        std::string Techset;
        VertexColors Colors = VertexColors::Tint;
        std::string ColorMap;   // the image drawn as the base colour ("" when none)
        std::vector<Texture> Textures;
        std::vector<std::vector<uint8_t>> Constants;   // the game's constant blocks (the adapter's tint, layers)
        int SortKey = -1;                               // the game's sort key, -1 when unknown
        bool MultipliesTarget = false;                  // XMaterial_t::MultipliesTarget
        bool AlphaTested = false;                       // XMaterial_t::AlphaTested
        bool AddsTarget = false;                        // XMaterial_t::AddsTarget
        bool BlendsTarget = false;                      // XMaterial_t::BlendsTarget
        bool LiesOnOthers = false;                      // XMaterial_t::LiesOnOthers
        bool Projected = false;                         // a projected decal's (Decals): faded by its vertices' alpha
        std::shared_ptr<const TexelLayers> Texels;      // a terrain's layers by texel, null when none
        std::vector<GroundLayer> Ground;                // what it is laid with, at most eight; empty: its own maps
    };

    // An image's pixels: PNG bytes embedded in the .glb, or files (absolute paths, which may be
    // written later in the run: a dependency). File is the image kind's (what the materials sidecar
    // names); Gltf a PNG of it for glTF tools (the map_png setting). The .glb names Gltf, else File
    // (a DDS through MSFT_texture_dds).
    struct Image
    {
        std::vector<uint8_t> Png;
        std::string File, Gltf;
        bool Empty() const { return Png.empty() && File.empty() && Gltf.empty(); }
    };

    // A picture laid on the sky image by the view alone, as Black Ops 4's sky shader lays its clouds and its far hills
    // (drawn in order): toward (azimuth, z), e = z + Offset; it is drawn where 0 <= e Scale <= 1, at u = Shift[0] -
    // azimuth Repeat / pi, v = Shift[1] + (1 - e Scale) Tile (down); its colour (times Tint) covers the sky by
    // a = Opacity alpha ^ Power. Laid: the sky under it is dimmed by its alpha first and the colour added.
    // SunLit: its colour is lerp(Color, Lit, sat(D . Sun)^Lobe) Tint, drawn by sat(D . Glow)^GlowLobe towards the grey
    // (luma (.3, .6, .1) of it times GlowGain)^GlowCurve. Unit: what the colour is times at the end, as the sky image is
    struct SkyBand
    {
        std::string Color, Alpha;   // keys of Images; Alpha's first channel
        bool Srgb = false, Laid = false, Once = false;   // Once: not repeated around
        float Offset = 0, Scale = 1, Repeat = 0.5f, Tile = 1, Shift[2] = { 0, 0 }, Tint[3] = { 1, 1, 1 }, Power = 1, Opacity = 1, Unit = 1;
        bool SunLit = false;
        std::string Lit;
        float Sun[3] = { 0, 0, 1 }, Glow[3] = { 0, 0, 1 }, Lobe = 1, GlowLobe = 1, GlowGain = 0, GlowCurve = 1;
    };

    struct Sky
    {
        std::vector<SkyBand> Bands;
        std::string Model;   // a sky drawn as a model (a key of Models), placed at the origin
        std::string Image;   // a sky drawn as a texture (a key of Images): written beside the .glb
        float Sun[3] = { 0, 0, 0 };   // unit vector toward the sun, game space (zero: unknown)
        float SunColor[3] = { 1, 1, 1 };   // the sun's hue, linear (its brightest channel 1)
        // the sun's light where it shines and the map's exposure (EV: the game shows light * 2^-EV), in
        // the lightmaps' unit, when the map holds them (HasLight: Black Ops II)
        bool HasLight = false;
        float SunLight = 0.0f, Exposure = 0.0f;   // SunLight: SunColor times it
        bool ExposureUnread = false;  // the sun's light is known, the map's exposure is not (the script meters)
        bool SunLive = false;         // no page holds where it shines: the import script's sun lamp lights the lightmapped world too
        // the sun's brightness as the game gives it, in the unit its lamps' candela light a surface in
        // (MapScene::LampUnit; 0: not read)
        float SunBrightness = 0.0f;
        bool Atmosphere = false;      // the game draws the sky by scattering (no texture): a physical sky
        SkyLook Look;                 // how the game reads Image toward a view (MapSky.h)
        std::string Panorama;         // Image's cube as an equirectangular .hdr (MapSky.h), "" none
    };

    // A brush of the clip map: the convex volume its sides bound. Each side is a plane whose normal
    // points out of the brush (a point p is inside when Normal . p <= Dist for every side), with
    // the clip map's material name when the game keeps one per side ("" otherwise) and the flags
    // the game gives the side. Contents are the brush's content flags (Quake's lineage: 1 solid,
    // 0x10000 player clip, 0x20000 monster clip, ...). The axis-aligned sides the game keeps as a
    // bounding box are sides here like the others; a side may bound nothing (a bevel).
    struct BrushSide
    {
        float Normal[3] = { 0, 0, 1 };
        float Dist = 0.0f;
        std::string Material;
        uint32_t Contents = 0, Surface = 0;
    };

    struct Brush
    {
        uint32_t Contents = 0;
        std::vector<BrushSide> Sides;
    };

    // The level's collision, from its clip map: the world's brushes, and each brush model's, in
    // the model's own space (Models[N] is "*N" in the entity string; Models[0], the world, empty).
    struct Collision
    {
        std::vector<Brush> Brushes;
        std::vector<std::vector<Brush>> Models;
        // the entity string's trigger volumes (MapTriggers: "model" "?N" is element N), in its entity's space
        std::vector<std::vector<Brush>> Triggers;
        size_t ClipBrushes = 0;   // the clip map's brush count (world and models): what was read from
        // the clip map's materials (name, content flags): what names the tool materials of this game
        std::vector<std::pair<std::string, uint32_t>> Materials;
        std::vector<uint32_t> MaterialSurfaces;   // each one's surface flags
        // the world's collision triangles (patches, terrain): three floats per vertex, three
        // vertex numbers per triangle (a, b, c), in world space, each facing out where
        // (b - a) x (c - a) points (a game storing them the other way round is turned by its reader)
        std::vector<float> Vertices;
        std::vector<uint32_t> Triangles;
        // each triangle's material, a number into Materials (its content flags: a patch the
        // player stood on, one only bullets stopped at), when the game's reader gives them (else
        // empty; NoMaterial for a triangle no leaf of the clip map's AABB tree names)
        static constexpr uint32_t NoMaterial = 0xffffffffu;
        std::vector<uint32_t> TriangleMaterials;
        bool Empty() const { return Brushes.empty() && Models.empty() && Triggers.empty(); }
        // whether content flags (the lineage's bits) stop anything: water 0x20, foliage 0x2,
        // nonColliding 0x4 alone stop nothing (ToolNames would make them clip, a player wall)
        static bool Stops(uint32_t Contents)
        {
            return (Contents & (0x1 | 0x10 | 0x40 | 0x80 | 0x200 | 0x400 | 0x800 | 0x1000 | 0x2000 | 0x10000 | 0x20000 | 0x1000000)) != 0;
        }
    };

    // The level's navigation data as the game keeps it: the raw buffers of its navigation assets
    // (Black Ops 4's navmesh and navvolume, Havok AI tagfiles), decoded by the writer
    // (MapNavmeshWriter.cpp) only when map_navmesh asks for them.
    struct NavBuffer
    {
        std::string Asset;      // "navmesh", "navvolume"
        uint32_t Instance = 0;  // which asset of that type (zone order)
        uint32_t Field = 0;     // which buffer of the asset (its order in the asset)
        bool Points = false;    // not a tagfile: three floats per point, in world units
        std::vector<uint8_t> Bytes;
    };

    // A level's baked lighting as its game stores it (Black Ops III's probe volumes), read only when
    // the map_lighting setting asks for it (BakeLight, MapSceneExport.cpp)
    class BakedLight
    {
    public:
        virtual ~BakedLight() = default;
        // reads the data (the packages' volumes, decoded): false and Why when it cannot
        virtual bool Load(std::string& Why) = 0;
        // the light (irradiance, linear, the game's HDR scale) reaching a surface at P (world space)
        // whose unit normal is N
        virtual void Irradiance(const float P[3], const float N[3], float Rgb[3]) const = 0;
        // the game's exposure reference at P (Black Ops III: its probes' exposures, weighted as the
        // light is): the light a camera there would expose for, before the map's EV limits; 0: none
        virtual float Exposure(const float P[3]) const { (void)P; return 0; }
        // how much of the sun, which Irradiance leaves out, reaches P (0 to 1), when the light is kept so
        // (Black Ops' and World at War's grids; Describe's "sun"); < 0: not kept
        virtual float SunAt(const float P[3]) const { (void)P; return -1; }
        // it lights the placed models only (Black Ops' light grid): the world keeps its own light
        virtual bool ModelsOnly() const { return false; }
        // a placed model's ambient cube (Instance::LightCube) when the light is kept by model, not by
        // place (Modern Warfare II and III): its bounds' centre and half size in world axes; false: by place
        virtual bool InstanceCube(const Instance& In, const float Centre[3], const float Half[3], float Cube[18]) const
        {
            (void)In, (void)Centre, (void)Half, (void)Cube;
            return false;
        }
        // the lighting states the level has data for (Black Ops III: a volume's four, the others
        // dummies), the one read (Load) and choosing another (before Load or after: read again);
        // false when it is not one of them
        virtual std::vector<int> States() const { return { 0 }; }
        virtual int State() const { return 0; }
        virtual bool Select(int State) { return State == 0; }
        // what the .glb's scene extras say of it (JSON object text)
        virtual std::string Describe() const = 0;
        // the raw data as files under Dir (map_lighting raw); how many were written
        virtual size_t WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Counters) const = 0;
        // the selected state's reflection probes for the map's look (Images: their panoramas too); before or after Load
        virtual void Reflections(std::vector<Look::ReflectionProbe>& Out, bool Images) const { (void)Out, (void)Images; }
        // counters of what was read
        std::map<std::string, size_t> Counters;
    };

    // A baked lightmap as Black Ops II keeps it (its "*lightmap<N>_secondary" image): Width x 3 *
    // Height RGBA8 texels, three pages stacked, each Width x Height, addressed by a surface's
    // lightmap UV (Surface::LightmapUvs: one page, the shader reading page k at v / 3 + k / 3):
    // 0 the ambient colour, 1 the highlight colour (both HDR: rgb / a), 2 the dominant light's
    // direction in world space (rgb * 2 - 1), the sun's visibility in its alpha. The game's diffuse
    // light: ambient + highlight * saturate(dot(direction, N)) + alpha * sun * saturate(dot(toward
    // the sun, N)). WriteMapFiles writes the pages as images (Files: "ambient",
    // "highlight", "direction" to the absolute paths written).
    // A title whose reader decodes its lightmap itself (Black Ops: chroma and luminance pages, a
    // tangent-space direction) gives Ambient instead of Rgba: linear RGB floats (Width x Height x 3),
    // written as the "ambient" page; with Highlight (the same) and Slope (Width x Height x 2 bytes,
    // the direction as a tangent-space slope (x, y) = byte / 255 * 4 - 2, the normal map's own
    // slope space), the "highlight" and "direction" pages too, the direction page marked
    // "direction_space": "tangent_slope" (its diffuse: MapGlbWriter's lightmaps extras).
    struct Lightmap
    {
        int Index = 0;
        std::string Source;                      // the game's image
        uint32_t Width = 0, Height = 0;          // a page
        std::vector<uint8_t> Rgba;               // the three pages, as stored
        std::vector<float> Ambient, Highlight;   // or decoded by the reader
        std::vector<uint8_t> Slope;
        std::vector<float> Primary;              // the game's run-time primary lights baked (linear RGB, a page), or none
        std::map<std::string, std::string> Files;
        bool TangentSlope = false;               // its direction page is Slope (written)
        // Slope is instead the tangent-space direction as Modern Warfare II and III keep it, octahedral
        // (d = rg * 2 - 1, x = (d.x + d.y) / 2, y = (d.x - d.y) / 2, z = max(0.0341, 1 - |x| - |y|)):
        // "direction_space": "tangent_octahedral", the light ambient (1 + n.z) / 2 + highlight sat(n . l)
        bool Octahedral = false;
        float Median = 0;                        // the luminance of its lit texels' light (an Octahedral one's)
        // Or (Call of Duty 2, with Ambient for a flat normal) the light as the game keeps it, in the
        // display's values: for red, green and blue an RGBA8 page of four coefficients, the normal's own
        // and three directions around it in the tangent plane, weighted by the normal map's slope; and the
        // sun's visibility (a byte, its own size) with its light BasisSun, which the game adds before it
        // multiplies the colour map. Written as "basis_r", "basis_g", "basis_b" and "sun_visibility" (PNG).
        std::array<std::vector<uint8_t>, 3> Basis;
        std::vector<uint8_t> SunVisibility;
        uint32_t SunWidth = 0, SunHeight = 0;
        float BasisSun[3] = { 0, 0, 0 };
        // Ambient, Highlight and Slope are the display's values too, summed as Black Ops' are, the sun over
        // them (SunVisibility, BasisSun), and only then multiplied by the colour map (World at War)
        bool Display = false;
        // Slope is instead the x and y of a unit tangent-space direction l (byte / 127.5 - 1), its z sqrt(1 - x^2 - y^2):
        // "direction_space": "tangent_unit", the light ambient + highlight sat(n . l), n the unit normal (Infinity Ward's
        // games from Modern Warfare 2 on). AmbientFacing: ambient times n.z; Squared: the sum of the two squared.
        // SunVisibility and BasisSun: the sun, added in linear light where the surface names it
        bool Unit = false, AmbientFacing = false, Squared = false;
    };

    // A reflection probe: where it was captured (world space) and its cube image (a key of
    // MapScene::Images: written by the image kind)
    struct ReflectionProbe
    {
        float Origin[3] = { 0, 0, 0 };
        std::string Image;
    };

    // The probes a level's surfaces and models reflect, each the panorama of its cube, Width x Height linear
    // RGB floats, one under the other in one image ("<map>_reflections.hdr"): how a lit shader uses its texel is
    // the game's (Formula "waw", "bo1", "bo2": the import script's, docs/games/T4.md, T5.md, T6.md).
    // Harmonics: twelve floats a probe, the light it was captured in (Black Ops II)
    struct ReflectionAtlas
    {
        uint32_t Width = 128, Height = 64;
        std::string Formula, File;
        std::vector<float> Rgb, Harmonics;
        std::vector<float> Origins;   // three a probe: a model that names none (0: the games' stand-in) takes the nearest
        size_t Count() const { return Rgb.size() / ((size_t)Width * Height * 3); }
        // the cube of a DDS as the next probe (black when it is not read)
        bool Add(const void* Dds, size_t Size, int Texels, uint32_t Mip);
    };

    // The level's height fog as the game's scripts set it (setVolFog, game units): the fog reaches
    // half its opacity HalfDistance past Start, its density halving every HalfHeight above BaseHeight;
    // Color as the script gives it (gamma), Opacity its most
    struct Fog
    {
        bool Set = false;
        float Start = 0, HalfDistance = 0, HalfHeight = 0, BaseHeight = 0;
        float Color[3] = { 0, 0, 0 };
        float Opacity = 1;
        // the fog as the game's shaders draw it, when its reader knows them (Linear): the colour in
        // linear light (the script's as is, times its fog_scale), drawn towards SunColor as the view
        // nears SunDir: sat((cos - SunCos[1]) / (SunCos[0] - SunCos[1])), equal cosines: no sun fog;
        // the light let through min(1, 2^(Start / HalfDistance - ln 2 distance / HalfDistance density))
        bool Linear = false;
        float LinearColor[3] = { 0, 0, 0 }, SunColor[3] = { 0, 0, 0 }, SunDir[3] = { 0, 0, 1 }, SunCos[2] = { 1, 1 };
        // LightUnit: those colours are in the unit of the map's sun and lamps (Sky::SunBrightness; Black Ops
        // 4, Cold War). The sky has its own half height and most opacity there (SkyOpacity < 0: this fog's)
        bool LightUnit = false;
        float SkyHalfHeight = 0, SkyOpacity = -1;
        bool OpacityCaps = false;   // the two opacities are where the fog stops (Black Ops 4), not what it is times
        // a fog drawn on display values (Display): even at every height without a HalfHeight (Call of Duty
        // 1 and 2), e^(-ln 2 (distance - Start) / HalfDistance) let through, or, with End, whole at End and
        // none at Start, the rest straight between; with one (World at War), the light let through is
        // Linear's; the sky is not fogged
        bool Display = false;
        float End = 0;
        // the Infinity Ward games' from Modern Warfare 2 on (Ray), even at every height: the light let through is
        // max(1 - Opacity, 2^(-(distance - Start) / half)), half HalfDistance, SunHalf where the view is at the sun
        // (sat((cos - SunCos[1]) / (SunCos[0] - SunCos[1])); equal cosines: no sun fog), LinearColor drawn towards
        // SunColor by the same; the sky covered by SkyIntensity x sat((angle from straight up - SkyMin) / (SkyMax - SkyMin))
        bool Ray = false;
        float SunHalf = 0, SkyIntensity = 0, SkyMin = 0, SkyMax = 0;
        // the haze of Advanced Warfare to WWII and the Remastered games (Atmosphere), as the exe hands it to the post
        // that draws it (postopaquefx_fog_hf): what a ray of d units goes through, T = (d DistanceScale - Start) x
        // 2^(-max(eye - BaseHeight, 0) / HalfHeight) x (1 - 2^(-rise / HalfHeight)) / (ln 2 rise / HalfHeight), rise the
        // ray's; the sky at SkyDistance (its Start and scale left out), faded by sat((sin(elevation) SkyFade[0]) +
        // SkyFade[1]). Let through, per channel: sat(1 - Opacity + Opacity e^(-T Extinction)); added in the rest's
        // place: InScatter x (3 / 16 pi (1 + cos^2) Air + (1 - g^2) / (4 pi (1 + g cos)^2) Haze), cos the view . SunDir,
        // g HazeSpread
        bool Atmosphere = false;
        float DistanceScale = 1, SkyDistance = 0, SkyFade[2] = { 0, 0 }, Extinction[3] = {}, InScatter[3] = {}, Air[3] = {}, Haze[3] = {}, HazeSpread = 0;
        // Modern Warfare 2019 and Vanguard: the ray's units past Start stop at MaxDistance (0: no limit), and SkyFade
        // is over the elevation in radians, not its sine
        float MaxDistance = 0;
        bool SkyFadeByAngle = false;
        // Black Ops III, on Linear and Atmosphere (Boxed: the fog of the volume that holds the most of the map): the
        // density goes on growing under BaseHeight; the sky is a ray SkyRise units long with a half height of its own
        // (SkyHalfHeight). Linear: SunOpacity its most opacity at the sun. Atmosphere (LightUnit: as above): the air's
        // phase by sat(cos) toward the sun, or 1 without a sun (AirEven); the haze by sat((distance - HazeStart) / HazeFade)
        bool Boxed = false, AirEven = false;
        float SunOpacity = 1, SkyRise = 0, HazeStart = 0, HazeFade = 0;
    };

    // The level's vision set (the game's post: film tints, saturation, tone curve): its name and
    // dvars as the game's .vision file gives them ("r_filmSaturation" -> "0.6737 0.7509 0.6105")
    struct Vision
    {
        std::string Name;
        std::map<std::string, std::string> Dvars;
        // the exposure those dvars give the map (EV over its baked light's unit), when its reader knows it
        bool HasExposure = false;
        float Exposure = 0;
        // The post those dvars make, as the game's own passes compute it (the game's reader fills
        // it; Set false: none). Tone: y = sat(White * h(Scale * x)), x the linear scene colour,
        // h(v) = (v(Av+CB)+DE)/(v(Av+B)+DF) - E/F (Curve: A..F; Tone false: no curve). Film, on
        // the display value y: three zones (dark, mid, light), each c' = lerp(y, 1 - l, Bleach[z])
        // with l = Luma . y, then Rows[z][k] . (c', 1) saturated per channel k; the zones blended
        // by lerp(lerp(dark, mid, sat(l Zones[0] + Zones[1])), light, sat(l Zones[2] + Zones[3]))
        struct Post
        {
            bool Set = false, Tone = false;
            float Curve[6] = {};
            float White = 1, Scale = 1;
            float Rows[3][3][4] = {};
            float Bleach[3] = {};
            float Zones[4] = {};
            float Luma[3] = {};
            // World at War's film in place of the zones (Ramp): with l = Luma . y, c' = Contrast
            // lerp(y, l, Desaturation) lerp(Dark, Light, l) + Bias, y the display value as lit (no curve)
            bool Ramp = false;
            float Contrast = 1, Desaturation = 0, Bias = 0, Dark[3] = { 1, 1, 1 }, Light[3] = { 1, 1, 1 };
            // the Infinity Ward games' film from Modern Warfare 2 on, in place of it (Tints): the tints a curve
            // Dark + 2 (Mid - Dark) l + (Light + Dark - 2 Mid) l^2, the desaturation from DesaturationDark (l 0)
            // to Desaturation (l 1)
            bool Tints = false;
            float Mid[3] = { 1, 1, 1 }, DesaturationDark = 0;
            // no film at all: the curve (and the metering) alone
            bool NoFilm = false;
            // y the frame's sRGB display values (a game drawing 8 bits with an sRGB write), the light clamped at 1
            bool Srgb = false;
            // The games' own exposure of each frame from Advanced Warfare on (Meter; the exe's compute shader
            // logaccumfinish): the frame's mean log light, in cd/m^2 (over Unit, 1000 times it when 0), exposed by
            // three EVs (dark, mid, light; L = 2^(EV - 2.84)) and their adjustments (EV); Auto false: at Exposure;
            // Lock: at the middle grey; MaxExposure: the least EV it exposes for
            bool Meter = false, Auto = true, Lock = false;
            float AutoAdjust = 0, Exposure = 0, ExposureAdjust = 0, MaxExposure = -10, Unit = 0;
            float Ev[3] = {}, Adjust[3] = {}, MinAdjust = 0, MaxAdjust = 0;
            // Ghosts' (Iris, its pixel shader update_dynamic_iris_adaptation_hq): the light times Target over the
            // frame's mean log light, within IrisLeast and IrisMost
            bool Iris = false;
            float IrisTarget = 0, IrisLeast = 0, IrisMost = 0;
            // the filmic curve that goes with it (Segments), 1 the exposed middle grey over 0.18:
            // y = (a x + b) / (c x + d), Low under Crossover, High from it
            bool Segments = false;
            float Crossover = 0, Low[4] = {}, High[4] = {};
            // Bloom, added to the tone curve's input x (Bloom false: none): v = sat(x Input), per
            // channel r = Break sat(v / Break)^LoPower + (1 - Break) sat((v - Break) / (1 - Break))^HiPower,
            // blurred (a Gaussian, Sigma of the frame's height; PreSigma before the remap), times Gain
            bool Bloom = false;
            float Input = 1, Break[3] = {}, LoPower[3] = {}, HiPower[3] = {}, Gain[3] = {}, Sigma = 0, PreSigma = 0;
        } Film;
    };

    // The water of an open sea, as the level says it (its materials have waves and no colour: the sidecar's
    // "sea"): what it scatters and absorbs per world unit, and its height
    struct SeaWater
    {
        bool Set = false;
        float Scatter[3] = { 0, 0, 0 }, Absorb[3] = { 0, 0, 0 }, Level = 0;
    };

    // What a level's Radiant source held and its compiler moved out of the entity string (Black Ops III's lights,
    // probes, decals, volumes), read back by the game's reader for the writer of a Radiant .map
    struct MapSource
    {
        using Keys = std::map<std::string, std::string>;
        std::vector<Keys> Entities;                    // every entity, in place of the entity string's
        // the brushes of those whose "model" is "!<n>", each side with its tool material, about the entity's origin
        std::vector<std::vector<Brush>> Volumes;
        std::map<std::string, Keys> Placements;        // what a placement (by its Instance::Name) has beyond its model and place
        const Keys* Of(const std::string& Placement) const
        {
            const auto It = Placements.find(Placement);
            return It == Placements.end() ? nullptr : &It->second;
        }
        struct Asset
        {
            std::string Name, Gdf;                     // "fog.gdf"
            std::vector<std::pair<std::string, std::string>> Fields;
            // a picture of its own (PNG bytes), and the field that names its file
            std::string PictureField;
            std::vector<uint8_t> Picture;
        };
        std::vector<Asset> Assets;                     // the GDT entries its entities name
        size_t Lights = 0, Decals = 0, ShapeLost = 0;   // of them, lights, decals; volumes left out, their shape not kept
    };

    // A decal the game projects on its world as it draws (MapDecals.h)
    struct DecalBox
    {
        std::string Material;
        // the box: Axis rows its directions (0 what the decal faces, 1 and 2 its plane), unit; Half its half sizes
        float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Origin[3] = { 0, 0, 0 }, Half[3] = { 1, 1, 1 };
        // the UVs of its corners: with a = (y + 1) / 2 and b = (1 - z) / 2 (y, z the place in the box, -1..1),
        // u = lerp(lerp(U0, U2, a), lerp(U1, U3, a), b), v = lerp(lerp(V0, V1, b), lerp(V2, V3, b), a)
        float U[4] = { 0, 0, 1, 1 }, V[4] = { 0, 1, 0, 1 };
        // it fades toward its sides from this part of its half sizes on (1: it does not)
        float Feather[3] = { 1, 1, 1 };
        // a surface turned away from it by more than this cosine is left alone
        float Facing = 0.5f;
        // what the level's artist painted of it, over (a, b): PaintWidth x PaintHeight bytes; empty: whole
        std::vector<uint8_t> Paint;
        uint32_t PaintWidth = 0, PaintHeight = 0;
    };

    struct MapScene
    {
        std::shared_ptr<BakedLight> Lighting;       // the level's baked lighting, when its game reads it
        std::string Name;
        std::string Game;                           // the game id ("bo4"): the materials sidecar's
        bool NodeKinds = false;                     // the .glb's nodes carry extras.kind (map_textures none)
        std::vector<Mesh> Objects;                  // world geometry
        std::vector<WorldSurface> WorldSurfaces;    // what Surface::Sources numbers; empty when the game does not tell
        std::map<std::string, Mesh> Models;         // what the instances place, by name
        std::vector<Instance> StaticInstances, DynamicInstances, SplinedInstances;
        std::vector<Group> Groups;                  // what Instance::Group numbers
        std::vector<Light> Lights;
        // the intensity (candela, as the sun is lux) of a lamp whose Light::Color is 1, where the game's unit
        // is established: the .glb then holds the game's own, with the sun they go with (Sky::SunBrightness);
        // 0: not, the .glb holds a rough one
        float LampUnit = 0.0f;
        // the lightmaps hold the lamps' bounce only, the game draws the lamps over them, in the lightmaps' own unit
        // (Modern Warfare 2019 on: extras.lightmaps.lamps "live")
        bool LampsLive = false;
        // what the sky panorama's texels are times to be the light the game adds, in the sun's unit (its sky
        // material's or its vision's factor; below 0: not established)
        float SkyUnit = -1.0f;
        // the map's exposure when its game has a fixed one (EV: a light of x shows as x 2^EV; 0: display values)
        bool FixedExposure = false;
        float LightExposure = 0.0f;
        // the lights' colours are in gamma space, as the game lights (its Radiant's _color, normalised to
        // its brightest channel, times intensity, unconverted: CoD4, 102 of 102 scripted lights on
        // killhouse, launchfacility_b, cargoship, mp_cargoship; World at War, 173 of 173 on
        // nazi_zombie_prototype, nazi_zombie_factory, mp_bgate, ber2); false: linear (Black Ops and Black
        // Ops II: the _color made linear from sRGB, times intensity)
        bool GammaLights = false;
        std::map<std::string, Material> Materials;  // by name
        std::map<std::string, Image> Images;        // by name
        float AmbientColor[3] = { 0, 0, 0 };
        Maps::Sky Sky;
        std::string MapEnts;                        // the entity string, as the game keeps it
        std::map<std::string, std::string> EntityKeys;   // a key the entity string numbers (MW3, Ghosts on), by number
        std::map<std::string, std::set<uint32_t>> HiddenBones;   // by model: what hangs on them is not drawn (a destructible's broken parts)
        Maps::Collision Collision;                  // the clip map's brushes, when the game reads them
        std::vector<NavBuffer> Navigation;          // the navigation assets' buffers, when the game reads them
        float NavigationScale = 1;                  // world units per navigation unit (Black Ops 4: inches per metre)
        std::vector<Lightmap> Lightmaps;            // the baked lightmaps, when the game's reader reads them
        ReflectionAtlas Reflections;
        std::vector<ReflectionProbe> Probes;        // the reflection probes, when the game's reader reads them
        Maps::Fog Fog;                              // the level's fog, when the game's reader finds it
        SeaWater Sea;                               // its sea's water, when the game's reader finds it
        std::vector<DecalBox> Decals;               // the decals it projects (ProjectDecals makes them Objects)
        Maps::Vision Vision;                        // the level's vision set, when the game's reader finds it
        Maps::Look Look;                            // its light and post as the game stores them (<map>_look.json)
        // fills Look, Fog and the sun for a lighting state (Images: the look's pictures too), when they hang on it; called
        // with the state exported, so nothing of it is read before (null: the reader filled them)
        std::function<void(MapScene& Scene, int State, bool Images)> LookOf;
        // the map's Radiant source, when its game's reader reads it back (null: from the scene); read when a .map is written
        std::function<std::shared_ptr<const MapSource>()> SourceOf;
        std::string ViewTransform;                  // Blender's view transform, 0 EV and no look; empty: the import script's choice

        // whether group G (Instance::Group) or one it sits under is hidden
        bool Hidden(int G) const
        {
            for (int Guard = 0; G >= 0 && G < (int)Groups.size() && Guard < 64; G = Groups[G].Parent, Guard++)
                if (Groups[G].Hidden) return true;
            return false;
        }

        // whether a writer without a hierarchy leaves group G's instances out
        bool LeftOut(int G) const
        {
            for (int Guard = 0; G >= 0 && G < (int)Groups.size() && Guard < 64; G = Groups[G].Parent, Guard++)
                if (Groups[G].Hidden && !Groups[G].Kept) return true;
            return false;
        }

        // true when the vertices of Material hold layer weights (VertexColors), not colours
        bool LayerWeights(const std::string& Material) const
        {
            const auto It = Materials.find(Material);
            return It != Materials.end() && It->second.Colors == VertexColors::LayerWeights;
        }
    };

    // The colour of V as a colour writer writes it: its own, white when Weights (its material's
    // vertices hold layer weights: MapScene::LayerWeights)
    inline const uint8_t* Tint(const Vertex& V, bool Weights)
    {
        static constexpr uint8_t White[4] = { 255, 255, 255, 255 };
        return Weights ? White : V.Color;
    }

    // A world material the map compiler merged from layered patches: its name "*", ",*" or ","
    // then the layers' numbers ("*9n_10n", "*7_243n(<layer>:<layer>)", ",*55n_7", ",86n_56n"), as
    // CoD4's lineage names them (seen in World at War, Black Ops, Black Ops II, Ghosts, Infinite
    // Warfare, Modern Warfare Remastered). Its vertices' colours are the layers' weights.
    inline bool LayeredWorldMaterial(const std::string& Name)
    {
        size_t I = 0;
        if (I < Name.size() && Name[I] == ',') I++;
        if (I < Name.size() && Name[I] == '*') I++;
        // Ghosts' and Infinite Warfare's two passes over one patch ("*r71n_72dn", then "*a71n_72dn" added to it)
        if (I > 0 && Name[I - 1] == '*' && I < Name.size() && (Name[I] == 'a' || Name[I] == 'r')) I++;
        return I > 0 && I < Name.size() && Name[I] >= '0' && Name[I] <= '9';
    }
    // A light's hue channel (its colour over its brightest channel) in linear light: a gamma-space
    // game's (MapScene::GammaLights) made linear from sRGB
    inline float LinearHue(const MapScene& Scene, float C)
    {
        return Scene.GammaLights ? (C <= 0.04045f ? C / 12.92f : std::pow((C + 0.055f) / 1.055f, 2.4f)) : C;
    }
    // The sky's sun (Sky.Sun, Sky.SunColor) from the scene's first sun light, when the sky has none:
    // its Dir points toward the light (Black Ops II's GfxLight, the IW engine's primary lights, whose
    // first is worldspawn's sun: MW2's mp_rust holds 13 more for its "stage" entities)
    inline void SunFromLights(MapScene& Scene)
    {
        if (Scene.Sky.Sun[0] || Scene.Sky.Sun[1] || Scene.Sky.Sun[2]) return;
        for (const Light& L : Scene.Lights)
        {
            if (L.Kind != Light::Type::Sun) continue;
            const float Len = std::sqrt(L.Dir[0] * L.Dir[0] + L.Dir[1] * L.Dir[1] + L.Dir[2] * L.Dir[2]);
            const float Bright = (std::max)(L.Color[0], (std::max)(L.Color[1], L.Color[2]));
            if (!(Len > 1e-4f)) continue;
            Scene.Sky.SunBrightness = Bright;
            for (int J = 0; J < 3; J++)
            {
                Scene.Sky.Sun[J] = L.Dir[J] / Len;
                Scene.Sky.SunColor[J] = Bright > 1e-4f ? LinearHue(Scene, L.Color[J] / Bright) : 1.0f;
            }
            return;
        }
    }
}
