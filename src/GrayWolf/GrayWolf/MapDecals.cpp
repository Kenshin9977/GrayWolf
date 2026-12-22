#include "stdafx.h"

#include "MapDecals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <execution>
#include <unordered_map>
#include <unordered_set>

namespace Maps
{
namespace
{
    using V3 = std::array<float, 3>;
    float Dot(const float* A, const float* B) { return (A[0] * B[0]) + (A[1] * B[1]) + (A[2] * B[2]); }

    // a corner of a cut triangle: its place in the box (x facing, y, z: -1..1 inside) and its world normal
    struct Corner
    {
        V3 At, Normal;
    };
    using Polygon = std::vector<Corner>;

    // what of P lies where Sign * At[K] <= Limit
    void Cut(const Polygon& P, int K, float Sign, float Limit, Polygon& Out)
    {
        Out.clear();
        for (size_t I = 0; I < P.size(); I++)
        {
            const Corner &A = P[I], &B = P[(I + 1) % P.size()];
            const float Da = Limit - (Sign * A.At[K]), Db = Limit - (Sign * B.At[K]);
            if (Da >= 0) Out.push_back(A);
            if ((Da >= 0) == (Db >= 0)) continue;
            const float T = Da / (Da - Db);
            Corner C;
            for (int J = 0; J < 3; J++) C.At[J] = A.At[J] + ((B.At[J] - A.At[J]) * T), C.Normal[J] = A.Normal[J] + ((B.Normal[J] - A.Normal[J]) * T);
            Out.push_back(C);
        }
    }

    // a corner made: its place, normal, UV and alpha, rounded (triangles side by side share theirs)
    using CornerKey = std::array<int, 9>;
    struct CornerHash
    {
        size_t operator()(const CornerKey& K) const
        {
            uint64_t H = 14695981039346656037ull;
            for (int X : K) H = (H ^ (uint32_t)X) * 1099511628211ull;
            return (size_t)(H ^ (H >> 32));
        }
    };

    float Lerp(float A, float B, float T) { return A + ((B - A) * T); }

    // a mesh's bounds in its own space
    struct Bounds
    {
        float Min[3] = { 1e30f, 1e30f, 1e30f }, Max[3] = { -1e30f, -1e30f, -1e30f };
        void Take(const float* P)
        {
            for (int J = 0; J < 3; J++) Min[J] = std::min(Min[J], P[J]), Max[J] = std::max(Max[J], P[J]);
        }
        // a ball touches them
        bool Near(const float* At, float Radius) const
        {
            float Far = 0;
            for (int J = 0; J < 3; J++)
            {
                const float Out = std::max({ Min[J] - At[J], At[J] - Max[J], 0.0f });
                Far += Out * Out;
            }
            return Far <= Radius * Radius;
        }
    };

    // a surface's bounds, whole and by runs of its triangles (a map's surfaces are far larger than a decal)
    struct Runs
    {
        static constexpr size_t Triangles = 32;
        Bounds All;
        std::vector<Bounds> Each;
        explicit Runs(const Surface& S)
        {
            Each.resize((S.Indices.size() / 3 + Triangles - 1) / Triangles);
            for (size_t I = 0; I < S.Indices.size() / 3 * 3; I++)
                if (S.Indices[I] < S.Vertices.size()) Each[I / 3 / Triangles].Take(S.Vertices[S.Indices[I]].Pos);
            for (const Bounds& B : Each)
                if (B.Min[0] <= B.Max[0]) All.Take(B.Min), All.Take(B.Max);
        }
    };

    class Projector
    {
    public:
        Projector(const DecalBox& Box, float Lift) : D(Box), Raise(Lift)
        {
            for (float F : D.Feather) Fades = Fades || F < 0.999f;
            bool Even = true;
            for (uint8_t P : D.Paint) Even = Even && P == D.Paint.front();
            // cells between the paint's texels, so that each is a corner; a fade alone, four
            const auto Cells = [&](uint32_t Texels) { return Even ? (Fades ? 4 : 1) : std::clamp((int)Texels, 2, 8); };
            Across = Cells(D.PaintWidth), Down = Cells(D.PaintHeight);
            Radius = std::sqrt(Dot(D.Half, D.Half));
            Cos = D.Facing;
        }

