#include "stdafx.h"

#include "MapFit.h"

#include "CollisionShapes.h"
#include "MapRadiantCheck.h"
#include "MapRadiantPlanes.h"

#include "../MapLive.h"
#include "../MapMaterials.h"
#include "../MapRadiantGeometry.h"
#include "../MapRadiantTextures.h"
#include "../ParallelFor.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <tuple>

namespace Maps
{
using namespace RadiantGeometry;

namespace
{
    // Brushes whose sides are all caulk made clip_full, the smallest first (they hide the least), until the
    // caulk corners left are Most at most: past it cod2map stops ("Temp vertex limit exceeded for
    // layered geometry", zm_zod), and a clip side is none. How many.
    size_t ThinCaulk(std::vector<PreparedBrush>& Brushes, size_t Most)
    {
        size_t Corners = 0;
        std::vector<std::pair<double, size_t>> Hidden;   // the box's size, brush
        for (size_t I = 0; I < Brushes.size(); I++)
        {
            const PreparedBrush& B = Brushes[I];
            if (!B.Written || B.Faces.empty()) continue;
            bool All = true;
            V3 Lo = { 1e30, 1e30, 1e30 }, Hi = { -1e30, -1e30, -1e30 };
            for (size_t K = 0; K < B.Faces.size(); K++)
            {
                const bool Caulk = !B.Textured[K] && B.Names[K] == "caulk";
                All = All && Caulk;
                if (Caulk) Corners += B.Faces[K].Points.size();
                for (const V3& P : B.Faces[K].Points)
                    for (size_t A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], P[A]), Hi[A] = (std::max)(Hi[A], P[A]);
            }
            if (All) Hidden.emplace_back((Hi[0] - Lo[0]) * (Hi[1] - Lo[1]) * (Hi[2] - Lo[2]), I);
        }
        std::sort(Hidden.begin(), Hidden.end());
        size_t Made = 0;
        for (const auto& [Size, I] : Hidden)
        {
            if (Corners <= Most) break;
            for (std::string& N : Brushes[I].Names) N = "clip_full";
            for (const BrushFace& F : Brushes[I].Faces) Corners -= F.Points.size();
            Made++;
        }
        return Made;
    }

    // B as brushes of Most sides at most that fill it together, cut in two through its middle across the axis
    // that leaves the larger half the fewest sides (BO4's mp_frenetic: a round clip of 87 sides, two of 46);
    // false when no cut helps
    bool SplitManySided(const Brush& B, size_t Most, std::vector<Brush>& Out, int Deep = 0)
    {
        if (B.Sides.size() <= Most)
        {
            Out.push_back(B);
            return true;
        }
        const std::vector<BrushFace> Faces = BrushFaces(B);
        if (Faces.size() < 4 || Deep > 8) return false;
        double Lo[3] = { 1e30, 1e30, 1e30 }, Hi[3] = { -1e30, -1e30, -1e30 };
        for (const BrushFace& F : Faces)
            for (const auto& P : F.Points)
                for (int A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], P[A]), Hi[A] = (std::max)(Hi[A], P[A]);
        Brush Best[2];
        size_t Fewest = Faces.size();
        for (int A = 0; A < 3; A++)
        {
            const double At = std::round((Lo[A] + Hi[A]) / 2);
            if (At <= Lo[A] || At >= Hi[A]) continue;
            Brush Half[2];
            for (int H = 0; H < 2; H++)
            {
                Half[H].Contents = B.Contents;
                BrushSide Cut = B.Sides[Faces[0].Side];
                for (int K = 0; K < 3; K++) Cut.Normal[K] = K == A ? (H ? -1.0f : 1.0f) : 0.0f;
                Cut.Dist = (float)(H ? -At : At);
                // the sides with something of them on this half
                for (const BrushFace& F : Faces)
                    if (std::any_of(F.Points.begin(), F.Points.end(), [&](const auto& P) { return H ? P[A] > At + 0.01 : P[A] < At - 0.01; }))
                        Half[H].Sides.push_back(B.Sides[F.Side]);
                Half[H].Sides.push_back(Cut);
            }
            if (const size_t Sides = (std::max)(Half[0].Sides.size(), Half[1].Sides.size()); Sides < Fewest)
                Fewest = Sides, Best[0] = std::move(Half[0]), Best[1] = std::move(Half[1]);
        }
        return !Best[0].Sides.empty() && SplitManySided(Best[0], Most, Out, Deep + 1) && SplitManySided(Best[1], Most, Out, Deep + 1);
    }

    // Boxes under floor triangles: the plane split in square cells, the triangles clipped to each;
    // per cell and layer of floor a box two units deep, its top a unit under the layer's lowest point
    // (a whole unit, so that flat floors give equal tops), equal tops merged into rectangles along
    // x then y. Cells of Finest units, twice as wide until at most Most boxes; still too many at
    // Coarsest, those farthest from play (Far) left out.
    struct FloorBoxing
    {
        static constexpr double Finest = 16.0, Coarsest = 4096.0;
        double Cell = Finest;
        std::vector<std::array<double, 6>> Boxes;   // low corner, high corner
        size_t LeftOut = 0;
    };
    FloorBoxing FloorBoxes(const std::vector<std::array<V3, 3>>& Tris, double Most, const std::function<double(const V3&)>& Far, const V3& Mid)
    {
        FloorBoxing R;
        for (R.Cell = FloorBoxing::Finest;; R.Cell *= 2)
        {
            const double C = R.Cell;
            std::map<std::pair<int64_t, int64_t>, std::vector<std::array<double, 3>>> Parts;   // cell -> the triangles' parts in it: lowest z, highest z, area
            for (const auto& T : Tris)
            {
                double Lo[3] = { 1e300, 1e300, 1e300 }, Hi[2] = { -1e300, -1e300 };
                for (const V3& P : T)
                {
                    for (int A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], P[A]);
                    for (int A = 0; A < 2; A++) Hi[A] = (std::max)(Hi[A], P[A]);
                }
                // the cells the triangle itself covers (clipped to each, xy), each its part's lowest z
                for (int64_t X = (int64_t)std::floor(Lo[0] / C); X <= (int64_t)std::floor(Hi[0] / C); X++)
                    for (int64_t Y = (int64_t)std::floor(Lo[1] / C); Y <= (int64_t)std::floor(Hi[1] / C); Y++)
                    {
                        std::vector<V3> Poly(T.begin(), T.end());
                        const double Bound[4] = { X * C, (X + 1) * C, Y * C, (Y + 1) * C };
                        for (int E = 0; E < 4 && Poly.size() >= 3; E++)
                        {
                            const int A = E / 2;
                            const double Edge = Bound[E], Sign = E % 2 ? -1.0 : 1.0;   // keep Sign * (p[A] - Edge) >= 0
                            std::vector<V3> Next;
                            for (size_t I = 0; I < Poly.size(); I++)
                            {
                                const V3& P = Poly[I];
                                const V3& Q = Poly[(I + 1) % Poly.size()];
                                const double Dp = Sign * (P[A] - Edge), Dq = Sign * (Q[A] - Edge);
                                if (Dp >= 0) Next.push_back(P);
                                if ((Dp >= 0) != (Dq >= 0)) Next.push_back(Add(P, Mul(Sub(Q, P), Dp / (Dp - Dq))));
                            }
                            Poly = std::move(Next);
                        }
                        if (Poly.size() < 3) continue;
                        double Area = 0, Z = 1e300, Zh = -1e300;
                        for (size_t I = 0; I < Poly.size(); I++)
                        {
                            const V3& P = Poly[I];
                            const V3& Q = Poly[(I + 1) % Poly.size()];
                            Area += P[0] * Q[1] - Q[0] * P[1];
                            Z = (std::min)(Z, P[2]), Zh = (std::max)(Zh, P[2]);
                        }
                        if (std::abs(Area) < 1e-3) continue;
                        Parts[{ X, Y }].push_back({ Z, Zh, std::abs(Area) / 2 });
                    }
            }
            // by top, then row (y), then x: runs along x, then runs stacked along y
            std::map<int64_t, std::map<int64_t, std::vector<int64_t>>> ByTop;
            // a cell's parts in layers (one starting more than Gap over the highest of the one under it):
            // the lowest layer a box, a higher one only when its parts fill the cell (a box over the
            // open edge of a raised floor would lid the floor under it)
            constexpr double Gap = 8.0;
            for (auto& [Cell, Of] : Parts)
            {
                std::sort(Of.begin(), Of.end());
                double Low = Of[0][0], High = Of[0][1], Area = 0;
                bool Lowest = true;
                const auto Flush = [&]() {
                    if (Lowest || Area >= 0.98 * C * C) ByTop[(int64_t)std::floor(Low) - 1][Cell.second].push_back(Cell.first);
                    Lowest = false;
                };
                for (const auto& P : Of)
                {
                    if (P[0] > High + Gap)
                    {
                        Flush();
                        Low = P[0], High = P[1], Area = 0;
                    }
                    High = (std::max)(High, P[1]);
                    Area += P[2];
                }
                Flush();
            }
            R.Boxes.clear();
            for (auto& [Top, Rows] : ByTop)
            {
                struct Run { int64_t X0, X1, Y0, Y1; };
                std::vector<Run> Open, Done;
                int64_t LastY = 0;
                bool First = true;
                for (auto& [Y, Xs] : Rows)
                {
                    std::sort(Xs.begin(), Xs.end());
                    std::vector<std::pair<int64_t, int64_t>> Runs;
                    for (const int64_t X : Xs)
                        if (!Runs.empty() && Runs.back().second + 1 == X) Runs.back().second = X;
                        else Runs.push_back({ X, X });
                    std::vector<Run> Next;
                    for (const auto& [X0, X1] : Runs)
                    {
                        bool Grown = false;
                        if (!First && LastY + 1 == Y)
                            for (auto& O : Open)
                                if (O.X0 == X0 && O.X1 == X1 && O.Y1 == LastY)
                                {
                                    Next.push_back({ X0, X1, O.Y0, Y });
                                    O.Y1 = INT64_MIN;   // taken
                                    Grown = true;
                                    break;
                                }
                        if (!Grown) Next.push_back({ X0, X1, Y, Y });
                    }
                    for (const Run& O : Open)
                        if (O.Y1 != INT64_MIN) Done.push_back(O);
                    Open = std::move(Next);
                    LastY = Y;
                    First = false;
                }
                Done.insert(Done.end(), Open.begin(), Open.end());
                for (const Run& B : Done)
                    R.Boxes.push_back({ B.X0 * C, B.Y0 * C, (double)Top - 2, (B.X1 + 1) * C, (B.Y1 + 1) * C, (double)Top });
            }
            size_t InPlay = 0;
            for (const auto& B : R.Boxes) InPlay += Far(V3{ (B[0] + B[3]) / 2, (B[1] + B[4]) / 2, B[5] }) <= 0;
            if ((double)InPlay <= Most || R.Cell >= FloorBoxing::Coarsest) break;
        }
        if ((double)R.Boxes.size() > Most)
        {
            const size_t Keep = Most > 0 ? (size_t)Most : 0;
            std::vector<std::tuple<double, double, size_t>> Order;
            for (size_t I = 0; I < R.Boxes.size(); I++)
            {
                const auto& B = R.Boxes[I];
                const V3 C = { (B[0] + B[3]) / 2, (B[1] + B[4]) / 2, B[5] };
                Order.push_back({ Far(C), Length(Sub(C, Mid)), I });
            }
            std::stable_sort(Order.begin(), Order.end());
            std::vector<std::array<double, 6>> Kept;
            for (size_t I = 0; I < Keep && I < Order.size(); I++) Kept.push_back(R.Boxes[std::get<2>(Order[I])]);
            R.LeftOut = R.Boxes.size() - Kept.size();
            R.Boxes = std::move(Kept);
        }
        return R;
    }
}

