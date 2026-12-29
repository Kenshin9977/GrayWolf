#include "stdafx.h"

#include "MapRadiantDecals.h"

#include "../MapRadiantGeometry.h"
#include "../MapRadiantRebuild.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>

namespace Maps
{
namespace
{
    using namespace RadiantGeometry;

    constexpr double SamePlane = 0.4;    // units between two planes cod2map may still cut together
    constexpr double SameFacing = 0.999;
    constexpr double Touching = 0.05;    // units two triangles may share along an edge without overlapping
    constexpr double Cell = 128.0;

    struct Flat
    {
        std::array<V3, 3> P;
        V3 N{};
        double D = 0;
        bool Area = false;
    };

    // whether two triangles of one plane (normal N) share area
    bool Overlap(const V3& N, const Flat& A, const Flat& B)
    {
        for (const Flat* Of : { &A, &B })
            for (size_t I = 0; I < 3; I++)
            {
                const V3 X = Cross(N, Sub(Of->P[(I + 1) % 3], Of->P[I]));
                const double L = std::sqrt(Dot(X, X));
                if (L < 1e-9) continue;
                double Lo[2] = { 1e30, 1e30 }, Hi[2] = { -1e30, -1e30 };
                for (size_t J = 0; J < 3; J++)
                {
                    const double Q[2] = { Dot(X, A.P[J]) / L, Dot(X, B.P[J]) / L };
                    for (int S = 0; S < 2; S++) Lo[S] = (std::min)(Lo[S], Q[S]), Hi[S] = (std::max)(Hi[S], Q[S]);
                }
                if (Hi[0] <= Lo[1] + Touching || Hi[1] <= Lo[0] + Touching) return false;
            }
        return true;
    }

    // the first of I's set, the sets joined by giving one's first the other's
    size_t Root(std::vector<size_t>& Up, size_t I)
    {
        while (Up[I] != I) I = Up[I] = Up[Up[I]];
        return I;
    }

