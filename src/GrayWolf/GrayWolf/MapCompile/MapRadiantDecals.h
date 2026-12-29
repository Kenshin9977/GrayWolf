#pragma once

// How a map's decals are given to the target's compiler (map_surfaces patches). It cuts the faces that lie
// close together against one another, and stops on the slivers heaped decals leave (tris_mergeconcave.cpp:454):
// one decal lies on a wall as a patch, those over it are drawn by the world's models, which it does not cut.

#include "../MapRadiantJoin.h"
#include "../MapRadiantWriter.h"
#include "../MapScene.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Maps
{
    // A decal's drawn triangle: Layer the decal layers its own lies over, Group its material
    struct DecalTriangle
    {
        PatchTriangle T;
        int Layer = 0;
        uint32_t Group = 0;
    };

    struct LaidDecals
    {
        // each triangle's height in its heap: 0 a patch's, else the models', that many decals up (1 for one the
        // compiler would stop on for the points inside it)
        std::vector<int> Levels;
        // the patches' sheets (the triangles of one material that share edges on one plane): the numbers of
        // those each was made of, and its triangles, thinned of the points their neighbours give
        struct Sheet
        {
            std::vector<size_t> Of;
            std::vector<PatchTriangle> Triangles;
        };
        std::vector<Sheet> Sheets;
        size_t Heaped = 0, Knotted = 0;   // the models' triangles: over other decals, for their points inside
    };
    // Written: a triangle, by number, as its patch is written (its layer weights' colours)
    LaidDecals LayDecals(const std::vector<DecalTriangle>& Decals, const std::function<PatchTriangle(size_t)>& Written);

    // how far a decal stands off the surface under it, Level decals up
    double DecalLift(int Level);
    // the corners of a decal's patch lifted by Lift along the faces they are in, those at one place together
    // (a cell without area, a bridge's, keeps none: Facing's)
    std::vector<std::array<double, 3>> Lifted(const PatchGrid& G, const std::array<double, 3>& Facing, double Lift);
    // how such a material's name ends for its layer: "Terrain Decal 2" as "_terraindecal2"
    std::string LayerEnding(const std::string& Layer);
    // the material the world's models draw a decal's triangle K of S with: S's own for its layer (RadiantGdt::DecalLayers)
    std::string DecalMaterial(const MapScene& Scene, const Surface& S, size_t K, RadiantGdt* Gdt);
}