// the draw surfaces cod2map makes of what is written so far: one a brush side and one a patch
// (MAX_MAP_DRAW_SURFS; measured on MW4's mp_rex_rm_shipment: 275098 patches with 16000 floor
// boxes past it, 13500 not, a box's sides all counting whatever their tool)
size_t DrawSurfaces(const RadiantStats& Stats)
{
    return Stats.Patches + Stats.OverlayPatches[0] + Stats.OverlayPatches[1] + Stats.OverlayPatches[2] + Stats.TerrainPatches +
           Stats.CollisionPatches + Stats.Faces - Stats.SidesHidden;
}

// The sides of Brushes that make no draw surface: those that lie wholly on one side of another facing
// them (cod2map cuts them away; one only several together hide is not told: on zm_zod 8600 to these
// 76300), and a clip brush's, which hide none, where an umbra_volume brush keeps the BSP to the sky
// (measured so: zm_zod's brushes take 263000 to 293000 surfaces, and 156000 clip sides more still
// compile; without that brush such a map stops at MAX_MAP_NODES first).
size_t HiddenSides(const std::vector<PreparedBrush>& Brushes)
{
    struct Side
    {
        size_t Brush;
        const std::vector<V3>* Points;
        V3 Normal, Lo, Hi;
    };
    constexpr double Near = 0.05;
    size_t Count = 0;
    std::map<std::array<int64_t, 4>, std::array<std::vector<Side>, 2>> Planes;   // the sides of a plane, by the way they face
    for (size_t I = 0; I < Brushes.size(); I++)
    {
        const PreparedBrush& B = Brushes[I];
        if (!B.Written) continue;
        bool Clip = true;
        for (size_t K = 0; K < B.Names.size(); K++) Clip = Clip && !B.Textured[K] && B.Names[K] != "caulk";
        if (Clip)
        {
            Count += B.Faces.size();
            continue;
        }
        for (const BrushFace& F : B.Faces)
        {
            if (F.Points.size() < 3) continue;
            Side S{ I, &F.Points, { 0, 0, 0 }, F.Points[0], F.Points[0] };
            for (size_t J = 1; J + 1 < F.Points.size(); J++)
                S.Normal = Add(S.Normal, Cross(Sub(F.Points[J], F.Points[0]), Sub(F.Points[J + 1], F.Points[0])));
            const double L = Length(S.Normal);
            if (L < 1e-9) continue;
            S.Normal = Mul(S.Normal, 1.0 / L);
            for (const V3& P : F.Points)
                for (int A = 0; A < 3; A++) S.Lo[A] = (std::min)(S.Lo[A], P[A]), S.Hi[A] = (std::max)(S.Hi[A], P[A]);
            int Axis = 0;
            for (int A = 1; A < 3; A++)
                if (std::fabs(S.Normal[A]) > std::fabs(S.Normal[Axis]) + 1e-6) Axis = A;
            const double Way = S.Normal[Axis] > 0 ? 1 : -1;
            const std::array<int64_t, 4> Key{ std::llround(S.Normal[0] * Way * 200), std::llround(S.Normal[1] * Way * 200), std::llround(S.Normal[2] * Way * 200),
                                              std::llround(Dot(S.Normal, F.Points[0]) * Way * 4) };
            Planes[Key][Way > 0].push_back(S);
        }
    }
    const auto On = [](const Side& S, const Side& Over) {   // S wholly on Over
        for (int A = 0; A < 3; A++)
            if (S.Lo[A] < Over.Lo[A] - Near || S.Hi[A] > Over.Hi[A] + Near) return false;
        const std::vector<V3>& Q = *Over.Points;
        for (size_t J = 0; J < Q.size(); J++)
        {
            V3 In = Cross(Over.Normal, Sub(Q[(J + 1) % Q.size()], Q[J]));
            const double L = Length(In);
            if (L < 1e-9) continue;
            In = Mul(In, 1.0 / L);
            for (const V3& P : *S.Points)
                if (Dot(In, Sub(P, Q[J])) < -Near) return false;
        }
        return true;
    };
    for (auto& [Key, Ways] : Planes)
        for (int W = 0; W < 2; W++)
        {
            // (by where they start: only those that start before a side can hold it)
            std::vector<Side>& Over = Ways[1 - W];
            std::sort(Over.begin(), Over.end(), [](const Side& A, const Side& B) { return A.Lo[0] < B.Lo[0]; });
            for (const Side& S : Ways[W])
                for (const Side& O : Over)
                {
                    if (O.Lo[0] > S.Lo[0] + Near) break;
                    if (O.Brush == S.Brush || !On(S, O)) continue;
                    Count++;
                    break;
                }
        }
    return Count;
}

