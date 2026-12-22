#pragma once

// The baked light of a level as Infinity Ward's engine keeps it from Modern Warfare 2 to Advanced
// Warfare, Modern Warfare Remastered, MW2 Campaign Remastered, WWII and Infinite Warfare: pairs of images in GfxWorldDraw,
// the primary (how much of the surface's sun or lamps each texel sees) and the secondary, two pages
// stacked: the light from every side and the highlight, the highlight's direction in their alphas.
// Facts and their proof: graywolf-tools docs/maps-export/iw-baked-light.md.

#include "Games/Common/BakedPages.h"
#include "MapLive.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace IwBaked
{
    // Where a title keeps it. Count: the pairs' number (u32) in GfxWorld (-1: not read), Pages their
    // array of two image pointers. A GfxSurface's page (u8, 31 none) and its light (LightBytes): an
    // entry of ComWorld's environments (EnvCount u32, Envs: ten bytes, four u16 lights and how many),
    // or the light itself (EnvCount -1)
    struct Layout
    {
        int64_t Count = -1, Pages = 0;
        int64_t Surface = 0x20, Light = 0x22;
        int LightBytes = 2;
        int64_t EnvCount = -1, Envs = 0;
        // the secondary holds what the shader squares, its direction as slopes (MW2, MW3: A8R8G8B8);
        // else linear half floats, its direction a unit vector's x and y
        bool Slopes = false;
        bool AmbientFacing = false;       // the light from every side times the normal's z (up to Ghosts)
        int64_t LightExponent = -1;       // ComPrimaryLight's spot exponent (u8)
        bool InverseSquare = false;       // its lamps' falloff: (1 - (d / r)^2) / (1 + d^2), d in inches
        // GfxImage: its format (u8), bytes (u32), sizes (u16), pixels (a pointer), name (a pointer);
        // Slopes: the pixels' GfxImageLoadDef instead (D3D format 8, bytes 0xc, pixels 0x10)
        int64_t Format = 0x18, Size = 0x24, Width = 0x2c, Height = 0x2e, Pixels = 0x38, Name = 0x60;
        uint8_t HalfFormat = 10, MaskFormat = 80;   // what Format says of the two (WWII's own numbers: 25, 13)
        // Infinite Warfare: Pages leads to an array of pointers to {a name, the primary, the secondary, the direction}
        // instead of pairs: the secondary without alphas, the direction octahedral, the primary a signed distance to the
        // edge of the sun's shadow
        bool Three = false;
        // the sun lights every surface through its texels' mask, no surface naming a light (WWII, Infinite Warfare: their
        // lamps are listed by screen tile and drawn live, none in the pages)
        bool SunEverywhere = false;
        // a vertex's lightmap UV in its record (two floats)
        int64_t VertexUv = 28;
    };

    // A primary light as the lit shaders read it
    struct Lamp
    {
        uint8_t Type = 0, Exponent = 1;   // 1 sun, 2 spot, 3 omni
        float Color[3] = {}, Dir[3] = {}, Origin[3] = {}, Radius = 0, CosOuter = 0, CosInner = 0;
        std::string Def;                  // its light definition, whose row the falloff is where InverseSquare is not set
    };

    // What a level's reader gives: the zone, where a pointer field leads (-1: nowhere), GfxWorld, ComWorld's lights
    struct Source
    {
        ByteView Zone;
        std::function<int64_t(int64_t Field)> Target;
        std::function<std::string(int64_t Field)> Text;
        int64_t World = -1, Com = -1;
        int PointerSize = 8;
        std::vector<Lamp> Lamps;          // by their number
        std::function<void(const char* Name, size_t N)> Count;
    };

    // The page and the sun of each surface, for the world's builder (WorldLayout::Lightmap, SunLit);
    // UvOf: a vertex's lightmap UV
    void Surfaces(const Source& S, const Layout& L, Maps::WorldLayout& W, Maps::WorldBuilder::FetchLightmapUv UvOf);
    // The scene's lightmaps, the sun they let through (Sky::HasLight) and the lamps' light on the
    // surfaces naming them. Read: a vertex (position, normal), as the world's builder reads it
    void Read(const Source& S, const Layout& L, const Maps::WorldLayout& W, const Maps::WorldBuilder::Fetch& Read, Maps::MapScene& Scene);
}
