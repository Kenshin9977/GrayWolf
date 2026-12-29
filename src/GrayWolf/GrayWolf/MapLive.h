#pragma once

#include "ByteView.h"

// A map's pieces as the live readers give them, in MapScene terms: a material (XMaterial_t) and a
// model (the live model reader's mesh). What every game read through its live readers shares.

#include "MapScene.h"

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct XMaterial_t;
namespace ExportWriters { struct LiveModel; }

namespace Maps
{
    // Adds M once (by name) and returns the name surfaces use for it.
    std::string AddMaterial(MapScene& Scene, const XMaterial_t& M);
    // The scene without these materials and the surfaces that have them (a model left with none goes too): how many triangles
    size_t DropMaterials(MapScene& Scene, const std::set<std::string>& Names);
    // The model's loaded LOD as Scene.Models[Name], its materials added; false without a triangle.
    // Drawn (when set) leaves out the surfaces of a material the game does not draw as geometry
    // (a shadow caster), counted in Hidden. Colors (when set): the materials whose surfaces keep their
    // vertices' colours, white in the others'.
    bool AddModel(MapScene& Scene, const std::string& Name, const ExportWriters::LiveModel& M,
                  const std::function<bool(const XMaterial_t&)>& Drawn = nullptr, size_t* Hidden = nullptr,
                  const std::function<bool(const XMaterial_t&)>& Colors = nullptr);
    // Drops M's faces that hang on one of Bones (a destructible's broken parts); the number dropped
    size_t HideBones(ExportWriters::LiveModel& M, const std::set<uint32_t>& Bones);
    // The terrain alone (map_content terrain): the world meshes named "terrain*" and their materials
    // and images; models, instances, lights, entities and collision dropped
    void KeepTerrain(MapScene& Scene, std::map<std::string, uint64_t>& Models);
    // map_effects: the effects' lights (Light::Effect) and a scripted effect's placements (in a group
    // of Kind "effect_scripted") the setting leaves out dropped (Mode off, on, scripted)
    void KeepEffects(MapScene& Scene, const std::string& Mode);
    // GH_MAPDEBUG=<file>: where a map reader writes what it read (its fields, raw), else nullptr
    FILE* DebugFile();
    // A placement's rotation from a quaternion (x, y, z, w) into Instance::Axis.
    void AxisFromQuat(const float Q[4], float Axis[9]);
    // A static model's placement as MW (2019) to Black Ops 7 pack it (24 bytes at Pos): its origin
    // in 1/4096 units (3 i32), its rotation a quaternion of u16 mapped to [-1, 1] (at 12), its scale
    // at 20 (a float, or a half when HalfScale). Name and Model are the caller's.
    Instance PackedPlacement(ByteView Image, int64_t Pos, bool HalfScale);
    // A name kept inline at Pos (a char array, NUL-terminated within Max): empty when it is not
    // printable text.
    std::string InlineName(ByteView Image, int64_t Pos, size_t Max);

    // The entity string ({ "key" "value" ... } blocks, Quake 3 to IW5) as key/value maps, in
    // order; false when it does not read as one. A key may be a bare token (MW3 numbers them).
    using Entity = std::map<std::string, std::string>;
    bool ParseEntities(const std::string& Text, std::vector<Entity>& Out);
    // Count floats of an entity's value ("origin" "1 2 3"); false when missing or short.
    bool EntityFloats(const Entity& E, const char* Key, float* Out, int Count);
    // Quake 3's AnglesToAxis ("angles": pitch, yaw, roll in degrees) as Instance::Axis rows.
    void AnglesToAxis(const float Angles[3], float Axis[9]);
    // AddWorld's brush models 1..n ("brushmodel_<n>") are kept in their own space (CoD4, World at
    // War: centred on their entity's origin). PlaceBrushModel moves model N by a placement (false:
    // no such mesh); PlaceBrushModels moves each to the entity whose "model" is "*<n>" (its origin
    // and angles) and returns the ones with a mesh and no entity (left where they are).
    bool PlaceBrushModel(MapScene& Scene, uint32_t N, const float Origin[3], const float Axis[9]);
    std::vector<uint32_t> PlaceBrushModels(MapScene& Scene, const std::vector<Entity>& Ents);