MapFit::MapFit(const IRadiantTarget& Of, const std::string& Setting, RadiantStats& S)
    : Target(Of), Lim(Of.HardLimits()), Stats(S), Off(Setting == "off"), Strict(Setting == "strict"), Fitting(Of.Fits() && !Off), Room(Strict ? 0.7 : 0.85)
{
}

BridgeRoom MapFit::Bridges() const
{
    const auto Left = [&](double Share) {
        const double Surfaces = Share * (double)Target.HardLimits().DrawSurfaces;
        return Off || Surfaces == 0 ? SIZE_MAX : (size_t)(std::max)(0.0, Surfaces - (double)DrawSurfaces(Stats));
    };
    return BridgeRoom{ Left(Room), Left((1 + Room) / 2) };
}

void MapFit::TellBridges() const
{
    const BridgeStats& B = Stats.Rebuild.Bridges;
    if (!B.Reach) return;
    Stats.Warnings.push_back("the world's patches bridged: " + std::to_string(B.Before) + " made " + std::to_string(B.After) +
                             " by cells without area between pieces of one material up to " + std::to_string(B.Reach) + " units apart (" +
                             std::to_string(Stats.Faces - Stats.SidesHidden) + " brush sides that count; cod2map's MAX_MAP_DRAW_SURFS: " +
                             std::to_string(Target.HardLimits().DrawSurfaces) + ")");
}

void MapFit::Exploders(std::vector<Entity>& Ents) const
{
    // Radiant's 256 exploders ("This map will fail to link"): past Room of them, the exploders of
    // the highest numbers let go (their entities kept, without "script_exploder")
    if (const size_t Most = (size_t)(Room * Target.HardLimits().Exploders); Fitting && Most)
    {
        std::set<std::pair<long long, std::string>> Numbers;   // by number, then name
        for (const Entity& E : Ents)
            if (const auto X = E.find("script_exploder"); X != E.end()) Numbers.insert({ std::atoll(X->second.c_str()), X->second });
        if (Numbers.size() > Most)
        {
            std::set<std::string> Kept;
            for (const auto& [N, Name] : Numbers)
                if (Kept.size() < Most) Kept.insert(Name);
            for (Entity& E : Ents)
                if (const auto X = E.find("script_exploder"); X != E.end() && !Kept.count(X->second)) E.erase(X);
            Stats.ExplodersDropped = Numbers.size() - Kept.size();
            Stats.Warnings.push_back(std::to_string(Numbers.size()) + " exploders, the " + std::to_string(Stats.ExplodersDropped) +
                                     " of the highest numbers let go (Radiant: 256 at most or the map fails to link)");
        }
    }
}

const MapFit::PlayArea& MapFit::FindPlay(const std::vector<Entity>& Ents)
{
    for (const Entity& E : Ents)
    {
        const auto Class = E.find("classname");
        if (Class == E.end()) continue;
        const std::string& C = Class->second;
        float O[3];
        if (!(C.rfind("info_player_start", 0) == 0 || (C.rfind("mp_", 0) == 0 && C.find("spawn") != std::string::npos)) || !EntityFloats(E, "origin", O, 3))
            continue;
        Play.Found = true;
        for (int A = 0; A < 3; A++) Play.Lo[A] = (std::min)(Play.Lo[A], (double)O[A]), Play.Hi[A] = (std::max)(Play.Hi[A], (double)O[A]);
    }
    for (int A = 0; A < 3; A++) Play.StartLo[A] = Play.Lo[A], Play.StartHi[A] = Play.Hi[A];
    for (int A = 0; A < 3; A++)
    {
        const double Margin = A < 2 ? Target.PlayMargin().Across : Target.PlayMargin().Up;
        Play.Lo[A] -= Margin, Play.Hi[A] += Margin;
    }
    return Play;
}

double MapFit::Far(const V3& P) const
{
    if (!Play.Found) return Length(Sub(P, Middle));
    double D2 = 0;
    for (int A = 0; A < 3; A++)
    {
        const double D = P[A] < Play.Lo[A] ? Play.Lo[A] - P[A] : P[A] > Play.Hi[A] ? P[A] - Play.Hi[A] : 0.0;
        D2 += D * D;
    }
    return std::sqrt(D2);
}

MapFit::V3 MapFit::PlayMiddle() const
{
    return Play.Found ? V3{ (Play.Lo[0] + Play.Hi[0]) / 2, (Play.Lo[1] + Play.Hi[1]) / 2, (Play.Lo[2] + Play.Hi[2]) / 2 } : Middle;
}

bool MapFit::RoomForLayers(const MapScene& Scene, size_t Layers) const
{
    // MAX_MAP_MATERIALS (11776) and the linker's 65536 assets of a fast file (a material about four:
    // itself, its images): the materials the map may name (the world's and the models', the
    // overlays'); past Room, the overlays (the blend layers drawn over the world) left out first
    if (!Fitting) return true;
    std::set<std::string> Named;
    for (const Mesh& M : Scene.Objects)
        for (const Surface& S : M.Surfaces) Named.insert(S.Material);
    for (const auto& [Name, Model] : Scene.Models)
        for (const Surface& S : Model.Surfaces) Named.insert(S.Material);
    const double Most = (std::min)(Room * Target.HardLimits().Materials, Room * Target.HardLimits().Assets / 4.0);
    if ((double)(Named.size() + Layers) > Most && Layers)
    {
        Stats.Warnings.push_back(std::to_string(Named.size()) + " materials and " + std::to_string(Layers) +
                                 " blend layers: the layers left out (Black Ops III's tools: " + std::to_string(Target.HardLimits().Materials) +
                                 " materials, " + std::to_string(Target.HardLimits().Assets) + " assets in a fast file)");
        return false;
    }
    return true;
}

bool MapFit::SplitBrushes(const std::vector<Brush>& World, bool Patches, std::vector<Brush>& Out) const
{
    const size_t Most = Patches ? (std::min)(Target.MaxBrushSides(), (size_t)60) : Target.MaxBrushSides();
    if (std::none_of(World.begin(), World.end(), [Most](const Brush& B) { return B.Sides.size() > Most; })) return false;
    for (const Brush& B : World)
        if (std::vector<Brush> Parts; SplitManySided(B, Most, Parts)) Out.insert(Out.end(), Parts.begin(), Parts.end());
        else Stats.BrushesManySided++;
    return true;
}