    template <class F>
    void EachCell(const Flat& T, F&& Do)
    {
        int64_t Lo[3], Hi[3];
        for (size_t A = 0; A < 3; A++)
        {
            const auto [L, H] = std::minmax({ T.P[0][A], T.P[1][A], T.P[2][A] });
            // the plane's slack too: a triangle just across a cell's border is met
            Lo[A] = (int64_t)std::floor((L - SamePlane) / Cell), Hi[A] = (int64_t)std::floor((H + SamePlane) / Cell);
        }
        for (int64_t X = Lo[0]; X <= Hi[0]; X++)
            for (int64_t Y = Lo[1]; Y <= Hi[1]; Y++)
                for (int64_t Z = Lo[2]; Z <= Hi[2]; Z++) Do(CellKey(X, Y, Z));
    }
}

// Each triangle's height in the heap: 0 on the surface itself, else one more than the highest of the
// decals under it (a lower layer, or its own and drawn before), whole sheets at once. Sheets: each
// triangle's sheet (a triangle's number, the same for all of a sheet)
static std::vector<int> DecalLevels(const std::vector<DecalTriangle>& Decals, std::vector<size_t>& Sheets)
{
    const size_t Count = Decals.size();
    std::vector<Flat> Tris(Count);
    std::vector<size_t> Sheet(Count);
    std::iota(Sheet.begin(), Sheet.end(), (size_t)0);

    // ---- the sheets: triangles of one look sharing an edge, facing one way (the first drawn names it)
    using Corner = std::array<int64_t, 3>;
    std::map<std::tuple<uint32_t, int, Corner, Corner>, std::vector<size_t>> Edges;
    for (size_t I = 0; I < Count; I++)
    {
        Flat& T = Tris[I];
        std::array<Corner, 3> C;
        for (size_t J = 0; J < 3; J++)
            for (size_t A = 0; A < 3; A++) T.P[J][A] = Decals[I].T.V[J].P[A], C[J][A] = std::llround(T.P[J][A] * 64.0);
        T.N = Cross(Sub(T.P[1], T.P[0]), Sub(T.P[2], T.P[0]));
        const double L = std::sqrt(Dot(T.N, T.N));
        T.Area = L >= 0.02;
        if (!T.Area) continue;
        for (double& A : T.N) A /= L;
        T.D = Dot(T.N, T.P[0]);
        for (size_t J = 0; J < 3; J++)
        {
            const auto [A, B] = std::minmax(C[J], C[(J + 1) % 3]);
            std::vector<size_t>& Of = Edges[{ Decals[I].Group, Decals[I].Layer, A, B }];
            for (const size_t K : Of)
                if (Dot(Tris[K].N, T.N) > SameFacing)
                {
                    const size_t X = Root(Sheet, K), Y = Root(Sheet, I);
                    Sheet[(std::max)(X, Y)] = (std::min)(X, Y);
                }
            Of.push_back(I);
        }
    }

    Sheets.resize(Count);
    for (size_t I = 0; I < Count; I++) Sheets[I] = Root(Sheet, I);

    // ---- laid one after the other, the bottom layer first
    std::map<std::pair<int, size_t>, std::vector<size_t>> Order;
    for (size_t I = 0; I < Count; I++) Order[{ Decals[I].Layer, Root(Sheet, I) }].push_back(I);
    std::vector<int> Levels(Count, 0);
    std::unordered_map<uint64_t, std::vector<size_t>> Laid;
    for (const auto& [Key, Mine] : Order)
    {
        int Level = 0;
        for (const size_t I : Mine)
        {
            const Flat& T = Tris[I];
            if (!T.Area) continue;
            EachCell(T, [&](uint64_t At) {
                const auto It = Laid.find(At);
                if (It == Laid.end()) return;
                for (const size_t K : It->second)
                {
                    const Flat& U = Tris[K];
                    if (Levels[K] >= Level && std::fabs(Dot(T.N, U.N)) > SameFacing && std::fabs(Dot(U.N, T.P[0]) - U.D) < SamePlane && Overlap(T.N, T, U))
                        Level = Levels[K] + 1;
                }
            });
        }
        for (const size_t I : Mine)
        {
            Levels[I] = Level;
            if (Tris[I].Area) EachCell(Tris[I], [&](uint64_t At) { Laid[At].push_back(I); });
        }
    }
    return Levels;
}

namespace
{
    constexpr double Off = 0.02;          // units a point taken out may lie off the triangle over it
    constexpr double UvOff = 1.0 / 400;   // and its UV
    constexpr double Thin = 0.02;         // the least height of a triangle made

    double Height(const V3& A, const V3& B, const V3& C, const V3& N)   // below 0: turned over
    {
        const V3 E[3] = { Sub(B, A), Sub(C, B), Sub(A, C) };
        double Long = 1e-12;
        for (const V3& Of : E) Long = (std::max)(Long, std::sqrt(Dot(Of, Of)));
        return Dot(Cross(E[0], Sub(C, A)), N) / Long;
    }

    struct SheetMesh
    {
        std::vector<PatchCorner> Points;
        std::vector<std::array<int, 3>> Tris;   // -1 first: taken out
        std::vector<std::vector<int>> Of;       // each point's triangles
        uint32_t Group = 0;

        // the ring round point P, in order; empty when it is not wholly inside
        std::vector<int> Ring(int P) const
        {
            std::map<int, int> Next;
            for (const int T : Of[(size_t)P])
            {
                const auto& V = Tris[(size_t)T];
                const size_t At = V[0] == P ? 0 : V[1] == P ? 1 : 2;
                if (!Next.emplace(V[(At + 1) % 3], V[(At + 2) % 3]).second) return {};
            }
            std::vector<int> Out;
            if (Next.size() < 3) return Out;
            int V = Next.begin()->first;
            do
            {
                Out.push_back(V);
                const auto It = Next.find(V);
                if (It == Next.end() || Out.size() > Next.size()) return {};
                V = It->second;
            } while (V != Out[0]);
            if (Out.size() != Next.size()) Out.clear();
            return Out;
        }

