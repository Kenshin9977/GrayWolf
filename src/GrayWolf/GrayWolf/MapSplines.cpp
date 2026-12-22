#include "stdafx.h"

#include "MapSplines.h"

#include "MapLive.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <execution>
#include <memory>

namespace Maps
{
namespace
{
    using V3 = std::array<float, 3>;
    V3 Cross(const V3& A, const V3& B) { return { A[1] * B[2] - A[2] * B[1], A[2] * B[0] - A[0] * B[2], A[0] * B[1] - A[1] * B[0] }; }
    float Dot(const V3& A, const V3& B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }
    V3 Unit(const V3& A)
    {
        const float L = std::sqrt(Dot(A, A));
        return L > 0 ? V3{ A[0] / L, A[1] / L, A[2] / L } : A;
    }
    // the rows of M weighted by V
    V3 Rows(const float M[9], const V3& V)
    {
        return { V[0] * M[0] + V[1] * M[3] + V[2] * M[6], V[0] * M[1] + V[1] * M[4] + V[2] * M[7], V[0] * M[2] + V[1] * M[5] + V[2] * M[8] };
    }
    V3 AlongCurve(int Axis, const float P[3])
    {
        switch (Axis)
        {
        case 1: return { -P[0], -P[1], P[2] };
        case 2: return { P[1], -P[0], P[2] };
        case 3: return { -P[1], P[0], P[2] };
        case 4: return { P[2], P[1], -P[0] };
        case 5: return { -P[2], P[1], P[0] };
        default: return { P[0], P[1], P[2] };
        }
    }
}

// The vertex shaders' own steps (graywolf-tools docs/maps-export/splines.md names them, game by game)
void SplineBend::Bend(const float Pos[3], const float Normal[3], float OutPos[3], float OutNormal[3]) const
{
    float Own[3] = { Pos[0], Pos[1], Pos[2] }, OwnNormal[3] = { Normal[0], Normal[1], Normal[2] };
    if (Prefab)
    {
        const V3 A = Rows(PrefabAxis, { Pos[0] * PrefabScale, Pos[1] * PrefabScale, Pos[2] * PrefabScale }), B = Rows(PrefabAxis, { Normal[0], Normal[1], Normal[2] });
        for (int K = 0; K < 3; K++) Own[K] = A[K] + PrefabOrigin[K], OwnNormal[K] = B[K];
    }
    V3 P = AlongCurve(Axis, Own);
    for (int K = 0; K < 3; K++) P[K] = P[K] * Scale + Offset[K];
    const float Along = P[0] * Stretch + Start;

    size_t N = 1;   // the last segment that starts at or before it, the first and the last going on past their ends
    while (N < Segments.size() && !(Segments[N].Start > Along)) N++;
    const SplineSegment& S = Segments[N - 1];
    const float T = (Along - S.Start) / S.Length, In = (std::min)(T, 1.0f);

    V3 Dir, Bent;
    for (int K = 0; K < 3; K++) Dir[K] = S.Tangent[0][K] * In * In + S.Tangent[1][K] * In + S.Tangent[2][K];
    Dir = Unit(Dir);

    V3 Up = { 0, 0, 1 };
    if (UpFrom == SplineBend::Up::Fixed)
    {
        const float Rad = 0.01745329252f, Sp = std::sin(Angles[0] * Rad), Cp = std::cos(Angles[0] * Rad), Sy = std::sin(Angles[1] * Rad),
                    Cy = std::cos(Angles[1] * Rad), Sr = std::sin(Angles[2] * Rad), Cr = std::cos(Angles[2] * Rad);
        Up = { Cy * Sp * Cr + Sy * Sr, Sy * Sp * Cr - Cy * Sr, Cp * Cr };
    }
    else if (UpFrom == SplineBend::Up::Turned)
    {
        const float *A = S.Turn[0], *B = S.Turn[1];
        const float Sign = A[0] * B[0] + A[1] * B[1] + A[2] * B[2] + A[3] * B[3] >= 0 ? 1.0f : -1.0f;
        float Q[4], Len = 0;
        for (int K = 0; K < 4; K++) Q[K] = A[K] + T * (B[K] * Sign - A[K]), Len += Q[K] * Q[K];
        Len = std::sqrt(Len);
        for (float& C : Q) C /= Len;
        Up = { 2 * (Q[0] * Q[2] + Q[1] * Q[3]), 2 * (Q[1] * Q[2] - Q[0] * Q[3]), 1 - 2 * (Q[0] * Q[0] + Q[1] * Q[1]) };
    }
    V3 Side = Cross(Up, Dir);
    if (std::sqrt(Dot(Side, Side)) <= 0.01f) Side = Cross(std::abs(Dir[2]) == 1.0f ? V3{ 0, 1, 0 } : V3{ 0, 0, 1 }, Dir);
    Side = Unit(Side);
    const V3 Over = Cross(Dir, Side);

    const V3 X = Rows(S.ToAligned, Dir), Side1 = Rows(S.ToAligned, Side), Over1 = Rows(S.ToAligned, Over);
    const float Roll = S.Bank[0] + In * (S.Bank[1] + In * (S.Bank[2] + In * S.Bank[3])), Sn = std::sin(Roll), Cs = std::cos(Roll);
    V3 Y, Z;
    for (int K = 0; K < 3; K++) Y[K] = Cs * Side1[K] - Sn * Over1[K], Z[K] = Sn * Side1[K] + Cs * Over1[K];

    for (int K = 0; K < 3; K++)
    {
        Bent[K] = T <= 1 ? S.Curve[0][K] + T * (S.Curve[1][K] + T * (S.Curve[2][K] + T * S.Curve[3][K]))
                         : S.Curve[0][K] + S.Curve[1][K] + S.Curve[2][K] + S.Curve[3][K] + (T - 1) * S.Length * X[K];
        Bent[K] += P[1] * Y[K] + P[2] * Z[K];
    }
    const V3 W = Rows(S.ToWorld, Bent), M = AlongCurve(Axis, OwnNormal);
    V3 Nr;
    for (int K = 0; K < 3; K++) Nr[K] = M[0] * X[K] + M[1] * Y[K] + M[2] * Z[K];
    Nr = Unit(Rows(S.ToWorld, Nr));
    for (int K = 0; K < 3; K++) OutPos[K] = W[K] + S.Origin[K], OutNormal[K] = Nr[K];
}

std::shared_ptr<SplineBend> SplineBuffers::Bend(uint32_t N) const
{
    const auto Holds = [&](int64_t At, uint64_t Bytes) { return At >= 0 && (uint64_t)At + Bytes <= Image.size(); };
    if (N == 0 || N >= InstanceCount || !Holds(Instances, (uint64_t)InstanceCount * (uint64_t)InstanceSize) ||
        !Holds(Segments, (uint64_t)SegmentCount * (uint64_t)SegmentSize))
        return nullptr;
    const auto Read = [&](int64_t At, float* To, size_t Count) { std::memcpy(To, Image.data() + At, Count * sizeof(float)); };
    const auto Number = [&](int64_t At) { uint32_t V; std::memcpy(&V, Image.data() + At, 4); return V; };
    // modelXExtent 0, instanceLength 4, modelSplineOrigin 8, distFromStartNode 20, modelScale 24, upDownOffset 28,
    // leftRightOffset 32, segmentBegin 36, segmentEnd 40, spliningAxisType 44
    const int64_t P = Instances + (int64_t)N * InstanceSize;
    float F[9];
    Read(P, F, 9);
    const uint32_t First = Number(P + 36), End = Number(P + 40);
    if (F[0] == 0 || End <= First || End > SegmentCount) return nullptr;
    auto Out = std::make_shared<SplineBend>();
    Out->Number = (int)N;
    Out->Stretch = F[1] / F[0], Out->Start = F[5], Out->Scale = F[6], Out->Axis = (int)Number(P + 44);
    Out->Offset[0] = -F[2], Out->Offset[1] = F[8] - F[3], Out->Offset[2] = F[7] - F[4];
    if (InstanceSize == 64)
    {
        float A[4];
        Read(P + 48, A, 4);
        Out->UpFrom = A[0] > 0 ? SplineBend::Up::Fixed : SplineBend::Up::Turned;
        std::copy(A + 1, A + 4, Out->Angles);
    }
    if (InstanceSize == 100)
    {
        Out->Prefab = true;
        Read(P + 48, &Out->PrefabScale, 1), Read(P + 52, Out->PrefabOrigin, 3), Read(P + 64, Out->PrefabAxis, 9);
    }
    Out->Segments.resize(End - First);
    for (uint32_t I = First; I < End; I++)
    {
        // distFromStartNode 0, length 4, bezierEval 8, entBezierDerEval 56, entToAligned 92, modelToWld 128, its
        // origin 164, bankAngleBezierEval 176
        SplineSegment& S = Out->Segments[I - First];
        const int64_t At = Segments + (int64_t)I * SegmentSize;
        Read(At, &S.Start, 1), Read(At + 4, &S.Length, 1), Read(At + 8, S.Curve[0], 12), Read(At + 56, S.Tangent[0], 9);
        Read(At + 92, S.ToAligned, 9), Read(At + 128, S.ToWorld, 9), Read(At + 164, S.Origin, 3), Read(At + 176, S.Bank, 4);
        if (SegmentSize == 224) Read(At + 192, S.Turn[0], 8);
        if (!(S.Length > 0)) return nullptr;
    }
    return Out;
}

namespace
{
    // What bending a model gives: the model itself placed (Straight), or a copy
    struct Laid
    {
        bool Straight = false, Any = false;
        float Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Origin[3] = { 0, 0, 0 }, Scale = 1;
        float Lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, Hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        Mesh Copy;
    };