BrushPlan MapFit::PlanBrushes(const MapScene& Scene, const std::vector<Entity>& Ents, const Entity* Worldspawn, const std::vector<Brush>& World,
                              const std::function<std::string(const Brush& B, const BrushSide& S)>& Tool, bool Patches)
{
    if (!Play.Found && !Scene.Collision.Vertices.empty())
    {
        const auto& Cv = Scene.Collision.Vertices;
        for (size_t I = 0; I + 2 < Cv.size(); I += 3)
            for (int A = 0; A < 3; A++) Middle[A] += Cv[I + A] / (double)(Cv.size() / 3);
    }
    // the brush models the entities name, with their brushes of few enough sides
    std::vector<size_t> ModelsNamed;
    {
        std::set<size_t> Seen;
        for (const Entity& E : Ents)
        {
            const auto Model = E.find("model");
            if (&E == Worldspawn || Model == E.end() || Model->second.empty() || Model->second[0] != '*') continue;
            const size_t N = (size_t)std::strtoul(Model->second.c_str() + 1, nullptr, 10);
            if (N < Scene.Collision.Models.size() && !Scene.Collision.Models[N].empty() && Seen.insert(N).second) ModelsNamed.push_back(N);
        }
    }
    // each brush's planes as cod2map makes them (MapRadiantPlanes.h); the world's, then the models'
    // (where they stand), then the triggers'
    struct Pooled
    {
        const Brush* B = nullptr;
        size_t Model = 0;   // 0: the world's
        V3 Centre = { 0, 0, 0 };
        CompilerBrush Planes;
    };
    std::vector<Pooled> Pool;
    for (const Brush& B : World) Pool.push_back({ &B, 0 });
    // where each brush model stands (its entity's origin, then its axis): its brushes are counted as
    // written there
    std::map<size_t, std::array<float, 12>> ModelPlace;
    for (const Entity& E : Ents)
        if (const auto M = E.find("model"); M != E.end() && !M->second.empty() && M->second[0] == '*')
        {
            float O[3] = { 0, 0, 0 }, Ang[3] = { 0, 0, 0 }, Axis[9];
            EntityFloats(E, "origin", O, 3);
            EntityFloats(E, "angles", Ang, 3);
            AnglesToAxis(Ang, Axis);
            std::array<float, 12> P;
            for (int K = 0; K < 3; K++) P[K] = O[K];
            for (int K = 0; K < 9; K++) P[3 + K] = Axis[K];
            ModelPlace.try_emplace((size_t)std::strtoul(M->second.c_str() + 1, nullptr, 10), P);
        }
    for (const size_t N : ModelsNamed)
        for (const Brush& B : Scene.Collision.Models[N])
            if (FewEnough(B)) Pool.push_back({ &B, N });
    const size_t Movable = Pool.size();
    for (const auto& Volumes : Scene.Collision.Triggers)
        for (const Brush& B : Volumes)
            if (FewEnough(B)) Pool.push_back({ &B, (size_t)-1 });
    {
        struct None {};
        ParallelFor<None>(Pool.size(), 64, [&](size_t I, None&) {
            const auto At = ModelPlace.find(Pool[I].Model);
            const Brush Moved = Pool[I].Model && At != ModelPlace.end() ? MovedBrush(*Pool[I].B, At->second.data(), At->second.data() + 3) : *Pool[I].B;
            Pool[I].Planes = CompilerPlanes(Moved);
            const std::vector<BrushFace> Faces = BrushFaces(Moved);
            size_t N = 0;
            for (const BrushFace& F : Faces)
                for (const V3& P : F.Points) Pool[I].Centre = Add(Pool[I].Centre, P), N++;
            if (N) Pool[I].Centre = Mul(Pool[I].Centre, 1.0 / (double)N);
        });
    }
    // Converted: world brushes written as collision patches instead (no plane, no node);
    // Stripped: brush models left their drawn triangles only
    BrushPlan Plan;
    Plan.Converted.assign(World.size(), 0);
    std::vector<char>& Converted = Plan.Converted;
    std::set<size_t>& Stripped = Plan.Stripped;
    const auto Count = [&]() {
        // a brush model's brushes are planes twice to cod2map: as written (where it stands) and
        // found again at its origin (0x1400a45c0)
        std::vector<const CompilerBrush*> Kept;
        std::vector<CompilerPlane> Again;
        for (size_t I = 0; I < Pool.size(); I++)
        {
            if (I < Converted.size() ? Converted[I] : Stripped.count(Pool[I].Model) != 0) continue;
            Kept.push_back(&Pool[I].Planes);
            if (const auto At = ModelPlace.find(Pool[I].Model); I >= Converted.size() && At != ModelPlace.end())
                for (const auto* List : { &Pool[I].Planes.Sides, &Pool[I].Planes.Bevels })
                    for (CompilerPlane P : *List)
                    {
                        P.D -= P.N[0] * At->second[0] + P.N[1] * At->second[1] + P.N[2] * At->second[2];
                        Again.push_back(P);
                    }
        }
        return CountPlanes(Kept, Again);
    };
    // the count planned here runs about 6 % under the .map's (the points written on a grid, the
    // triggers counted as they stand): planned counts taken 10 % higher
    constexpr double Planned = 1.1;
    const double BrushRoom = Patches && !Strict ? 0.97 : Room;   // counted, not estimated
    const auto OverPlanes = [&](const PlaneCount& C) {
        return Fitting && ((double)C.Slots * Planned > Room * Lim.PlaneSlots || (double)C.SidePlanes * Planned > Room * 0x20000 ||
                           (double)C.Brushes + 6 > BrushRoom * Lim.Brushes || (double)C.CollisionSides * Planned > Room * Lim.BrushSides);
    };
    PlaneCount Planes = Count();
    const PlaneCount PlanesBefore = Planes;
    {
        // the world's brushes by distance from play, farthest first (those outside it, then those
        // inside), a twentieth of the world at a time; then, last, the brush models (most planes
        // first): doors, lifts and movers keep their collision while the world can give
        std::vector<size_t> Outside, Inside;
        for (size_t I = 0; I < Converted.size(); I++) (Far(Pool[I].Centre) > 0 ? Outside : Inside).push_back(I);
        const auto Farthest = [&](std::vector<size_t>& L, bool FromMiddle) {
            const V3 Mid = PlayMiddle();
            std::stable_sort(L.begin(), L.end(), [&](size_t A, size_t B) {
                const double Da = FromMiddle ? Length(Sub(Pool[A].Centre, Mid)) : Far(Pool[A].Centre);
                const double Db = FromMiddle ? Length(Sub(Pool[B].Centre, Mid)) : Far(Pool[B].Centre);
                return Da > Db;
            });
        };
        const size_t Step = (std::max)((size_t)1, Converted.size() / 20);
        const auto Convert = [&](std::vector<size_t>& L) {
            for (size_t At = 0; At < L.size() && OverPlanes(Planes);)
            {
                for (const size_t End = (std::min)(L.size(), At + Step); At < End; At++) Converted[L[At]] = 1;
                Planes = Count();
            }
        };
        if (OverPlanes(Planes))
        {
            Farthest(Outside, false);
            Convert(Outside);
        }
        if (OverPlanes(Planes))
        {
            Farthest(Inside, true);
            Convert(Inside);
        }
        if (OverPlanes(Planes))
        {
            std::vector<std::pair<size_t, size_t>> Own;   // a model's own slots, the model
            for (const size_t N : ModelsNamed)
            {
                std::vector<const CompilerBrush*> Of;
                for (size_t I = Converted.size(); I < Movable; I++)
                    if (Pool[I].Model == N) Of.push_back(&Pool[I].Planes);
                Own.push_back({ CountPlanes(Of).Slots, N });
            }
            std::stable_sort(Own.begin(), Own.end(), [](const auto& A, const auto& B) { return A.first > B.first; });
            for (const auto& [Taken, N] : Own)
            {
                if (!OverPlanes(Planes)) break;
                Stripped.insert(N);
                Stats.BrushesOverBudget += Scene.Collision.Models[N].size();
                Planes = Count();
            }
        }
    }
    Stats.BrushesAsPatches = (size_t)std::count(Converted.begin(), Converted.end(), 1);
    Stats.PlaneSlotsPlanned = Planes.Slots;
    if (Stats.BrushesAsPatches || !Stripped.empty())
        Stats.Warnings.push_back("brushes fitted to Black Ops III's cod2map: " + std::to_string(PlanesBefore.Slots) + " plane slots, " +
                                 std::to_string(PlanesBefore.SidePlanes) + " planes written, " + std::to_string(PlanesBefore.Brushes) + " brushes -> " +
                                 std::to_string(Planes.Slots) + ", " + std::to_string(Planes.SidePlanes) + ", " + std::to_string(Planes.Brushes) + ": " +
                                 std::to_string(Stats.BrushesAsPatches) + " world brushes made collision patches (farthest from play first), " +
                                 std::to_string(Stripped.size()) + " brush models left their drawn triangles (limits " + std::to_string(Lim.PlaneSlots) +
                                 " slots, 131072 planes, " + std::to_string(Lim.Brushes) + " brushes)");
    // the collision a converted brush keeps: its faces' triangles, as the collision triangles' patches
    for (size_t I = 0; I < Converted.size(); I++)
    {
        if (!Converted[I]) continue;
        const Brush& B = *Pool[I].B;
        bool Collides = false;
        for (const BrushSide& S : B.Sides)
        {
            const std::string N = Tool(B, S);
            Collides = Collides || N == "caulk" || N.rfind("clip", 0) == 0;
        }
        if (!Collides) continue;
        for (const BrushFace& F : BrushFaces(B))
            for (size_t K = 1; K + 1 < F.Points.size(); K++) Plan.Collision.push_back({ F.Points[0], F.Points[K], F.Points[K + 1] });
    }
    // a level whose game gives no collision (MW4's clip map is not read): its world's drawn triangles
    // collide instead (as drawn, facing their front), fitted below like the rest, nearest play first.
    // A drawn triangle turns clockwise seen from its front, a collision one counter-clockwise (it
    // faces along (b - a) x (c - a): the patches and prisms below): each turned round. Taken as
    // drawn, every patch faced down and every prism stood 2 units out of its surface.
    size_t DrawnAsCollision = 0;
    const double Limit = Target.WorldLimit();
    const auto Within = [Limit](const V3& P) { return !(std::fabs(P[0]) > Limit) && !(std::fabs(P[1]) > Limit) && !(std::fabs(P[2]) > Limit); };
    if (Fitting && Scene.Collision.Triangles.empty() && Scene.Collision.Brushes.empty())
        for (const Mesh& M : Scene.Objects)
        {
            if (DrawnWorld::Owner(M.Name)) continue;
            for (const Surface& S : M.Surfaces)
            {
                if (NoSurface(Scene, S.Material)) continue;
                for (size_t K = 0; K + 2 < S.Indices.size(); K += 3)
                {
                    const uint32_t* I = &S.Indices[K];
                    if (I[0] >= S.Vertices.size() || I[1] >= S.Vertices.size() || I[2] >= S.Vertices.size()) continue;
                    std::array<V3, 3> T;
                    for (int J = 0; J < 3; J++) T[J] = { S.Vertices[I[J]].Pos[0], S.Vertices[I[J]].Pos[1], S.Vertices[I[J]].Pos[2] };
                    if (!Within(T[0]) || !Within(T[1]) || !Within(T[2])) continue;
                    std::swap(T[1], T[2]);
                    Plan.Collision.push_back(T);
                    DrawnAsCollision++;
                }
            }
        }
    if (DrawnAsCollision)
        Stats.Warnings.push_back("no collision read for this game: the world's " + std::to_string(DrawnAsCollision) + " drawn triangles collide instead");
    // MAX_MAP_NODES (0x8000) and MAX_MAP_LEAFS: Black Ops III's BSP is split by the brushes' sides but
    // clip ones (a field of clip brushes made 6 nodes where caulk ones made more than 32768). Its
    // nodes measured against those sides: up to 1.48 a side (BO4's mp_frenetic); past Room of the
    // limit at 1.6 a side, the brushes farthest from play keep clip sides only (Flat), untextured.
    // Not as patches: the level's umbra_volume brush has the sky's sides alone split it (zm_zod: 31 nodes).
    std::set<const Brush*>& Flat = Plan.Flat;
    {
        constexpr double NodesPerSide = 1.6;
        const auto Structural = [&](const Brush& B) {
            for (const BrushSide& S : B.Sides)
                if (Tool(B, S).rfind("clip", 0) != 0) return true;
            return false;
        };
        std::vector<std::pair<double, size_t>> Kept;   // distance from play, pool index
        size_t Sides = 6 * 6;   // the sky box's
        for (size_t I = 0; I < Pool.size(); I++)
        {
            if (I < Converted.size() ? Converted[I] : Stripped.count(Pool[I].Model) != 0) continue;
            if (!Structural(*Pool[I].B)) continue;
            Sides += Pool[I].B->Sides.size();
            Kept.push_back({ Far(Pool[I].Centre), I });
        }
        const double Budget = Room * 0x8000 / NodesPerSide;
        Stats.StructuralSides = Sides;
        if (Fitting && !Patches && (double)Sides > Budget)
        {
            std::stable_sort(Kept.begin(), Kept.end());
            size_t Running = 6 * 6;
            for (const auto& [D, I] : Kept)
            {
                Running += Pool[I].B->Sides.size();
                if ((double)Running > Budget) Flat.insert(Pool[I].B);
            }
            Stats.BrushesFlat = Flat.size();
            Stats.Warnings.push_back("brushes kept out of Black Ops III's BSP: " + std::to_string(Sides) + " sides would split it (MAX_MAP_NODES " +
                                     std::to_string(0x8000) + ", 1.6 a side at most): " +
                                     std::to_string(Flat.size()) + " brushes farthest from play made clip only, their faces drawn by the world's models");
        }
    }
    return Plan;
}

