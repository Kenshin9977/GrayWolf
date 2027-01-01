#include "stdafx.h"

#include "MapRadiantJoin.h"

#include "MapRadiantGeometry.h"
#include "ParallelFor.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
#include <unordered_map>

namespace Maps
{
namespace
{
    using namespace RadiantGeometry;

    constexpr double Weld = 0.02;          // points closer are one
    constexpr double UvClose = 1.0 / 400;  // UVs closer are one, whole repeats aside
    constexpr int ColourClose = 2;         // of 255
    // folded back on itself: a sheet's two sides (a fence's), which are two patches. A hard edge parts nothing:
    // a patch holds no normals, and the compiler smooths by angle alike inside one and between two (zm_giant's
    // meshes: 0.3 % and 0.1 % of the flat edges hard, 85 % and 99 % of those folded by more than 72 degrees)
    constexpr double Back = -0.9;
    constexpr double Flat = 0.002;         // how far off a plane, or a line, a point left out may be
    constexpr int MostCells = 125;         // a grid's cells a side (the stock maps' patches go to 126 points)
    constexpr double PatchCost = 200;      // of a patch, a point costing 1 (the map compiler counts the patches, not their points)

    // ---- one component: triangles joined through shared edges

    struct Component
    {
        std::vector<PatchCorner> Points;
        std::vector<std::array<int, 3>> Tris;
    };

    using Beside = std::vector<std::array<int, 3>>;   // the triangle across edge K (corner K to K + 1), -1 none

    uint64_t EdgeKey(int A, int B) { return ((uint64_t)(uint32_t)A << 32) | (uint32_t)B; }

    Beside Neighbours(const std::vector<std::array<int, 3>>& Tris)
    {
        std::unordered_map<uint64_t, int> At;   // a directed edge -> its triangle * 3 + edge (-2: several)
        At.reserve(Tris.size() * 3);
        for (size_t T = 0; T < Tris.size(); T++)
            for (int K = 0; K < 3; K++)
                if (const auto [It, New] = At.emplace(EdgeKey(Tris[T][K], Tris[T][(K + 1) % 3]), (int)(T * 3) + K); !New) It->second = -2;
        Beside Out(Tris.size(), { -1, -1, -1 });
        for (size_t T = 0; T < Tris.size(); T++)
            for (int K = 0; K < 3; K++)
            {
                const auto Mine = At.find(EdgeKey(Tris[T][K], Tris[T][(K + 1) % 3])), Other = At.find(EdgeKey(Tris[T][(K + 1) % 3], Tris[T][K]));
                if (Mine->second >= 0 && Other != At.end() && Other->second >= 0) Out[T][K] = Other->second / 3;
            }
        return Out;
    }

    // whether C is what the straight line from A to B gives at C's place
    bool OnLine(const PatchCorner& A, const PatchCorner& C, const PatchCorner& B)
    {
        const V3 D = Sub(B.P, A.P);
        const double L2 = Dot(D, D);
        if (L2 < Weld * Weld) return false;
        const double T = Dot(Sub(C.P, A.P), D) / L2;
        if (T <= 0 || T >= 1 || Length(Sub(C.P, Add(A.P, Mul(D, T)))) > Flat) return false;
        for (int K = 0; K < 2; K++)
            if (std::fabs(A.Uv[K] + (B.Uv[K] - A.Uv[K]) * T - C.Uv[K]) > UvClose) return false;
        for (int K = 0; K < 4; K++)
            if (std::fabs(A.C[K] + (B.C[K] - A.C[K]) * T - C.C[K]) > ColourClose) return false;
        return true;
    }

    // whether Q lies where triangle (A, B, C) carried on would be (its plane, its UVs, its colours)
    bool Carries(const PatchCorner& A, const PatchCorner& B, const PatchCorner& C, const PatchCorner& Q)
    {
        const V3 E1 = Sub(B.P, A.P), E2 = Sub(C.P, A.P), D = Sub(Q.P, A.P);
        const V3 N = Cross(E1, E2);
        const double L2 = Dot(N, N);
        if (L2 < 1e-12 || std::fabs(Dot(N, D)) > Flat * std::sqrt(L2)) return false;
        const double S = Dot(Cross(D, E2), N) / L2, T = Dot(Cross(E1, D), N) / L2;
        const double Room = 1 + std::fabs(S) + std::fabs(T);   // the corners' own rounding carried on
        for (int K = 0; K < 2; K++)
            if (std::fabs(A.Uv[K] + (B.Uv[K] - A.Uv[K]) * S + (C.Uv[K] - A.Uv[K]) * T - Q.Uv[K]) > UvClose / 4 * Room) return false;
        for (int K = 0; K < 4; K++)
            if (std::fabs(A.C[K] + (B.C[K] - A.C[K]) * S + (C.C[K] - A.C[K]) * T - Q.C[K]) > Room) return false;
        return true;
    }

    // The component without the points its surface runs straight through (the map compiler's, where
    // other geometry touches an edge; a flat stretch's own): each collapsed along an edge when the
    // triangles round it then draw the same surface. How many were left out.
    size_t LeaveOutStraight(Component& C)
    {
        std::vector<std::vector<int>> Of(C.Points.size());   // each point's triangles
        for (size_t T = 0; T < C.Tris.size(); T++)
            for (const int V : C.Tris[T]) Of[(size_t)V].push_back((int)T);
        std::vector<char> Gone(C.Tris.size(), 0), Queued(C.Points.size(), 1);
        std::vector<int> Next(C.Points.size());
        std::iota(Next.begin(), Next.end(), 0);
        size_t Left = 0;
        const auto P = [&C](int V) -> const PatchCorner& { return C.Points[(size_t)V]; };
        std::vector<std::pair<int, int>> Round;   // the point's triangles in turn: (point after it, point before it)
        for (size_t At = 0; At < Next.size(); At++)
        {
            const int V = Next[At];
            Queued[(size_t)V] = 0;
            const std::vector<int>& Mine = Of[(size_t)V];
            if (Mine.empty() || Mine.size() > 64) continue;
            Round.clear();
            for (const int T : Mine)
                for (int K = 0; K < 3; K++)
                    if (C.Tris[(size_t)T][K] == V) Round.emplace_back(C.Tris[(size_t)T][(K + 1) % 3], C.Tris[(size_t)T][(K + 2) % 3]);
            // in order round it: an open fan from its first edge, a closed one from anywhere
            size_t First = 0;
            bool Open = false;
            for (size_t I = 0; I < Round.size() && !Open; I++)
                if (std::none_of(Round.begin(), Round.end(), [&](const auto& R) { return R.second == Round[I].first; })) First = I, Open = true;
            std::swap(Round[0], Round[First]);
            bool Whole = true;
            for (size_t I = 1; I < Round.size() && Whole; I++)
            {
                size_t J = I;
                while (J < Round.size() && Round[J].first != Round[I - 1].second) J++;
                Whole = J < Round.size();
                if (Whole) std::swap(Round[I], Round[J]);
            }
            if (!Whole || (!Open && Round.back().second != Round[0].first)) continue;
            // where the surface bends round it: none (a flat stretch), or a line through it
            std::vector<int> Bends;
            for (size_t I = Open ? 1 : 0; I < Round.size(); I++)
            {
                const auto& Before = Round[(I + Round.size() - 1) % Round.size()];
                if (!Carries(P(V), P(Before.first), P(Before.second), P(Round[I].second))) Bends.push_back(Round[I].first);
            }
            std::vector<int> Onto;
            if (Open)
            {
                if (!Bends.empty() || !OnLine(P(Round[0].first), P(V), P(Round.back().second))) continue;
                Onto = { Round[0].first, Round.back().second };
            }
            else if (Bends.empty())
                for (const auto& R : Round) Onto.push_back(R.first);
            else if (Bends.size() == 2 && OnLine(P(Bends[0]), P(V), P(Bends[1])))
                Onto = Bends;
            else
                continue;
            for (const int W : Onto)
            {
                bool Fits = true;
                for (const auto& [A, B] : Round)
                {
                    if (A == W || B == W) continue;
                    const V3 Was = Cross(Sub(P(A).P, P(V).P), Sub(P(B).P, P(V).P)), Is = Cross(Sub(P(A).P, P(W).P), Sub(P(B).P, P(W).P));
                    const double Lw = Length(Was), Li = Length(Is), Edge = Length(Sub(P(A).P, P(B).P));
                    Fits = Fits && Li > 0.05 * Edge && Dot(Was, Is) > 0.9999 * Lw * Li;
                }
                size_t Going = 0;
                for (const auto& [A, B] : Round) Going += A == W || B == W;
                if (!Fits || Going == 0 || Going > 2) continue;
                // each neighbour of both is a corner of a triangle that goes; W has it in one or two of its own
                {
                    std::vector<int> Both;
                    for (const int T : Of[(size_t)W])
                        for (const int Q : C.Tris[(size_t)T])
                            if (Q != W && Q != V && std::any_of(Round.begin(), Round.end(), [Q](const auto& R) { return R.first == Q || R.second == Q; })) Both.push_back(Q);
                    std::sort(Both.begin(), Both.end());
                    Both.erase(std::unique(Both.begin(), Both.end()), Both.end());
                    if (Both.size() != Going) continue;
                }
                const std::vector<int> Was = Mine;
                for (const int T : Was)
                {
                    auto& Tri = C.Tris[(size_t)T];
                    if (Tri[0] == W || Tri[1] == W || Tri[2] == W)
                    {
                        Gone[(size_t)T] = 1;
                        for (const int Q : Tri)
                            if (Q != V) std::erase(Of[(size_t)Q], T);
                        continue;
                    }
                    for (int& Q : Tri)
                        if (Q == V) Q = W;
                    Of[(size_t)W].push_back(T);
                }
                Of[(size_t)V].clear();
                Left++;
                for (const auto& [A, B] : Round)
                    for (const int Q : { A, B })
                        if (!Queued[(size_t)Q]) Queued[(size_t)Q] = 1, Next.push_back(Q);
                break;
            }
        }
        if (Left)
        {
            size_t N = 0;
            for (size_t T = 0; T < C.Tris.size(); T++)
                if (!Gone[T]) C.Tris[N++] = C.Tris[T];
            C.Tris.resize(N);
        }
        return Left;
    }

