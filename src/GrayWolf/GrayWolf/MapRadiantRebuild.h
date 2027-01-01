#pragma once

// The compiled world put back as its Radiant source held it (map_surfaces patches), for a game whose
// surfaces tell what they were (MapScene::WorldSurfaces; Black Ops III): each drawn triangle goes to
// the brush side it was cut from, what no side draws is joined into patches (MapRadiantJoin.h) that
// collide as the collision triangles lying on them say, and those collision triangles are not
// written a second time. Measured on zm_factory against the mod tools' own zm_giant.map.

#include "MapPatchOrder.h"
#include "MapRadiantJoin.h"
#include "MapRadiantTextures.h"
#include "MapScene.h"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace Maps
{
    // What a patch is written with, its shape aside
    struct PatchLook
    {
        std::string Material, Contents, DecalLayer;   // the contents line's words ("" no line), the decal layer ("" none)
        auto operator<=>(const PatchLook&) const = default;
    };

    struct RebuildStats
    {
        size_t SidesDropped = 0, BrushesKeptWhole = 0;   // planes left out of the brushes; brushes whose size would have moved
        size_t Faces = 0, FacesDrawn = 0;
        size_t FacesTied = 0;   // of those drawn, as near two base planes to a millionth: Radiant may take the other's axes
        size_t FacesOthers = 0;   // left a tool: other sides draw more of the face than was left for it
        size_t FacesShared = 0;   // left a tool: patches will lie on the face, drawn twice there it stops cod2map
        size_t BrushesUncollided = 0;                    // brushes the clip map does not hold, closed again from their drawn faces
        size_t OnBrushes = 0, Cut = 0, OnPatches = 0;    // drawn triangles: wholly on brush sides, in part, on none
        size_t CollisionOnPatches = 0, CollisionLeft = 0;
        size_t CollidesBetween = 0;   // drawn triangles found under a collision triangle its test points had missed
        size_t DecalsHeaped = 0, DecalsLaid = 0;   // decal triangles over other decals (left to the models), and on the surface itself
        size_t DecalsKnotted = 0, DecalsThinned = 0;   // those left to the models for the points inside them; those laid, once thinned
        size_t CollidesNot = 0;   // drawn triangles whose surface says they collide, on no collision triangle: written nonColliding
        OrderStats Order;
        size_t Curves = 0;   // the patches written as the curves they were divided from   // the patches read back from the clip map's order
        JoinStats Join;
        BridgeStats Bridges;
        size_t ConesLeft = 0;   // brushes nothing collides with left as patches: cod2map refuses their shape
    };

    class WorldRebuild
    {
    public:
        using V3 = std::array<double, 3>;
        using Progress = std::function<bool(size_t Done)>;

        // whether Scene tells enough of its world for it
        static bool Can(const MapScene& Scene) { return !Scene.WorldSurfaces.empty(); }
        // what surface Surf's triangle K of Object was, null: not told (written as before)
        static const WorldSurface* Told(const MapScene& Scene, const Surface& S, size_t K);

        explicit WorldRebuild(const MapScene& Scene);

        // The brushes without the planes that bound nothing of them or cut off less than 1/25 of a unit
        // (the compiler's box and its bevels); one as it is when its bounds would move by more than a unit
        std::vector<Brush> Clean(const std::vector<Brush>& Brushes, RebuildStats& Stats) const;

        // How a brush of these contents is written: drawn (its sides' materials, caulk where nothing is
        // drawn; its contents line) or a tool (each side's name)
        static bool Drawn(uint32_t Contents);
        static std::string ContentsLine(uint32_t Contents);
        std::string Tool(const Brush& B, const BrushSide& S) const;   // "" none known

        // A side's face that may be drawn: its polygon on N . p = D, the normal read back from its text
        struct Face
        {
            std::vector<V3> Points;
            V3 N, Read;
            double D;
        };
        // Each face's material and projection (Material empty: not drawn): of the sides that could draw
        // a triangle, the one it fills most of. What they draw is cut from Drawn's triangles.
        bool Texture(DrawnWorld& Drawn, const std::vector<Face>& Faces, std::vector<SideTexture>& Out, RadiantTextureStats& Counts,
                     RebuildStats& Stats, const Progress& Tick);

        // The brushes nothing collides with (the source's "contents nonColliding"), which the clip map does
        // not keep: flat faces left that meet in one convex solid, closed by its bounds, when they fill
        // the sides they lie on; three planes at least (two could be any depth). To give to Texture next.
        std::vector<Brush> Uncollided(const DrawnWorld::SkipTest& Skip, RebuildStats& Stats) const;

        // The world's drawn triangles left, as patches; the collision triangles they stand for taken out
        // of Triangles and Materials (Collision's). The triangles so written are Taken in Drawn when
        // there are Most patches at most. The decals over other decals are not (MapCompile/MapRadiantDecals.h): Heaped.
        bool Patches(DrawnWorld& Drawn, const DrawnWorld::SkipTest& Skip, std::vector<uint32_t>& Triangles, std::vector<uint32_t>& Materials,
                     size_t Most, const BridgeRoom& Room, std::vector<PatchGrid>& Out, std::vector<PatchLook>& Looks, RebuildStats& Stats, const Progress& Tick);

        // how high in its heap a decal's triangle left out of the patches lies, 0: not one
        int Heaped(size_t Object, size_t Surface, size_t K) const
        {
            const auto It = Heaps.find({ (uint32_t)Object, (uint32_t)Surface, (uint32_t)K });
            return It == Heaps.end() ? 0 : It->second;
        }

    private:
        const MapScene& Scene;
        std::map<std::array<uint32_t, 3>, int> Heaps;
        std::map<std::pair<uint32_t, uint32_t>, std::string> Tools;   // surface flags, contents -> the clip map's tool material
        std::map<std::array<uint32_t, 3>, std::vector<std::vector<V3>>> Left;   // object, surface, triangle -> what no side draws of it
    };

    // A drawn triangle (indices 3K..) as a joiner's, turned to face the way it is drawn
    PatchTriangle DrawnPatch(const Surface& S, size_t K, bool Weights, uint32_t Group);
}