        // the world's bounds may touch the box
        bool Near(const Bounds& B) const { return B.Near(D.Origin, Radius); }

        // where it is and how far it reaches in a placed model's own space
        void Within(const Instance& In, float* At, float& Reach) const
        {
            const float R[3] = { D.Origin[0] - In.Origin[0], D.Origin[1] - In.Origin[1], D.Origin[2] - In.Origin[2] }, Scale = std::max(std::abs(In.Scale), 1e-6f);
            for (int J = 0; J < 3; J++) At[J] = Dot(R, &In.Axis[(ptrdiff_t)J * 3]) / In.Scale;
            Reach = Radius / Scale;
        }
        void Within(float* At, float& Reach) const { std::copy_n(D.Origin, 3, At), Reach = Radius; }

        // one triangle, in world space
        void Take(const float* const P[3], const float* const N[3])
        {
            Polygon Now;
            for (int I = 0; I < 3; I++)
            {
                Corner C;
                const float R[3] = { P[I][0] - D.Origin[0], P[I][1] - D.Origin[1], P[I][2] - D.Origin[2] };
                for (int J = 0; J < 3; J++) C.At[J] = Dot(R, &D.Axis[J * 3]) / std::max(D.Half[J], 1e-3f), C.Normal[J] = N[I][J];
                Now.push_back(C);
            }
            for (int J = 0; J < 3; J++)
                if ((Now[0].At[J] > 1 && Now[1].At[J] > 1 && Now[2].At[J] > 1) || (Now[0].At[J] < -1 && Now[1].At[J] < -1 && Now[2].At[J] < -1)) return;
            // the way the triangle faces, on the side its vertices' normals say
            const float A[3] = { P[1][0] - P[0][0], P[1][1] - P[0][1], P[1][2] - P[0][2] }, B[3] = { P[2][0] - P[0][0], P[2][1] - P[0][1], P[2][2] - P[0][2] };
            float F[3] = { (A[1] * B[2]) - (A[2] * B[1]), (A[2] * B[0]) - (A[0] * B[2]), (A[0] * B[1]) - (A[1] * B[0]) };
            const float Length = std::sqrt(Dot(F, F));
            if (Length < 1e-8f) return;
            const float Mean[3] = { N[0][0] + N[1][0] + N[2][0], N[0][1] + N[1][1] + N[2][1], N[0][2] + N[1][2] + N[2][2] };
            const float Side = (Dot(F, Mean) < 0 ? -1.0f : 1.0f) / Length;
            for (float& X : F) X *= Side;
            if (Dot(F, D.Axis) < Cos) return;
            // a wall's layers (its base, its stains) lie on one another: the first alone takes it, else its paint counts twice
            std::array<std::array<int, 3>, 3> Where{};
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 3; J++) Where[I][J] = (int)std::lround(P[I][J] * 16);
            std::sort(Where.begin(), Where.end());
            CornerKey Place{};
            for (int I = 0; I < 9; I++) Place[I] = Where[I / 3][I % 3];
            if (!Taken.insert(Place).second) return;
            Polygon Next;
            for (int J = 0; J < 3; J++) Cut(Now, J, 1, 1, Next), Cut(Next, J, -1, 1, Now);
            if (Now.size() < 3) return;
            // by the cells its fade and its paint ask for (one no larger than a cell holds them at its own corners: a
            // dense ground's would only be multiplied)
            const auto Parts = [&](int K, int Cells) {
                const auto [Low, High] = std::minmax_element(Now.begin(), Now.end(), [K](const Corner& L, const Corner& R) { return L.At[K] < R.At[K]; });
                return High->At[K] - Low->At[K] <= 2.0f / (float)Cells ? 1 : Cells;
            };
            const int Across = Parts(1, this->Across), Down = Parts(2, this->Down);
            for (int X = 0; X < Across; X++)
            {
                const float X0 = -1 + (2.0f * X / Across), X1 = -1 + (2.0f * (X + 1) / Across);
                Polygon Column = Now;
                if (Across > 1) Cut(Now, 1, -1, -X0, Next), Cut(Next, 1, 1, X1, Column);
                if (Column.size() < 3) continue;
                for (int Y = 0; Y < Down; Y++)
                {
                    const float Y0 = -1 + (2.0f * Y / Down), Y1 = -1 + (2.0f * (Y + 1) / Down);
                    Polygon Cell = Column;
                    if (Down > 1) Cut(Column, 2, -1, -Y0, Next), Cut(Next, 2, 1, Y1, Cell);
                    if (Cell.size() >= 3) Add(Cell, F);
                }
            }
        }