    // ---- grids over a component's triangles

    struct Cell
    {
        int T1 = -1, T2 = -1;   // its triangles (-1: a triangle without area, a row drawn to one point)
        bool Turned = false;
    };
    struct Candidate
    {
        int W = 0, H = 0;           // cells
        std::vector<int> V;         // (W + 1) x (H + 1) points, by X then Y
        std::vector<Cell> Cells;    // W x H
        const Cell& At(int X, int Y) const { return Cells[(size_t)(X * H + Y)]; }
        int Point(int X, int Y) const { return V[(size_t)(X * (H + 1) + Y)]; }
    };

    // The grid being grown, in the middle of a board large enough for any
    class Grower
    {
    public:
        Grower(const std::vector<std::array<int, 3>>& T, const Beside& B) : Tris(T), Next(B), Stamp(T.size(), 0) {}

        // Grids from the cell of triangles A and the one across its edge E: grown along one axis then
        // the other (Across: Y first), each way they stop at given to Take
        template <class F>
        void From(int A, int E, bool Across, const F& Take)
        {
            const int B = Next[(size_t)A][(size_t)E];
            const auto& Ta = Tris[(size_t)A];
            const int P = Ta[(size_t)E], Q = Ta[(size_t)(E + 1) % 3], R = Ta[(size_t)(E + 2) % 3], S = Third(B, P, Q);
            // counter-clockwise P, S, Q, R; split from P to Q
            Query++;
            X0 = Y0 = Middle, X1 = Y1 = Middle + 1;
            Board[X0][Y0] = P, Board[X1][Y0] = S, Board[X1][Y1] = Q, Board[X0][Y1] = R;
            Cells[X0][Y0] = { A, B, true };
            Stamp[(size_t)A] = Stamp[(size_t)B] = Query;
            Sx = X0, Sy = Y0;
            for (int Trims = 0;; Trims++)
            {
                bool Any = Trims == 0;   // else a part of the grid taken before
                for (bool Grew = true; Grew;)
                {
                    Grew = false;
                    // right and left, then top and bottom (or the other way about)
                    for (const int Pair : { Across ? 1 : 0, Across ? 0 : 1 })
                        for (const int Side : { Pair, Pair + 2 })
                            while (Extend(Side)) Grew = Any = true;
                }
                // a side whose triangles all meet in one point: a last row drawn to it (the grid taken
                // so, then grown on without)
                const std::array<int, 4> Was = { X0, X1, Y0, Y1 };
                CapTris.clear();
                for (int Side = 0; Side < 4; Side++) Cap(Side);
                if (Any) Take(Copy());
                for (const int T : CapTris) Stamp[(size_t)T] = 0;
                X0 = Was[0], X1 = Was[1], Y0 = Was[2], Y1 = Was[3];
                if (Trims == MostTrims || !Trim()) return;
            }
        }

    private:
        static constexpr int MostTrims = 12, Size = 2 * MostCells + 4, Middle = MostCells + 1;
        const std::vector<std::array<int, 3>>& Tris;
        const Beside& Next;
        std::vector<uint32_t> Stamp;
        uint32_t Query = 0;
        int Board[Size][Size];
        Cell Cells[Size][Size];
        int X0 = 0, X1 = 0, Y0 = 0, Y1 = 0, Sx = 0, Sy = 0;
        std::vector<int> CapTris;   // the triangles of the rows drawn to a point
        int New[Size];      // the row being added: its points, its cells
        Cell Row[Size];
        int KeepFrom[4] = {}, KeepTo[4] = {};   // the cells of each side a row could be added to, round the seed's

        int Third(int T, int A, int B) const
        {
            for (const int V : Tris[(size_t)T])
                if (V != A && V != B) return V;
            return -1;
        }
        // the triangle across the edge of T from A to B (either way round)
        int Over(int T, int A, int B) const
        {
            const auto& Q = Tris[(size_t)T];
            for (size_t K = 0; K < 3; K++)
                if ((Q[K] == A && Q[(K + 1) % 3] == B) || (Q[K] == B && Q[(K + 1) % 3] == A)) return Next[(size_t)T][K];
            return -1;
        }
        // side 0 right, 1 top, 2 left, 3 bottom, walked with the grid on the left: its cells' count, the
        // board's place of its point I, of the point outside it, of cell I outside it
        int Count(int Side) const { return Side % 2 == 0 ? Y1 - Y0 : X1 - X0; }
        std::pair<int, int> Inner(int Side, int I) const
        {
            return Side == 0 ? std::pair{ X1, Y0 + I } : Side == 1 ? std::pair{ X1 - I, Y1 } : Side == 2 ? std::pair{ X0, Y1 - I } : std::pair{ X0 + I, Y0 };
        }
        std::pair<int, int> Outer(int Side, int I) const
        {
            auto [X, Y] = Inner(Side, I);
            (Side % 2 == 0 ? X : Y) += Side < 2 ? 1 : -1;
            return { X, Y };
        }
        std::pair<int, int> CellAt(int Side, int I) const
        {
            return Side == 0 ? std::pair{ X1, Y0 + I } : Side == 1 ? std::pair{ X1 - I - 1, Y1 } : Side == 2 ? std::pair{ X0 - 1, Y1 - I - 1 } : std::pair{ X0 + I, Y0 - 1 };
        }
        // the grid's cell behind cell I of a side
        const Cell& Behind(int Side, int I) const
        {
            auto [X, Y] = CellAt(Side, I);
            (Side % 2 == 0 ? X : Y) += Side < 2 ? -1 : 1;
            return Cells[X][Y];
        }
        int Point(int Side, int I) const
        {
            const auto [X, Y] = Inner(Side, I);
            return Board[X][Y];
        }
        // the triangle outside edge I of a side
        int Outside(int Side, int I) const
        {
            const int A = Point(Side, I), B = Point(Side, I + 1);
            if (A == B) return -1;
            const Cell& C = Behind(Side, I);
            for (const int T : { C.T1, C.T2 })
            {
                if (T < 0) continue;
                const auto& Q = Tris[(size_t)T];
                for (size_t K = 0; K < 3; K++)
                    if (Q[K] == A && Q[(K + 1) % 3] == B)
                    {
                        const int O = Next[(size_t)T][K];
                        return O >= 0 && Stamp[(size_t)O] != Query ? O : -1;
                    }
            }
            return -1;
        }
        // cell I of a side with its outer triangle O drawn to the outer point I (First) or I + 1
        bool Make(int Side, int I, int O, bool First, int& Wi, int& Wn)
        {
            const int Vi = Point(Side, I), Vn = Point(Side, I + 1), X = Third(O, Vi, Vn);
            const int T = First ? Over(O, Vn, X) : Over(O, Vi, X);
            if (T < 0 || T == O || Stamp[(size_t)T] == Query) return false;
            const int Q = First ? Third(T, Vn, X) : Third(T, Vi, X);
            if (Q < 0 || Q == Vi || Q == Vn) return false;
            Wi = First ? X : Q, Wn = First ? Q : X;
            Row[I] = { O, T, (Side % 2 == 1) == First };
            return true;
        }
        // the rows' cells from the seed's outward, as far as they go: false when not all of them
        bool Try(int Side, bool First)
        {
            const int N = Count(Side);
            const int At = Side == 0 ? Sy - Y0 : Side == 1 ? X1 - 1 - Sx : Side == 2 ? Y1 - 1 - Sy : Sx - X0;
            int From = At, To = At;   // the cells made: [From, To)
            const int O = Outside(Side, At);
            if (O < 0) return false;
            int Wi = -1, Wn = -1;
            if (!Make(Side, At, O, First, Wi, Wn)) return false;
            New[At] = Wi, New[At + 1] = Wn;
            To = At + 1;
            for (int I = At + 1; I < N; I++, To++)
            {
                const int Q = Outside(Side, I);
                if (Q < 0) break;
                const bool F = Third(Q, Point(Side, I), Point(Side, I + 1)) == New[I];
                if (!Make(Side, I, Q, F, Wi, Wn) || Wi != New[I]) break;
                New[I + 1] = Wn;
            }
            for (int I = At - 1; I >= 0; I--, From--)
            {
                const int Q = Outside(Side, I);
                if (Q < 0) break;
                const bool F = Third(Q, Point(Side, I), Point(Side, I + 1)) != New[I + 1];
                if (!Make(Side, I, Q, F, Wi, Wn) || Wn != New[I + 1]) break;
                New[I] = Wi;
            }
            if (To - From > KeepTo[Side] - KeepFrom[Side]) KeepFrom[Side] = From, KeepTo[Side] = To;
            return From == 0 && To == N;
        }
        bool Extend(int Side)
        {
            KeepFrom[Side] = KeepTo[Side] = 0;
            if ((Side % 2 == 0 ? X1 - X0 : Y1 - Y0) >= MostCells) return false;
            const int N = Count(Side);
            for (const bool First : { true, false })
            {
                if (!Try(Side, First)) continue;
                // no triangle twice in the row
                bool Once = true;
                for (int I = 0; I < N && Once; I++)
                    for (const int T : { Row[I].T1, Row[I].T2 })
                    {
                        Once = Once && Stamp[(size_t)T] != Query;
                        Stamp[(size_t)T] = Query;
                    }
                if (!Once)
                {
                    // taken back: the triangles of the row alone
                    for (int I = 0; I < N; I++) Stamp[(size_t)Row[I].T1] = Stamp[(size_t)Row[I].T2] = 0;
                    continue;
                }
                Put(Side, N);
                return true;
            }
            return false;
        }
        void Put(int Side, int N)
        {
            for (int I = 0; I <= N; I++)
            {
                const auto [X, Y] = Outer(Side, I);
                Board[X][Y] = New[I];
            }
            for (int I = 0; I < N; I++)
            {
                const auto [X, Y] = CellAt(Side, I);
                Cells[X][Y] = Row[I];
            }
            (Side == 0 ? X1 : Side == 1 ? Y1 : Side == 2 ? X0 : Y0) += Side < 2 ? 1 : -1;
        }
        void Cap(int Side)
        {
            const int N = Count(Side);
            if (N < 2 || (Side % 2 == 0 ? X1 - X0 : Y1 - Y0) >= MostCells) return;
            int Apex = -1;
            for (int I = 0; I < N; I++)
            {
                const int O = Outside(Side, I);
                if (O < 0) return;
                const int X = Third(O, Point(Side, I), Point(Side, I + 1));
                if (Apex >= 0 && X != Apex) return;
                Apex = X;
                Row[I] = { O, -1, false };
            }
            for (int I = 0; I < N; I++)
                for (int J = 0; J < I; J++)
                    if (Row[I].T1 == Row[J].T1) return;
            for (int I = 0; I <= N; I++) New[I] = Apex;
            for (int I = 0; I < N; I++) Stamp[(size_t)Row[I].T1] = Query, CapTris.push_back(Row[I].T1);
            Put(Side, N);
        }
        Candidate Copy() const
        {
            Candidate C;
            C.W = X1 - X0, C.H = Y1 - Y0;
            for (int X = X0; X <= X1; X++)
                for (int Y = Y0; Y <= Y1; Y++) C.V.push_back(Board[X][Y]);
            for (int X = X0; X < X1; X++)
                for (int Y = Y0; Y < Y1; Y++) C.Cells.push_back(Cells[X][Y]);
            return C;
        }
        // The grid cut to the cells of the side that could take the most of a row, its seed kept, to
        // grow on; false when no side could take a cell, or the grid is one cell wide
        bool Trim()
        {
            int Best = -1;
            double Most = 0;
            for (int Side = 0; Side < 4; Side++)
            {
                const int N = Count(Side), Kept = KeepTo[Side] - KeepFrom[Side];
                if (Kept <= 0 || Kept >= N) continue;
                if ((double)Kept / N > Most) Most = (double)Kept / N, Best = Side;
            }
            if (Best < 0) return false;
            int A[4] = { X0, X1, Y0, Y1 };
            const int F = KeepFrom[Best], T = KeepTo[Best];
            if (Best == 0) A[2] = Y0 + F, A[3] = Y0 + T;
            else if (Best == 1) A[0] = X1 - T, A[1] = X1 - F;
            else if (Best == 2) A[2] = Y1 - T, A[3] = Y1 - F;
            else A[0] = X0 + F, A[1] = X0 + T;
            for (int X = X0; X < X1; X++)
                for (int Y = Y0; Y < Y1; Y++)
                    if (X < A[0] || X >= A[1] || Y < A[2] || Y >= A[3])
                        for (const int Q : { Cells[X][Y].T1, Cells[X][Y].T2 })
                            if (Q >= 0) Stamp[(size_t)Q] = 0;
            X0 = A[0], X1 = A[1], Y0 = A[2], Y1 = A[3];
            return true;
        }
    };

