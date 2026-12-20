#include "stdafx.h"

#include "PrimaryLights.h"

#include <algorithm>
#include <cmath>

namespace T5PrimaryLights
{
    namespace
    {
        float Sat(float X) { return X < 0 ? 0.0f : X > 1 ? 1.0f : X; }
        float Smooth(float X) { return X * X * (3 - 2 * X); }
        float Dot(const float* A, const float* B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }

        void Normalize(float* V)
        {
            const float L = std::sqrt(Dot(V, V));
            if (L > 0)
                for (int K = 0; K < 3; K++) V[K] /= L;
        }

        // the fade pair as the renderer packs falloff (f0, f1, f2, f3) for a depth or distance t:
        // in from f0 to f2, out from f1 to f3 (equal ends: t - f0, f1 - t)
        void Fades(const float* F, float T, float& In, float& Out)
        {
            In = Sat(F[0] == F[2] ? T - F[0] : (T - F[0]) / (F[2] - F[0]));
            Out = Sat(F[3] == F[1] ? F[1] - T : (T - F[1]) / (F[3] - F[1]));
        }
    }

    float Reach(const Light& L, const float P[3], const float N[3])
    {
        if (L.Type == 1) return Sat(Dot(N, L.Dir));   // the sun: Dir towards it, no reach
        if (L.Type != 2 && L.Type != 3) return 0;
        float D[3] = { L.Origin[0] - P[0], L.Origin[1] - P[1], L.Origin[2] - P[2] };
        const float Dist = std::sqrt(Dot(D, D));
        if (Dist <= 0) return 0;
        const float NdotL = Sat(Dot(N, D) / Dist);
        if (NdotL <= 0) return 0;
        if (L.Type == 3)   // omni: the fades each smoothed, on the distance
        {
            float In = 0, Out = 0;
            Fades(L.Falloff, Dist, In, Out);
            const float Att = L.Atten[0] + 1.5287891e-5f + L.Atten[1] * Dist + L.Atten[2] * Dist * Dist;
            return Smooth(In) * Smooth(Out) * Att * NdotL;
        }
        // spot: its basis (SpotLightViewMatrix), forward -Dir, up perpendicular to it, rolled
        float F[3] = { -L.Dir[0], -L.Dir[1], -L.Dir[2] };
        Normalize(F);
        int Pos = F[0] * F[0] > F[1] * F[1] ? 1 : 0;
        if (F[Pos] * F[Pos] > F[2] * F[2]) Pos = 2;
        float Up[3] = { F[0] * -F[Pos], F[1] * -F[Pos], F[2] * -F[Pos] };
        Up[Pos] += 1;
        Normalize(Up);
        float Right[3] = { Up[1] * F[2] - Up[2] * F[1], Up[2] * F[0] - Up[0] * F[2], Up[0] * F[1] - Up[1] * F[0] };
        Normalize(Right);
        const float S = std::sin(L.Angle[2]), C = std::cos(L.Angle[2]);
        float R2[3], U2[3];
        for (int K = 0; K < 3; K++) R2[K] = -Right[K] * C + Up[K] * S, U2[K] = Right[K] * S + Up[K] * C;
        const float Rel[3] = { -D[0], -D[1], -D[2] };
        const float Z = Dot(Rel, F);
        if (Z <= 0) return 0;
        const float CosO = L.CosOuter, Cot = CosO / std::sqrt((std::max)(1e-8f, 1 - CosO * CosO));
        const float Px = Dot(Rel, R2) * Cot / Z, Py = Dot(Rel, U2) * Cot / Z;
        const float Near = (std::max)(L.Falloff[0], 0.001f);
        const float Q = L.Falloff[1] != Near ? L.Falloff[1] / (L.Falloff[1] - Near) : 1.0f;
        const float T = Q * (Z - Near);
        float In = 0, Out = 0;
        Fades(L.Falloff, T, In, Out);
        const float Fade = Smooth(In * Out);
        const float a = L.AAbB[0], A = L.AAbB[1], b = L.AAbB[2], B = L.AAbB[3];
        float Cone = 0;
        if (L.Angle[3] == 0)   // a box
            Cone = Smooth(Sat(A != a ? (A - std::fabs(Px)) / (A - a) : 1.0f)) * Smooth(Sat(B != b ? (B - std::fabs(Py)) / (B - b) : 1.0f));
        else   // a superellipse, exponent 2 / Angle[3]
        {
            const float E = 2.0f / L.Angle[3];
            const auto Radius = [E, Px, Py](float X, float Y) {
                const float Sum = std::pow(std::fabs(Py * X), E) + std::pow(std::fabs(Px * Y), E);
                return Sum > 0 ? std::pow(Sum, -1.0f / E) : 1e30f;
            };
            const float Inner = a * b * Radius(a, b), Outer = A * B * Radius(A, B);
            const float Den = Outer - Inner;
            Cone = Smooth(Sat(Den != 0 ? (Outer - 1) / Den : Outer >= 1 ? 1.0f : 0.0f));
        }
        const float Att = L.Atten[0] + 1.5287891e-5f + L.Atten[1] * T + L.Atten[2] * T * T;
        return Fade * Cone * Att * NdotL;
    }

