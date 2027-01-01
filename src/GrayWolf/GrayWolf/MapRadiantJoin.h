#pragma once

// Drawn triangles joined back into the mesh patches (grids of control points) a Radiant source holds
// them as: the map compiler turns each patch into triangles, two a cell, and adds points where other
// geometry touches an edge. Every grid written gives the very triangles it was made from (or, for a
// flat stretch whose added points are left out, the same surface: shape, UVs and colours).

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

namespace Maps
{
    struct PatchCorner
    {
        std::array<double, 3> P{};
        double Uv[2] = { 0, 0 };
        float N[3] = { 0, 0, 0 };   // the vertex normal; all 0: not known, never compared
        uint8_t C[4] = { 255, 255, 255, 255 };
    };
    struct PatchTriangle
    {
        PatchCorner V[3];     // it faces along (V1 - V0) x (V2 - V0)
        uint32_t Group = 0;   // only triangles of one group (a material, its contents, its decal layer) are joined
    };
    // Ctrl[X * Height + Y]: row X of the .map, its point Y; a triangle faces along (row X + 1 - row X) x
    // (point Y + 1 - point Y). Turned, the same way: the cell from it split to (X + 1, Y + 1) ("f 1")
    // A cell may be without area: a triangle's (two of its points one), or a row written twice where two
    // surfaces touch with their own UVs or colours.
    struct PatchGrid
    {
        uint32_t Group = 0, Width = 0, Height = 0;
        std::vector<PatchCorner> Ctrl;
        std::vector<char> Turned;
        size_t Triangles = 0;   // the triangles it draws
        bool Told = false;      // the source's own rows and points (MapPatchOrder.h), not joined triangles
        bool Divided = false;   // known for the points of a curve the compiler divided (MapPatchOrder.h)
        // that curve's control points where they were found (MapPatchCurve.h), written in the grid's place
        uint32_t CurveWidth = 0, CurveHeight = 0, Smooth = 0;
        std::vector<PatchCorner> Curve;
    };
    struct JoinStats
    {
        size_t Triangles = 0, Degenerate = 0, Components = 0, Clusters = 0,   // (clusters: of components that touch)
                Grids = 0, Points = 0, PointsLeftOut = 0, Single = 0;
    };

    // Tris as grids (each triangle in one of them), on the machine's threads, the same from one run
    // to the next. Tick is told the triangles done; false from it stops the work (JoinPatches false).
    bool JoinPatches(const std::vector<PatchTriangle>& Tris, std::vector<PatchGrid>& Out, JoinStats& Stats,
                     const std::function<bool(size_t Done)>& Tick = {});

    // G turned so that its rows lie as a source's usually do: its texture to the right from row to row and up from
    // point to point, a single cell first with the plain split. The same triangles
    void TurnAsSource(PatchGrid& G);

    // The patches there is room for: Most wanted; Last where more reach than MapRadiantJoin.cpp's Local
    // would be needed, which only that is worth
    struct BridgeRoom
    {
        size_t Most = SIZE_MAX, Last = SIZE_MAX;
    };
    // Grids brought to Room if that can be: narrow ones of one group made one grid, nearest
    // together, by cells without area from one to the next (nothing drawn there, nothing collides). What
    // may be put together spans Reach units, no more than it takes (the game culls a patch as a whole).
    struct BridgeStats
    {
        size_t Before = 0, After = 0, Reach = 0;   // Reach 0: none needed
        size_t Stacked = 0, StackedReach = 0;      // narrow grids in one plane with another layer's (a decal's, its wall's), bridged last; 0: not
    };
    BridgeStats BridgePatches(std::vector<PatchGrid>& Grids, const BridgeRoom& Room);
}