    // a triangle on its own as a grid of one cell, its last two points one
    Candidate Alone(const std::array<int, 3>& T, int Number)
    {
        return { 1, 1, { T[0], T[2], T[1], T[2] }, { { Number, -1, false } } };
    }

    double Cost(int W, int H) { return PatchCost + (double)(W + 1) * (H + 1); }

    // what a candidate saves against its triangles written two by two
    double Saves(const Candidate& C)
    {
        int N = 0;
        for (const Cell& Q : C.Cells) N += (Q.T1 >= 0) + (Q.T2 >= 0);
        return Cost(1, 1) / 2 * N - Cost(C.W, C.H);
    }

    // The part of C whose triangles are all free that saves most (none: no cell)
    Candidate FreePart(const Candidate& C, const std::vector<char>& Taken)
    {
        // the largest rectangle of free cells, a column of heights at a time
        std::vector<int> High((size_t)C.H, 0);
        double Most = -1e300;
        int Bx = 0, By = 0, Bw = 0, Bh = 0;
        for (int X = 0; X < C.W; X++)
        {
            for (int Y = 0; Y < C.H; Y++)
            {
                const Cell& Q = C.At(X, Y);
                const bool Free = (Q.T1 < 0 || !Taken[(size_t)Q.T1]) && (Q.T2 < 0 || !Taken[(size_t)Q.T2]);
                High[(size_t)Y] = Free ? High[(size_t)Y] + 1 : 0;
            }
            for (int Y = 0; Y < C.H; Y++)
            {
                int W = High[(size_t)Y];
                for (int Z = Y; Z < C.H && W > 0; Z++)
                {
                    W = (std::min)(W, High[(size_t)Z]);
                    if (W == 0) break;
                    const double S = Cost(1, 1) * W * (Z - Y + 1) - Cost(W, Z - Y + 1);
                    if (S > Most) Most = S, Bx = X - W + 1, By = Y, Bw = W, Bh = Z - Y + 1;
                }
            }
        }
        Candidate Out;
        if (Bw == 0) return Out;
        Out.W = Bw, Out.H = Bh;
        for (int X = Bx; X <= Bx + Bw; X++)
            for (int Y = By; Y <= By + Bh; Y++) Out.V.push_back(C.Point(X, Y));
        for (int X = Bx; X < Bx + Bw; X++)
            for (int Y = By; Y < By + Bh; Y++) Out.Cells.push_back(C.At(X, Y));
        return Out;
    }

    // The grids covering the triangles at the least cost found: those that save most first, each cut
    // to what is left when it comes up; again with the order shaken, the best kept
    std::vector<Candidate> Cover(const std::vector<Candidate>& All, const std::vector<std::array<int, 3>>& Tris, double& Total)
    {
        size_t Work = Tris.size();
        for (const Candidate& C : All) Work += C.Cells.size();
        const int Rounds = (int)std::clamp<size_t>(400000 / (std::max)(Work, (size_t)1), 1, 48);
        std::vector<Candidate> Best;
        Total = 1e300;
        for (int Round = 0; Round < Rounds; Round++)
        {
            uint64_t Seed = 0x9e3779b97f4a7c15ull * (uint64_t)(Round + 1);
            const auto Shake = [&]() {
                if (Round == 0) return 1.0;
                Seed ^= Seed << 13, Seed ^= Seed >> 7, Seed ^= Seed << 17;
                return 0.7 + 0.6 * (double)(Seed >> 11) / 9007199254740992.0;
            };
            struct Waiting
            {
                double Score;
                size_t Number;
                bool operator<(const Waiting& O) const { return Score != O.Score ? Score < O.Score : Number > O.Number; }
            };
            std::priority_queue<Waiting> Line;
            std::vector<Candidate> Cut;   // the candidates cut to what was left, numbered after All
            std::vector<double> Factor(All.size());
            for (size_t I = 0; I < All.size(); I++) Factor[I] = Shake(), Line.push({ Saves(All[I]) * Factor[I], I });
            std::vector<double> CutFactor;
            std::vector<char> Taken(Tris.size(), 0);
            std::vector<Candidate> Mine;
            double Sum = 0;
            while (!Line.empty())
            {
                const size_t N = Line.top().Number;
                Line.pop();
                const Candidate& C = N < All.size() ? All[N] : Cut[N - All.size()];
                bool Free = true;
                for (const Cell& Q : C.Cells) Free = Free && (Q.T1 < 0 || !Taken[(size_t)Q.T1]) && (Q.T2 < 0 || !Taken[(size_t)Q.T2]);
                if (Free)
                {
                    for (const Cell& Q : C.Cells)
                        for (const int T : { Q.T1, Q.T2 })
                            if (T >= 0) Taken[(size_t)T] = 1;
                    Sum += Cost(C.W, C.H);
                    Mine.push_back(C);
                    continue;
                }
                Candidate Part = FreePart(C, Taken);
                if (Part.W == 0) continue;
                const double F = N < All.size() ? Factor[N] : CutFactor[N - All.size()];
                const double S = Saves(Part) * F;
                Cut.push_back(std::move(Part));
                CutFactor.push_back(F);
                Line.push({ S, All.size() + Cut.size() - 1 });
            }
            for (size_t T = 0; T < Tris.size(); T++)
                if (!Taken[T]) Mine.push_back(Alone(Tris[T], (int)T)), Sum += Cost(1, 1);
            if (Sum < Total) Total = Sum, Best = std::move(Mine);
        }
        return Best;
    }