    namespace
    {
        constexpr float ShadowCell = 64;   // game units
    }

    SunShadow::SunShadow(const float Dir[3], const std::vector<Triangle>& Casters)
    {
        for (int K = 0; K < 3; K++) D[K] = Dir[K];
        Normalize(D);
        int Least = std::fabs(D[0]) < std::fabs(D[1]) ? 0 : 1;
        if (std::fabs(D[2]) < std::fabs(D[Least])) Least = 2;
        for (int K = 0; K < 3; K++) A[K] = (K == Least ? 1.0f : 0.0f) - D[Least] * D[K];
        Normalize(A);
        B[0] = D[1] * A[2] - D[2] * A[1], B[1] = D[2] * A[0] - D[0] * A[2], B[2] = D[0] * A[1] - D[1] * A[0];
        float MaxX = -1e30f, MaxY = -1e30f;
        MinX = MinY = 1e30f;
        for (const Triangle& T : Casters)
        {
            Flat F;
            for (int K = 0; K < 3; K++)
            {
                F.X[K] = Dot(T.V[K].Pos, A), F.Y[K] = Dot(T.V[K].Pos, B), F.Depth[K] = Dot(T.V[K].Pos, D);
                MinX = (std::min)(MinX, F.X[K]), MaxX = (std::max)(MaxX, F.X[K]);
                MinY = (std::min)(MinY, F.Y[K]), MaxY = (std::max)(MaxY, F.Y[K]);
            }
            Tris.push_back(F);
        }
        if (Tris.empty() || (MaxX - MinX) / ShadowCell > 4096 || (MaxY - MinY) / ShadowCell > 4096) return;
        const auto Cell = [](float V, float Min) { return (uint32_t)((V - Min) / ShadowCell); };
        Columns = Cell(MaxX, MinX) + 1, Rows = Cell(MaxY, MinY) + 1;
        Cells.resize((size_t)Columns * Rows);
        for (uint32_t T = 0; T < Tris.size(); T++)
        {
            const Flat& F = Tris[T];
            const uint32_t X0 = Cell((std::min)({ F.X[0], F.X[1], F.X[2] }), MinX), X1 = Cell((std::max)({ F.X[0], F.X[1], F.X[2] }), MinX);
            const uint32_t Y0 = Cell((std::min)({ F.Y[0], F.Y[1], F.Y[2] }), MinY), Y1 = Cell((std::max)({ F.Y[0], F.Y[1], F.Y[2] }), MinY);
            for (uint32_t Y = Y0; Y <= Y1 && Y < Rows; Y++)
                for (uint32_t X = X0; X <= X1 && X < Columns; X++) Cells[(size_t)Y * Columns + X].push_back(T);
        }
    }

