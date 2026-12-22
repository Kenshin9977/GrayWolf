#pragma once

// The light grid of Ghosts, Advanced Warfare, Modern Warfare Remastered, MW2 Campaign Remastered and
// WWII: a tree of blocks of points (32 x 32 x 64 inches apart), each point an entry of a palette of
// second-order spherical harmonics; and what the static models keep of their light themselves.
// Facts and their proof: graywolf-tools docs/maps-export/iw-baked-light.md.

#include "ByteView.h"
#include "MapScene.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace IwLightGrid
{
    // Where a title keeps it, from GfxLightGrid (Grid, in GfxWorld; -1: not read): the palette's exponent
    // limits (two i8), its entries (u32), their addresses, its stream (bytes, pointer), the tree (0x50)
    struct Layout
    {
        int64_t Grid = -1;
        int64_t Limits = 0x78, Entries = 0x88, Addresses = 0x90, StreamSize = 0x98, Stream = 0xa0, Tree = 0x348;
        bool Older = false;   // Ghosts: no stage number before the tree's depth, a block's sizes in 6 bits
        // the static models: GfxStaticModelDrawInst's flags (u16) and the array of their light, 0x18 bytes
        // each (Light, in GfxWorld; -1: the title keeps none)
        int64_t Flags = 0, Light = -1;
        // WWII and Infinite Warfare: probes in place of the tree, 64 bytes each (nine spherical harmonics of the incoming
        // light a channel, half floats), their list from GfxWorld (Probes; -1: none): count u32, data, positions
        int64_t Probes = -1, ProbeCount = 0, ProbeData = 0, ProbePlaces = 0;
        // a static model's: OwnProbe, its number (u32 in its record) in the list the exe draws it with (OwnData, from
        // Probes; Infinite Warfare), or, in WWII, its box of them: the number its light holds, in the boxes (Boxes: count
        // u32, then their array: the first probe u32 0, how many along each axis u16 4, u16 6, u32 8), in BoxProbes (the same)
        int64_t OwnProbe = -1, OwnCount = 0, OwnData = 0, Boxes = -1, BoxProbes = 0;
    };

    struct Source
    {
        ByteView Zone;
        std::function<int64_t(int64_t Field)> Target;   // where a pointer field leads, -1 nowhere
        int64_t World = -1, Models = -1, ModelSize = 0;   // GfxWorld; the static models' records
        uint32_t ModelCount = 0;
        std::string Title;
        std::function<void(const char* Name, size_t N)> Count;
    };

    // The light of a level's placed models, a static model (Instance::LightIndex, its number) by what it keeps;
    // its vertices' own light goes to Instance::VertexLight. The scene's lightmaps still hold their texels.
    // nullptr when there is none
    std::shared_ptr<Maps::BakedLight> Read(const Source& S, const Layout& L, Maps::MapScene& Scene);
}
