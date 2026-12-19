#pragma once

// Black Ops' light grid (GfxLightGrid at GfxWorld + 0x218): the baked light of its placed models,
// as a Maps::BakedLight for them only (the world keeps its lightmaps). Rows, runs and the packed
// colours as BlackOps.exe reads them: graywolf-tools docs/games/T5.md, "Light grid".
// Irradiance: the mean of a point's 56 samples (their directions unread), trilinear over the points
// around P not in set 0 (walls, outside), else the nearest such point within two.

#include "MapScene.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace T5LightGrid
{
    struct Raw
    {
        uint16_t Mins[3] = {}, Maxs[3] = {};
        uint32_t RowAxis = 0, ColAxis = 1;
        std::vector<uint16_t> RowStart;
        std::vector<uint8_t> Rows, Entries, Colors;
        // the art script's r_lightGridIntensity and r_lightGridContrast (FUN_00738f90): each sample
        // pow(sample * Intensity, 1 + Contrast)
        float Intensity = 1, Contrast = 0;
        // the sun (primary light 1), which the game adds at run time where a point's primary light
        // (its entry's byte 2) is it: its colour and the direction towards it
        float Sun[3] = {}, SunDir[3] = {};
    };

    std::shared_ptr<Maps::BakedLight> Make(Raw R);
}