    // A placement as good as the bending over every vertex: within a fiftieth of an inch and half a degree
    bool Placement(const Mesh& Model, const Mesh& Bent, const SplineBend& B, const float Mid[3], Laid& Out)
    {
        const float Up[3] = { 0, 0, 1 };
        float At[3], N[3], J[3][3], Len[3];
        B.Bend(Mid, Up, At, N);
        for (int A = 0; A < 3; A++)
        {
            float P[3] = { Mid[0], Mid[1], Mid[2] }, Q[3], F[3], G[3];
            std::copy(P, P + 3, Q);
            P[A] += 4, Q[A] -= 4;
            B.Bend(P, Up, F, N), B.Bend(Q, Up, G, N);
            Len[A] = 0;
            for (int K = 0; K < 3; K++) J[A][K] = (F[K] - G[K]) / 8, Len[A] += J[A][K] * J[A][K];
            Len[A] = std::sqrt(Len[A]);
            if (!(Len[A] > 1e-6f)) return false;
        }
        Out.Scale = (Len[0] + Len[1] + Len[2]) / 3;
        for (int A = 0; A < 3; A++)
            for (int K = 0; K < 3; K++) Out.Axis[A * 3 + K] = J[A][K] / Len[A];
        for (int K = 0; K < 3; K++)
            Out.Origin[K] = At[K] - Out.Scale * (Mid[0] * Out.Axis[K] + Mid[1] * Out.Axis[3 + K] + Mid[2] * Out.Axis[6 + K]);
        for (size_t S = 0; S < Model.Surfaces.size(); S++)
            for (size_t V = 0; V < Model.Surfaces[S].Vertices.size(); V++)
            {
                const Vertex &M = Model.Surfaces[S].Vertices[V], &W = Bent.Surfaces[S].Vertices[V];
                float Off = 0, Same = 0, Size = 0;
                for (int K = 0; K < 3; K++)
                {
                    float P = Out.Origin[K], D = 0;
                    for (int A = 0; A < 3; A++) P += Out.Scale * M.Pos[A] * Out.Axis[A * 3 + K], D += M.Normal[A] * Out.Axis[A * 3 + K];
                    Off += (P - W.Pos[K]) * (P - W.Pos[K]), Same += D * W.Normal[K], Size += M.Normal[K] * M.Normal[K];
                }
                if (Off > 0.02f * 0.02f || (Size > 0.5f && Same < 0.99996f * std::sqrt(Size))) return false;
            }
        return true;
    }