    // ---- strips: a path of triangles, each sharing an edge with the next, is a grid of two rows whatever
    // way it turns: a triangle moves one of its two rails, two moving one each make a cell split in two

    // The triangles not Taken as few paths as found: from the triangles with the fewest neighbours left
    // first, then joined by moving their ends (Posa's rotations: an end linked to a neighbour inside a
    // path, that path cut beside it, whose cut end is the new end; the count stays, until two ends meet)
    class Paths
    {
    public:
        Paths(const std::vector<std::array<int, 3>>& T, const Beside& B, const std::vector<char>& Out) : Tris(T), Next(B), Taken(Out), Link(T.size(), { -1, -1 }) {}
        std::vector<std::vector<int>> Find()
        {
            const int N = (int)Tris.size();
            std::vector<char> In(Taken);   // in a path, or no triangle of ours
            const auto Free = [&](int T) {
                int F = 0;
                for (const int O : Next[(size_t)T]) F += O >= 0 && O != T && !In[(size_t)O];
                return F;
            };
            std::array<std::vector<int>, 4> Line;   // by neighbours left (looked at again when taken out)
            for (int T = N - 1; T >= 0; T--)
                if (!In[(size_t)T]) Line[(size_t)Free(T)].push_back(T);
            for (size_t F = 0; F < 4;)
            {
                if (Line[F].empty())
                {
                    F++;
                    continue;
                }
                const int S = Line[F].back();
                Line[F].pop_back();
                if (In[(size_t)S]) continue;
                In[(size_t)S] = 1;
                size_t Length = 1, Low = F;
                for (int Way = 0; Way < 2; Way++)
                    for (int At = S; Length < MostTris;)
                    {
                        int Best = -1, Least = 4;
                        for (const int O : Next[(size_t)At])
                            if (O >= 0 && !In[(size_t)O])
                                if (const int G = Free(O); G < Least) Least = G, Best = O;
                        if (Best < 0) break;
                        Tie(At, Best);
                        In[(size_t)Best] = 1, Length++;
                        for (const int O : Next[(size_t)Best])
                            if (O >= 0 && !In[(size_t)O])
                            {
                                const size_t G = (size_t)Free(O);
                                Line[G].push_back(O), Low = (std::min)(Low, G);
                            }
                        At = Best;
                    }
                F = Low;
            }
            Meet();
            std::vector<std::vector<int>> Out;
            std::vector<char> Seen(Tris.size(), 0);
            for (int T = 0; T < N; T++)
                if (!Taken[(size_t)T] && !Seen[(size_t)T] && Link[(size_t)T][1] < 0)
                {
                    std::vector<int> P;
                    for (int Before = -1, At = T; At >= 0;)
                    {
                        P.push_back(At), Seen[(size_t)At] = 1;
                        const int To = Link[(size_t)At][0] == Before ? Link[(size_t)At][1] : Link[(size_t)At][0];
                        Before = At, At = To;
                    }
                    Out.push_back(std::move(P));
                }
            return Out;
        }

    private:
        static constexpr size_t MostTris = 2 * MostCells - 2;   // of a path: what a grid can hold, walked at each turn
        const std::vector<std::array<int, 3>>& Tris;
        const Beside& Next;
        const std::vector<char>& Taken;
        std::vector<std::array<int, 2>> Link;   // a triangle's neighbours in its path (the first filled first)

        void Tie(int A, int B)
        {
            Link[(size_t)A][Link[(size_t)A][0] < 0 ? 0 : 1] = B;
            Link[(size_t)B][Link[(size_t)B][0] < 0 ? 0 : 1] = A;
        }
        void Cut(int A, int B)
        {
            for (const auto& [P, Q] : { std::pair{ A, B }, std::pair{ B, A } })
            {
                auto& L = Link[(size_t)P];
                if (L[0] == Q) L[0] = L[1];
                L[1] = -1;
            }
        }
        // the path from its end A, each triangle told: its length
        template <class F>
        size_t Walk(int A, const F& Fn) const
        {
            size_t N = 0;
            for (int Before = -1, At = A; At >= 0; N++)
            {
                Fn(At, Before);
                const int To = Link[(size_t)At][0] == Before ? Link[(size_t)At][1] : Link[(size_t)At][0];
                Before = At, At = To;
            }
            return N;
        }
        void Meet()
        {
            constexpr int MostTurns = 60;
            std::vector<int> Ends;
            for (int T = 0; T < (int)Tris.size(); T++)
                if (!Taken[(size_t)T] && Link[(size_t)T][1] < 0) Ends.push_back(T);
            if (Ends.size() < 2) return;
            uint64_t Seed = 0x2545f4914f6cdd1dull;
            std::vector<uint32_t> Mine(Tris.size(), 0);   // the walk that last met a triangle
            std::vector<int> Before(Tris.size(), -1);
            uint32_t Query = 0;
            for (int Pass = 0; Pass < 4; Pass++)
            {
                bool Any = false;
                for (const int First : Ends)
                {
                    int End = First, Was = -1;   // (Was: not linked again at once)
                    if (Link[(size_t)End][1] >= 0) continue;
                    for (int Turn = 0; Turn < MostTurns; Turn++)
                    {
                        Query++;
                        const size_t Length = Walk(End, [&](int T, int B) { Mine[(size_t)T] = Query, Before[(size_t)T] = B; });
                        struct Move
                        {
                            int To, Off;   // linked to To, To cut from Off
                        };
                        Move Moves[6];
                        int Count = 0;
                        bool Met = false;
                        for (const int O : Next[(size_t)End])
                        {
                            if (O < 0 || O == End || Taken[(size_t)O] || O == Link[(size_t)End][0] || O == Link[(size_t)End][1]) continue;
                            const auto& L = Link[(size_t)O];
                            if (Mine[(size_t)O] == Query)
                            {
                                if (Before[(size_t)O] != End && Before[(size_t)O] != Was) Moves[Count++] = { O, Before[(size_t)O] };
                                continue;
                            }
                            // the other path's two sides of O
                            size_t Side[2] = { 0, 0 };
                            for (int K = 0; K < 2; K++)
                                for (int B = O, At = L[(size_t)K]; At >= 0; Side[K]++)
                                {
                                    const int To = Link[(size_t)At][0] == B ? Link[(size_t)At][1] : Link[(size_t)At][0];
                                    B = At, At = To;
                                }
                            if (L[1] < 0 && Length + Side[0] + 1 <= MostTris)
                            {
                                Tie(End, O);
                                Met = Any = true;
                                break;
                            }
                            for (int K = 0; K < 2; K++)
                                if (L[(size_t)K] >= 0 && L[(size_t)K] != Was && Length + Side[1 - K] + 1 <= MostTris) Moves[Count++] = { O, L[(size_t)K] };
                        }
                        if (Met || Count == 0) break;
                        Seed ^= Seed << 13, Seed ^= Seed >> 7, Seed ^= Seed << 17;
                        const Move& M = Moves[(Seed >> 20) % (uint64_t)Count];
                        Cut(M.To, M.Off);
                        Tie(End, M.To);
                        Was = M.To, End = M.Off;
                    }
                }
                if (!Any) break;
                Ends.clear();
                for (int T = 0; T < (int)Tris.size(); T++)
                    if (!Taken[(size_t)T] && Link[(size_t)T][1] < 0) Ends.push_back(T);
            }
        }
    };

    // Beside of a component and, at each edge, the neighbour's edge number
    struct Meeting
    {
        Beside Next, Edge;
    };

    // A path as grids of two rows, MostCells cells at most each. Where two triangles meet by place alone
    // (their UVs or colours differ, or they face opposite ways) the row is written twice, with the points
    // of each: a cell without area, no gap spanned
    void Strips(const std::vector<int>& Path, const std::vector<std::array<int, 3>>& Tris, const Meeting& By, std::vector<Candidate>& Out)
    {
        for (size_t From = 0; From < Path.size();)
        {
            const size_t Left = Path.size() - From;
            if (Left == 1)
            {
                Out.push_back(Alone(Tris[(size_t)Path[From]], Path[From]));
                return;
            }
            const auto Corner = [&](size_t I, int K) { return Tris[(size_t)Path[From + I]][(size_t)(K % 3)]; };
            // the edges a triangle is entered and left by
            std::vector<int> In(Left, -1), Away(Left, -1);
            for (size_t I = 0; I + 1 < Left; I++)
                for (int K = 0; K < 3 && Away[I] < 0; K++)
                    if (By.Next[(size_t)Path[From + I]][(size_t)K] == Path[From + I + 1] && K != In[I])
                        Away[I] = K, In[I + 1] = By.Edge[(size_t)Path[From + I]][(size_t)K];
            // the rails (L, R) before the triangle, entered from R to L; it adds its third corner, to the
            // rail its way out leaves: out by (L, New) the right one moves, by (New, R) the left
            const auto Seam = [&](size_t I) { return Corner(I, Away[I]) != Corner(I + 1, In[I + 1] + 1) || Corner(I, Away[I] + 1) != Corner(I + 1, In[I + 1]); };
            std::vector<char> Right(Left, 0);
            for (size_t I = 1; I < Left; I++) Right[I] = I + 1 < Left ? Away[I] == (In[I] + 1) % 3 : !Right[I - 1];
            Right[0] = !Right[1];
            int L = Right[0] ? Corner(0, Away[0]) : Corner(0, Away[0] + 2), R = Right[0] ? Corner(0, Away[0] + 2) : Corner(0, Away[0] + 1);
            Candidate G;
            G.H = 1;
            G.V = { L, R };
            size_t I = 0;
            const auto Step = [&](size_t J) {
                const int New = J == 0 ? Corner(0, Right[0] ? Away[0] + 1 : Away[0]) : Corner(J, In[J] + 2);
                (Right[J] ? R : L) = New;
            };
            const auto Add = [&](const Cell& C) {
                G.Cells.push_back(C);
                G.V.insert(G.V.end(), { L, R });
                G.W++;
            };
            while (I < Left && G.W < MostCells)
            {
                if (I > 0 && Seam(I - 1))
                {
                    if (G.W + 1 == MostCells) break;
                    L = Corner(I, In[I] + 1), R = Corner(I, In[I]);
                    Add({});
                }
                const bool Two = I + 1 < Left && Right[I] != Right[I + 1] && !Seam(I);
                Step(I);
                if (Two) Step(I + 1);
                Add({ Path[From + I], Two ? Path[From + I + 1] : -1, Two && Right[I] != 0 });
                I += Two ? 2 : 1;
            }
            Out.push_back(std::move(G));
            From += I;
        }
    }

