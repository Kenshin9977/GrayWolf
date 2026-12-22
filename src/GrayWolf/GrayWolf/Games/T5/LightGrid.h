#pragma once

// Black Ops' light grid (GfxLightGrid at GfxWorld + 0x218): the baked light of its placed models,
// as a Maps::BakedLight for them only (the world keeps its lightmaps). Rows, runs and the packed
// colours as BlackOps.exe reads them: graywolf-tools docs/games/T5.md, "Light grid".
// Irradiance: a point's 56 samples toward the face, trilinear over the points around P not in set 0
// (walls, outside), else the nearest such point within two. The samples are the shell of the 4 x 4 x 4
// texture the model shaders read at n / max|n|: BlackOps.exe (0x738990) gives sample K, x fastest, then y,
// then z, the interior skipped, the direction (x, y, z) 2/3 - 1. Kept as an ambient cube (the squares of
// the normal's components weigh six faces), fitted to the 56 by least squares.
// Black Ops II's (GfxWorld + 0x1d0) has the same rows, runs, entries and spacing (mp_castaway 136 054
// points, mp_dockside 111 185: as many as its entries, no bad row) and sets of another kind: Coeffs.

#include "ByteView.h"
#include "ExportNaming.h"
#include "MapScene.h"

#include <cstdint>
#include <cstring>
#include <functional>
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
        // Black Ops II's sets, instead of Colors (GfxCompressedLightGridCoeffs, 54 bytes: nine
        // coefficients of r, g, b, u16): its exe (0x44aea0) reads each as u16 / 2048 - 16 and takes
        // (0x44ae00) the light toward the unit (x, y, z) as c0 + c1 x + c2 y + c3 z + c4 xz + c5 yz +
        // c6 xy + c7 (3z^2 - 1) + c8 (x^2 - y^2), no less than 0
        std::vector<uint16_t> Coeffs;
        // Black Ops II's boxes for where the grid has no point (its exe, 0x44d8a0), 0x28 bytes each: mins[3] and
        // maxs[3], then at 0x24 the set (u16) of a point inside; the first box that holds it
        std::vector<uint8_t> Boxes;
        // the art script's r_lightGridIntensity and r_lightGridContrast (FUN_00738f90): each sample
        // pow(sample * Intensity, 1 + Contrast)
        float Intensity = 1, Contrast = 0;
        // the sun (primary light 1), which the game adds at run time where a point's primary light
        // (its entry's byte 2) is it: its colour and the direction towards it
        float Sun[3] = {}, SunDir[3] = {};
        // World at War's sets, 56 plain r, g, b bytes: display values (as Sun then), twice a byte / 255
        // (its model shaders), raised to linear light once summed
        bool Display = false;
        // what another primary light (the entry's byte 2) gives a face N at P, added at the points that
        // see it; none: only the sun's (SunAt)
        std::function<bool(uint32_t Light, const float P[3], const float N[3], float Out[3])> Lamp;
    };

    // N bytes of a zone at Target (a pointer field's, -1: none); false when they are not there
    template <class T>
    bool CopyArray(ByteView Z, int64_t Target, uint64_t N, std::vector<T>& Out)
    {
        if (Target < 0 || N == 0 || Target + (int64_t)N > (int64_t)Z.size()) return false;
        Out.resize(N / sizeof(T));
        std::memcpy(Out.data(), Z.data() + Target, Out.size() * sizeof(T));
        return true;
    }

    // A GfxLightGrid's bounds (u16 mins[3], maxs[3] at G + Mins), axes, rows and entries, at the same
    // places in both games: rowAxis 0x14, colAxis 0x18, rowDataStart 0x1c, rawRowDataSize 0x20,
    // rawRowData 0x24, entryCount 0x28, entries 0x2c. Target: where the pointer field at a place leads
    inline bool ReadRows(ByteView Z, int64_t G, int64_t Mins, const std::function<int64_t(int64_t)>& Target, Raw& R)
    {
        using ExportNaming::At;
        for (int A = 0; A < 3; A++) R.Mins[A] = At<uint16_t>(Z, G + Mins + A * 2), R.Maxs[A] = At<uint16_t>(Z, G + Mins + 6 + A * 2);
        R.RowAxis = At<uint32_t>(Z, G + 0x14), R.ColAxis = At<uint32_t>(Z, G + 0x18);
        if (R.RowAxis > 2 || R.Maxs[R.RowAxis] < R.Mins[R.RowAxis]) return false;
        const uint64_t Rows = (uint64_t)R.Maxs[R.RowAxis] - R.Mins[R.RowAxis] + 1;
        return CopyArray(Z, Target(G + 0x1c), Rows * 2, R.RowStart) && CopyArray(Z, Target(G + 0x24), At<uint32_t>(Z, G + 0x20), R.Rows) &&
               CopyArray(Z, Target(G + 0x2c), (uint64_t)At<uint32_t>(Z, G + 0x28) * 4, R.Entries);
    }

    std::shared_ptr<Maps::BakedLight> Make(Raw R);
}
