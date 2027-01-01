#include "stdafx.h"

#include "MapPatchOrder.h"

#include <algorithm>
#include <cmath>
#include <queue>
#include <map>
#include <unordered_map>

namespace Maps
{
namespace
{
    constexpr uint32_t None = UINT32_MAX;
    constexpr uint32_t MostSide = 126;   // points a side of a patch
    constexpr size_t Kept = 16;          // chains kept at a number
    constexpr uint32_t Idle = 1;         // rows, or columns, of points all seen before that a patch may end with
    // What a chain is charged: a patch, one out of the surfaces' order, a point no patch brings, a cell of
    // one triangle; a patch whose cells are all split the other way, or some of them. Set by what gives
    // back the most patches of The Giant's source
    constexpr double PatchCost = 1.5, OrderCost = 3, LeftCost = 6, HalfCost = 0.3, AllTurned = 0.6, SomeTurned = 1.1;
    constexpr double RingGain = 0.01;   // one that comes round to its own first row or column, over the same less that row

    // A cell read from its triangles, First visited first: its corners (row X, point Y). One squashed to a
    // triangle (two corners at one place) stores that one alone (Second None): only its corners are visited.
    struct Cell
    {
        uint32_t C00, C01, C10, C11;
        uint32_t First, Second;
        char Turned;   // 2: a curve's, its X and Y exchanged here (its cells go up its points first)
        std::array<uint32_t, 4> Visit;   // a point twice where fewer than four are visited
        bool Half() const { return Second == None; }
    };
    uint64_t Key(uint32_t A, uint32_t B) { return (uint64_t)A << 32 | B; }