void MapFit::Caulk(std::vector<PreparedBrush>& Brushes) const
{
    const size_t Most = Lim.CaulkVertices;
    if (!Most) return;
    Stats.CaulkBrushesClip = ThinCaulk(Brushes, Most);
    if (Stats.CaulkBrushesClip)
        Stats.Warnings.push_back(std::to_string(Stats.CaulkBrushesClip) + " brushes with nothing drawn on them made clip only: they hide nothing from the engine now (cod2map takes " +
                                 std::to_string(Most) + " corners of caulk)");
}

void MapFit::Collision(std::vector<Triangle>& Tris3, std::vector<int>& Tool3) const
{
    {
        // cod2map's collision triangles (0x80000; its indices, 0xc0000, are the distinct corners of its
        // partitions, not three a triangle: BO3's own zm_zod holds 274229 triangles) and vertices
        // (0x40000): past the share, those farthest from play left out (no player reaches them)
        const double MostTris = Room * Lim.CollisionTriangles, MostCorners = Room * Lim.CollisionVertices;
        std::set<std::array<int64_t, 3>> Corners;
        for (const auto& T : Tris3)
            for (const V3& P : T) Corners.insert(CornerKey(P));
        if (Fitting && (double)Tris3.size() > MostTris || (double)Corners.size() > MostCorners)
        {
            std::vector<std::pair<double, size_t>> Order;
            for (size_t I = 0; I < Tris3.size(); I++)
            {
                const auto& T = Tris3[I];
                Order.push_back({ (std::min)({ Far(T[0]), Far(T[1]), Far(T[2]) }), I });
            }
            std::stable_sort(Order.begin(), Order.end());
            std::vector<std::array<V3, 3>> Fit;
            std::vector<int> FitTool;
            Corners.clear();
            for (const auto& [D, I] : Order)
            {
                size_t New = 0;
                for (const V3& P : Tris3[I]) New += !Corners.count(CornerKey(P));
                if ((double)Fit.size() + 1 > MostTris || (double)(Corners.size() + New) > MostCorners) break;
                for (const V3& P : Tris3[I]) Corners.insert(CornerKey(P));
                Fit.push_back(Tris3[I]);
                FitTool.push_back(Tool3[I]);
            }
            Tool3 = std::move(FitTool);
            Stats.CollisionFitted = Tris3.size() - Fit.size();
            Stats.CollisionOutsidePlay = Stats.CollisionFitted;
            Stats.Warnings.push_back("collision fitted to Black Ops III's cod2map: " + std::to_string(Tris3.size()) + " triangles -> " +
                                     std::to_string(Fit.size()) + ", those farthest from play left out (" + std::to_string((size_t)MostTris) +
                                     " triangles, " + std::to_string((size_t)MostCorners) + " vertices at most)");
            Tris3 = std::move(Fit);
        }
    }
    // the triangles of one plane and one tool: cod2map merges them into concave windings as a
    // group of at most 32768 (MAX_WINDINGS_PER_CONCAVE_GROUP, "Try -blocksize 0", its fragments
    // counted), the compile ending past it. A level's flat ground in one mesh crosses it (MW4
    // shipment's Havok ground at z 0: 26000 patches over 6700 by 6700 units): past half of it,
    // those farthest from play left out.
    if (Fitting)
    {
        constexpr size_t MostCoplanar = 16384;
        using PlaneKey = std::tuple<int, int64_t, int64_t, int64_t, int64_t>;   // tool, normal, distance
        std::map<PlaneKey, std::vector<size_t>> OnPlane;
        for (size_t I = 0; I < Tris3.size(); I++)
        {
            const auto& T = Tris3[I];
            V3 N = Cross(Sub(T[1], T[0]), Sub(T[2], T[0]));
            const double L = Length(N);
            if (!(L > 0)) continue;
            N = Mul(N, 1.0 / L);
            // a plane either way round: the same plane to cod2map
            if (N[2] < 0 || (N[2] == 0 && (N[1] < 0 || (N[1] == 0 && N[0] < 0)))) N = Mul(N, -1.0);
            OnPlane[{ Tool3[I], std::llround(N[0] * 100.0), std::llround(N[1] * 100.0), std::llround(N[2] * 100.0), std::llround(Dot(N, T[0])) }]
                .push_back(I);
        }
        std::vector<char> Drop(Tris3.size(), 0);
        size_t Dropped = 0;
        for (auto& [Key, Of] : OnPlane)
        {
            if (Of.size() <= MostCoplanar) continue;
            std::vector<std::pair<double, size_t>> Order;
            for (const size_t I : Of) Order.push_back({ (std::min)({ Far(Tris3[I][0]), Far(Tris3[I][1]), Far(Tris3[I][2]) }), I });
            std::stable_sort(Order.begin(), Order.end());
            for (size_t K = MostCoplanar; K < Order.size(); K++) Drop[Order[K].second] = 1, Dropped++;
        }
        if (Dropped)
        {
            std::vector<std::array<V3, 3>> Kept;
            std::vector<int> KeptTool;
            for (size_t I = 0; I < Tris3.size(); I++)
                if (!Drop[I]) Kept.push_back(Tris3[I]), KeptTool.push_back(Tool3[I]);
            Stats.CollisionCoplanarLeftOut = Dropped;
            Stats.Warnings.push_back("collision fitted to Black Ops III's cod2map: " + std::to_string(Dropped) + " triangles left out of planes holding over " +
                                     std::to_string(MostCoplanar) + " of one tool (those farthest from play; its concave windings stop at 32768 a plane)");
            Tris3 = std::move(Kept);
            Tool3 = std::move(KeptTool);
        }
    }
}

