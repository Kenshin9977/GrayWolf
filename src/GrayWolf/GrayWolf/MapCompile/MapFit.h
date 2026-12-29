#pragma once

// What of a map the target's compiler (cod2map: graywolf-tools/docs/bo3-modtools-limits.md) takes, and as
// what. The writer (MapRadiantWriter.h) asks, then writes: nothing here writes the .map. Past a limit, what
// a player misses least goes first, told in a warning.

#include "../MapRadiantJoin.h"
#include "../MapRadiantWriter.h"
#include "../RadiantTarget.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Maps
{
    // What becomes of the clip map's brushes
    struct BrushPlan
    {
        std::vector<char> Converted;   // world brushes written as collision patches instead (no plane, no node)
        std::set<size_t> Stripped;     // the brush models left their drawn triangles only
        std::set<const Brush*> Flat;   // kept out of the BSP: clip sides only, untextured
        // what collides besides the clip map's triangles: the converted brushes, or a drawn world without a clip map
        std::vector<std::array<std::array<double, 3>, 3>> Collision;
    };

    struct Placement
    {
        const Instance* I;
        size_t Entries;   // the misc_models it writes
        bool Foliage;
        double Size;      // its largest side, scaled
    };
    // Level 1 leaves the foliage out, 2 the props under SmallProp too; Least: the smallest kept past that
    struct PlacementRule
    {
        int Level = 0;
        double Least = 0;
        bool Keeps(const Placement& P) const { return !(Level >= 1 && P.Foliage) && !(Level >= 2 && P.Size < SmallProp) && !(P.Size < Least); }
    };

    class MapFit
    {
    public:
        using V3 = std::array<double, 3>;
        using Triangle = std::array<V3, 3>;
        // the players' starts, and those grown by the target's margins
        struct PlayArea
        {
            bool Found = false;
            double Lo[3] = { 1e30, 1e30, 1e30 }, Hi[3] = { -1e30, -1e30, -1e30 };
            double StartLo[3] = {}, StartHi[3] = {};
        };

        // Setting: map_fit ("fit" 0.85 of each limit, "strict" 0.7, "off": only told). Target and Stats outlive it
        MapFit(const IRadiantTarget& Target, const std::string& Setting, RadiantStats& Stats);

        // whether the map is fitted to the limits (the target Fits, map_fit not "off")
        bool On() const { return Fitting; }

        // ---- the entities
        void Exploders(std::vector<Entity>& Ents) const;
        const PlayArea& FindPlay(const std::vector<Entity>& Ents);
        // how far from play (0 within it); without starts, from the collision's middle (once PlanBrushes ran)
        double Far(const V3& P) const;
        // of the entities holding brushes, those let go (kept as points)
        std::set<const Entity*> BrushEntities(const std::vector<const Entity*>& Holding) const;

        // ---- the brushes
        // World cut into brushes of few enough sides, in Out (those no cut helps left out); false: all are already
        bool SplitBrushes(const std::vector<Brush>& World, bool Patches, std::vector<Brush>& Out) const;
        bool FewEnough(const Brush& B) const { return B.Sides.size() <= Target.MaxBrushSides(); }
        // World: as split; Worldspawn: its entity, null none; Tool: a side's tool material
        BrushPlan PlanBrushes(const MapScene& Scene, const std::vector<Entity>& Ents, const Entity* Worldspawn, const std::vector<Brush>& World,
                              const std::function<std::string(const Brush& B, const BrushSide& S)>& Tool, bool Patches);
        // all-caulk brushes made clip_full past the corners the compiler takes, whatever map_fit says
        void Caulk(std::vector<PreparedBrush>& Brushes) const;

        // ---- the collision triangles, Tools the number of each one's tool
        void Collision(std::vector<Triangle>& Tris3, std::vector<int>& Tool3) const;
        // whether Count prisms and the clip map's Brushes pass the target's budget of plane slots: patches instead
        bool PrismsPastPlanes(const std::vector<Brush>& Brushes, size_t Count, const std::function<Brush(size_t)>& Prism) const;

        // ---- the drawn world
        // the patches there is room for beside what Stats counts, for every target with the limit; what bridging did
        BridgeRoom Bridges() const;
        void TellBridges() const;
        // whether the blend layers' overlays fit among the materials
        bool RoomForLayers(const MapScene& Scene, size_t Layers) const;
        // the floor triangles (distance from play, key) left to the world's models
        std::unordered_set<uint64_t> Floors(std::vector<std::pair<double, uint64_t>>& All, size_t MostPatches) const;
        // the occluder under floors that are patches. Write counts each brush in Stats before the next is
        // decided (false: not written); Only: the material of all its sides, "" their own
        void OccludeFloors(const std::vector<Triangle>& Floors, const std::string& Under,
                           const std::function<bool(const Brush& B, const std::string& Only)>& Write) const;

        // ---- the placements: from the level asked (map_props), what fits beside EntityNumber entities
        PlacementRule Placements(const std::vector<Placement>& All, int Level, size_t EntityNumber, bool Patches) const;

        // ---- what goes out against the target's hard limits, each one passed a line, whatever map_fit says
        void CheckModel(const std::string& Name, const std::vector<const Surface*>& Surfaces);
        // Out: the whole .map; Named: its materials; EntryNames: the GDT's models, to tell a name given twice
        const std::vector<std::string>& Check(const std::string& Out, size_t EntityNumber, size_t Named, const std::map<std::string, size_t>& EntryNames);

    private:
        V3 PlayMiddle() const;

        const IRadiantTarget& Target;
        const IRadiantTarget::Limits Lim;
        RadiantStats& Stats;
        const bool Off, Strict, Fitting;
        const double Room;   // the share of a limit the map may take
        PlayArea Play;
        V3 Middle = { 0, 0, 0 };
        std::vector<std::string> Over;
    };

    // the draw surfaces the compiler makes of what Stats counts so far
    size_t DrawSurfaces(const RadiantStats& Stats);
    // the sides of Brushes it makes none of
    size_t HiddenSides(const std::vector<PreparedBrush>& Brushes);
}
