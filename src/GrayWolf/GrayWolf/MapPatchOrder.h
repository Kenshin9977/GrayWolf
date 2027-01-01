#pragma once

// The mesh patches of a map's source, read back from the order of its clip map. The compiler numbers
// a collision point the first time a patch visits it, patch after patch, cell after cell, and stores a
// triangle with its cell's diagonal first: the numbers therefore tell each patch's rows, its width and
// its splits. Nothing is guessed from the shape; what the numbers do not explain is not returned.

#include "MapRadiantJoin.h"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace Maps
{
    // Ctrl[X * Height + Y], Turned the same way, as MapRadiantJoin.h's PatchGrid: the collision points' numbers
    struct OrderedPatch
    {
        uint32_t Width = 0, Height = 0;
        std::vector<uint32_t> Ctrl;
        std::vector<char> Turned;
        std::vector<uint32_t> Triangles;   // those it takes, by number
        bool Curve = false;                // a curve's points as the compiler placed them, not its control points
        uint32_t First = 0, Next = 0;      // the numbers it brings: First to Next - 1
    };
    struct OrderStats
    {
        size_t Cells = 0, Tried = 0, Patches = 0, Points = 0, PointsLeft = 0, Triangles = 0;
        size_t Written = 0, Drawn = 0, NotWhole = 0;   // grids given, the drawn triangles in them, patches not drawn whole
    };

    // Points: three floats each. Stored: three points a triangle, in the file's own order (clockwise seen
    // from outside). Through(A, B): may two triangles sharing an edge be of one patch (their material,
    // their drawn texture running on)?
    std::vector<OrderedPatch> PatchesInOrder(const std::vector<float>& Points, const std::vector<uint32_t>& Stored,
                                             const std::function<bool(uint32_t A, uint32_t B)>& Through, OrderStats& Stats);

    // The drawn triangles of Tris that such a patch drew, as that patch (its points' UVs and colours theirs);
    // Taken: which. Contents: of Tris' groups, those whose material is the same. Only a patch drawn whole,
    // in one material, its texture running through, is given: a grid draws what its triangles drew.
    std::vector<PatchGrid> GridsInOrder(const std::vector<float>& Points, const std::vector<uint32_t>& Stored, const std::vector<PatchTriangle>& Tris,
                                        const std::vector<uint32_t>& Materials, std::vector<char>& Taken, OrderStats& Stats);
}