bool MapFit::PrismsPastPlanes(const std::vector<Brush>& Brushes, size_t Count, const std::function<Brush(size_t)>& Prism) const
{
    // Past the target's budget of plane slots (the prisms' with the clip map's brushes', as
    // cod2map makes them: MapRadiantPlanes.h), the polygons as patches instead, a triangle
    // each (a fan of the polygon), which take no plane: cod2map ends at MAX_MAP_PLANES (131072)
    // for Ghosts' and AW's collision, at MAX_MAP_PLANES_COMPILE for BO2's zm_transit. A patch
    // of one triangle cannot roof anything as a grid of walls did.
    const double Budget = Target.CollisionPlaneBudget();
    bool AsPatches = Count != 0 && Budget <= 0;
    if (Count && Budget > 0 && std::isfinite(Budget))
    {
        std::vector<CompilerBrush> Of(Brushes.size() + Count);
        struct None {};
        ParallelFor<None>(Of.size(), 64, [&](size_t I, None&) { Of[I] = CompilerPlanes(I < Brushes.size() ? Brushes[I] : Prism(I - Brushes.size())); });
        std::vector<const CompilerBrush*> All;
        for (const CompilerBrush& B : Of) All.push_back(&B);
        Stats.PrismPlaneSlots = CountPlanes(All).Slots;
        AsPatches = (double)Stats.PrismPlaneSlots > Budget;
        if (AsPatches)
            Stats.Warnings.push_back("collision as patches, not prisms: " + std::to_string(Count) + " prisms would take " +
                                     std::to_string(Stats.PrismPlaneSlots) + " plane slots with the brushes (Black Ops III's cod2map: " +
                                     std::to_string(0xa0000) + ")");
    }
    return AsPatches;
}

std::set<const Entity*> MapFit::BrushEntities(const std::vector<const Entity*>& Holding) const
{
    // which move is not known here: every one counted, the later ones let go
    std::set<const Entity*> LetGo;
    for (size_t I = 0; I < Holding.size(); I++)
        if (Fitting && (double)(I + 1) > Room * Lim.BrushModels) LetGo.insert(Holding[I]);
    Stats.BrushEntitiesDropped = LetGo.size();
    if (!LetGo.empty())
        Stats.Warnings.push_back(std::to_string(Holding.size()) + " brush entities, " + std::to_string(LetGo.size()) + " let go (kept as points) under cod2map's " +
                                 std::to_string(Lim.BrushModels) + " brush models that do not move");
    return LetGo;
}

std::unordered_set<uint64_t> MapFit::Floors(std::vector<std::pair<double, uint64_t>>& All, size_t MostPatches) const
{
    std::unordered_set<uint64_t> FloorsInModels;
    // fitted, half the draw surfaces at most (cod2map's MAX_MAP_DRAW_SURFS), the other half
    // left to the brushes and the floors' occluder (a prism or a box under them, DrawSurfaces)
    const size_t Most = Fitting ? (std::min)(MostPatches, (size_t)(Room * Lim.DrawSurfaces / 2)) : MostPatches;
    if (All.size() > Most)
    {
        std::nth_element(All.begin(), All.begin() + Most, All.end());
        for (size_t I = Most; I < All.size(); I++) FloorsInModels.insert(All[I].second);
        Stats.FloorsInModels = FloorsInModels.size();
        Stats.Warnings.push_back("floors as patches fitted: " + std::to_string(All.size()) + " floor triangles, the " + std::to_string(Most) +
                                 " nearest play as patches, " + std::to_string(FloorsInModels.size()) + " left in the world's models");
    }
    return FloorsInModels;
}