        Surface Out;

    private:
        float PaintAt(float A, float B) const
        {
            if (D.Paint.empty()) return 1;
            // the texels' centres span the tile
            const float X = std::clamp((A * D.PaintWidth) - 0.5f, 0.0f, (float)(D.PaintWidth - 1)), Y = std::clamp((B * D.PaintHeight) - 0.5f, 0.0f, (float)(D.PaintHeight - 1));
            const uint32_t X0 = (uint32_t)X, Y0 = (uint32_t)Y, X1 = std::min(X0 + 1, D.PaintWidth - 1), Y1 = std::min(Y0 + 1, D.PaintHeight - 1);
            const auto Texel = [&](uint32_t I, uint32_t J) { return (float)D.Paint[((size_t)J * D.PaintWidth) + I]; };
            return Lerp(Lerp(Texel(X0, Y0), Texel(X1, Y0), X - X0), Lerp(Texel(X0, Y1), Texel(X1, Y1), X - X0), Y - Y0) / 255.0f;
        }

        void Add(const Polygon& P, const float* Face)
        {
            std::vector<Vertex> Corners;
            bool Shown = false;
            for (const Corner& C : P)
            {
                Vertex O;
                const float A = (C.At[1] * 0.5f) + 0.5f, B = 0.5f - (C.At[2] * 0.5f);
                O.Uv[0] = Lerp(Lerp(D.U[0], D.U[2], A), Lerp(D.U[1], D.U[3], A), B);
                O.Uv[1] = Lerp(Lerp(D.V[0], D.V[1], B), Lerp(D.V[2], D.V[3], B), A);
                float Fade = 1;
                for (int J = 0; J < 3; J++)
                {
                    if (D.Feather[J] >= 0.999f) continue;
                    const float T = std::clamp((std::abs(C.At[J]) - D.Feather[J]) / (1 - D.Feather[J]), 0.0f, 1.0f);
                    Fade = std::min(Fade, 1 - (T * T * (3 - (2 * T))));
                }
                O.Color[3] = (uint8_t)std::lround(std::clamp(Fade * PaintAt(A, B), 0.0f, 1.0f) * 255);
                Shown = Shown || O.Color[3] != 0;
                const float Length = std::sqrt(std::max(C.Normal[0] * C.Normal[0] + C.Normal[1] * C.Normal[1] + C.Normal[2] * C.Normal[2], 1e-12f));
                // raised along the surface's own normal, the same for the triangles that meet there
                const bool Smooth = Dot(C.Normal.data(), Face) > 0.5f * Length;
                for (int J = 0; J < 3; J++)
                {
                    O.Normal[J] = C.Normal[J] / Length;
                    O.Pos[J] = D.Origin[J] + ((Smooth ? O.Normal[J] : Face[J]) * Raise);
                    for (int K = 0; K < 3; K++) O.Pos[J] += C.At[K] * D.Half[K] * D.Axis[(K * 3) + J];
                }
                Corners.push_back(O);
            }
            if (!Shown) return;
            std::vector<uint32_t> Own;
            for (const Vertex& O : Corners)
            {
                const auto Whole = [](float X, float Step) { return (int)std::lround(X * Step); };
                const CornerKey K = { Whole(O.Pos[0], 256), Whole(O.Pos[1], 256), Whole(O.Pos[2], 256), Whole(O.Normal[0], 64), Whole(O.Normal[1], 64), Whole(O.Normal[2], 64),
                                      Whole(O.Uv[0], 4096), Whole(O.Uv[1], 4096), O.Color[3] };
                const auto [It, New] = Shared.emplace(K, (uint32_t)Out.Vertices.size());
                if (New) Out.Vertices.push_back(O);
                Own.push_back(It->second);
            }
            // (a fan, wound as the scene keeps the game's: clockwise from where it faces)
            float N[3];
            {
                const float *P0 = Corners[0].Pos, *P1 = Corners[1].Pos, *P2 = Corners[2].Pos;
                const float A[3] = { P1[0] - P0[0], P1[1] - P0[1], P1[2] - P0[2] }, B[3] = { P2[0] - P0[0], P2[1] - P0[1], P2[2] - P0[2] };
                N[0] = (A[1] * B[2]) - (A[2] * B[1]), N[1] = (A[2] * B[0]) - (A[0] * B[2]), N[2] = (A[0] * B[1]) - (A[1] * B[0]);
            }
            const bool Turned = Dot(N, Face) > 0;
            for (uint32_t I = 1; I + 1 < Corners.size(); I++)
            {
                const uint32_t A = Own[0], B = Own[Turned ? I + 1 : I], E = Own[Turned ? I : I + 1];
                if (A == B || B == E || A == E) continue;   // (a sliver, its corners one)
                Out.Indices.insert(Out.Indices.end(), { A, B, E });
            }
        }