    // World geometry out of a game's shared vertex and index buffers: triangles grouped by
    // material, each buffer vertex copied once per group (Fetch reads it; false: outside).
    class WorldBuilder
    {
    public:
        using Fetch = std::function<bool(uint32_t Index, Vertex& Out)>;
        // a vertex's UV sets after its Uv: up to Max pairs written to Out, how many returned
        using FetchUvs = std::function<uint32_t(uint32_t Index, float* Out, uint32_t Max)>;
        // a vertex's lightmap UV (two floats to Out; false: none, 0, 0 kept)
        using FetchLightmapUv = std::function<bool(uint32_t Index, float* Out)>;
        // a vertex of a surface of more than four layers: layers 4 to 7's weights (four bytes to Out)
        using FetchWeights = std::function<void(uint32_t Index, uint8_t* Out)>;
        static constexpr uint32_t MaxMoreUvs = 7;
        WorldBuilder(std::string Name, Fetch Read, FetchUvs MoreUvs = {}, FetchLightmapUv LightmapUv = {}, FetchWeights MoreWeights = {})
            : Out{ std::move(Name), {} }, Read(std::move(Read)), MoreUvs(std::move(MoreUvs)), LightmapUv(std::move(LightmapUv)),
              MoreWeights(std::move(MoreWeights)) {}
        // false when a vertex could not be read (the triangle is left out). Lightmap: the baked
        // lightmap the triangle samples (-1: none), kept with LightmapUv set: each vertex's in
        // Surface::Lightmaps, its UV in LightmapUvs (triangles stay grouped by material)
        // Probe: the reflection probe its surface names (< 0: not read), each vertex's in Surface::Probes
        bool Triangle(const std::string& Material, uint32_t A, uint32_t B, uint32_t C, int Lightmap = -1, int Probe = -1);
        // the game's surface the triangles added from now on are of (Surface::Sources)
        void From(uint32_t Surface) { Source = Surface; }
        size_t Triangles() const { return Count; }
        Mesh Take() { return std::move(Out); }

    private:
        Mesh Out;
        Fetch Read;
        FetchUvs MoreUvs;
        FetchLightmapUv LightmapUv;
        FetchWeights MoreWeights;
        std::unordered_map<std::string, size_t> Group;                  // material -> surface
        std::vector<std::unordered_map<uint32_t, uint32_t>> Remap;      // per surface
        size_t Count = 0;
        uint32_t Source = UINT32_MAX;   // none told
    };

    // A world's brush models as meshes: "world" (model 0, the level) and "brushmodel_<n>" (its
    // movers), each from the surfaces Range gives it ([first, end), clipped to SurfaceCount), Surface
    // adding one surface's triangles to the model's builder; a model without a triangle left out
    void BuildWorld(MapScene& Scene, uint32_t BrushCount, uint32_t SurfaceCount,
                    const std::function<std::pair<uint32_t, uint32_t>(uint32_t Brush)>& Range, const WorldBuilder::Fetch& Read,
                    const std::function<void(uint32_t Surface, WorldBuilder& Mesh)>& Surface, const WorldBuilder::FetchUvs& MoreUvs = {},
                    const WorldBuilder::FetchLightmapUv& LightmapUv = {}, const WorldBuilder::FetchWeights& MoreWeights = {});

