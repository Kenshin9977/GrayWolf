#pragma once

// The baked light as the IW9 engine keeps it (Modern Warfare II and III; the headers are Black Ops 6's,
// 7's and Modern Warfare 4's too): a lightmap page for the world (the ambient share, the colour, the
// light's direction) and, for each placed model, a small box of light in one atlas of two 3D images.
// Facts and their proof: graywolf-tools docs/games/IW9/lighting.md.

#include "MapScene.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace BakedPages
{
    // An image's pixels in the zone, its format a DXGI_FORMAT
    struct Image
    {
        int Format = 0;
        uint32_t Width = 0, Height = 0, Depth = 1;
        const uint8_t* Pixels = nullptr;
        size_t Size = 0;
    };

    // A lightmap page (its ambient share, colour and direction images) as MapScene's Lightmap, its
    // direction page octahedral; false and Why when an image does not decode
    bool ReadLightmap(const Image& Share, const Image& Colour, const Image& Direction, Maps::Lightmap& Out, std::string& Why);

    // The light boxes of a transient zone: the atlas, Count {scale xyz, 0, bias xyz, 0} (32 bytes) and
    // Count boxes (64 bytes: three rows world -> box in [0, 1], flags)
    struct Volumes
    {
        uint32_t Zone = 0, Count = 0;
        Image Colour, Direction;
        const uint8_t *Places = nullptr, *Boxes = nullptr;
    };
    // A placed model's box: Maps::Instance::LightIndex numbers these
    struct Placement
    {
        uint32_t Zone = 0, Volume = 0;
        float Origin[3] = { 0, 0, 0 };
    };
    // The placed models' light out of them, its data copied; Title: the game's, in the .glb's extras.
    // nullptr and Why when an atlas does not decode
    std::shared_ptr<Maps::BakedLight> ModelLight(const std::vector<Volumes>& Zones, std::vector<Placement> Placed, const std::string& Title,
                                                 std::string& Why);
}
