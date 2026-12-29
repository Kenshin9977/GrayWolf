#pragma once

#include "ByteView.h"

// What the Treyarch map readers (BO3 T7, BO4 T8) share and Infinity Ward's do not: the world's
// vertices in two streams, the 0x60 GfxSurface with its material at 0x48, dynamic entities that
// open with a quaternion, an origin, the model and the destroyed model, and primary lights typed
// 1 sun, 2 spot, 4 omni with their origin at 72. The rest of each record differs per game.

#include "DiskGame.h"
#include "MapLive.h"
#include "MapSplines.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace Treyarch
{
    constexpr int64_t SurfaceSize = 0x60, SurfaceMaterial = 0x48;

    // A world vertex: its position (12 bytes) in one stream, its colour, uv and 10:10:10 normal
    // (20 bytes) in the other.
    Maps::WorldBuilder::Fetch WorldVertices(ByteView Image, int64_t Positions, int64_t Data, uint32_t Count);

    // The world surfaces whose material Drawn (by its address) says the game never draws: shadow casters, caulk
    // (IDiskZone's MaterialDrawn, as the placed models' surfaces). For Maps::WorldLayout::Skip.
    std::unordered_set<uint32_t> UndrawnSurfaces(const Maps::WorldLayout& L, const std::function<bool(uint64_t)>& Drawn);

    // The decal layer of a surface's sort (0: none), its number + 1 in the tools' list (deffiles/material.awi,
    // layerSortDecal; Snow 4, Grunge 14); Black Ops III sorts decals of one layer lying on another further, past the last one too
    void SetDecalLayer(Maps::WorldSurface& S, uint8_t Sort);
    // What the source held each of a Black Ops 4 or Cold War world's surfaces as: the surface's flags +0x54 (0x18 the
    // gbuffer's opaque, a brush's side or a mesh as Black Ops III's; 0x10 alone its decals; others drawn forward), its draw
    // list +0x55 (2 the decals), its sort +0x58. Whether a surface collides is not told: all but the decals are said to
    void SourceDecals(ByteView Image, const Maps::WorldLayout& L, std::vector<Maps::WorldSurface>& Out);

    // The map's spline models: their instances and their segments, each a buffer record (its bytes 0, a record's size
    // u32 8, their count u32 0xc) at Models and Segments. InstanceSize: Black Ops 4's 48, Cold War's 100
    Maps::SplineBuffers SplineBuffers(ByteView Image, int64_t Models, int64_t Segments, const std::function<int64_t(uint64_t)>& Off, int64_t InstanceSize = 48);
    // A static model added to the scene, bent when Spline (None: it is not one) numbers it among the spline models:
    // its placement (64 bytes at Place) is then the identity, with the bent model's bounds, mins 32 and maxs 44
    void AddStaticModel(Maps::MapScene& Scene, Maps::Instance In, ByteView Image, int64_t Place, const Maps::SplineBuffers& Splines, uint32_t Spline, uint32_t None);

    // Dynamic entities (Stride bytes each) as placements; ModelAt names a model's address.
    void DynamicEntities(ByteView Image, int64_t List, uint32_t Count, int64_t Stride, const std::string& Prefix,
                         const std::function<std::string(uint64_t)>& ModelAt, Maps::MapScene& Scene,
                         std::map<std::string, uint64_t>& Models);

    // The sun a map's lamps are weighed against (Maps::Sky::SunBrightness) where its own is not read: 2^13, what
    // Black Ops 4's mp_frenetic holds. A choice: every Cold War map (its sun is not found yet), a map without a sun
    constexpr float UsualSun = 8192.0f;

    // Where a game keeps the rest of a primary light (its origin at 72 in BO4, 104 in Cold War)
    struct LightFields
    {
        int64_t Size = 0, Color = 0, Dir = 0, CosHalfFov = 0, Radius = 0, Origin = 72;
        int64_t Feather = -1;   // the spot's fov_feather, 0..1 (-1: the game keeps none, as Black Ops III)
        // Dir holds where the light shines (Black Ops 4: its spots' fixtures lie the other way),
        // negated into Maps::Light::Dir; else toward the light, as the other games keep it
        bool DirShines = false;
        // the u32 shadow quality (Black Ops III 132: 1 casts no shadow, the Radiant PRIMARY_NOSHADOWMAP 1;
        // 3 a shadow map; another value is left unknown); -1: not read
        int64_t ShadowQuality = -1;
        // how the colour's brightness is an intensity (MapScene::LampUnit; 0: not established), and the
        // distance in inches it is given at (Black Ops III: 12, a foot, unless its maker chose another); -1: 1 inch
        float Unit = 0;
        int64_t GivenAt = -1;
        // Radiant's four floats cut_on, radius (inches), near_edge, far_edge (0..1 of the way from cut_on to
        // radius: where the fade in ends, where the fade out starts), read with GivenAt: Maps::Light::Falloff
        int64_t Falloff = -1;
        // Radiant's superellipse: a spot's inner and outer width, inner and outer height, 0..1 of its outer cone
        int64_t Superellipse = -1;
    };
    void Lights(ByteView Image, int64_t List, uint32_t Count, const LightFields& F, Maps::MapScene& Scene);

    // The brush models (water, glass, script pieces), kept around their own origin, moved to their entity of the
    // scene's MapEnts (Maps::PlaceBrushModels): how many have none. A volume_weathergrime's box, which the game
    // projects grime from and never draws, is left out
    size_t PlaceBrushModels(Maps::MapScene& Scene);

    // The sky's sun (Sky.Sun, Sky.SunColor) from the scene's first sun primary light, when the sky
    // has none: Black Ops II's GfxLight dir points toward the light (its sun 37 degrees above the
    // horizon on mp_nuketown_2020; its lightmaps' dominant directions are the sky's, not the sun's)
    void SunFromLights(Maps::MapScene& Scene);

    // The entities (BO4's entity_list, Cold War's entitylist) as the map_ents text: { "key"
    // "value" ... } per entity. Count entities of 0x30 bytes from Array (the key-value count at 0,
    // the pairs at 8); a pair (0x20): the key string at 0, the value at 8, its type at 0x18 (2
    // string, 3 three floats, 4 a 60-bit name hash, 5 float, 6 u32). C2M BlackOps4.cs. Off and
    // String follow a pointer; HashName names a hash ("" unknown: written #<hex>). Model, when
    // set, gives an entity without a "model" key one from its number and its model index (i32
    // at 0x10): "*N" for a brush model, "?N" for a trigger volume, "" none.
    struct EntityCounts
    {
        size_t Keys = 0, KeysNamed = 0, Hashes = 0, HashesNamed = 0;
    };
    std::string EntityText(ByteView Image, int64_t Array, uint64_t Count, const std::function<int64_t(uint64_t)>& Off,
                           const std::function<std::string(uint64_t)>& String, const std::function<std::string(uint64_t)>& HashName,
                           EntityCounts& N, const std::function<std::string(uint64_t Entity, int32_t ModelIndex)>& Model = {});
    // The mapents kind for a zone's entity text (EntityText's): its entities' pairs, a key's order
    // within its entity alphabetical (IwctxReaders::ExportMapEnts writes the TSV)
    void ExportMapEnts(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& Zone, const std::string& Text);
}