    // A GfxWorld's surfaces as every game lays them out (C2M's readers, BO4 and Ghosts): brush
    // models own ranges of surfaces (model 0 is the level), a surface a range of triangles in the
    // world's one index buffer, its indices counted from its first vertex. Field places per game.
    struct WorldLayout
    {
        const ByteView* Image = nullptr;   // the served zone
        int64_t Surfaces = -1, Brushes = -1, Indices = -1;   // where the arrays are (-1: not in the zone)
        uint32_t SurfaceCount = 0, BrushCount = 0, IndexCount = 0;
        int64_t SurfaceSize = 0, FirstVertex = 0, TriCount = 0, BaseIndex = 0, Material = 0;   // u32, u16, u32, pointer
        uint32_t FirstVertexUnit = 1;   // what the first vertex counts: vertices (1), or bytes of a stream
        // non-zero: the first vertex is a byte offset into a block of vertices this many bytes each,
        // not always a whole vertex (Black Ops II); a vertex is then read by its byte offset
        uint32_t VertexBytes = 0;
        int PointerSize = 8;            // the material pointer's width (4 on a 32-bit game)
        int64_t BrushSize = 0, FirstSurface = 0, SurfaceCountAt = 0;                           // u32, i32
        int BrushFieldBytes = 4;   // the two brush fields' width: 4, or 2 (IW4/IW5: u16, 0xffff none)
        // surfaces left out (the sky's, which the import script draws from its texture instead)
        const std::unordered_set<uint32_t>* Skip = nullptr;
        bool Sources = false;   // each triangle's surface kept by its number (Surface::Sources; the reader fills WorldSurfaces)
        // added to a surface's first vertex, by the surface's position (a level whose vertices are in
        // several transient zones: where that surface's zone starts in the vertex space Read reads)
        std::function<uint32_t(int64_t Surface)> VertexBase;
        // a surface's vertex's UV sets after its Uv (by the surface's position and the vertex's
        // number in it: up to Max pairs written to Out, how many returned); unset: one set
        std::function<uint32_t(int64_t Surface, uint32_t Local, float* Out, uint32_t Max)> MoreUvs;
        // the baked lightmap a surface samples: a u8 at this offset in it (-1: not read), NoLightmap
        // when none (Black Ops II: 31); a vertex's UV in it by LightmapUv (by the key Read reads)
        int64_t Lightmap = -1;
        uint8_t NoLightmap = 0xff;
        int64_t Probe = -1;   // the reflection probe a surface names (u8; -1: not read)
        WorldBuilder::FetchLightmapUv LightmapUv;
        // a surface's primary light, a u8 at this offset (-1: not read; 0: none, Surface::NoPrimary)
        int64_t PrimaryLight = -1;
        uint8_t OnlyPrimary = 0;   // not 0: the one whose light the lightmap's pages hold, any other as none
        std::function<bool(int64_t Surface)> SunLit;   // else whether the sun the pages mask lights the surface
    };
    // Adds one world mesh per brush model with triangles; the triangles left out (a vertex not read).
    size_t AddWorld(MapScene& Scene, const WorldLayout& L, const WorldBuilder::Fetch& Read,
                    const std::function<std::string(uint64_t Material)>& MaterialOf);

    // The layers' own UVs of a compiled layered material's vertices in the IW lineage (World at
    // War, Ghosts, MWR, Infinite Warfare): the world's layer block (GfxWorldDraw's vld: Data,
    // Size bytes), a surface's byte offset into it a u32 at the surface's start, its material (a
    // pointer at Material, PointerSize bytes) named "*<a>_<b>..." (",*" on MWR and IW), an id per
    // layer with letters after its number. Per vertex: the UV (two floats) of each layer after
    // the first, then 4 bytes per later layer normal mapped ("n") while the vertex's own tangent
    // is taken (by a normal mapped base or an earlier layer), 4 per layer marked "d" or "z", and
    // past four later layers 4 more (a second colour of weights: mwr's ",*130n_39n_239n_131_132n",
    // 48 bytes, ends with bytes where the floats are tiny). Measured on each sample's ranges
    // against their vertex counts (nazi_zombie_prototype 95, mp_prisonbreak 544, mwr mp_shipment
    // 324, mp_flip 45; the last range ends the block exactly).
    // NameOf: a material's name by its address. Unset when Data < 0 or Size is 0.
    std::function<uint32_t(int64_t Surface, uint32_t Local, float* Out, uint32_t Max)> NamedLayerUvs(
        const ByteView& Image, int64_t Data, uint64_t Size, int64_t Material, int PointerSize,
        std::function<std::string(uint64_t Address)> NameOf, bool SecondColour = true);
}