void MapFit::OccludeFloors(const std::vector<Triangle>& Floors, const std::string& Under,
                           const std::function<bool(const Brush& B, const std::string& Only)>& Write) const
{
    // under the floors (patches: cod2map makes a patch an Umbra target, never an occluder, a
    // caulk patch included) the target's occluder as brushes: without it Umbra had no ground
    // where the floors were patches, and a camera near it fell in view cells that culled
    // everything (BO1's mp_nuked). The floor's own planes, a unit lower, merged plane by plane,
    // each polygon a caulk prism two units thick (exact: what fixed mp_nuked in game), when the
    // map has room for them; else a heightfield of boxes (FloorBoxes), a unit under the lowest
    // floor of each cell, as fine as the brushes left to the map allow
    if (Floors.empty()) return;
    // (not the clip map's brushes)
    const auto Count = [&](const Brush& B, const std::string& Only) {
        if (Write(B, Only)) Stats.Brushes--, Stats.FloorOccluderBrushes++;
    };
    bool Prisms = false;
    // the share of cod2map's caulk corners ("layered geometry") our caulk may take: on MW4's
    // mp_rex_rm_shipment it counted some 170000 to 200000 more than the caulk we write
    constexpr double CaulkShare = 0.7;
    {
        std::vector<std::array<V3, 3>> Lowered = Floors;
        for (auto& T : Lowered)
            for (V3& P : T) P[2] -= 1.0;
        const IRadiantTarget::Merge M = Target.CollisionMerge();
        size_t Dropped = 0;
        const std::vector<Polygon> Polygons = CoplanarPolygons(Lowered, Dropped, M.Distance, M.MinDot);
        // a prism of n corners: n + 2 sides (draw surfaces), 6n caulk corners
        double Sides = 0, Corners = 0;
        for (const Polygon& G : Polygons) Sides += (double)G.Loop.size() + 2, Corners += 6.0 * (double)G.Loop.size();
        Prisms = !Fitting || ((double)Polygons.size() <= Room * Lim.Brushes - (double)Stats.Brushes - 64.0 &&
                              Sides <= Room * Lim.BrushSides - (double)Stats.Faces && Sides <= Room * Lim.DrawSurfaces - (double)DrawSurfaces(Stats) &&
                              Corners <= CaulkShare * Room * Lim.CaulkVertices - (double)Stats.CaulkVertices);
        const auto WritePrism = [&](const Polygon& G) {
            Brush B;
            PolygonPrism(G.Loop, G.N, G.D, 2.0, B);
            Count(B, Under);
        };
        if (Prisms)
            for (const Polygon& G : Polygons) WritePrism(G);
        else if (Fitting)
        {
            // too many: the largest polygons in play as prisms within a third of what is left
            // (a raised floor's edges, which the heightfield's cells leave open), the boxes after
            std::vector<std::pair<double, size_t>> InPlay;
            for (size_t I = 0; I < Polygons.size(); I++)
            {
                const Polygon& G = Polygons[I];
                V3 C = { 0, 0, 0 };
                double Area = 0;
                for (size_t K = 0; K < G.Loop.size(); K++)
                {
                    C = Add(C, Mul(G.Loop[K], 1.0 / (double)G.Loop.size()));
                    if (K >= 2) Area += Length(Cross(Sub(G.Loop[K - 1], G.Loop[0]), Sub(G.Loop[K], G.Loop[0]))) / 2;
                }
                if (Far(C) <= 0 && Area >= 1024.0) InPlay.push_back({ -Area, I });
            }
            std::sort(InPlay.begin(), InPlay.end());
            const double Third = 1.0 / 3.0;
            const double MostBrushes = Third * (Room * Lim.Brushes - (double)Stats.Brushes - 64.0),
                         MostSides = Third * (std::min)(Room * Lim.BrushSides - (double)Stats.Faces, Room * Lim.DrawSurfaces - (double)DrawSurfaces(Stats)),
                         MostCorners = Third * (CaulkShare * Room * Lim.CaulkVertices - (double)Stats.CaulkVertices);
            double Brushes = 0, Taken = 0, Caulk = 0;
            for (const auto& [Area, I] : InPlay)
            {
                const double N = (double)Polygons[I].Loop.size();
                if (Brushes + 1 > MostBrushes || Taken + N + 2 > MostSides || Caulk + 6 * N > MostCorners) break;
                Brushes += 1, Taken += N + 2, Caulk += 6 * N;
                WritePrism(Polygons[I]);
            }
        }
    }
    if (!Prisms)
    {
        // a box: one brush, six sides, six draw surfaces (cod2map makes one of every brush side
        // and patch: MAX_MAP_DRAW_SURFS), 24 caulk corners (all caulk: with clip_full sides, its
        // caulk top never reached Umbra's scene)
        const double MostBoxes =
            Fitting ? (std::min)({ Room * Lim.Brushes - (double)Stats.Brushes - 64.0, (Room * Lim.BrushSides - (double)Stats.Faces) / 6.0,
                                   (Room * Lim.DrawSurfaces - (double)DrawSurfaces(Stats)) / 6.0,
                                   (CaulkShare * Room * Lim.CaulkVertices - (double)Stats.CaulkVertices) / 24.0 })
                    : std::numeric_limits<double>::infinity();
        const V3 Mid = PlayMiddle();
        const FloorBoxing Boxes = FloorBoxes(Floors, MostBoxes, [this](const V3& P) { return Far(P); }, Mid);
        Stats.FloorOccluderCell = (size_t)Boxes.Cell;
        Stats.FloorOccluderLeftOut = Boxes.LeftOut;
        for (const auto& Box : Boxes.Boxes) Count(BoxBrush(&Box[0], &Box[3], 0, Under), "");
        if (Boxes.Cell > FloorBoxing::Finest || Boxes.LeftOut)
            Stats.Warnings.push_back("floor occluder fitted to Black Ops III's cod2map: cells of " + std::to_string((int)Boxes.Cell) + " units, " +
                                     std::to_string(Boxes.Boxes.size()) + " boxes" +
                                     (Boxes.LeftOut ? ", " + std::to_string(Boxes.LeftOut) + " farthest from play left out" : std::string()) +
                                     " (" + std::to_string((size_t)(std::max)(0.0, MostBoxes)) + " brushes left)");
    }
}

PlacementRule MapFit::Placements(const std::vector<Placement>& All, int Level, size_t EntityNumber, bool Patches) const
{
    PlacementRule Rule{ Level, 0 };
    const auto MiscModels = [&]() {
        size_t N = 0;
        for (const Placement& P : All) N += Rule.Keeps(P) ? P.Entries : 0;
        return N;
    };
    {
        // the world's tiles, written after: none as patches, and the count is then the .map's own, taken
        // to the limit but a few (zm_zod: 63,672 of 65,535, compiled whole)
        // (past the limit the next level, then the smallest props, until they fit)
        const double TileRoom = Patches ? 0 : 2048;
        const double Share = Patches && !Strict ? 0.99 : Room;
        const double Most = (std::min)(Share * Lim.StaticModels, Share * Lim.Entities - (double)EntityNumber) - TileRoom;
        const size_t Before = MiscModels();
        const int Asked = Rule.Level;
        while (Fitting && (double)MiscModels() > Most && Rule.Level < 2) Rule.Level++;
        if (Fitting && (double)MiscModels() > Most)
        {
            std::vector<std::pair<double, size_t>> BySize;   // size, entries of the kept ones
            for (const Placement& P : All)
                if (Rule.Keeps(P)) BySize.push_back({ P.Size, P.Entries });
            std::sort(BySize.begin(), BySize.end());
            double N = (double)MiscModels();
            for (size_t K = 0; K < BySize.size() && N > Most;)
            {
                const double Size = BySize[K].first;
                for (; K < BySize.size() && BySize[K].first == Size; K++) N -= (double)BySize[K].second;
                Rule.Least = std::nextafter(Size, 1e300);
            }
        }
        if (Rule.Level != Asked || Rule.Least > 0)
        {
            size_t Gone = 0;
            const PlacementRule First{ Asked, 0 };
            for (const Placement& P : All) Gone += First.Keeps(P) && !Rule.Keeps(P);
            Stats.PlacementsFitted = Gone;
            Stats.Warnings.push_back("placements fitted to Black Ops III's cod2map: " + std::to_string(Before) + " misc_models -> " + std::to_string(MiscModels()) +
                                     " (" + std::to_string(Lim.StaticModels) + " static models at most, room kept for the world's tiles): " +
                                     (Rule.Level == 2 ? "foliage and props under " + std::to_string((int)SmallProp) + " units left out" : "foliage left out") +
                                     (Rule.Least > 0 ? ", then props under " + std::to_string((long long)std::ceil(Rule.Least)) + " units" : std::string()));
        }
    }
    return Rule;
}