    bool SunShadow::Blocks(const float P[3], const float N[3]) const
    {
        constexpr float Off = 2, Bias = 4;   // game units
        const float Q[3] = { P[0] + N[0] * Off, P[1] + N[1] * Off, P[2] + N[2] * Off };
        const float X = Dot(Q, A), Y = Dot(Q, B), Depth = Dot(Q, D) + Bias;
        if (Cells.empty() || X < MinX || Y < MinY) return false;
        const uint32_t Cx = (uint32_t)((X - MinX) / ShadowCell), Cy = (uint32_t)((Y - MinY) / ShadowCell);
        if (Cx >= Columns || Cy >= Rows) return false;
        for (const uint32_t T : Cells[(size_t)Cy * Columns + Cx])
        {
            const Flat& F = Tris[T];
            const float Area = (F.X[1] - F.X[0]) * (F.Y[2] - F.Y[0]) - (F.X[2] - F.X[0]) * (F.Y[1] - F.Y[0]);
            if (std::fabs(Area) < 1e-6f) continue;   // edge on to the sun
            const float W1 = ((X - F.X[0]) * (F.Y[2] - F.Y[0]) - (F.X[2] - F.X[0]) * (Y - F.Y[0])) / Area;
            const float W2 = ((F.X[1] - F.X[0]) * (Y - F.Y[0]) - (X - F.X[0]) * (F.Y[1] - F.Y[0])) / Area;
            if (W1 < 0 || W2 < 0 || W1 + W2 > 1) continue;
            if ((1 - W1 - W2) * F.Depth[0] + W1 * F.Depth[1] + W2 * F.Depth[2] > Depth) return true;
        }
        return false;
    }

    std::vector<float> Bake(const std::vector<Light>& Lights, const std::vector<Triangle>& Tris, uint32_t Width, uint32_t Height,
                            const std::vector<float>& Vis, uint32_t VisW, uint32_t VisH, const SunShadow* Shadow, size_t& Lit)
    {
        const auto Of = [&](uint32_t K, const float P[3], const float N[3], float Out[3]) {
            if (K >= Lights.size()) return false;
            const Light& L = Lights[K];
            if (L.Type < 1 || L.Type > 3 || (L.Diffuse[0] <= 0 && L.Diffuse[1] <= 0 && L.Diffuse[2] <= 0)) return false;
            const float R = Reach(L, P, N);
            if (R <= 0 || (L.Type == 1 && Shadow && Shadow->Blocks(P, N))) return false;
            for (int Ch = 0; Ch < 3; Ch++) Out[Ch] = L.Diffuse[Ch] * R;
            return true;
        };
        std::vector<Triangle> Drawn;   // a triangle without such a light covers no texel
        for (const Triangle& T : Tris)
            if (T.Light < Lights.size())
                if (const Light& L = Lights[T.Light]; L.Type >= 1 && L.Type <= 3 && (L.Diffuse[0] > 0 || L.Diffuse[1] > 0 || L.Diffuse[2] > 0)) Drawn.push_back(T);
        return BakeWith(Of, Drawn, Width, Height, Vis, VisW, VisH, Lit);
    }

