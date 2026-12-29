#pragma once

// The drawn world's materials on the Radiant export's brushes (MapRadiantWriter.h): a brush side
// lying on drawn triangles (the world's for a world brush, its brush model's for a brush
// entity's) takes the material covering most of its face, its texture projection fitted to their
// UVs; the triangles its face covers whole are not written again. Projection of "<material> W H Sx Sy R 0": Quake 3's base axes for the plane,
// turned R degrees, u = (p . s - Sx) / W, v = (p . t - Sy) / H (measured on World at War's
// mp_castle, mod tools source against the compiled zone).

#include "MapScene.h"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Maps
{
    struct RadiantTextureStats
    {
        size_t Sides = 0;            // sides of solid brushes looked at
        size_t SidesTextured = 0;    // given a drawn material
        size_t SidesSplit = 0;       // of those, a second material over 5% of the drawn area on the face
        size_t SidesNoFit = 0;       // drawn triangles on the face, no projection fitted (degenerate UVs)
        size_t SidesMixedMaps = 0;   // the material's triangles on the face mapped two ways (over 5% of its area not the fitted way)
        size_t SidesUvMissed = 0;    // fitted, but missing the drawn UVs by more than MaxUvError: left a tool
        size_t SidesUndrawn = 0;     // over 5% of the face neither drawn the fitted way nor inside another brush: left a tool
        size_t BrushesTextured = 0;  // brushes with at least one textured side
        // a fitted side's largest UV error at its drawn vertices, as written (one repeat = 1)
        size_t UvExact = 0, UvBelow1e3 = 0, UvBelow1e2 = 0, UvBelow1e1 = 0, UvAbove = 0;
        double UvErrorSum = 0;
        size_t TrianglesDrawn = 0, TrianglesRemoved = 0;
        size_t TrianglesColoured = 0;   // drawn with vertex colours (a tint, an alpha fade; MapScene's Tint) no brush side carries: left out of the matching
        // the matched triangles' farthest vertex from the side's plane: 0, below 1e-3, 1e-2, the tolerance (what the tolerance rests on)
        size_t Distance[4] = { 0, 0, 0, 0 };
        // the share of a textured side's face its drawn triangles cover: below 10%, 50%, 90%, the rest
        size_t Coverage[4] = { 0, 0, 0, 0 };
    };

    // a tool material's name (lower case): caulk, clip, trigger, sky, ...
    bool RadiantTool(const std::string& Lower);
    // a material only the shadows draw (BO1's shadowcaster, its texture the word SHADOW): no surface
    bool ShadowCaster(const std::string& Material);
    // a material drawing the source's sky (its technique set "wc_sky": BO1's sky_day, a box around
    // the level): no surface, the target draws its own sky (as a lit box BO1 mp_firingrange's, 5760
    // units up, kept the sun off the level's light bake)
    bool SourceSky(const MapScene& Scene, const std::string& Material);
    // a drawn surface the Radiant source leaves out (ShadowCaster, SourceSky)
    inline bool NoSurface(const MapScene& Scene, const std::string& Material) { return ShadowCaster(Material) || SourceSky(Scene, Material); }
    // Quake 3's texture axes (s, t) of a plane of normal N, as Radiant projects onto it
    void RadiantBaseAxes(const std::array<double, 3>& N, std::array<double, 3>& S, std::array<double, 3>& T);

    // A side's material and texture projection
    struct SideTexture
    {
        std::string Material;   // the scene material's name
        double Width = 64, Height = 64, ShiftX = 0, ShiftY = 0, Rotation = 0;
        double UvError = 0;     // the largest UV error at the drawn vertices
    };

    class DrawnWorld
    {
    public:
        using V3 = std::array<double, 3>;

        // Scene.Objects' drawn triangles, tool materials and vertex-coloured triangles left out
        // (counted in Stats), and those Skip (when given) tells (object, surface, triangle)
        using SkipTest = std::function<bool(size_t Object, size_t Surf, size_t K)>;
        DrawnWorld(const MapScene& Scene, RadiantTextureStats& Stats, const SkipTest& Skip = nullptr);

        // whose a mesh is: 0 the world's, N brush model N's ("brushmodel_<N>")
        static uint32_t Owner(const std::string& MeshName);

        // Face: a side's polygon (counter-clockwise seen from outside) on N . p = D (N unit, out
        // of the brush); Written: the normal Radiant reads back (it picks the base axes). True
        // when drawn triangles cover enough of the face: Out the material covering most of it,
        // its projection fitted to their UVs; the face's whole triangles of it marked removed.
        // Only the triangles of Owner's meshes are looked at. Hidden (when given) tells a point
        // inside another brush: the part of a face it hides needs no drawn triangle.
        // Several threads may texture faces at once, each with its own Scratch (none: the
        // world's own, one thread at a time).
        using HiddenTest = std::function<bool(const V3&)>;
        struct Scratch
        {
            std::vector<uint32_t> Stamp;   // the query that last looked at each triangle
            uint32_t Query = 0;
        };
        bool Texture(const std::vector<V3>& Face, const V3& N, double D, const V3& Written, uint32_t Owner, const HiddenTest* Hidden,
                     SideTexture& Out, RadiantTextureStats& Stats, Scratch* Mine = nullptr);

        // whether triangle K (indices 3K..3K+2) of Scene.Objects[Object].Surfaces[Surf] is drawn by a brush
        bool Removed(size_t Object, size_t Surf, size_t K) const;
        // triangle K of that surface written otherwise (MapRadiantRebuild.h): Removed from then on
        void Take(size_t Object, size_t Surf, size_t K) { Gone[Object][Surf][K] = 1; }
        size_t Count() const { return Tris.size(); }

        // Every material and mapping the drawn triangles on a face have (Texture takes the one
        // covering most of it), each fitted: the part of the face it covers, its triangles
        struct SideFit
        {
            SideTexture Texture;
            double Share = 0;
            std::vector<uint32_t> Triangles;   // by number (Triangle)
            // the other triangles on the face, or so near its plane that a compiler takes them for it: number, area
            std::vector<std::pair<uint32_t, double>> Beside;
        };
        std::vector<SideFit> Fits(const std::vector<V3>& Face, const V3& N, double D, const V3& Written, uint32_t Owner,
                                  RadiantTextureStats& Stats, Scratch& Mine) const;
        // triangle Number's place in the scene, its corners
        struct Place
        {
            uint32_t Object, Surf, K;
            const V3* P;
        };
        Place Triangle(uint32_t Number) const { return { Tris[Number].Object, Tris[Number].Surf, Tris[Number].K, Tris[Number].P }; }

    private:
        struct Tri
        {
            V3 P[3];
            double Uv[3][2];
            V3 N;   // unit, facing as the vertex normals do
            double Area;
            uint32_t Material, Object, Surf, K, Owner;
        };
        // a triangle on a face's plane overlapping it: its area inside it, whole or not
        struct Hit
        {
            uint32_t Tri;
            double Inside;
            bool Whole;
        };
        std::vector<Hit> Meet(const std::vector<V3>& Face, const V3& N, double D, uint32_t Whose, Scratch& Sc, RadiantTextureStats& Stats,
                              double Off) const;   // Off: how far from the plane
        // u = A x + B y + U, v = C x + E y + V on a plane's base axes
        struct UvMap
        {
            double A, B, C, E, U, V;   // U, V: at the face's centre, whole repeats aside
            double Area;
        };
        std::vector<UvMap> GroupMaps(const std::vector<V3>& Face, const std::vector<Hit>& Hits, uint32_t Material, int Sv, int Tv,
                                     std::vector<int>& GroupOf) const;
        bool FitMap(const std::vector<Hit>& Hits, const std::vector<int>& GroupOf, int Main, int Sv, int Tv, SideTexture& Out) const;
        std::vector<Tri> Tris;
        std::vector<std::string> Names;
        std::vector<std::vector<std::vector<char>>> Gone;   // per object, surface, triangle
        // a grid of cells, each holding the triangles facing one way (the axis their normal is
        // closest to) whose bounds reach it: (cell, triangle) sorted, a cell's range by its key
        std::vector<std::pair<uint64_t, uint32_t>> Grid;
        std::unordered_map<uint64_t, std::pair<uint32_t, uint32_t>> Cells;
        std::vector<uint32_t> Large;   // the triangles across too many cells for the grid, in their order
        Scratch Own;
    };

    // Stats' counts added to Into
    void Add(RadiantTextureStats& Into, const RadiantTextureStats& Stats);
}