void MapFit::CheckModel(const std::string& Name, const std::vector<const Surface*>& Surfaces)
{
    if (Lim.NameLength && Name.size() > Lim.NameLength)
        Over.push_back("model " + Name + ": a name of " + std::to_string(Name.size()) + " characters (" + std::to_string(Lim.NameLength) + " at most)");
    std::map<std::string, size_t> Held;
    for (const Surface* S : Surfaces) Held[S->Material] += S->Indices.size();
    if (Lim.ModelSurfaces && Held.size() > Lim.ModelSurfaces)
        Over.push_back("model " + Name + ": " + std::to_string(Held.size()) + " materials (" + std::to_string(Lim.ModelSurfaces) + " at most)");
    for (const auto& [Material, Corners] : Held)
        if (Lim.MaterialVertices && Corners > Lim.MaterialVertices)
            Over.push_back("model " + Name + ": " + std::to_string(Corners) + " vertices of " + Material + " (" +
                           std::to_string(Lim.MaterialVertices) + " at most)");
}

const std::vector<std::string>& MapFit::Check(const std::string& Out, size_t EntityNumber, size_t Named, const std::map<std::string, size_t>& EntryNames)
{
    for (const auto& [Name, Count] : EntryNames)
        if (Count > 1) Over.push_back("model " + Name + ": " + std::to_string(Count) + " GDT entries of that name (gdtdb refuses the tree)");
    // cod2map's counts of the whole map: its entities, its static models (each misc_model), its
    // materials (the GDT's), its world's drawn triangles (a patch's one); the planes, brushes and
    // brush sides it makes of the brushes as written (MapRadiantPlanes.h), the patches' collision
    {
        const PlaneCount Pc = CountPlanes(Out);
        Stats.PlaneSlots = Pc.Slots, Stats.PlaneSidePlanes = Pc.SidePlanes;
        Stats.BoxBevels = Pc.BoxBevels, Stats.EdgeBevels = Pc.EdgeBevels, Stats.CollisionBrushSides = Pc.CollisionSides;
        if (Lim.PlaneSlots && Pc.Slots > Lim.PlaneSlots)
            Over.push_back(std::to_string(Pc.Slots) + " plane slots, about (cod2map's MAX_MAP_PLANES_COMPILE: " + std::to_string(Lim.PlaneSlots) + "; " +
                           std::to_string(Pc.Brushes) + " brushes, " + std::to_string(Pc.Sides) + " sides, " +
                           std::to_string(Pc.BoxBevels + Pc.EdgeBevels) + " bevels)");
        if (Lim.Brushes && Pc.Brushes > Lim.Brushes)
            Over.push_back(std::to_string(Pc.Brushes) + " brushes (cod2map's MAX_MAP_BRUSHES: " + std::to_string(Lim.Brushes) + ")");
        if (Lim.BrushSides && Pc.CollisionSides > Lim.BrushSides)
            Over.push_back(std::to_string(Pc.CollisionSides) + " brush sides with their bevels, about (cod2map's MAX_MAP_BRUSHSIDES: " +
                           std::to_string(Lim.BrushSides) + ")");
        if (Lim.CollisionTriangles && Stats.PatchCollisionTriangles > Lim.CollisionTriangles)
            Over.push_back(std::to_string(Stats.PatchCollisionTriangles) + " collision triangles of patches (cod2map's MAX_MAP_COLLISIONTRIS: " +
                           std::to_string(Lim.CollisionTriangles) + ")");
        if (Lim.CollisionVertices && Stats.PatchCollisionVertices > Lim.CollisionVertices)
            Over.push_back(std::to_string(Stats.PatchCollisionVertices) + " collision vertices of patches (cod2map's MAX_MAP_COLLISIONVERTS: " +
                           std::to_string(Lim.CollisionVertices) + ")");
        // Radiant counts the exploders by their number (script_exploder)
        std::set<std::string> Exploders;
        const std::string Key = "\"script_exploder\" \"";
        for (size_t At = Out.find(Key); At != std::string::npos; At = Out.find(Key, At + Key.size()))
        {
            const size_t From = At + Key.size(), To = Out.find('"', From);
            if (To != std::string::npos && To > From) Exploders.insert(Out.substr(From, To - From));
        }
        if (Lim.Exploders && Exploders.size() > Lim.Exploders)
            Over.push_back(std::to_string(Exploders.size()) + " exploders (Radiant: \"" + std::to_string(Lim.Exploders) + "... will fail to link\")");
        if (Lim.BrushModels && Stats.BrushEntities > Lim.BrushModels)
            Stats.Warnings.push_back(std::to_string(Stats.BrushEntities) + " brush entities: cod2map takes " + std::to_string(Lim.BrushModels) +
                                     " that do not move (MAX non dyn entity brush models)");
    }
    {
        size_t MiscModels = 0;
        const std::string Misc = "\"classname\" \"misc_model\"";
        for (size_t At = Out.find(Misc); At != std::string::npos; At = Out.find(Misc, At + Misc.size())) MiscModels++;
        const size_t Drawn = Stats.Patches + Stats.OverlayPatches[0] + Stats.OverlayPatches[1] + Stats.OverlayPatches[2];
        if (Lim.Entities && EntityNumber > Lim.Entities)
            Over.push_back(std::to_string(EntityNumber) + " entities (cod2map's MAX_MAP_ENTITIES: " + std::to_string(Lim.Entities) + ")");
        if (Lim.StaticModels && MiscModels > Lim.StaticModels)
            Over.push_back(std::to_string(MiscModels) + " misc_models (cod2map: \"Exceeded " + std::to_string(Lim.StaticModels) + " static map models\")");
        if (Lim.Materials && Named > Lim.Materials)
            Over.push_back(std::to_string(Named) + " materials (cod2map's MAX_MAP_MATERIALS: " + std::to_string(Lim.Materials) + ")");
        // the linker's fast file: its xmodels, materials and their images (three a material, about)
        if (const size_t Assets = Stats.ModelFiles + Stats.WorldModels + 4 * Named; Lim.Assets && Assets > Lim.Assets)
            Over.push_back(std::to_string(Assets) + " assets, about (the linker's \"More than " + std::to_string(Lim.Assets) + " assets in fast file\")");
        if (Lim.DrawSurfaces && DrawSurfaces(Stats) > Lim.DrawSurfaces)
            Over.push_back(std::to_string(DrawSurfaces(Stats)) + " draw surfaces, about: a patch or a brush side each (cod2map's MAX_MAP_DRAW_SURFS: " + std::to_string(Lim.DrawSurfaces) + ")");
        if (Lim.CaulkVertices && Stats.CaulkVertices > Lim.CaulkVertices)
            Over.push_back(std::to_string(Stats.CaulkVertices) + " corners of caulk sides (cod2map's \"Temp vertex limit (" + std::to_string(Lim.CaulkVertices) + ") exceeded for layered geometry\")");
        if (Lim.WorldTriangles && Drawn > Lim.WorldTriangles)
            Over.push_back(std::to_string(Drawn) + " patches (cod2map's MAX_MAP_TRIANGLES: " + std::to_string(Lim.WorldTriangles) + " drawn triangles)");
    }
    // what the compiler stops on besides those counts (MapRadiantCheck.h)
    static const std::set<std::string> Counted = { "plane_slots", "brushes", "collision_brush_sides", "patch_collision_vertices",
                                                   "patch_collision_triangles", "entities", "static_models", "materials", "exploders" };
    for (const MapCheck& K : CheckMap(Out))
        if (K.State == MapCheck::Level::Error && !Counted.contains(K.Name))
            Over.push_back(K.Name + ": " + std::to_string(K.Count) + " (" + K.Message + (K.Where.empty() ? "" : ", " + K.Where) + ")");
    Stats.LimitsOver = Over.size();
    for (const std::string& Line : Over) Stats.Warnings.push_back("over a Black Ops III limit: " + Line);
    return Over;
}
}