    // Best with its grids of Least triangles at least, the other triangles as strips
    std::vector<Candidate> Mixed(const std::vector<Candidate>& Best, size_t Least, const std::vector<std::array<int, 3>>& Tris, const Meeting& By, double& Total)
    {
        std::vector<Candidate> Out;
        std::vector<char> Taken(Tris.size(), 0);
        for (const Candidate& C : Best)
        {
            size_t N = 0;
            for (const Cell& Q : C.Cells) N += (Q.T1 >= 0) + (Q.T2 >= 0);
            if (N < Least || C.W < 2 || C.H < 2) continue;
            for (const Cell& Q : C.Cells)
                for (const int T : { Q.T1, Q.T2 })
                    if (T >= 0) Taken[(size_t)T] = 1;
            Out.push_back(C);
        }
        for (const std::vector<int>& P : Paths(Tris, By.Next, Taken).Find()) Strips(P, Tris, By, Out);
        Total = 0;
        for (const Candidate& C : Out) Total += Cost(C.W, C.H);
        return Out;
    }

    // The grids of one component as it is: every pair of triangles grown, every point's fan
    std::vector<Candidate> Grids(const Component& C, double& Total)
    {
        if (C.Tris.size() == 1)
        {
            Total = Cost(1, 1);
            return { Alone(C.Tris[0], 0) };
        }
        const Beside Next = Neighbours(C.Tris);
        std::vector<Candidate> All;
        const auto Grow = std::make_unique<Grower>(C.Tris, Next);   // (its board is large for a thread's stack)
        // a pair of triangles (its first triangle and edge) already the cell of so many grids starts none
        std::vector<std::array<uint8_t, 3>> In(C.Tris.size(), { 0, 0, 0 });
        const auto Count = [&](const Candidate& G) {
            for (const Cell& Q : G.Cells)
                if (Q.T1 >= 0 && Q.T2 >= 0)
                    for (const auto& [A, B] : { std::pair{ Q.T1, Q.T2 }, std::pair{ Q.T2, Q.T1 } })
                        for (size_t K = 0; K < 3; K++)
                            if (Next[(size_t)A][K] == B && In[(size_t)A][K] < 255) In[(size_t)A][K]++;
        };
        // the cells held bounded (a component of 50 000 triangles would hold gigabytes): past Held, only the
        // pairs no grid has start one
        const size_t Held = 20000 + 24 * C.Tris.size();
        for (const bool Across : { false, true })
        {
            size_t Cells = 0;
            for (auto& I : In) I = { 0, 0, 0 };
            for (size_t T = 0; T < C.Tris.size(); T++)
                for (int K = 0; K < 3; K++)
                    if (Next[T][(size_t)K] > (int)T && In[T][(size_t)K] < (Cells > Held ? 1 : 2))
                        Grow->From((int)T, K, Across, [&](Candidate G) {
                            Count(G);
                            Cells += G.Cells.size();
                            All.push_back(std::move(G));
                        });
        }
        // the triangles round a point, drawn to it
        std::vector<char> Done(C.Points.size(), 0);
        for (size_t T = 0; T < C.Tris.size(); T++)
            for (size_t K = 0; K < 3; K++)
            {
                const int Apex = C.Tris[T][K];
                if (Done[(size_t)Apex]) continue;
                // back to the fan's first triangle, then round
                int At = (int)T;
                const auto Corner = [&](int Q) {
                    size_t J = 0;
                    while (C.Tris[(size_t)Q][J] != Apex) J++;
                    return J;
                };
                for (size_t Guard = 0; Guard < C.Tris.size(); Guard++)
                {
                    const int B = Next[(size_t)At][Corner(At)];
                    if (B < 0 || B == (int)T) break;
                    At = B;
                }
                Candidate F;
                F.H = 1;
                const int First = At;
                for (int N = 0; N < MostCells; N++)
                {
                    const size_t J = Corner(At);
                    if (N == 0) F.V.insert(F.V.end(), { C.Tris[(size_t)At][(J + 1) % 3], Apex });
                    F.V.insert(F.V.end(), { C.Tris[(size_t)At][(J + 2) % 3], Apex });
                    F.Cells.push_back({ At, -1, false });
                    F.W++;
                    At = Next[(size_t)At][(J + 2) % 3];
                    if (At < 0 || At == First) break;
                }
                Done[(size_t)Apex] = 1;
                if (F.W >= 3) All.push_back(std::move(F));
            }
        return Cover(All, C.Tris, Total);
    }

    // Grids' small ones as strips instead, where that costs less than Total
    void WithStrips(std::vector<Candidate>& Best, const std::vector<Candidate>& Grids, const std::vector<std::array<int, 3>>& Tris, const Meeting& By, double& Total)
    {
        if (Best.size() < 2) return;
        for (const size_t Least : { (size_t)8, (size_t)24, (size_t)96, (size_t)400, Tris.size() + 1 })
        {
            double Sum = 0;
            std::vector<Candidate> Other = Mixed(Grids, Least, Tris, By, Sum);
            if (Sum < Total) Total = Sum, Best = std::move(Other);
        }
    }

    // The neighbours by the places of the edges: the two triangles facing the same way first, then any two
    // left (another facing, a third face on the edge)
    Meeting Meetings(const Component& C)
    {
        std::map<V3, int> Places;
        std::vector<int> Place;
        for (const PatchCorner& P : C.Points) Place.push_back(Places.emplace(P.P, (int)Places.size()).first->second);
        Meeting Out{ Beside(C.Tris.size(), { -1, -1, -1 }), Beside(C.Tris.size(), { -1, -1, -1 }) };
        std::unordered_map<uint64_t, std::vector<int>> Edges;
        Edges.reserve(C.Tris.size() * 2);
        for (size_t T = 0; T < C.Tris.size(); T++)
            for (int K = 0; K < 3; K++)
            {
                const int A = Place[(size_t)C.Tris[T][(size_t)K]], B = Place[(size_t)C.Tris[T][(size_t)(K + 1) % 3]];
                Edges[EdgeKey((std::min)(A, B), (std::max)(A, B))].push_back((int)T * 3 + K);
            }
        for (int Round = 0; Round < 3; Round++)   // one surface (the same points), one facing, any
            for (size_t T = 0; T < C.Tris.size(); T++)
                for (int K = 0; K < 3; K++)
                {
                    if (Out.Next[T][(size_t)K] >= 0) continue;
                    const int A = C.Tris[T][(size_t)K], B = C.Tris[T][(size_t)(K + 1) % 3];
                    const auto& Of = Edges[EdgeKey((std::min)(Place[(size_t)A], Place[(size_t)B]), (std::max)(Place[(size_t)A], Place[(size_t)B]))];
                    for (const int E : Of)
                    {
                        const size_t U = (size_t)E / 3, J = (size_t)E % 3;
                        if (U == T || Out.Next[U][J] >= 0) continue;
                        const int P = C.Tris[U][J], Q = C.Tris[U][(J + 1) % 3];
                        if (Round == 0 && (P != B || Q != A)) continue;
                        if (Round == 1 && Place[(size_t)P] != Place[(size_t)B]) continue;
                        Out.Next[T][(size_t)K] = (int)U, Out.Edge[T][(size_t)K] = (int)J;
                        Out.Next[U][J] = (int)T, Out.Edge[U][J] = K;
                        break;
                    }
                }
        return Out;
    }

    // ---- the triangles as components

    int Root(std::vector<int>& Up, int A)
    {
        while (Up[(size_t)A] != A) A = Up[(size_t)A] = Up[(size_t)Up[(size_t)A]];
        return A;
    }

