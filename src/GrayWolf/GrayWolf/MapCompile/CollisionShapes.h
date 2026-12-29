#pragma once

// Collision triangles and boxes as the shapes the target's compiler takes (MapFit.h): brushes, terrain patches

#include "../MapRadiantGeometry.h"
#include "../MapScene.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace Maps
{
    using RadiantGeometry::V3;

    // A collision triangle as a brush: its face, the face Thick units behind, a side per edge;
    // false for one thinner than 1/20 unit (no face to stand on, its planes would not survive
    // three points)
    bool Prism(const V3 P[3], double Thick, Brush& B);
    // A convex polygon (counter-clockwise around N, on N . p = D) as a brush: its face, the face
    // Thick units behind, a side per edge
    void PolygonPrism(const std::vector<V3>& Loop, const V3& N, double D, double Thick, Brush& B);
    // a box between two corners, all its sides of Material
    Brush BoxBrush(const double* From, const double* To, uint32_t Contents, const std::string& Material);
    // B moved (a brush model's, to where its entity stands): a plane N . p = D by p' = Axis^T p + O is
    // N' = Axis^T N, D' = D + N' . O
    Brush MovedBrush(Brush B, const float* Origin, const float* Axis);

    // Collision triangles merged plane by plane into convex polygons: each grows by the triangles
    // across its edges (sharing both corners, facing the same way within MinDot, their third corner
    // on its plane within Tol) while it stays convex, up to MaxCorners corners, its corners put on
    // its plane. Each polygon its triangles' count;
    // Dropped the triangles a prism would not take (Prism's test: too thin).
    struct Polygon
    {
        std::vector<V3> Loop;
        V3 N;
        double D = 0;
        size_t Triangles = 0;
    };
    std::vector<Polygon> CoplanarPolygons(const std::vector<std::array<V3, 3>>& Tris, size_t& Dropped, double Tol = 0.01, double MinDot = 1.0 - 1e-6);

    // Collision triangles as terrain patches: paired into quads across their longest edge (facing
    // the same way), the quads grown into grids (a cell's right and top neighbours sharing its edges
    // and one another's), MaxCells by MaxCells cells at most. A grid's Ctrl[x][y] (x across its
    // rows, y along them, as the .map writes them: a patch's triangles face along (Ctrl[x + 1][y] -
    // Ctrl[x][y]) x (Ctrl[x][y + 1] - Ctrl[x][y]), as the collision triangles do: the stock
    // prefabs' terrain and clip patches, Black Ops III's traces) and Turned[x][y], the cell from
    // Ctrl[x][y] split from it to Ctrl[x + 1][y + 1] ("f 1") rather than across: each cell the
    // game's two triangles. The triangles no quad takes are left in Rest, a sliver (Sliver, below
    // MinArea) among them.
    struct TerrainGrid
    {
        std::vector<std::vector<V3>> Ctrl;
        std::vector<std::vector<char>> Turned;
    };
    std::vector<TerrainGrid> TerrainGrids(const std::vector<std::array<V3, 3>>& Tris, std::vector<std::array<V3, 3>>& Rest, double MinArea);
    // a triangle cod2map drops from a patch (asserting "tot_faces == triCount", AW): under MinArea
    // square units, or thinner than a tenth of a unit; none when MinArea is 0
    bool Sliver(const V3& A, const V3& B, const V3& C, double MinArea);
}