        bool Joined(int A, int B, int But) const   // by a triangle that is not of But's
        {
            for (const int T : Of[(size_t)A])
            {
                const auto& V = Tris[(size_t)T];
                if (std::find(V.begin(), V.end(), B) != V.end() && std::find(V.begin(), V.end(), But) == V.end()) return true;
            }
            return false;
        }

        // whether triangle V gives point P as it is
        bool Gives(const std::array<int, 3>& V, const PatchCorner& P, const V3& N) const
        {
            const PatchCorner* C[3] = { &Points[(size_t)V[0]], &Points[(size_t)V[1]], &Points[(size_t)V[2]] };
            const double Area = Dot(Cross(Sub(C[1]->P, C[0]->P), Sub(C[2]->P, C[0]->P)), N);
            if (Area <= 1e-9) return false;
            double W[3];
            for (size_t J = 0; J < 3; J++) W[J] = Dot(Cross(Sub(C[(J + 1) % 3]->P, P.P), Sub(C[(J + 2) % 3]->P, P.P)), N) / Area;
            if (W[0] < -1e-6 || W[1] < -1e-6 || W[2] < -1e-6) return false;
            const auto At = [&W](double A, double B, double D) { return A * W[0] + B * W[1] + D * W[2]; };
            for (size_t A = 0; A < 3; A++)
                if (std::fabs(At(C[0]->P[A], C[1]->P[A], C[2]->P[A]) - P.P[A]) > Off || std::fabs(At(C[0]->N[A], C[1]->N[A], C[2]->N[A]) - P.N[A]) > 0.05) return false;
            for (size_t A = 0; A < 2; A++)
                if (std::fabs(At(C[0]->Uv[A], C[1]->Uv[A], C[2]->Uv[A]) - P.Uv[A]) > UvOff) return false;
            for (size_t A = 0; A < 4; A++)
                if (std::fabs(At(C[0]->C[A], C[1]->C[A], C[2]->C[A]) - P.C[A]) > 2.0) return false;
            return true;
        }