    // (each vector of them: those that meet at an edge by place, their UVs, colours or facing apart)
    std::vector<std::vector<Component>> Components(const std::vector<PatchTriangle>& All, std::vector<uint32_t> Of, size_t& Degenerate)
    {
        // points closer than Weld one
        std::unordered_map<uint64_t, std::vector<int>> Cells;
        std::vector<V3> Places;
        const double Side = 4 * Weld;
        const auto PlaceOf = [&](const V3& P) {
            int64_t C[3];
            for (int A = 0; A < 3; A++) C[A] = (int64_t)std::floor(P[A] / Side);
            const auto Key = [](int64_t X, int64_t Y, int64_t Z) {
                return ((uint64_t)X * 0x9e3779b97f4a7c15ull) ^ ((uint64_t)Y * 0xc2b2ae3d27d4eb4full) ^ ((uint64_t)Z * 0x165667b19e3779f9ull);
            };
            int64_t Lo[3], Hi[3];
            for (int A = 0; A < 3; A++) Lo[A] = (int64_t)std::floor((P[A] - Weld) / Side), Hi[A] = (int64_t)std::floor((P[A] + Weld) / Side);
            for (int64_t X = Lo[0]; X <= Hi[0]; X++)
                for (int64_t Y = Lo[1]; Y <= Hi[1]; Y++)
                    for (int64_t Z = Lo[2]; Z <= Hi[2]; Z++)
                        if (const auto It = Cells.find(Key(X, Y, Z)); It != Cells.end())
                            for (const int I : It->second)
                                if (Length(Sub(Places[(size_t)I], P)) <= Weld) return I;
            Places.push_back(P);
            Cells[Key(C[0], C[1], C[2])].push_back((int)Places.size() - 1);
            return (int)Places.size() - 1;
        };
        std::vector<std::array<int, 3>> Where;
        std::vector<uint32_t> Kept;
        for (const uint32_t T : Of)
        {
            const std::array<int, 3> W = { PlaceOf(All[T].V[0].P), PlaceOf(All[T].V[1].P), PlaceOf(All[T].V[2].P) };
            if (W[0] == W[1] || W[1] == W[2] || W[0] == W[2])
            {
                Degenerate++;
                continue;
            }
            Kept.push_back(T);
            Where.push_back(W);
        }
        Of = std::move(Kept);
        // the edges two triangles share, facing the same way, their UVs whole repeats apart
        std::unordered_map<uint64_t, std::vector<int>> Edges;
        Edges.reserve(Of.size() * 3);
        for (size_t T = 0; T < Of.size(); T++)
            for (int K = 0; K < 3; K++) Edges[EdgeKey(Where[T][K], Where[T][(K + 1) % 3])].push_back((int)(T * 3) + K);
        struct Join
        {
            int To = -1, Edge = 0;
            double Shift[2] = { 0, 0 };
        };
        std::vector<std::array<Join, 3>> Joins(Of.size());
        const auto Facing = [&](size_t T) {
            const V3 N = Cross(Sub(Places[(size_t)Where[T][1]], Places[(size_t)Where[T][0]]), Sub(Places[(size_t)Where[T][2]], Places[(size_t)Where[T][0]]));
            return Mul(N, 1.0 / (std::max)(Length(N), 1e-12));
        };
        const auto Alike = [](const PatchCorner& A, const PatchCorner& B, double (&Shift)[2], bool Given) {
            for (int K = 0; K < 2; K++)
            {
                const double D = A.Uv[K] - B.Uv[K];
                if (!Given) Shift[K] = std::round(D);
                if (std::fabs(D - Shift[K]) > UvClose) return false;
            }
            for (int K = 0; K < 4; K++)
                if (std::abs((int)A.C[K] - (int)B.C[K]) > ColourClose) return false;
            return true;
        };
        for (size_t T = 0; T < Of.size(); T++)
            for (int K = 0; K < 3; K++)
            {
                if (Joins[T][(size_t)K].To >= 0) continue;
                const auto It = Edges.find(EdgeKey(Where[T][(K + 1) % 3], Where[T][K]));
                if (It == Edges.end()) continue;
                for (const int E : It->second)
                {
                    const size_t U = (size_t)E / 3, J = (size_t)E % 3;
                    if (U == T || Joins[U][J].To >= 0) continue;
                    double Shift[2];
                    if (Dot(Facing(T), Facing(U)) < Back) continue;
                    if (!Alike(All[Of[T]].V[K], All[Of[U]].V[(J + 1) % 3], Shift, false) || !Alike(All[Of[T]].V[(K + 1) % 3], All[Of[U]].V[J], Shift, true)) continue;
                    // the same triangle turned round (both faces of a sheet) is no neighbour
                    if (Where[T][(K + 2) % 3] == Where[U][(J + 2) % 3]) continue;
                    Joins[T][(size_t)K] = { (int)U, (int)J, { Shift[0], Shift[1] } };
                    Joins[U][J] = { (int)T, K, { -Shift[0], -Shift[1] } };
                    break;
                }
            }
        // each component from its first triangle, the others' UVs shifted to meet it
        std::vector<int> Comp(Of.size(), -1);
        std::vector<std::array<double, 2>> Shift(Of.size(), { 0, 0 });
        std::vector<int> Up(Of.size() * 3);
        std::iota(Up.begin(), Up.end(), 0);
        std::vector<Component> Out;
        std::vector<int> Line;
        std::vector<std::vector<int>> Members;
        for (size_t T = 0; T < Of.size(); T++)
        {
            if (Comp[T] >= 0) continue;
            const int Number = (int)Members.size();
            Members.emplace_back();
            Line = { (int)T };
            Comp[T] = Number;
            for (size_t At = 0; At < Line.size(); At++)
            {
                const size_t A = (size_t)Line[At];
                Members.back().push_back((int)A);
                for (const Join& J : Joins[A])
                    if (J.To >= 0 && Comp[(size_t)J.To] < 0)
                    {
                        Comp[(size_t)J.To] = Number;
                        Shift[(size_t)J.To] = { Shift[A][0] + J.Shift[0], Shift[A][1] + J.Shift[1] };
                        Line.push_back(J.To);
                    }
            }
        }
        for (size_t T = 0; T < Of.size(); T++)
            for (int K = 0; K < 3; K++)
            {
                const Join& J = Joins[T][(size_t)K];
                if (J.To < 0) continue;
                const size_t U = (size_t)J.To;
                if (Shift[T][0] + J.Shift[0] != Shift[U][0] || Shift[T][1] + J.Shift[1] != Shift[U][1]) continue;   // round a pipe, back a repeat off
                const int A1 = Root(Up, (int)(T * 3) + K), B1 = Root(Up, (int)(U * 3) + (J.Edge + 1) % 3);
                if (A1 != B1) Up[(size_t)(std::max)(A1, B1)] = (std::min)(A1, B1);
                const int A2 = Root(Up, (int)(T * 3) + (K + 1) % 3), B2 = Root(Up, (int)(U * 3) + J.Edge);
                if (A2 != B2) Up[(size_t)(std::max)(A2, B2)] = (std::min)(A2, B2);
            }
        for (const auto& M : Members)
        {
            Component& C = Out.emplace_back();
            std::unordered_map<int, int> Local;
            for (const int T : M)
            {
                std::array<int, 3> Tri;
                for (int K = 0; K < 3; K++)
                {
                    const auto [It, New] = Local.emplace(Root(Up, T * 3 + K), (int)C.Points.size());
                    if (New)
                    {
                        PatchCorner P = All[Of[(size_t)T]].V[K];
                        P.P = Places[(size_t)Where[(size_t)T][K]];
                        P.Uv[0] += Shift[(size_t)T][0], P.Uv[1] += Shift[(size_t)T][1];
                        C.Points.push_back(P);
                    }
                    Tri[K] = It->second;
                }
                if (Tri[0] == Tri[1] || Tri[1] == Tri[2] || Tri[0] == Tri[2])
                    Degenerate++;
                else
                    C.Tris.push_back(Tri);
            }
        }
        std::vector<int> Of2(Members.size());
        std::iota(Of2.begin(), Of2.end(), 0);
        std::unordered_map<uint64_t, int> Met;   // an edge either way round -> a component it is of
        for (size_t T = 0; T < Of.size(); T++)
            for (int K = 0; K < 3; K++)
            {
                const int A = Where[T][(size_t)K], B = Where[T][(size_t)(K + 1) % 3];
                const auto [It, New] = Met.emplace(EdgeKey((std::min)(A, B), (std::max)(A, B)), Comp[T]);
                const int P = Root(Of2, It->second), Q = Root(Of2, Comp[T]);
                if (P != Q) Of2[(size_t)(std::max)(P, Q)] = (std::min)(P, Q);
            }
        std::vector<std::vector<Component>> Together(Out.size());
        for (size_t I = 0; I < Out.size(); I++)
            if (!Out[I].Tris.empty()) Together[(size_t)Root(Of2, (int)I)].push_back(std::move(Out[I]));
        std::erase_if(Together, [](const auto& C) { return C.empty(); });
        return Together;
    }
}

bool JoinPatches(const std::vector<PatchTriangle>& Tris, std::vector<PatchGrid>& Out, JoinStats& Stats, const std::function<bool(size_t Done)>& Tick)
{
    Stats.Triangles += Tris.size();
    std::map<uint32_t, std::vector<uint32_t>> ByGroup;
    for (size_t T = 0; T < Tris.size(); T++) ByGroup[Tris[T].Group].push_back((uint32_t)T);
    std::vector<std::pair<uint32_t, std::vector<uint32_t>>> Groups;
    for (auto& [Group, Of] : ByGroup) Groups.push_back({ Group, std::move(Of) });
    struct None {};
    std::vector<std::vector<std::vector<Component>>> Parts(Groups.size());
    std::vector<size_t> Degenerate(Groups.size(), 0);
    if (!ParallelFor<None>(Groups.size(), 1, [&](size_t G, None&) { Parts[G] = Components(Tris, Groups[G].second, Degenerate[G]); },
                           [&](size_t) { return !Tick || Tick(0); }))
        return false;
    // the largest first: the threads end together
    struct Job
    {
        uint32_t Group;
        std::vector<Component>* Pieces;
        size_t Count = 0;
        std::vector<PatchGrid> Grids;
        size_t LeftOut = 0, Single = 0;
    };
    std::vector<Job> Jobs;
    for (size_t G = 0; G < Groups.size(); G++)
    {
        Stats.Degenerate += Degenerate[G];
        for (std::vector<Component>& C : Parts[G])
        {
            Job& J = Jobs.emplace_back();
            J.Group = Groups[G].first, J.Pieces = &C;
            for (const Component& P : C) J.Count += P.Tris.size();
            Stats.Components += C.size();
        }
    }
    std::vector<size_t> Order(Jobs.size());
    std::iota(Order.begin(), Order.end(), (size_t)0);
    std::stable_sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Jobs[A].Count > Jobs[B].Count; });
    std::atomic<size_t> Done{ 0 };
    if (!ParallelFor<None>(Order.size(), 1, [&](size_t I, None&) {
            Job& J = Jobs[Order[I]];
            // each piece's grids, with or without the points its surface runs straight through; then the small
            // ones of all as strips that run from piece to piece
            Component C;
            std::vector<Candidate> Best, Plain;   // the best so far, the grids alone
            double Total = 0;
            for (Component& Piece : *J.Pieces)
            {
                const auto Of = [](const Component& P, std::vector<Candidate>& Only, double& Cost) {
                    Only = Grids(P, Cost);
                    std::vector<Candidate> Mine = Only;
                    if (Mine.size() > 1) WithStrips(Mine, Only, P.Tris, Meetings(P), Cost);
                    return Mine;
                };
                double Cost = 0;
                std::vector<Candidate> Only, Mine = Of(Piece, Only, Cost);
                Component Straight = Piece;
                if (const size_t Left = Piece.Tris.size() > 2 ? LeaveOutStraight(Straight) : 0)
                {
                    double Other = 0;
                    std::vector<Candidate> Fewer, Theirs = Of(Straight, Fewer, Other);
                    if (Other < Cost) Mine = std::move(Theirs), Only = std::move(Fewer), Piece = std::move(Straight), Cost = Other, J.LeftOut += Left;
                }
                const int Points = (int)C.Points.size(), Faces = (int)C.Tris.size();
                for (auto* All : { &Mine, &Only })
                    for (Candidate& G : *All)
                    {
                        for (int& V : G.V) V += Points;
                        for (Cell& Q : G.Cells) Q.T1 += Q.T1 >= 0 ? Faces : 0, Q.T2 += Q.T2 >= 0 ? Faces : 0;
                    }
                C.Points.insert(C.Points.end(), Piece.Points.begin(), Piece.Points.end());
                for (std::array<int, 3> T : Piece.Tris)
                {
                    for (int& V : T) V += Points;
                    C.Tris.push_back(T);
                }
                Total += Cost;
                Best.insert(Best.end(), std::make_move_iterator(Mine.begin()), std::make_move_iterator(Mine.end()));
                Plain.insert(Plain.end(), std::make_move_iterator(Only.begin()), std::make_move_iterator(Only.end()));
            }
            if (J.Pieces->size() > 1) WithStrips(Best, Plain, C.Tris, Meetings(C), Total);
            for (const Candidate& G : Best)
            {
                PatchGrid& P = J.Grids.emplace_back();
                P.Group = J.Group, P.Width = (uint32_t)G.W + 1, P.Height = (uint32_t)G.H + 1;
                for (const int V : G.V) P.Ctrl.push_back(C.Points[(size_t)V]);
                P.Turned.assign(P.Ctrl.size(), 0);
                for (int X = 0; X < G.W; X++)
                    for (int Y = 0; Y < G.H; Y++)
                    {
                        const Cell& Q = G.At(X, Y);
                        P.Turned[(size_t)(X * (G.H + 1) + Y)] = Q.Turned;
                        P.Triangles += (Q.T1 >= 0) + (Q.T2 >= 0);
                    }
                // whole repeats toward 0: the first point's
                for (int K = 0; K < 2; K++)
                {
                    double Lo = 1e300;
                    for (const PatchCorner& V : P.Ctrl) Lo = (std::min)(Lo, V.Uv[K]);
                    for (PatchCorner& V : P.Ctrl) V.Uv[K] -= std::floor(Lo + 1e-6);
                }
                J.Single += P.Triangles == 1;
            }
            *J.Pieces = {};
            Done += J.Count;
        }, [&](size_t) { return !Tick || Tick(Done); }))
        return false;
    Stats.Clusters += Jobs.size();
    for (Job& J : Jobs)
    {
        Stats.PointsLeftOut += J.LeftOut, Stats.Single += J.Single;
        for (PatchGrid& G : J.Grids)
        {
            Stats.Grids++, Stats.Points += G.Ctrl.size();
            Out.push_back(std::move(G));
        }
    }
    return true;
}

