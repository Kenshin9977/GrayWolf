#pragma once

// A level, the same for every game: what a game's map reader fills (Exports(Kind::Map, ...)) and
// the one writer (MapGlbWriter.h) turns into a .glb. Taken from C2M's CoDMap, which held 26
// games: world meshes, models placed by static, dynamic and splined instances, lights, materials
// by name and the images they use, the sky, the ambient colour and the entity string. Positions
// stay in the game's space (Z up, inches); triangles keep the game's winding.

#include "LayerPaint.h"
#include "MapSky.h"

#include <array>
#include <cmath>
#include <cstdint>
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
        size_t Triangles() const { return Indices.size() / 3; }
    };

    // World geometry (in world space) or a model (in its own space, LOD 0).
    struct Mesh
    {
        std::string Name;
        std::vector<Surface> Surfaces;
        int Group = -1;   // world geometry: the MapScene::Groups node it sits under, -1 at the scene's root
    };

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
        // what the game says of that light, when it does (Black Ops II): where it takes it (world
        // space, three floats; empty: the model's bounds' centre), or its own light at each vertex of
        // the model's first level, in order (three linear floats each), which stands for the level's
        std::vector<float> LightAt, VertexLight;
        int64_t LightIndex = -1;   // the number the level's baked light knows it by (BakedLight::InstanceCube)
        // the probes' exposure there (BakedLight::Exposure) and where it was taken (world space):
        // four floats, empty when none
        std::vector<float> LightExposure;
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

    struct Material
    {
        std::string Name;
        std::string AssetName;   // XMaterial_t's
        std::string Techset;
        VertexColors Colors = VertexColors::Tint;
        std::string ColorMap;   // the image drawn as the base colour ("" when none)
        std::vector<Texture> Textures;
        std::vector<std::vector<uint8_t>> Constants;   // the game's constant blocks (the adapter's tint, layers)
        std::vector<LayerPaint> Paints;                 // XMaterial_t::Paints
        int SortKey = -1;                               // the game's sort key, -1 when unknown
        bool MultipliesTarget = false;                  // XMaterial_t::MultipliesTarget
        bool AlphaTested = false;                       // XMaterial_t::AlphaTested
        bool AddsTarget = false;                        // XMaterial_t::AddsTarget
        bool BlendsTarget = false;                      // XMaterial_t::BlendsTarget
        bool LiesOnOthers = false;                      // XMaterial_t::LiesOnOthers
        std::shared_ptr<const TexelLayers> Texels;      // a terrain's layers by texel, null when none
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

    struct Sky
    {
        std::string Model;   // a sky drawn as a model (a key of Models), placed at the origin
        std::string Image;   // a sky drawn as a texture (a key of Images): written beside the .glb
        float Sun[3] = { 0, 0, 0 };   // unit vector toward the sun, game space (zero: unknown)
        float SunColor[3] = { 1, 1, 1 };   // the sun's hue, linear (its brightest channel 1)
        // the sun's light where it shines and the map's exposure (EV: the game shows light * 2^-EV), in
        // the lightmaps' unit, when the map holds them (HasLight: Black Ops II)
        bool HasLight = false;
        float SunLight = 0.0f, Exposure = 0.0f;   // SunLight: SunColor times it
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
    };

    // A reflection probe: where it was captured (world space) and its cube image (a key of
    // MapScene::Images: written by the image kind)
    struct ReflectionProbe
    {
        float Origin[3] = { 0, 0, 0 };
        std::string Image;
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
        // a fog drawn on display values (Display): even at every height without a HalfHeight (Call of Duty
        // 1 and 2), e^(-ln 2 (distance - Start) / HalfDistance) let through, or, with End, whole at End and
        // none at Start, the rest straight between; with one (World at War), the light let through is
        // Linear's; the sky is not fogged
        bool Display = false;
        float End = 0;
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
            // Bloom, added to the tone curve's input x (Bloom false: none): v = sat(x Input), per
            // channel r = Break sat(v / Break)^LoPower + (1 - Break) sat((v - Break) / (1 - Break))^HiPower,
            // blurred (a Gaussian, Sigma of the frame's height; PreSigma before the remap), times Gain
            bool Bloom = false;
            float Input = 1, Break[3] = {}, LoPower[3] = {}, HiPower[3] = {}, Gain[3] = {}, Sigma = 0, PreSigma = 0;
        } Film;
    };

    struct MapScene
    {
        std::shared_ptr<BakedLight> Lighting;       // the level's baked lighting, when its game reads it
        std::string Name;
        std::string Game;                           // the game id ("bo4"): the materials sidecar's
        bool NodeKinds = false;                     // the .glb's nodes carry extras.kind (map_textures none)
        std::vector<Mesh> Objects;                  // world geometry
        std::map<std::string, Mesh> Models;         // what the instances place, by name
        std::vector<Instance> StaticInstances, DynamicInstances, SplinedInstances;
        std::vector<Group> Groups;                  // what Instance::Group numbers
        std::vector<Light> Lights;
        // the intensity (candela, as the sun is lux) of a lamp whose Light::Color is 1, where the game's unit
        // is established: the .glb then holds the game's own, with the sun they go with (Sky::SunBrightness);
        // 0: not, the .glb holds a rough one
        float LampUnit = 0.0f;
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
        std::vector<ReflectionProbe> Probes;        // the reflection probes, when the game's reader reads them
        Maps::Fog Fog;                              // the level's fog, when the game's reader finds it
        Maps::Vision Vision;                        // the level's vision set, when the game's reader finds it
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
