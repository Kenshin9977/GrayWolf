#pragma once

#include "Bo4DiskExport.h"
#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <functional>
#include <unordered_map>

class CoDPackageCache;

// A Black Ops 4 level's light and post as its zone holds them (MapScene::Look): the sun, the exposure, the fogs, the
// colour table and the film curve before it, the reflection probes, the volumetric fog and the ground cover, off its
// lighting asset (0x1f8) and its GfxWorld (0x1ab0). Offsets and proofs: graywolf-tools docs/games/T8.md and its lighting pages.
namespace Bo4MapLook
{
    struct Source
    {
        ByteView Img;
        std::function<int64_t(int64_t Field)> Follow;   // the position the pointer field at Field names, -1 none
        const Bo4DiskExport::ZoneAssets* Assets = nullptr;
        CoDPackageCache* Packages = nullptr;            // the probes' cubes (null: their places alone)
    };

    // Lighting, World: the two assets' positions (-1 none)
    void Read(const Source& Src, int64_t Lighting, int64_t World, Maps::MapScene& Scene);

    // The pictures its sky's shader lays over the panorama (Sky::Bands: a band of clouds, two of far hills), of the one
    // technique set read. Returns how many it holds that are not read: clouds on a plane
    size_t SkyBands(const Bo4DiskExport::ZoneAssets& Assets, Maps::MapScene& Scene);
}