namespace
{
    constexpr size_t MostRow = 4;   // points across a grid a bridge takes
    constexpr size_t Local = 512, MostReach = 2048;   // units a bridged patch may span: freely, at the very most

    // G a quarter turn round: the same triangles
    PatchGrid QuarterTurn(const PatchGrid& G)
    {
        PatchGrid Out;
        Out.Group = G.Group, Out.Width = G.Height, Out.Height = G.Width, Out.Triangles = G.Triangles;
        Out.Turned.assign(G.Ctrl.size(), 0);
        for (size_t X = 0; X < Out.Width; X++)
            for (size_t Y = 0; Y < Out.Height; Y++)
            {
                Out.Ctrl.push_back(G.Ctrl[(G.Width - 1 - Y) * G.Height + X]);
                if (X + 1 < Out.Width && Y + 1 < Out.Height) Out.Turned[X * Out.Height + Y] = !G.Turned[(G.Width - 2 - Y) * G.Height + X];
            }
        return Out;
    }

    // Of (grids lying along their Width) as one grid: from the last row of one to a point, one corner at
    // a time, to the first point of the next, and out to its first row
    PatchGrid Bridged(const std::vector<const PatchGrid*>& Of)
    {
        PatchGrid Out;
        Out.Group = Of[0]->Group;
        for (const PatchGrid* G : Of) Out.Height = (std::max)(Out.Height, G->Height);
        const auto Row = [&](const PatchGrid& G, size_t X, size_t From, size_t To, bool Splits) {
            for (size_t Y = 0; Y < Out.Height; Y++)
            {
                Out.Ctrl.push_back(G.Ctrl[X * G.Height + (std::min)((std::max)(Y, From), To)]);
                Out.Turned.push_back(Splits && Y + 1 < G.Height ? G.Turned[X * G.Height + Y] : 0);
            }
            Out.Width++;
        };
        for (size_t I = 0; I < Of.size(); I++)
        {
            const PatchGrid& G = *Of[I];
            const size_t Last = G.Height - 1;
            if (I > 0)
                for (size_t To = 0; To < Last; To++) Row(G, 0, 0, To, false);
            for (size_t X = 0; X < G.Width; X++) Row(G, X, 0, Last, X + 1 < G.Width);
            if (I + 1 < Of.size())
                for (size_t From = 1; From <= Last; From++) Row(G, G.Width - 1, From, Last, false);
            Out.Triangles += G.Triangles;
        }
        return Out;
    }
}

namespace
{
    // What each plane holds: the parts of the grids that lie in it, to tell layers one on another (decals
    // over a wall): the map compiler cuts those against each other, without end when long bridged ones meet
    class Layers
    {
    public:
        struct Box
        {
            V3 Lo, Hi;
        };
        using Key = std::array<int64_t, 4>;
        explicit Layers(const std::vector<PatchGrid>& Grids)
        {
            Of.resize(Grids.size());
            for (size_t I = 0; I < Grids.size(); I++)
            {
                const PatchGrid& G = Grids[I];
                std::map<Key, Box> Mine;
                for (size_t X = 0; X + 1 < G.Width; X++)
                    for (size_t Y = 0; Y + 1 < G.Height; Y++)
                    {
                        const V3 &A = G.Ctrl[X * G.Height + Y].P, &B = G.Ctrl[(X + 1) * G.Height + Y].P, &C = G.Ctrl[(X + 1) * G.Height + Y + 1].P,
                                 &D = G.Ctrl[X * G.Height + Y + 1].P;
                        const bool T = G.Turned[X * G.Height + Y] != 0;
                        Take(Mine, A, B, T ? C : D);
                        Take(Mine, T ? A : B, C, D);
                    }
                for (const auto& [K, B] : Mine)
                {
                    Planes[K].push_back({ B, G.Group });
                    Of[I].push_back(K);
                }
            }
            for (auto& [K, List] : Planes)
                std::sort(List.begin(), List.end(), [](const Part& A, const Part& B) { return A.B.Lo[0] < B.B.Lo[0]; });
        }
        // whether a part of another group lies in a plane of grid I within B
        bool Stacked(size_t I, uint32_t Group, const Box& B) const
        {
            constexpr double Over = 0.25;   // (touching is not overlapping)
            for (const Key& K : Of[I])
                for (const Part& P : Planes.find(K)->second)
                {
                    if (P.B.Lo[0] > B.Hi[0]) break;
                    if (P.Group == Group) continue;
                    int Wide = 0;
                    bool Meets = true;
                    for (size_t A = 0; A < 3; A++)
                    {
                        const double Common = (std::min)(P.B.Hi[A], B.Hi[A]) - (std::max)(P.B.Lo[A], B.Lo[A]);
                        Meets = Meets && Common > -Over, Wide += Common > Over;
                    }
                    if (Meets && Wide >= 2) return true;
                }
            return false;
        }