    std::vector<float> BakeWith(const Shade& Of, const std::vector<Triangle>& Tris, uint32_t Width, uint32_t Height,
                                const std::vector<float>& Vis, uint32_t VisW, uint32_t VisH, size_t& Lit)
    {
        Lit = 0;
        const size_t Texels = (size_t)Width * Height;
        std::vector<float> Page(Texels * 3, 0.0f);
        if (!Texels || Vis.size() != (size_t)VisW * VisH * 4) return Page;
        std::vector<uint8_t> Covered(Texels, 0);
        // the visibility over a page texel's footprint
        const auto Visible = [&](uint32_t X, uint32_t Y) {
            const uint32_t X0 = X * VisW / Width, X1 = (std::max)(X0 + 1, (X + 1) * VisW / Width);
            const uint32_t Y0 = Y * VisH / Height, Y1 = (std::max)(Y0 + 1, (Y + 1) * VisH / Height);
            float Sum = 0;
            for (uint32_t J = Y0; J < Y1 && J < VisH; J++)
                for (uint32_t I = X0; I < X1 && I < VisW; I++) Sum += Vis[((size_t)J * VisW + I) * 4 + 1];
            return Sum / (float)((X1 - X0) * (Y1 - Y0));
        };
        for (const Triangle& Tr : Tris)
        {
            float X[3], Y[3];
            for (int K = 0; K < 3; K++) X[K] = Tr.V[K].Uv[0] * Width - 0.5f, Y[K] = Tr.V[K].Uv[1] * Height - 0.5f;
            const float Area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
            if (std::fabs(Area) < 1e-12f) continue;
            const int Xa = (std::max)(0, (int)std::floor((std::min)({ X[0], X[1], X[2] }))), Xb = (std::min)((int)Width - 1, (int)std::ceil((std::max)({ X[0], X[1], X[2] })));
            const int Ya = (std::max)(0, (int)std::floor((std::min)({ Y[0], Y[1], Y[2] }))), Yb = (std::min)((int)Height - 1, (int)std::ceil((std::max)({ Y[0], Y[1], Y[2] })));
            for (int Ty = Ya; Ty <= Yb; Ty++)
                for (int Tx = Xa; Tx <= Xb; Tx++)
                {
                    const float W1 = ((Tx - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Ty - Y[0])) / Area;
                    const float W2 = ((X[1] - X[0]) * (Ty - Y[0]) - (Tx - X[0]) * (Y[1] - Y[0])) / Area;
                    const float W0 = 1 - W1 - W2;
                    if (W0 < -1e-4f || W1 < -1e-4f || W2 < -1e-4f) continue;
                    float P[3], N[3];
                    for (int K = 0; K < 3; K++)
                    {
                        P[K] = W0 * Tr.V[0].Pos[K] + W1 * Tr.V[1].Pos[K] + W2 * Tr.V[2].Pos[K];
                        N[K] = W0 * Tr.V[0].Normal[K] + W1 * Tr.V[1].Normal[K] + W2 * Tr.V[2].Normal[K];
                    }
                    Normalize(N);
                    const size_t K = (size_t)Ty * Width + Tx;
                    Covered[K] = 1;
                    const float V = Visible((uint32_t)Tx, (uint32_t)Ty);
                    float Rgb[3];
                    if (V <= 0 || !Of(Tr.Light, P, N, Rgb)) continue;
                    for (int Ch = 0; Ch < 3; Ch++) Page[K * 3 + Ch] = Rgb[Ch] * V;
                    Lit++;
                }
        }
        for (int Ring = 0; Ring < 2; Ring++)   // the edges: covered neighbours' mean
        {
            std::vector<uint8_t> Next = Covered;
            for (uint32_t Ty = 0; Ty < Height; Ty++)
                for (uint32_t Tx = 0; Tx < Width; Tx++)
                {
                    const size_t K = (size_t)Ty * Width + Tx;
                    if (Covered[K]) continue;
                    float Sum[3] = {};
                    int Count = 0;
                    for (int Dy = -1; Dy <= 1; Dy++)
                        for (int Dx = -1; Dx <= 1; Dx++)
                        {
                            const int Nx = (int)Tx + Dx, Ny = (int)Ty + Dy;
                            if (Nx < 0 || Ny < 0 || Nx >= (int)Width || Ny >= (int)Height) continue;
                            const size_t J = (size_t)Ny * Width + Nx;
                            if (!Covered[J]) continue;
                            for (int Ch = 0; Ch < 3; Ch++) Sum[Ch] += Page[J * 3 + Ch];
                            Count++;
                        }
                    if (!Count) continue;
                    for (int Ch = 0; Ch < 3; Ch++) Page[K * 3 + Ch] = Sum[Ch] / Count;
                    Next[K] = 1;
                }
            Covered.swap(Next);
        }
        return Page;
    }
}
