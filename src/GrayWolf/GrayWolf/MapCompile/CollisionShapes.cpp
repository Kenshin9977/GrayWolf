#include "stdafx.h"

#include "CollisionShapes.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

namespace Maps
{
using namespace RadiantGeometry;

namespace
{
    // B's side on the plane Normal . p = Dist
    void AddSide(Brush& B, const V3& Normal, double Dist)
    {
        BrushSide S;
        for (int J = 0; J < 3; J++) S.Normal[J] = (float)Normal[J];
        S.Dist = (float)Dist;
        B.Sides.push_back(S);
    }

    // Whether Loop (around N) turns the same way at every corner (straight allowed)
    bool Convex(const std::vector<V3>& Loop, const V3& N)
    {
        for (size_t J = 0; J < Loop.size(); J++)
        {
            const V3& A = Loop[(J + Loop.size() - 1) % Loop.size()];
            const V3& B = Loop[J];
            const V3& C = Loop[(J + 1) % Loop.size()];
            const V3 E1 = Sub(B, A), E2 = Sub(C, B);
            if (Dot(Cross(E1, E2), N) < -1e-6 * Length(E1) * Length(E2)) return false;
        }
        return true;
    }

    // Loop without its straight corners (sine below 1e-5): no two sides on one plane
    std::vector<V3> Corners(const std::vector<V3>& Loop)
    {
        std::vector<V3> Out;
        for (size_t J = 0; J < Loop.size(); J++)
        {
            const V3& A = Loop[(J + Loop.size() - 1) % Loop.size()];
            const V3& B = Loop[J];
            const V3& C = Loop[(J + 1) % Loop.size()];
            const V3 E1 = Sub(B, A), E2 = Sub(C, B);
            if (Length(Cross(E1, E2)) > 1e-5 * Length(E1) * Length(E2)) Out.push_back(B);
        }
        return Out;
    }
}

bool Prism(const V3 P[3], double Thick, Brush& B)
{
    V3 N = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
    const double Twice = Length(N);
    double Longest = 0;
    for (int J = 0; J < 3; J++) Longest = (std::max)(Longest, Length(Sub(P[(J + 1) % 3], P[J])));
    if (Twice < 0.01 || Twice / Longest < 0.05) return false;
    N = Mul(N, 1.0 / Twice);
    AddSide(B, N, Dot(N, P[0]));
    AddSide(B, Mul(N, -1), -(Dot(N, P[0]) - Thick));
    for (int J = 0; J < 3; J++)
    {
        V3 E = Cross(Sub(P[(J + 1) % 3], P[J]), N);
        E = Mul(E, 1.0 / Length(E));
        if (Dot(E, Sub(P[(J + 2) % 3], P[J])) > 0) E = Mul(E, -1);
        AddSide(B, E, Dot(E, P[J]));
    }
    return true;
}

void PolygonPrism(const std::vector<V3>& Loop, const V3& N, double D, double Thick, Brush& B)
{
    AddSide(B, N, D);
    AddSide(B, Mul(N, -1), -(D - Thick));
    V3 Centre = { 0, 0, 0 };
    for (const V3& P : Loop) Centre = Add(Centre, Mul(P, 1.0 / (double)Loop.size()));
    for (size_t J = 0; J < Loop.size(); J++)
    {
        const V3& A = Loop[J];
        V3 E = Cross(Sub(Loop[(J + 1) % Loop.size()], A), N);
        E = Mul(E, 1.0 / Length(E));
        if (Dot(E, Sub(Centre, A)) > 0) E = Mul(E, -1);
        AddSide(B, E, Dot(E, A));
    }
}

Brush BoxBrush(const double* From, const double* To, uint32_t Contents, const std::string& Material)
{
    Brush B;
    B.Contents = Contents;
    for (int K = 0; K < 3; K++)
        for (int Sign = -1; Sign <= 1; Sign += 2)
        {
            BrushSide S;
            S.Normal[0] = S.Normal[1] = S.Normal[2] = 0;
            S.Normal[K] = (float)Sign;
            S.Dist = (float)(Sign > 0 ? To[K] : -From[K]);
            S.Material = Material;
            B.Sides.push_back(S);
        }
    return B;
}

Brush MovedBrush(Brush B, const float* Origin, const float* Axis)
{
    for (auto& S : B.Sides)
    {
        const float N[3] = { S.Normal[0], S.Normal[1], S.Normal[2] };
        for (int K = 0; K < 3; K++) S.Normal[K] = N[0] * Axis[K] + N[1] * Axis[3 + K] + N[2] * Axis[6 + K];
        S.Dist += S.Normal[0] * Origin[0] + S.Normal[1] * Origin[1] + S.Normal[2] * Origin[2];
    }
    return B;
}

std::vector<Polygon> CoplanarPolygons(const std::vector<std::array<V3, 3>>& Tris, size_t& Dropped, double Tol, double MinDot)
{
    constexpr size_t MaxCorners = 24;
    using Key = std::array<int64_t, 3>;
    const auto EdgeOf = [&](const V3& A, const V3& B) {
        const Key Ka = CornerKey(A), Kb = CornerKey(B);
        return Ka < Kb ? std::make_pair(Ka, Kb) : std::make_pair(Kb, Ka);
    };
    std::vector<V3> Normals(Tris.size());
    std::vector<char> Usable(Tris.size(), 0), Used(Tris.size(), 0);
    std::map<std::pair<Key, Key>, std::vector<size_t>> Edges;
    for (size_t T = 0; T < Tris.size(); T++)
    {
        const auto& P = Tris[T];
        const V3 N = Cross(Sub(P[1], P[0]), Sub(P[2], P[0]));
        const double Twice = Length(N);
        double Longest = 0;
        for (int J = 0; J < 3; J++) Longest = (std::max)(Longest, Length(Sub(P[(J + 1) % 3], P[J])));
        if (Twice < 0.01 || Twice / Longest < 0.05) continue;
        Normals[T] = Mul(N, 1.0 / Twice);
        Usable[T] = 1;
        for (int J = 0; J < 3; J++) Edges[EdgeOf(P[J], P[(J + 1) % 3])].push_back(T);
    }
    std::vector<Polygon> Out;
    for (size_t T = 0; T < Tris.size(); T++)
    {
        if (!Usable[T])
        {
            Dropped++;
            continue;
        }
        if (Used[T]) continue;
        Used[T] = 1;
        Polygon G{ { Tris[T][0], Tris[T][1], Tris[T][2] }, Normals[T], Dot(Normals[T], Tris[T][0]), 1 };
        // the loop's corners on G's plane
        const auto Flat = [&G](std::vector<V3> Loop) {
            for (V3& P : Loop) P = Sub(P, Mul(G.N, Dot(G.N, P) - G.D));
            return Loop;
        };
        for (bool Grew = true; Grew && G.Loop.size() < MaxCorners;)
        {
            Grew = false;
            for (size_t E = 0; E < G.Loop.size() && !Grew; E++)
            {
                const V3& A = G.Loop[E];
                const V3& B = G.Loop[(E + 1) % G.Loop.size()];
                const auto It = Edges.find(EdgeOf(A, B));
                if (It == Edges.end()) continue;
                for (const size_t U : It->second)
                {
                    if (Used[U] || Dot(Normals[U], G.N) < MinDot) continue;
                    const Key Ka = CornerKey(A), Kb = CornerKey(B);
                    const V3* C = nullptr;
                    for (const V3& Q : Tris[U])
                        if (const Key K = CornerKey(Q); K != Ka && K != Kb) C = &Q;
                    if (!C || std::fabs(Dot(G.N, *C) - G.D) > Tol) continue;
                    std::vector<V3> Next = G.Loop;
                    Next.insert(Next.begin() + (std::ptrdiff_t)E + 1, *C);
                    if (!Convex(Flat(Next), G.N)) continue;
                    G.Loop = std::move(Next);
                    Used[U] = 1;
                    G.Triangles++;
                    Grew = true;
                    break;
                }
            }
        }
        G.Loop = Corners(Flat(G.Loop));
        if (G.Loop.size() >= 3) Out.push_back(std::move(G));
        else Dropped += G.Triangles;
    }
    return Out;
}

bool Sliver(const V3& A, const V3& B, const V3& C, double MinArea)
{
    if (!(MinArea > 0)) return false;
    const double Area = Length(Cross(Sub(B, A), Sub(C, A))) / 2;
    const double Longest = (std::max)({ Length(Sub(B, A)), Length(Sub(C, B)), Length(Sub(A, C)) });
    return Area < MinArea || 2 * Area / Longest < 0.1;
}
std::vector<TerrainGrid> TerrainGrids(const std::vector<std::array<V3, 3>>& Tris, std::vector<std::array<V3, 3>>& Rest, double MinArea)
{
    constexpr size_t MaxCells = 16;
    using Key = std::array<int64_t, 3>;
    using Edge = std::pair<Key, Key>;
    const auto EdgeOf = [](const Key& A, const Key& B) { return A < B ? Edge(A, B) : Edge(B, A); };
    std::map<Key, V3> Points;
    std::vector<std::array<Key, 3>> Corners(Tris.size());
    std::vector<V3> Normals(Tris.size());
    std::map<Edge, std::vector<size_t>> Edges;
    for (size_t T = 0; T < Tris.size(); T++)
    {
        for (int J = 0; J < 3; J++)
        {
            Corners[T][J] = CornerKey(Tris[T][J]);
            Points.emplace(Corners[T][J], Tris[T][J]);
        }
        Normals[T] = Cross(Sub(Tris[T][1], Tris[T][0]), Sub(Tris[T][2], Tris[T][0]));
        for (int J = 0; J < 3; J++) Edges[EdgeOf(Corners[T][J], Corners[T][(J + 1) % 3])].push_back(T);
    }
    // the quads: each triangle, longest edge first, with an unpaired one across that edge
    const auto Longest = [&](size_t T) {
        int Best = 0;
        double Len = -1;
        for (int J = 0; J < 3; J++)
            if (const double L = Length(Sub(Tris[T][(J + 1) % 3], Tris[T][J])); L > Len) Len = L, Best = J;
        return std::make_pair(Len, Best);
    };
    std::vector<size_t> Order(Tris.size());
    for (size_t T = 0; T < Order.size(); T++) Order[T] = T;
    std::stable_sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Longest(A).first > Longest(B).first; });
    std::vector<char> Paired(Tris.size(), 0);
    std::vector<std::array<Key, 4>> Loops;     // corners counter-clockwise as the triangles turn: p, r, q, s
    std::vector<std::pair<Key, Key>> Diagonals;
    for (size_t T = 0; T < Tris.size(); T++)
        if (Sliver(Tris[T][0], Tris[T][1], Tris[T][2], MinArea)) Paired[T] = 2;   // to Rest
    for (const size_t T : Order)
    {
        if (Paired[T]) continue;
        const int J = Longest(T).second;
        const Key P = Corners[T][J], Q = Corners[T][(J + 1) % 3], R = Corners[T][(J + 2) % 3];
        if (P == Q || Q == R || R == P) continue;
        for (const size_t U : Edges[EdgeOf(P, Q)])
        {
            if (U == T || Paired[U] || Dot(Normals[U], Normals[T]) <= 0) continue;
            Key S{};
            int Others = 0;
            for (const Key& K : Corners[U])
                if (K != P && K != Q) S = K, Others++;
            if (Others != 1 || S == R) continue;
            Paired[T] = Paired[U] = 1;
            // T turns P, Q, R and U Q, P, S: the quad turns P, S, Q, R
            Loops.push_back({ P, S, Q, R });
            Diagonals.push_back(EdgeOf(P, Q));
            break;
        }
    }
    for (size_t T = 0; T < Tris.size(); T++)
        if (Paired[T] != 1) Rest.push_back(Tris[T]);
    std::map<Edge, std::vector<size_t>> QuadEdges;
    for (size_t Q = 0; Q < Loops.size(); Q++)
        for (int K = 0; K < 4; K++) QuadEdges[EdgeOf(Loops[Q][K], Loops[Q][(K + 1) % 4])].push_back(Q);
    // the cell across side 1 (right) or 2 (top) of cell (Q, K): K its bottom-left corner
    using Cell = std::pair<size_t, int>;
    const auto Across = [&](const Cell& C, int Side, Cell& Out) {
        const auto& L = Loops[C.first];
        const Key& A = L[(C.second + Side) % 4];
        const Key& B = L[(C.second + Side + 1) % 4];
        for (const size_t Q : QuadEdges[EdgeOf(A, B)])
        {
            if (Q == C.first) continue;
            const auto& M = Loops[Q];
            for (int K = 0; K < 4; K++)
                if (Side == 1 ? M[K] == A && M[(K + 3) % 4] == B : M[K] == B && M[(K + 1) % 4] == A)
                {
                    Out = { Q, K };
                    return true;
                }
        }
        return false;
    };
    // grids grown from the quads with the fewest neighbours (corners, edges) first, the largest
    // of the four ways round kept
    std::vector<size_t> Seeds(Loops.size()), Neighbours(Loops.size(), 0);
    for (size_t Q = 0; Q < Loops.size(); Q++)
    {
        Seeds[Q] = Q;
        for (int K = 0; K < 4; K++) Neighbours[Q] += QuadEdges[EdgeOf(Loops[Q][K], Loops[Q][(K + 1) % 4])].size() - 1;
    }
    std::stable_sort(Seeds.begin(), Seeds.end(), [&](size_t A, size_t B) { return Neighbours[A] < Neighbours[B]; });
    std::vector<char> Used(Loops.size(), 0);
    std::vector<TerrainGrid> Out;
    for (const size_t Seed : Seeds)
    {
        if (Used[Seed]) continue;
        std::vector<std::vector<Cell>> Best;
        size_t BestCells = 0;
        for (int K0 = 0; K0 < 4; K0++)
        {
            std::set<size_t> Taken = { Seed };
            std::vector<std::vector<Cell>> Rows(1, { { Seed, K0 } });
            for (Cell Next; Rows[0].size() < MaxCells && Across(Rows[0].back(), 1, Next) && !Used[Next.first] && Taken.insert(Next.first).second;)
                Rows[0].push_back(Next);
            while (Rows.size() < MaxCells)
            {
                std::vector<Cell> Up;
                std::set<size_t> Adding;
                bool Fits = true;
                for (const Cell& C : Rows.back())
                {
                    Cell T;
                    if (!Across(C, 2, T) || Used[T.first] || Taken.count(T.first) || !Adding.insert(T.first).second)
                    {
                        Fits = false;
                        break;
                    }
                    Up.push_back(T);
                }
                for (size_t I = 0; Fits && I + 1 < Up.size(); I++)
                {
                    Cell R;
                    Fits = Across(Up[I], 1, R) && R == Up[I + 1];
                }
                if (!Fits) break;
                Taken.insert(Adding.begin(), Adding.end());
                Rows.push_back(std::move(Up));
            }
            if (Taken.size() > BestCells) BestCells = Taken.size(), Best = std::move(Rows);
        }
        // cells (i, along) of rows of cells (j, across), the .map's rows along i: Ctrl[i][j] the
        // bottom-left corner of cell (i, j). (row 1 - row 0) x (column 1 - column 0) is then
        // (Br - Bl) x (Tl - Bl), the way the triangles face (Ctrl[j][i], rows across, wrote
        // every collision patch facing down: traces from above went through mp_nuked's ground)
        const size_t Width = Best[0].size(), Height = Best.size();
        TerrainGrid G;
        G.Ctrl.assign(Width + 1, std::vector<V3>(Height + 1));
        G.Turned.assign(Width + 1, std::vector<char>(Height + 1, 0));
        for (size_t J = 0; J < Height; J++)
            for (size_t I = 0; I < Width; I++)
            {
                const auto& [Q, K] = Best[J][I];
                Used[Q] = 1;
                const auto& L = Loops[Q];
                const Key& Bl = L[K];
                const Key& Br = L[(K + 1) % 4];
                const Key& Tr = L[(K + 2) % 4];
                const Key& Tl = L[(K + 3) % 4];
                G.Ctrl[I][J] = Points[Bl];
                G.Ctrl[I + 1][J] = Points[Br];
                G.Ctrl[I][J + 1] = Points[Tl];
                G.Ctrl[I + 1][J + 1] = Points[Tr];
                G.Turned[I][J] = Diagonals[Q] == EdgeOf(Bl, Tr);
            }
        Out.push_back(std::move(G));
    }
    return Out;
}
}