    Laid Lay(const Mesh& Model, const SplineBend& B)
    {
        Laid Out;
        Out.Copy = Model;
        float Lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, Hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (Surface& S : Out.Copy.Surfaces)
            for (Vertex& V : S.Vertices)
            {
                float P[3], N[3];
                for (int K = 0; K < 3; K++) Lo[K] = (std::min)(Lo[K], V.Pos[K]), Hi[K] = (std::max)(Hi[K], V.Pos[K]);
                B.Bend(V.Pos, V.Normal, P, N);
                std::copy(P, P + 3, V.Pos), std::copy(N, N + 3, V.Normal);
                for (int K = 0; K < 3; K++) Out.Lo[K] = (std::min)(Out.Lo[K], P[K]), Out.Hi[K] = (std::max)(Out.Hi[K], P[K]);
                Out.Any = true;
            }
        if (!Out.Any || !std::isfinite(Out.Lo[0] + Out.Lo[1] + Out.Lo[2] + Out.Hi[0] + Out.Hi[1] + Out.Hi[2]))
        {
            Out.Any = false;
            return Out;
        }
        const float Mid[3] = { (Lo[0] + Hi[0]) / 2, (Lo[1] + Hi[1]) / 2, (Lo[2] + Hi[2]) / 2 };
        Out.Straight = Placement(Model, Out.Copy, B, Mid, Out);
        if (Out.Straight)
        {
            Out.Copy = Mesh();
            return Out;
        }
        // the copy about its own middle (whole units: nothing lost to rounding)
        const float Unturned[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        std::copy(Unturned, Unturned + 9, Out.Axis);
        Out.Scale = 1;
        for (int K = 0; K < 3; K++) Out.Origin[K] = std::round((Out.Lo[K] + Out.Hi[K]) / 2);
        for (Surface& S : Out.Copy.Surfaces)
            for (Vertex& V : S.Vertices)
                for (int K = 0; K < 3; K++) V.Pos[K] -= Out.Origin[K];
        return Out;
    }
}

size_t BendSplines(MapScene& Scene, std::map<std::string, size_t>& Counters)
{
    size_t Unplaced = 0;
    if (Scene.SplinedInstances.empty()) return Unplaced;
    std::vector<Laid> Done(Scene.SplinedInstances.size());
    std::vector<size_t> Order(Done.size());
    for (size_t I = 0; I < Order.size(); I++) Order[I] = I;
    std::for_each(std::execution::par, Order.begin(), Order.end(), [&](size_t I) {
        const Instance& In = Scene.SplinedInstances[I];
        const auto Model = Scene.Models.find(In.Model);
        if (In.Bend && !In.Bend->Segments.empty() && Model != Scene.Models.end()) Done[I] = Lay(Model->second, *In.Bend);
    });

    int Hidden = -1;
    for (size_t I = 0; I < Done.size(); I++)
    {
        Instance& In = Scene.SplinedInstances[I];
        Laid& L = Done[I];
        const std::shared_ptr<const SplineBend> B = std::move(In.Bend);
        In.Bend = nullptr;
        if (!L.Any)
        {
            // its model is not read: an empty at its bounds' centre, when the game gives them
            if (B && B->Half[0] >= 0 && !Scene.Models.count(In.Model))
            {
                std::copy(B->Centre, B->Centre + 3, In.Origin);
                Counters["map_splines_without_model"]++;
                continue;
            }
            if (Hidden < 0)
            {
                Group G;
                G.Name = "splines_unplaced", G.Hidden = true, G.Kind = "hidden";
                Hidden = (int)Scene.Groups.size();
                Scene.Groups.push_back(G);
            }
            In.Group = Hidden;
            Counters["map_splines_unplaced"]++, Unplaced++;
            continue;
        }
        std::copy(L.Axis, L.Axis + 9, In.Axis), std::copy(L.Origin, L.Origin + 3, In.Origin);
        In.Scale = L.Scale;
        Counters[L.Straight ? "map_splines_straight" : "map_splines_bent"]++;
        if (B->Half[0] >= 0)
        {
            // the game's bounds hold every level of detail, the first is read here: inside, a tenth of an inch and
            // a hundredth of their size apart (the segments' values are rounded)
            float Out = 0;
            const float Most = (std::max)({ B->Half[0], B->Half[1], B->Half[2] });
            for (int K = 0; K < 3; K++)
                Out = (std::max)({ Out, B->Centre[K] - B->Half[K] - L.Lo[K], L.Hi[K] - B->Centre[K] - B->Half[K] });
            const bool Bad = Out > 0.1f + 0.01f * Most;
            Counters[Bad ? "map_splines_off_bounds" : "map_splines_in_bounds"]++;
            if (FILE* Dbg = DebugFile())
                std::fprintf(Dbg, "[spline] %s %s %s out %.3f bent %.2f %.2f %.2f / %.2f %.2f %.2f game %.2f %.2f %.2f / %.2f %.2f %.2f\n", In.Name.c_str(),
                             In.Model.c_str(), Bad ? "OFF" : "in", Out, L.Lo[0], L.Lo[1], L.Lo[2], L.Hi[0], L.Hi[1], L.Hi[2], B->Centre[0] - B->Half[0],
                             B->Centre[1] - B->Half[1], B->Centre[2] - B->Half[2], B->Centre[0] + B->Half[0], B->Centre[1] + B->Half[1],
                             B->Centre[2] + B->Half[2]);
        }
        if (FILE* Dbg = DebugFile())   // three vertices in and out, to hold against the game's shader
            if (const auto& Vs = Scene.Models.at(In.Model).Surfaces.front().Vertices; !Vs.empty())
                for (const size_t K : { (size_t)0, Vs.size() / 2, Vs.size() - 1 })
                {
                    float P[3], N[3];
                    B->Bend(Vs[K].Pos, Vs[K].Normal, P, N);
                    std::fprintf(Dbg, "[spline vertex] %s %d %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", In.Name.c_str(), B->Number, Vs[K].Pos[0],
                                 Vs[K].Pos[1], Vs[K].Pos[2], P[0], P[1], P[2], Vs[K].Normal[0], Vs[K].Normal[1], Vs[K].Normal[2], N[0], N[1], N[2]);
                }
        if (L.Straight) continue;
        std::string Name = In.Model + "_spline_" + std::to_string(I);
        L.Copy.Name = Name;
        Scene.Models[Name] = std::move(L.Copy);
        In.Model = std::move(Name);
    }
    return Unplaced;
}
}