        // point P taken out, its ring filled by its best ears; false: left as it is
        bool TakeOut(int P)
        {
            std::vector<int> R = Ring(P);
            if (R.empty()) return false;
            const auto At = [this](int I) -> const V3& { return Points[(size_t)I].P; };
            V3 N{};
            for (const int T : Of[(size_t)P])
            {
                const auto& V = Tris[(size_t)T];
                const V3 X = Cross(Sub(At(V[1]), At(V[0])), Sub(At(V[2]), At(V[0])));
                for (size_t A = 0; A < 3; A++) N[A] += X[A];
            }
            const double L = std::sqrt(Dot(N, N));
            if (L < 1e-9) return false;
            for (double& A : N) A /= L;
            std::vector<std::array<int, 3>> New;
            while (R.size() >= 3)
            {
                double Best = Thin;
                size_t Ear = R.size();
                for (size_t I = 0; I < R.size(); I++)
                {
                    const int A = R[(I + R.size() - 1) % R.size()], B = R[I], C = R[(I + 1) % R.size()];
                    const double H = Height(At(A), At(B), At(C), N);
                    if (H <= Best || (R.size() > 3 && Joined(A, C, P))) continue;
                    bool Free = true;
                    for (const int Q : R)
                        if (Q != A && Q != B && Q != C)
                            Free = Free && (Height(At(A), At(B), At(Q), N) < -1e-6 || Height(At(B), At(C), At(Q), N) < -1e-6 || Height(At(C), At(A), At(Q), N) < -1e-6);
                    if (Free) Best = H, Ear = I;
                }
                if (Ear == R.size()) return false;
                New.push_back({ R[(Ear + R.size() - 1) % R.size()], R[Ear], R[(Ear + 1) % R.size()] });
                R.erase(R.begin() + (ptrdiff_t)Ear);
            }
            if (std::none_of(New.begin(), New.end(), [&](const auto& V) { return Gives(V, Points[(size_t)P], N); })) return false;
            for (const int T : std::vector<int>(Of[(size_t)P]))
            {
                for (const int V : Tris[(size_t)T]) std::erase(Of[(size_t)V], T);
                Tris[(size_t)T][0] = -1;
            }
            for (const auto& V : New)
            {
                for (const int Q : V) Of[(size_t)Q].push_back((int)Tris.size());
                Tris.push_back(V);
            }
            return true;
        }
    };
}

// A sheet drawn with as few points inside it as it can: each one its neighbours give (its place, UV and
// colour) taken out, its outline kept. cod2map joins the triangles of a face round the edges between
// points inside it and keeps those edges as a hole without area, there and back; past two edges
// the rounding of its single floats may turn it, and it stops (zm_genesis, the same line).
// False: such a hole can still be made (four points inside or more, joined): not to give to cod2map.
static bool ThinSheet(std::vector<PatchTriangle>& Sheet)
{
    if (Sheet.empty()) return true;
    SheetMesh M;
    M.Group = Sheet[0].Group;
    using Place = std::array<int64_t, 3>;
    const auto PlaceOf = [](const PatchCorner& C) { return Place{ std::llround(C.P[0] * 64.0), std::llround(C.P[1] * 64.0), std::llround(C.P[2] * 64.0) }; };
    std::map<std::tuple<Place, int64_t, int64_t, std::array<uint8_t, 4>>, int> Known;
    std::vector<PatchTriangle> Kept;   // those of no area once their corners are one: as they are
    for (const PatchTriangle& T : Sheet)
    {
        std::array<int, 3> V{};
        for (size_t J = 0; J < 3; J++)
        {
            const PatchCorner& C = T.V[J];
            const auto [It, New] = Known.emplace(std::make_tuple(PlaceOf(C), std::llround(C.Uv[0] * 1024.0), std::llround(C.Uv[1] * 1024.0), std::array<uint8_t, 4>{ C.C[0], C.C[1], C.C[2], C.C[3] }),
                                                 (int)M.Points.size());
            if (New) M.Points.push_back(C), M.Of.emplace_back();
            V[J] = It->second;
        }
        if (V[0] == V[1] || V[1] == V[2] || V[2] == V[0])
        {
            Kept.push_back(T);
            continue;
        }
        for (const int P : V) M.Of[(size_t)P].push_back((int)M.Tris.size());
        M.Tris.push_back(V);
    }
    for (bool Again = true; Again;)
    {
        Again = false;
        for (int P = 0; P < (int)M.Points.size(); P++) Again = (!M.Of[(size_t)P].empty() && M.TakeOut(P)) || Again;
    }
    Sheet = std::move(Kept);
    for (const auto& V : M.Tris)
        if (V[0] >= 0) Sheet.push_back({ { M.Points[(size_t)V[0]], M.Points[(size_t)V[1]], M.Points[(size_t)V[2]] }, M.Group });

    // ---- the points still inside it, by place alone (cod2map looks at nothing else), joined by its edges
    std::map<Place, size_t> Places;
    std::map<std::pair<size_t, size_t>, int> Edges;
    for (const PatchTriangle& T : Sheet)
    {
        size_t V[3];
        for (size_t J = 0; J < 3; J++) V[J] = Places.emplace(PlaceOf(T.V[J]), Places.size()).first->second;
        for (size_t J = 0; J < 3; J++)
            if (V[J] != V[(J + 1) % 3]) Edges[std::minmax(V[J], V[(J + 1) % 3])]++;
    }
    std::vector<char> Border(Places.size(), 0);
    for (const auto& [E, N] : Edges)
        if (N == 1) Border[E.first] = Border[E.second] = 1;
    std::vector<size_t> Up(Places.size()), Count(Places.size(), 0);
    std::iota(Up.begin(), Up.end(), (size_t)0);
    for (const auto& [E, N] : Edges)
        if (!Border[E.first] && !Border[E.second]) Up[Root(Up, E.first)] = Root(Up, E.second);
    for (size_t I = 0; I < Up.size(); I++)
        if (!Border[I] && ++Count[Root(Up, I)] >= 4) return false;
    return true;
}

LaidDecals LayDecals(const std::vector<DecalTriangle>& Decals, const std::function<PatchTriangle(size_t)>& Written)
{
    LaidDecals Out;
    std::vector<size_t> SheetOf;
    Out.Levels = DecalLevels(Decals, SheetOf);
    std::map<size_t, std::vector<size_t>> Laid;
    for (size_t I = 0; I < Decals.size(); I++)
        if (Out.Levels[I] > 0) Out.Heaped++;
        else Laid[SheetOf[I]].push_back(I);
    for (auto& [Number, Mine] : Laid)
    {
        std::vector<PatchTriangle> Sheet;
        for (const size_t I : Mine) Sheet.push_back(Written(I));
        if (ThinSheet(Sheet))
        {
            Out.Sheets.push_back({ std::move(Mine), std::move(Sheet) });
            continue;
        }
        for (const size_t I : Mine) Out.Levels[I] = 1;
        Out.Knotted += Mine.size();
    }
    return Out;
}

// How far a decal's patch stands off the surface under it, the way it faces. On the surface's
// own plane cod2map cuts the two against each other ("coalescing coincident windings") and their
// slivers stop it (tris_mergeconcave.cpp: zm_genesis): 1/16 of a unit off. Those over another decal are
// in the world's models (MapRadiantDecals.h), 1/100 more for each under it
double DecalLift(int Level) { return 0.0625 + 0.01 * Level; }

std::vector<V3> Lifted(const PatchGrid& G, const V3& Facing, double Lift)
{
    std::map<std::array<int64_t, 3>, V3> Normals;
    const auto P = [&G](size_t X, size_t Y) -> const V3& { return G.Ctrl[X * G.Height + Y].P; };
    for (size_t X = 0; X + 1 < G.Width; X++)
        for (size_t Y = 0; Y + 1 < G.Height; Y++)
        {
            const std::array<V3, 4> C = { P(X, Y), P(X + 1, Y), P(X + 1, Y + 1), P(X, Y + 1) };
            const V3 N = Cross(Sub(C[2], C[0]), Sub(C[3], C[1]));
            for (const V3& Q : C)
            {
                V3& Of = Normals.try_emplace(CornerKey(Q), V3{ 0, 0, 0 }).first->second;
                Of = Add(Of, N);
            }
        }
    std::vector<V3> Out;
    Out.reserve(G.Ctrl.size());
    for (const PatchCorner& C : G.Ctrl)
    {
        const auto It = Normals.find(CornerKey(C.P));
        const V3 N = It != Normals.end() && Length(It->second) > 1e-6 ? It->second : Facing;
        Out.push_back(Add(C.P, Mul(N, Lift / (std::max)(Length(N), 1e-9))));
    }
    return Out;
}

std::string LayerEnding(const std::string& Layer)
{
    std::string Out = "_";
    for (const char C : Layer)
        if (std::isalnum((unsigned char)C)) Out += (char)std::tolower((unsigned char)C);
    return Out;
}

std::string DecalMaterial(const MapScene& Scene, const Surface& S, size_t K, RadiantGdt* Gdt)
{
    const WorldSurface* Was = WorldRebuild::Told(Scene, S, K);
    if (!Gdt || !Was || Was->DecalLayer.empty() || Scene.LayerWeights(S.Material)) return S.Material;
    const std::string Name = S.Material + LayerEnding(Was->DecalLayer);
    Gdt->DecalLayers.emplace(Name, std::make_pair(S.Material, Was->DecalLayer));
    return Name;
}
}