    private:
        struct Part
        {
            Box B;
            uint32_t Group;
        };
        std::map<Key, std::vector<Part>> Planes;
        std::vector<std::vector<Key>> Of;   // the planes of each grid
        static void Take(std::map<Key, Box>& Mine, const V3& A, const V3& B, const V3& C)
        {
            V3 N = Cross(Sub(B, A), Sub(C, A));
            const double L = std::sqrt(Dot(N, N));
            if (L < 1e-4) return;
            size_t Axis = 0;   // whichever way it faces
            for (size_t K = 1; K < 3; K++)
                if (std::fabs(N[K]) > std::fabs(N[Axis]) * 1.0001) Axis = K;
            const double Way = (N[Axis] > 0 ? 1 : -1) / L;
            for (double& V : N) V *= Way;
            const Key K{ std::llround(N[0] * 100), std::llround(N[1] * 100), std::llround(N[2] * 100), std::llround(Dot(N, A) * 2) };
            const auto [It, New] = Mine.emplace(K, Box{ A, A });
            for (const V3* P : { &A, &B, &C })
                for (size_t J = 0; J < 3; J++) It->second.Lo[J] = (std::min)(It->second.Lo[J], (*P)[J]), It->second.Hi[J] = (std::max)(It->second.Hi[J], (*P)[J]);
        }
    };
}

void TurnAsSource(PatchGrid& G)
{
    const bool Single = G.Width == 2 && G.Height == 2;
    PatchGrid Best;
    double Most = 0;
    PatchGrid T = G;
    for (int Turn = 0; Turn < 4; Turn++, T = QuarterTurn(T))
    {
        double Right = 0, Up = 0, All = 1e-9;
        for (size_t X = 0; X < T.Width; X++)
            for (size_t Y = 0; Y < T.Height; Y++)
            {
                const PatchCorner& C = T.Ctrl[X * T.Height + Y];
                if (X + 1 < T.Width)
                {
                    const PatchCorner& Next = T.Ctrl[(X + 1) * T.Height + Y];
                    Right += Next.Uv[0] - C.Uv[0], All += std::fabs(Next.Uv[0] - C.Uv[0]) + std::fabs(Next.Uv[1] - C.Uv[1]);
                }
                if (Y + 1 < T.Height)
                {
                    const PatchCorner& Next = T.Ctrl[X * T.Height + Y + 1];
                    Up -= Next.Uv[1] - C.Uv[1], All += std::fabs(Next.Uv[0] - C.Uv[0]) + std::fabs(Next.Uv[1] - C.Uv[1]);
                }
            }
        const double Is = (Right + Up) / All + (Single && !T.Turned[0] ? 4 : 0);
        if (Turn == 0 || Is > Most + 1e-6) Best = T, Most = Is;
    }
    Best.Told = G.Told;
    G = std::move(Best);
}

BridgeStats BridgePatches(std::vector<PatchGrid>& Grids, const BridgeRoom& Room)
{
    BridgeStats Stats;
    Stats.Before = Stats.After = Grids.size();
    if (Grids.size() <= Room.Most) return Stats;
    struct Narrow
    {
        size_t Grid, Rows;   // Rows: its own and those of its bridges
        V3 Lo, Hi;
    };
    std::map<std::pair<uint32_t, bool>, std::vector<Narrow>> Groups;   // (true: those stacked with another layer)
    for (PatchGrid& G : Grids)
        if (G.Width < G.Height) G = QuarterTurn(G);
    const Layers Stack(Grids);
    for (size_t I = 0; I < Grids.size(); I++)
    {
        const PatchGrid& G = Grids[I];
        if (G.Height > MostRow || G.Width + 2 * (G.Height - 1) > (size_t)MostCells + 1) continue;
        Narrow N{ I, G.Width + 2 * (G.Height - 1), G.Ctrl[0].P, G.Ctrl[0].P };
        for (const PatchCorner& C : G.Ctrl)
            for (size_t A = 0; A < 3; A++) N.Lo[A] = (std::min)(N.Lo[A], C.P[A]), N.Hi[A] = (std::max)(N.Hi[A], C.P[A]);
        const bool Stacked = Stack.Stacked(I, G.Group, { N.Lo, N.Hi });
        Stats.Stacked += Stacked;
        Groups[{ G.Group, Stacked }].push_back(N);
    }
    std::vector<std::vector<size_t>> Sets;   // the grids made one
    // the reach of the pieces no other layer lies on, then, those not enough, of the stacked ones
    constexpr std::array<std::array<size_t, 2>, 8> Steps = { { { 128, 0 }, { 256, 0 }, { Local, 0 }, { 1024, 0 }, { MostReach, 0 }, { MostReach, 128 }, { MostReach, 256 }, { MostReach, Local } } };
    for (const auto& [Free, Layered] : Steps)
    {
        if (Stats.After <= (Free <= Local ? Room.Most : Room.Last)) break;
        Sets.clear();
        Stats.Reach = Free, Stats.StackedReach = Layered, Stats.After = Grids.size();
        for (auto& [Group, All] : Groups)
        {
            const size_t Reach = Group.second ? Layered : Free;
            if (Reach == 0) continue;
            // (their joined box over no other layer's piece either)
            const auto Clear = [&, Stacked = Group.second, Of = Group.first](size_t From, size_t To, const V3& Lo, const V3& Hi) {
                for (size_t I = From; I < To && !Stacked; I++)
                    if (Stack.Stacked(All[I].Grid, Of, { Lo, Hi })) return false;
                return true;
            };
            // halved across its longest side until what is left fits one grid and Reach
            std::vector<std::pair<size_t, size_t>> Left{ { 0, All.size() } };
            while (!Left.empty())
            {
                const auto [From, To] = Left.back();
                Left.pop_back();
                if (To - From < 2) continue;
                V3 Lo = All[From].Lo, Hi = All[From].Hi, First, Last;
                size_t Rows = 0;
                for (size_t A = 0; A < 3; A++) First[A] = Last[A] = Lo[A] + Hi[A];
                for (size_t I = From; I < To; I++)
                {
                    Rows += All[I].Rows;
                    for (size_t A = 0; A < 3; A++)
                    {
                        Lo[A] = (std::min)(Lo[A], All[I].Lo[A]), Hi[A] = (std::max)(Hi[A], All[I].Hi[A]);
                        First[A] = (std::min)(First[A], All[I].Lo[A] + All[I].Hi[A]), Last[A] = (std::max)(Last[A], All[I].Lo[A] + All[I].Hi[A]);
                    }
                }
                const size_t Full = (size_t)MostCells + 1;
                if (Rows <= Full && (std::max)({ Hi[0] - Lo[0], Hi[1] - Lo[1], Hi[2] - Lo[2] }) <= (double)Reach && Clear(From, To, Lo, Hi))
                {
                    std::vector<size_t>& S = Sets.emplace_back();
                    for (size_t I = From; I < To; I++) S.push_back(All[I].Grid);
                    Stats.After -= S.size() - 1;
                    continue;
                }
                size_t Axis = 0;
                for (size_t A = 1; A < 3; A++)
                    if (Last[A] - First[A] > Last[Axis] - First[Axis]) Axis = A;
                std::sort(All.begin() + (ptrdiff_t)From, All.begin() + (ptrdiff_t)To, [Axis](const Narrow& A, const Narrow& B) {
                    return std::pair{ A.Lo[Axis] + A.Hi[Axis], A.Grid } < std::pair{ B.Lo[Axis] + B.Hi[Axis], B.Grid };
                });
                // (at a whole number of full grids)
                const size_t Parts = (std::max)((Rows + Full - 1) / Full, (size_t)2);
                const size_t Goal = Rows * (Parts / 2) / Parts;
                size_t Mid = From + 1;
                for (size_t Sum = All[From].Rows; Mid + 1 < To && Sum + All[Mid].Rows <= Goal; Mid++) Sum += All[Mid].Rows;
                Left.push_back({ From, Mid }), Left.push_back({ Mid, To });
            }
        }
    }
    std::vector<char> Gone(Grids.size(), 0);
    for (const std::vector<size_t>& S : Sets)
    {
        std::vector<const PatchGrid*> Of;
        for (const size_t I : S) Of.push_back(&Grids[I]);
        PatchGrid One = Bridged(Of);
        for (const size_t I : S) Gone[I] = 1;
        Grids[S[0]] = std::move(One), Gone[S[0]] = 0;
    }
    size_t Kept = 0;
    for (size_t I = 0; I < Grids.size(); I++)
        if (!Gone[I])
        {
            if (Kept != I) Grids[Kept] = std::move(Grids[I]);
            Kept++;
        }
    Grids.resize(Kept);
    return Stats;
}
}