    struct Grid
    {
        uint32_t Start = 0, Across = 0, Down = 0, Next = 0, Halves = 0, Turned = 0, Rings = 0;   // the cells follow from the first one
        double Cost() const
        {
            const uint32_t Cells = Across * Down;
            return PatchCost + HalfCost * Halves - RingGain * Rings + (!Turned ? 0 : Turned == Cells ? AllTurned : SomeTurned);
        }
    };
}

std::vector<OrderedPatch> PatchesInOrder(const std::vector<float>& Points, const std::vector<uint32_t>& Stored,
                                         const std::function<bool(uint32_t A, uint32_t B)>& Through, OrderStats& Stats)
{
    const uint32_t Count = (uint32_t)(Points.size() / 3), Triangles = (uint32_t)(Stored.size() / 3);

    // ---- the cells: a triangle and the one holding its first edge the other way round, each way
    std::vector<Cell> Cells;
    {
        std::unordered_multimap<uint64_t, uint32_t> Diagonal, Curved;
        for (uint32_t T = 0; T < Triangles; T++)
            Diagonal.emplace(Key(Stored[T * 3], Stored[T * 3 + 1]), T), Curved.emplace(Key(Stored[T * 3], Stored[T * 3 + 2]), T);
        for (uint32_t T = 0; T < Triangles; T++)
        {
            const uint32_t P = Stored[T * 3], Q = Stored[T * 3 + 1], R = Stored[T * 3 + 2];
            const auto [From, To] = Diagonal.equal_range(Key(Q, P));
            bool Mate = false;
            for (auto It = From; It != To; ++It)
            {
                const uint32_t S = Stored[It->second * 3 + 2];
                if (S == R || !Through(T, It->second)) continue;
                Cells.push_back({ R, P, Q, S, T, It->second, 0, { P, Q, R, S } });
                Cells.push_back({ P, S, R, Q, T, It->second, 1, { P, Q, R, S } });
                Mate = true;
            }
            // a curve's: the first triangle P Q R, the second R, the last corner, P
            const auto [Of, End] = Curved.equal_range(Key(R, P));
            for (auto It = Of; It != End; ++It)
            {
                const uint32_t S = Stored[It->second * 3 + 1];
                if (S != Q && It->second != T && Through(T, It->second)) Cells.push_back({ S, R, P, Q, T, It->second, 2, { P, Q, R, S } });
            }
            if (Mate) continue;
            for (const uint32_t S : { P, Q })
            {
                const std::array<uint32_t, 4> V = { P, Q, R, R };
                Cells.push_back({ R, P, Q, S, T, None, 0, V }), Cells.push_back({ S, Q, P, R, T, None, 0, V });
                Cells.push_back({ P, S, R, Q, T, None, 1, V }), Cells.push_back({ Q, R, S, P, T, None, 1, V });
            }
        }
    }
    Stats.Cells = Cells.size();
    std::unordered_multimap<uint64_t, uint32_t> Left, Top;   // a cell by an edge of it
    std::vector<std::vector<uint32_t>> At(Count);                           // the cells whose highest number it is among those unseen
    for (uint32_t C = 0; C < Cells.size(); C++)
    {
        const Cell& X = Cells[C];
        Left.emplace(Key(X.C00, X.C01), C), Top.emplace(Key(X.C00, X.C10), C);
        for (const uint32_t P : X.Visit) At[P].push_back(C);
    }
    const auto Joined = [&](const Cell& A, const Cell& B) {
        // the two triangles that share the edge: any pair of theirs may, the texture runs on or not
        if ((A.Turned == 2) != (B.Turned == 2)) return false;
        return Through(A.First, B.First) && (A.Half() || B.Half() || Through(A.Second, B.Second));
    };
    // the numbers a cell visits: below Next old, Next itself new, anything else not this cell's turn
    const auto Takes = [&](const Cell& X, uint32_t& Next) {
        uint32_t N = Next;
        for (const uint32_t P : X.Visit)
            if (P == N) N++;
            else if (P > N) return false;
        Next = N;
        return true;
    };

    // ---- the chain: at each number the cheapest ways to have explained those below it
    struct State
    {
        double Cost = 0;
        uint32_t From = None;
        uint16_t FromState = 0;
        Grid Patch;   // Down 0: the number left
        std::array<float, 7> Order{};   // the sort's: points, then the box
    };
    std::vector<std::vector<State>> Best(Count + 1);
    Best[0].push_back({});
    const auto Push = [&](uint32_t To, const State& S) {
        std::vector<State>& B = Best[To];
        // one no dearer and no further in the sort does all this one can, or one cheaper by a break of the order
        for (const State& X : B)
            if ((X.Cost <= S.Cost && X.Order <= S.Order) || X.Cost + OrderCost <= S.Cost) return;
        std::erase_if(B, [&](const State& X) { return (S.Cost <= X.Cost && S.Order <= X.Order) || S.Cost + OrderCost <= X.Cost; });
        const auto It = std::upper_bound(B.begin(), B.end(), S.Cost, [](double C, const State& X) { return C < X.Cost; });
        B.insert(It, S);
        if (B.size() > Kept) B.pop_back();
    };
    // what the sort compares: the points, then the box, an axis after the other
    using Sorted = std::array<float, 7>;
    std::vector<uint32_t> SeenIn(Count, 0);
    uint32_t Pass = 0;
    const auto Add = [&](Sorted& O, const Cell& X) {
        for (const uint32_t P : X.Visit)
        {
            if (SeenIn[P] == Pass) continue;
            SeenIn[P] = Pass, O[0]++;
            for (size_t A = 0; A < 3; A++)
            {
                const float V = Points[(size_t)P * 3 + A];
                O[1 + A * 2] = (std::min)(O[1 + A * 2], V), O[2 + A * 2] = (std::max)(O[2 + A * 2], V);
            }
        }
    };
    const Sorted Nothing = { 0, 1e30f, -1e30f, 1e30f, -1e30f, 1e30f, -1e30f };

    // the cell after Now along the row, and the row under Last: as the numbers from Next on allow
    const auto Beside = [&](const Cell& Now, uint32_t& Next) {
        const auto [From, To] = Left.equal_range(Key(Now.C10, Now.C11));
        for (auto It = From; It != To; ++It)
        {
            uint32_t M = Next;
            if (Joined(Now, Cells[It->second]) && Takes(Cells[It->second], M)) return Next = M, It->second;
        }
        return None;
    };
    const auto Below = [&](const std::vector<uint32_t>& Last, std::vector<uint32_t>& Under, uint32_t& Next) {
        Under.clear();
        for (size_t I = 0; I < Last.size(); I++)
        {
            const Cell& Up = Cells[Last[I]];
            uint32_t Pick = None;
            const auto [From, To] = Top.equal_range(Key(Up.C01, Up.C11));
            for (auto It = From; It != To && Pick == None; ++It)
            {
                const Cell& X = Cells[It->second];
                if (I && (Cells[Under[I - 1]].C10 != X.C00 || Cells[Under[I - 1]].C11 != X.C01)) continue;
                uint32_t M = Next;
                if (Joined(Up, X) && Takes(X, M)) Pick = It->second, Next = M;
            }
            if (Pick == None) return false;
            Under.push_back(Pick);
        }
        return true;
    };
    const auto Tell = [&](Grid& G, uint32_t C) {
        G.Halves += Cells[C].Half(), G.Turned += Cells[C].Turned == 1;
    };
    std::vector<std::pair<Grid, Sorted>> Found;
    // every grid whose first cell is Start: each width, each height that brings a number more
    const auto Grow = [&](uint32_t Start, uint32_t Number) {
        uint32_t Next = Number;
        if (!Takes(Cells[Start], Next)) return;
        std::vector<uint32_t> Row = { Start }, Last, Under;
        uint32_t Furthest = Number, Wider = 0;   // the numbers explained so far, the columns that added none
        for (;;)
        {
            Pass++;
            Sorted O = Nothing;
            Grid G{ Start, (uint32_t)Row.size(), 1, Next, 0, 0, 0 };
            // round to where it began: all its rows, then all its columns
            const auto Round = [&](const std::vector<uint32_t>& Of) { return Of.size() > 2 && Cells[Of.back()].C10 == Cells[Of[0]].C00 && Cells[Of.back()].C11 == Cells[Of[0]].C01; };
            const bool Around = Round(Row);
            bool Down = false;
            G.Rings = Around;
            for (size_t I = 0; I < Row.size(); I++) Add(O, Cells[Row[I]]), Tell(G, Row[I]);
            if (Next > Number) Found.push_back({ G, O });
            uint32_t Lower = 0;
            for (Last = Row; G.Down + 2 <= MostSide && Lower <= Idle; std::swap(Last, Under))
            {
                uint32_t N = G.Next;
                if (!Below(Last, Under, N)) break;
                for (size_t I = 0; I < Under.size(); I++) Add(O, Cells[Under[I]]), Tell(G, Under[I]);
                Lower = N > Number && N == G.Next ? Lower + 1 : 0;
                G.Down++, G.Next = N;
                Down = G.Down > 2;
                for (size_t I = 0; I < Under.size() && Down; I++) Down = Cells[Under[I]].C01 == Cells[Row[I]].C00 && Cells[Under[I]].C11 == Cells[Row[I]].C10;
                G.Rings = (Around && Round(Under)) + Down;
                if (N > Number) Found.push_back({ G, O });
                if (Down) break;
            }
            Wider = G.Next > Number && G.Next <= Furthest ? Wider + 1 : 0;
            Furthest = (std::max)(Furthest, G.Next);
            if (Around || Wider > Idle || Row.size() + 2 > MostSide) return;
            const uint32_t Pick = Beside(Cells[Row.back()], Next);
            if (Pick == None) return;
            Row.push_back(Pick);
        }
    };
    std::vector<uint32_t> Starts;
    std::priority_queue<std::pair<double, uint32_t>, std::vector<std::pair<double, uint32_t>>, std::greater<>> Past;   // the chains by cost, and where they stand
    for (uint32_t Number = 0; Number < Count; Number++)
    {
        while (!Past.empty() && Past.top().second <= Number) Past.pop();
        // no way on from here is cheaper than the one already past it (a cost never falls; the order's may differ)
        if (Best[Number].empty() || (!Past.empty() && Best[Number][0].Cost > Past.top().first + OrderCost))
        {
            Best[Number].clear();
            continue;
        }
        Found.clear(), Starts.clear();
        // the cells it is the first new number of (a patch beginning with a whole cell of points seen before is not told)
        for (const uint32_t C : At[Number])
        {
            uint32_t Next = Number;
            if (Takes(Cells[C], Next) && Next > Number) Starts.push_back(C);
        }
        for (const uint32_t S : Starts) Grow(S, Number);
        Stats.Tried += Found.size();
        const std::vector<State> Here = Best[Number];
        for (const auto& [G, O] : Found)
        {
            Past.push({ Here[0].Cost + G.Cost(), G.Next });
            for (size_t S = 0; S < Here.size(); S++)
                Push(G.Next, { Here[S].Cost + G.Cost() + (O < Here[S].Order ? OrderCost : 0), Number, (uint16_t)S, G, O });
        }
        for (size_t S = 0; S < Here.size(); S++) Push(Number + 1, { Here[S].Cost + LeftCost, Number, (uint16_t)S, {}, Here[S].Order });
    }

    // ---- the cheapest, read back
    std::vector<OrderedPatch> Out;
    std::vector<char> Taken(Triangles, 0);
    for (uint32_t At1 = Count, S = 0; At1 && !Best[At1].empty();)
    {
        const State& X = Best[At1][S];
        if (!X.Patch.Down) Stats.PointsLeft++;
        else
        {
            const Grid& G = X.Patch;
            OrderedPatch P;
            P.Width = G.Across + 1, P.Height = G.Down + 1, P.First = X.From, P.Next = At1;
            std::vector<uint32_t> Mine = { G.Start }, Last, Under;
            uint32_t Next = P.First;
            Takes(Cells[G.Start], Next);
            while (Mine.size() < G.Across) Mine.push_back(Beside(Cells[Mine.back()], Next));
            Last = Mine;
            for (uint32_t Y = 1; Y < G.Down; Y++, std::swap(Last, Under)) Below(Last, Under, Next), Mine.insert(Mine.end(), Under.begin(), Under.end());
            P.Ctrl.assign((size_t)P.Width * P.Height, 0), P.Turned.assign(P.Ctrl.size(), 0);
            for (uint32_t Y = 0; Y < G.Down; Y++)
                for (uint32_t I = 0; I < G.Across; I++)
                {
                    const Cell& C = Cells[Mine[(size_t)Y * G.Across + I]];
                    P.Ctrl[(size_t)I * P.Height + Y] = C.C00, P.Ctrl[(size_t)I * P.Height + Y + 1] = C.C01;
                    P.Ctrl[(size_t)(I + 1) * P.Height + Y] = C.C10, P.Ctrl[(size_t)(I + 1) * P.Height + Y + 1] = C.C11;
                    P.Turned[(size_t)I * P.Height + Y] = C.Turned == 1;
                    for (const uint32_t T : { C.First, C.Second })
                        if (T != None && !Taken[T]) Taken[T] = 1, P.Triangles.push_back(T);
                }
            if (Cells[G.Start].Turned == 2)
            {
                OrderedPatch Q = P;
                std::swap(Q.Width, Q.Height), Q.Curve = true;
                for (uint32_t I = 0; I < P.Width; I++)
                    for (uint32_t Y = 0; Y < P.Height; Y++) Q.Ctrl[(size_t)Y * Q.Height + I] = P.Ctrl[(size_t)I * P.Height + Y];
                P = std::move(Q);
            }
            Stats.Points += At1 - X.From, Stats.Triangles += P.Triangles.size();
            Out.push_back(std::move(P));
        }
        const uint32_t From = X.From;
        S = X.FromState, At1 = From;
    }
    std::reverse(Out.begin(), Out.end());
    Stats.Patches = Out.size();
    return Out;
}

namespace
{
    using V3 = std::array<double, 3>;
    V3 Sub(const V3& A, const V3& B) { return { A[0] - B[0], A[1] - B[1], A[2] - B[2] }; }
    V3 Cross(const V3& A, const V3& B) { return { A[1] * B[2] - A[2] * B[1], A[2] * B[0] - A[0] * B[2], A[0] * B[1] - A[1] * B[0] }; }
    double Dot(const V3& A, const V3& B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }

    // how a clip triangle is drawn in one material: its corners', and the drawn triangles that do it
    struct Look
    {
        uint32_t Material;
        PatchCorner V[3];
        std::vector<uint32_t> Of;
        std::vector<double> Share;   // the area of each that lies on it
        double Largest = 0;          // the area of the piece V was read from
        bool Pieces = false;
    };
    constexpr double NearPoint = 0.06, SameUv = 0.004;

    // B's UVs less A's over the corners the two triangles share: one shift of whole repeats, the colours alike
    bool Runs(const Look& A, const uint32_t* Pa, const Look& B, const uint32_t* Pb)
    {
        if (A.Material != B.Material) return false;
        double Shift[2] = { 0, 0 };
        bool First = true;
        for (int I = 0; I < 3; I++)
            for (int J = 0; J < 3; J++)
            {
                if (Pa[I] != Pb[J]) continue;
                for (int K = 0; K < 2; K++)
                {
                    const double D = B.V[J].Uv[K] - A.V[I].Uv[K];
                    if (First) Shift[K] = std::round(D);
                    if (std::fabs(D - Shift[K]) > SameUv) return false;
                }
                for (int K = 0; K < 4; K++)
                    if (std::abs((int)A.V[I].C[K] - (int)B.V[J].C[K]) > (A.Pieces || B.Pieces ? 6 : 1)) return false;
                First = false;
            }
        return true;
    }
}

std::vector<PatchGrid> GridsInOrder(const std::vector<float>& Points, const std::vector<uint32_t>& Stored, const std::vector<PatchTriangle>& Tris,
                                    const std::vector<uint32_t>& Materials, std::vector<char>& Taken, OrderStats& Stats)
{
    const size_t Count = Stored.size() / 3;
    const auto At = [&](uint32_t P) { return V3{ Points[(size_t)P * 3], Points[(size_t)P * 3 + 1], Points[(size_t)P * 3 + 2] }; };

    // ---- each drawn triangle on the clip triangle it is, or is a piece of
    constexpr double Side = 64;
    const auto Box = [](double X) { return (int64_t)std::floor(X / Side); };
    const auto Where = [](int64_t X, int64_t Y, int64_t Z) { return (uint64_t)(X * 73856093) ^ (uint64_t)(Y * 19349663) ^ (uint64_t)(Z * 83492791); };
    std::unordered_multimap<uint64_t, uint32_t> Clip;
    std::vector<V3> Normal(Count);
    std::vector<double> Area(Count);
    for (uint32_t T = 0; T < Count; T++)
    {
        const V3 A = At(Stored[(size_t)T * 3]), B = At(Stored[(size_t)T * 3 + 2]), C = At(Stored[(size_t)T * 3 + 1]);   // (stored clockwise)
        Normal[T] = Cross(Sub(B, A), Sub(C, A));
        const double L = std::sqrt(Dot(Normal[T], Normal[T]));
        Area[T] = L / 2;
        for (double& X : Normal[T]) X /= (std::max)(L, 1e-12);
        int64_t Lo[3], Hi[3];
        for (size_t K = 0; K < 3; K++) Lo[K] = Box((std::min)({ A[K], B[K], C[K] }) - 1), Hi[K] = Box((std::max)({ A[K], B[K], C[K] }) + 1);
        for (int64_t X = Lo[0]; X <= Hi[0]; X++)
            for (int64_t Y = Lo[1]; Y <= Hi[1]; Y++)
                for (int64_t Z = Lo[2]; Z <= Hi[2]; Z++)
                {
                    const V3 Mid = { ((double)X + 0.5) * Side, ((double)Y + 0.5) * Side, ((double)Z + 0.5) * Side };
                    const V3& N = Normal[T];
                    if (std::fabs(Dot(N, Sub(Mid, A))) <= (std::fabs(N[0]) + std::fabs(N[1]) + std::fabs(N[2])) * Side / 2 + 1) Clip.emplace(Where(X, Y, Z), T);
                }
    }
    std::vector<std::vector<Look>> Looks(Count), Pieces(Count);   // whole; made of the pieces met so far (V: the first's plane of UVs)
    std::vector<std::vector<double>> Filled(Count);
    std::vector<uint32_t> Near;
    for (uint32_t I = 0; I < Tris.size(); I++)
    {
        const PatchTriangle& D = Tris[I];
        const V3 N = Cross(Sub(D.V[1].P, D.V[0].P), Sub(D.V[2].P, D.V[0].P));
        const double L = std::sqrt(Dot(N, N));
        if (L < 1e-9) continue;
        V3 Mid;
        for (size_t K = 0; K < 3; K++) Mid[K] = (D.V[0].P[K] + D.V[1].P[K] + D.V[2].P[K]) / 3;
        Near.clear();
        int64_t Lo[3], Hi[3];
        for (size_t K = 0; K < 3; K++)
            Lo[K] = Box((std::min)({ D.V[0].P[K], D.V[1].P[K], D.V[2].P[K] })), Hi[K] = Box((std::max)({ D.V[0].P[K], D.V[1].P[K], D.V[2].P[K] }));
        for (int64_t X = Lo[0]; X <= Hi[0]; X++)
            for (int64_t Y = Lo[1]; Y <= Hi[1]; Y++)
                for (int64_t Z = Lo[2]; Z <= Hi[2]; Z++)
                    for (auto [It, End] = Clip.equal_range(Where(X, Y, Z)); It != End; ++It) Near.push_back(It->second);
        std::sort(Near.begin(), Near.end());
        Near.erase(std::unique(Near.begin(), Near.end()), Near.end());
        for (const uint32_t T : Near)
        {
            const uint32_t* S = &Stored[(size_t)T * 3];
            if (Area[T] < 1e-9 || Dot(N, Normal[T]) < 0.999 * L || std::fabs(Dot(Normal[T], Sub(Mid, At(S[0])))) > NearPoint) continue;
            // the drawn corners in the clip triangle's own axes
            const V3 A = At(S[0]), E1 = Sub(At(S[1]), A), E2 = Sub(At(S[2]), A), M = Cross(E1, E2);
            const double M2 = Dot(M, M);
            double U[3], W[3];
            int Corner[3] = { -1, -1, -1 };
            for (int J = 0; J < 3; J++)
            {
                const V3 Q = Sub(D.V[J].P, A);
                U[J] = Dot(Cross(Q, E2), M) / M2, W[J] = Dot(Cross(E1, Q), M) / M2;
                for (int K = 0; K < 3; K++)
                {
                    const V3 G = Sub(D.V[J].P, At(S[K]));
                    if (Dot(G, G) < NearPoint * NearPoint) Corner[K] = J;
                }
            }
            Look K{ Materials[D.Group], {}, { I }, { L / 2 }, L / 2, false };
            if (Corner[0] >= 0 && Corner[1] >= 0 && Corner[2] >= 0)
            {
                for (int J = 0; J < 3; J++) K.V[J] = D.V[Corner[J]];
                Looks[T].push_back(std::move(K));
                continue;
            }
            // a piece: the part of it over the clip triangle, cut in that one's axes
            std::vector<std::array<double, 2>> Part = { { U[0], W[0] }, { U[1], W[1] }, { U[2], W[2] } }, Next;
            for (int Edge = 0; Edge < 3 && !Part.empty(); Edge++)
            {
                const auto Side1 = [&](const std::array<double, 2>& Q) { return Edge == 0 ? Q[0] : Edge == 1 ? Q[1] : 1 - Q[0] - Q[1]; };
                Next.clear();
                for (size_t J = 0; J < Part.size(); J++)
                {
                    const auto &Q = Part[J], &R = Part[(J + 1) % Part.size()];
                    const double Da = Side1(Q), Db = Side1(R);
                    if (Da >= 0) Next.push_back(Q);
                    if ((Da > 0 && Db < 0) || (Da < 0 && Db > 0)) Next.push_back({ Q[0] + (R[0] - Q[0]) * Da / (Da - Db), Q[1] + (R[1] - Q[1]) * Da / (Da - Db) });
                }
                Part.swap(Next);
            }
            double Lies = 0;
            for (size_t J = 1; J + 1 < Part.size(); J++)
                Lies += (Part[J][0] - Part[0][0]) * (Part[J + 1][1] - Part[0][1]) - (Part[J + 1][0] - Part[0][0]) * (Part[J][1] - Part[0][1]);
            Lies = std::fabs(Lies) * Area[T];
            if (Lies < 1e-4 * (std::min)(Area[T], L / 2) || Lies < 1e-3) continue;
            K.Share[0] = Lies, K.Pieces = true;
            // the UVs and colours it would give the whole's corners
            const double Det = (U[1] - U[0]) * (W[2] - W[0]) - (U[2] - U[0]) * (W[1] - W[0]);
            if (std::fabs(Det) < 1e-9) continue;
            for (int J = 0; J < 3; J++)
            {
                const double X = (J == 1) - U[0], Y = (J == 2) - W[0];
                const double B1 = (X * (W[2] - W[0]) - Y * (U[2] - U[0])) / Det, B2 = (Y * (U[1] - U[0]) - X * (W[1] - W[0])) / Det;
                PatchCorner& C = K.V[J] = D.V[0];
                C.P = At(S[J]);
                for (int A2 = 0; A2 < 2; A2++) C.Uv[A2] += (D.V[1].Uv[A2] - D.V[0].Uv[A2]) * B1 + (D.V[2].Uv[A2] - D.V[0].Uv[A2]) * B2;
                for (int A2 = 0; A2 < 4; A2++)
                    C.C[A2] = (uint8_t)std::clamp(std::lround(D.V[0].C[A2] + (D.V[1].C[A2] - D.V[0].C[A2]) * B1 + (D.V[2].C[A2] - D.V[0].C[A2]) * B2), 0L, 255L);
            }
            // with those that say the same (their UVs no further off than the smaller of them can tell)
            size_t At1 = 0;
            const double Slack = SameUv + 0.002 * Area[T] / (std::max)(L / 2, 1e-9);
            for (; At1 < Pieces[T].size(); At1++)
            {
                const Look& X = Pieces[T][At1];
                bool Same = X.Material == K.Material;
                double Shift[2];
                for (int A2 = 0; A2 < 2; A2++) Shift[A2] = std::round(K.V[0].Uv[A2] - X.V[0].Uv[A2]);
                for (int J = 0; J < 3 && Same; J++)
                {
                    for (int A2 = 0; A2 < 2; A2++) Same = Same && std::fabs(K.V[J].Uv[A2] - X.V[J].Uv[A2] - Shift[A2]) < (std::min)(Slack, 0.1);
                    for (int A2 = 0; A2 < 4; A2++) Same = Same && std::abs((int)K.V[J].C[A2] - (int)X.V[J].C[A2]) <= 6;
                }
                if (Same) break;
            }
            if (At1 == Pieces[T].size())
                Pieces[T].push_back(std::move(K)), Filled[T].push_back(Lies);
            else
            {
                Look& X = Pieces[T][At1];
                X.Of.push_back(I), X.Share.push_back(Lies), Filled[T][At1] += Lies;
                if (L / 2 > X.Largest)
                {
                    for (int J = 0; J < 3; J++) X.V[J] = K.V[J];
                    X.Largest = L / 2;
                }
            }
        }
    }
    for (size_t T = 0; T < Count; T++)
        for (size_t K = 0; K < Pieces[T].size(); K++)
            if (std::fabs(Filled[T][K] - Area[T]) < 0.003 * Area[T] + 0.02) Looks[T].push_back(std::move(Pieces[T][K]));

    // ---- the patches, and each as it is drawn: once a material
    const std::vector<OrderedPatch> Patches = PatchesInOrder(Points, Stored, [&](uint32_t A, uint32_t B) {
        if (Looks[A].empty() || Looks[B].empty()) return true;   // (not drawn on its own points: nothing says it does not)
        for (const Look& X : Looks[A])
            for (const Look& Y : Looks[B])
                if (Runs(X, &Stored[(size_t)A * 3], Y, &Stored[(size_t)B * 3])) return true;
        return false;
    }, Stats);
    std::unordered_map<uint64_t, std::vector<uint32_t>> ByEdge;   // the clip triangles by their corners
    const auto Name = [](uint32_t A, uint32_t B, uint32_t C) {
        std::array<uint32_t, 3> K = { A, B, C };
        std::rotate(K.begin(), std::min_element(K.begin(), K.end()), K.end());
        return ((uint64_t)K[0] * 1000003 + K[1]) * 1000003 + K[2];
    };
    for (uint32_t T = 0; T < Count; T++) ByEdge[Name(Stored[(size_t)T * 3], Stored[(size_t)T * 3 + 1], Stored[(size_t)T * 3 + 2])].push_back(T);

    Taken.assign(Tris.size(), 0);
    std::vector<PatchGrid> Out;
    for (const OrderedPatch& P : Patches)
    {
        // its triangles that have an area, as stored, and which place of the grid each corner is: a ring's first and
        // last rows are the same points, each with its own UVs
        std::vector<uint32_t> Mine;
        std::vector<std::array<uint32_t, 3>> Places;
        bool Whole = true;
        const auto Has = [&](size_t Ia, size_t Ib, size_t Ic) {
            const uint32_t A = P.Ctrl[Ia], B = P.Ctrl[Ib], C = P.Ctrl[Ic];
            if (A == B || B == C || A == C) return;
            const auto It = ByEdge.find(Name(A, B, C));
            if (It != ByEdge.end())
            {
                Mine.push_back(It->second[0]);
                std::array<uint32_t, 3>& At3 = Places.emplace_back();
                for (size_t J = 0; J < 3; J++)
                {
                    const uint32_t S = Stored[(size_t)Mine.back() * 3 + J];
                    At3[J] = (uint32_t)(S == A ? Ia : S == B ? Ib : Ic);
                }
            }
            else
            {
                const V3 N = Cross(Sub(At(B), At(A)), Sub(At(C), At(A)));
                Whole = Whole && Dot(N, N) < 1e-4;
            }
        };
        for (uint32_t X = 0; X + 1 < P.Width; X++)
            for (uint32_t Y = 0; Y + 1 < P.Height; Y++)
            {
                const size_t I = (size_t)X * P.Height + Y;
                const size_t A = I, B = I + P.Height, C = I + P.Height + 1, D = I + 1;
                if (P.Turned[I]) Has(A, C, B), Has(C, A, D);
                else Has(D, B, A), Has(B, D, C);
            }
        std::vector<uint32_t> Tried;
        bool Given = false;
        for (size_t First = 0; Whole && !Mine.empty() && First < Looks[Mine[0]].size(); First++)
        {
            const uint32_t Material = Looks[Mine[0]][First].Material;
            if (std::find(Tried.begin(), Tried.end(), Material) != Tried.end()) continue;
            // from triangle to triangle over the points they share, the UVs moved by whole repeats to run on
            std::unordered_map<uint32_t, PatchCorner> Got;
            std::map<uint32_t, double> Used;   // the drawn triangles, and how much of each
            std::map<uint32_t, size_t> Groups;
            std::vector<char> Done(Mine.size(), 0);
            const auto Lay = [&](size_t K, const Look& L, bool Start) {
                const std::array<uint32_t, 3>& S = Places[K];
                double Shift[2] = { 0, 0 };
                bool Known = Start;
                for (int J = 0; J < 3; J++)
                    if (const auto It = Got.find(S[J]); It != Got.end())
                    {
                        for (int A = 0; A < 2; A++)
                        {
                            const double D = It->second.Uv[A] - L.V[J].Uv[A];
                            if (!Known) Shift[A] = std::round(D);
                            if (std::fabs(D - Shift[A]) > SameUv) return false;
                        }
                        for (int A = 0; A < 4; A++)
                            if (std::abs((int)It->second.C[A] - (int)L.V[J].C[A]) > (L.Pieces ? 6 : 2)) return false;
                        Known = true;
                    }
                if (!Known) return false;
                for (const uint32_t I : L.Of)
                    if (Taken[I]) return false;
                for (int J = 0; J < 3; J++)
                {
                    PatchCorner C = L.V[J];
                    C.P = At(P.Ctrl[S[J]]);
                    for (int A = 0; A < 2; A++) C.Uv[A] += Shift[A];
                    Got.emplace(S[J], C);
                }
                for (size_t I = 0; I < L.Of.size(); I++) Used[L.Of[I]] += L.Share[I];
                return true;
            };
            if (!Lay(0, Looks[Mine[0]][First], true)) continue;
            Done[0] = 1;
            size_t Laid = 1;
            for (bool More = true; More && Laid < Mine.size();)
            {
                More = false;
                for (size_t K = 1; K < Mine.size(); K++)
                    if (!Done[K])
                        for (const Look& L : Looks[Mine[K]])
                            if (L.Material == Material && Lay(K, L, false))
                            {
                                Done[K] = 1, Laid++, More = true;
                                break;
                            }
            }
            if (Laid < Mine.size()) continue;
            // each drawn triangle wholly in it: what reached further would be drawn twice, or not at all
            bool Full = true;
            for (const auto& [I, Of] : Used)
            {
                const PatchTriangle& D = Tris[I];
                const V3 N = Cross(Sub(D.V[1].P, D.V[0].P), Sub(D.V[2].P, D.V[0].P));
                const double Is = std::sqrt(Dot(N, N)) / 2;
                Full = Full && std::fabs(Is - Of) < 0.003 * Is + 0.02;
                Groups[D.Group]++;
            }
            if (!Full) continue;
            PatchGrid G;
            G.Group = std::max_element(Groups.begin(), Groups.end(), [](const auto& A, const auto& B) { return A.second < B.second; })->first;
            G.Width = P.Width, G.Height = P.Height, G.Triangles = Used.size();
            G.Turned = P.Turned, G.Told = true, G.Divided = P.Curve;
            bool All = true;
            for (uint32_t C = 0; C < P.Ctrl.size(); C++)
            {
                auto It = Got.find(C);
                // (a place of cells without area alone: as another place at that point)
                for (uint32_t Other = 0; It == Got.end() && Other < P.Ctrl.size(); Other++)
                    if (P.Ctrl[Other] == P.Ctrl[C]) It = Got.find(Other);
                All = All && It != Got.end();   // a point of no triangle: a patch the numbers cannot tell whole
                if (All) G.Ctrl.push_back(It->second);
            }
            if (!All) continue;
            for (const auto& [I, Of] : Used) Taken[I] = 1;
            Stats.Written++, Stats.Drawn += Used.size();
            Out.push_back(std::move(G));
            Tried.push_back(Material), Given = true;
        }
        Stats.NotWhole += !Given;
    }
    return Out;
}
}