        const DecalBox& D;
        std::unordered_map<CornerKey, uint32_t, CornerHash> Shared;
        std::unordered_set<CornerKey, CornerHash> Taken;   // the triangles that took it, by their corners' places
        float Raise, Radius = 0, Cos = 0.5f;
        bool Fades = false;
        int Across = 1, Down = 1;
    };

}

size_t ProjectDecals(MapScene& Scene, const std::function<bool(const std::string& Material)>& Takes)
{
    if (Scene.Decals.empty()) return 0;
    std::map<std::string, bool> Asked;
    const auto Solid = [&](const std::string& M) {
        const auto [It, New] = Asked.emplace(M, false);
        if (New) It->second = Takes(M);
        return It->second;
    };
    // what they fall on: the world's surfaces and the placed models, with their world bounds
    struct Target
    {
        const Surface* S;
        const Instance* In;   // null: the world's
        const Runs* Own;
        Bounds Box;
    };
    std::vector<Target> Targets;
    std::map<const Surface*, Runs> Own;
    for (const Mesh& M : Scene.Objects)
        for (const Surface& S : M.Surfaces)
        {
            if (S.Indices.empty() || !Solid(S.Material)) continue;
            const Runs& R = Own.emplace(&S, S).first->second;
            Targets.push_back({ &S, nullptr, &R, R.All });
        }
    for (const Instance& In : Scene.StaticInstances)
    {
        const auto Model = Scene.Models.find(In.Model);
        if (Model == Scene.Models.end() || Scene.Hidden(In.Group)) continue;
        for (const Surface& S : Model->second.Surfaces)
        {
            if (S.Indices.empty() || !Solid(S.Material)) continue;
            const auto Known = Own.find(&S);
            const Runs& R = Known != Own.end() ? Known->second : Own.emplace(&S, S).first->second;
            Target T{ &S, &In, &R, {} };
            for (int K = 0; K < 8; K++)
            {
                const float L[3] = { K & 1 ? R.All.Max[0] : R.All.Min[0], K & 2 ? R.All.Max[1] : R.All.Min[1], K & 4 ? R.All.Max[2] : R.All.Min[2] };
                float W[3];
                for (int J = 0; J < 3; J++) W[J] = In.Origin[J] + (In.Scale * ((L[0] * In.Axis[J]) + (L[1] * In.Axis[3 + J]) + (L[2] * In.Axis[6 + J])));
                T.Box.Take(W);
            }
            Targets.push_back(T);
        }
    }

    std::map<std::string, Mesh> Made;   // by material
    size_t Shown = 0;
    std::vector<Surface> Laid(Scene.Decals.size());   // each decal's own, joined in their order below
    std::for_each(std::execution::par, Laid.begin(), Laid.end(), [&](Surface& Own) {
        const size_t Number = (size_t)(&Own - Laid.data());
        // over what it lies on, the later over the earlier (the game draws them in order, on the depth it has)
        Projector P(Scene.Decals[Number], 0.06f + (0.012f * (float)(Number % 12)));
        for (const Target& T : Targets)
        {
            if (!P.Near(T.Box)) continue;
            float Here[3], Reach = 0;
            if (T.In == nullptr) P.Within(Here, Reach);
            else P.Within(*T.In, Here, Reach);
            for (size_t Run = 0; Run < T.Own->Each.size(); Run++)
            {
                if (!T.Own->Each[Run].Near(Here, Reach)) continue;
                for (size_t I = Run * Runs::Triangles * 3; I + 2 < std::min(T.S->Indices.size(), ((Run + 1) * Runs::Triangles * 3) + 2); I += 3)
                {
                    const uint32_t* K = &T.S->Indices[I];
                    if (K[0] >= T.S->Vertices.size() || K[1] >= T.S->Vertices.size() || K[2] >= T.S->Vertices.size()) continue;
                    V3 At[3], Normals[3];
                    for (int C = 0; C < 3; C++)
                    {
                        const Vertex& V = T.S->Vertices[K[C]];
                        for (int J = 0; J < 3; J++)
                        {
                            At[C][J] = T.In == nullptr ? V.Pos[J] : T.In->Origin[J] + (T.In->Scale * ((V.Pos[0] * T.In->Axis[J]) + (V.Pos[1] * T.In->Axis[3 + J]) + (V.Pos[2] * T.In->Axis[6 + J])));
                            Normals[C][J] = T.In == nullptr ? V.Normal[J] : (V.Normal[0] * T.In->Axis[J]) + (V.Normal[1] * T.In->Axis[3 + J]) + (V.Normal[2] * T.In->Axis[6 + J]);
                        }
                    }
                    const float* const Corners[3] = { At[0].data(), At[1].data(), At[2].data() };
                    const float* const Facing[3] = { Normals[0].data(), Normals[1].data(), Normals[2].data() };
                    P.Take(Corners, Facing);
                }
            }
        }
        Own = std::move(P.Out);
    });
    for (size_t Number = 0; Number < Laid.size(); Number++)
    {
        const DecalBox& D = Scene.Decals[Number];
        Surface& Own = Laid[Number];
        if (Own.Indices.empty()) continue;
        Shown++;
        Mesh& M = Made[D.Material];
        if (M.Surfaces.empty()) M.Surfaces.emplace_back().Material = D.Material;
        Surface& To = M.Surfaces.back();
        const uint32_t First = (uint32_t)To.Vertices.size();
        To.Vertices.insert(To.Vertices.end(), Own.Vertices.begin(), Own.Vertices.end());
        for (uint32_t I : Own.Indices) To.Indices.push_back(First + I);
        Own = {};
    }
    size_t N = 0;
    for (auto& [Name, M] : Made)
    {
        M.Name = "decals_" + std::to_string(N++);
        Scene.Objects.push_back(std::move(M));
    }
    return Shown;
}
}
