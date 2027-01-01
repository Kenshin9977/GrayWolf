#include "stdafx.h"

#include "MapPatchCurve.h"

#include <algorithm>
#include <cmath>

// How the compiler divides a curve, checked on the points The Giant's clip map keeps of its source's
// curves. Each three control points along a direction are an arc weighted as a quarter of a circle.
// All the arcs of a direction take the same number of steps, a power of two: the fewest whose chords
// stay within 0.11 x the smoothness of the arc. The rows and columns that then lie on the line
// between their neighbours are dropped: a straight direction keeps its ends only. Every cell is split
// from (row X + 1, point Y) to (row X, point Y + 1), a mesh's plain split.

namespace Maps
{
namespace
{
    constexpr double Weight = 0.70710678118654752440;   // of an arc's middle control point
    constexpr double ChordOff = 0.11, OnLine = 0.1;     // (units)
    constexpr double SamePoint = 0.02, SameUv = 1.0 / 1024;
    constexpr uint32_t MostSteps = 32, MostSmooth = 8;

    using Value = std::array<double, 5>;   // the point, its UV
    struct Sheet
    {
        size_t Width = 0, Height = 0;
        std::vector<Value> V;   // V[X * Height + Y]
        const Value& At(size_t X, size_t Y) const { return V[X * Height + Y]; }
    };

    Value Arc(const Value& A, const Value& B, const Value& C, double T)
    {
        const double Qa = (1 - T) * (1 - T), Qb = 2 * T * (1 - T) * Weight, Qc = T * T, Sum = Qa + Qb + Qc;
        Value R;
        for (size_t I = 0; I < R.size(); I++) R[I] = (A[I] * Qa + B[I] * Qb + C[I] * Qc) / Sum;
        return R;
    }
    double Apart(const Value& A, const Value& B)
    {
        return std::sqrt((A[0] - B[0]) * (A[0] - B[0]) + (A[1] - B[1]) * (A[1] - B[1]) + (A[2] - B[2]) * (A[2] - B[2]));
    }
    Sheet Across(const Sheet& S)
    {
        Sheet R{ S.Height, S.Width, {} };
        R.V.reserve(S.V.size());
        for (size_t Y = 0; Y < S.Height; Y++)
            for (size_t X = 0; X < S.Width; X++) R.V.push_back(S.At(X, Y));
        return R;
    }

    // The steps each arc of S's rows takes at a smoothness of 1 x Off / ChordOff
    uint32_t Steps(const Sheet& S, double Off)
    {
        for (uint32_t K = 2; K < MostSteps; K *= 2)
        {
            double Most = 0;
            for (size_t X = 0; X + 2 < S.Width; X += 2)
                for (size_t Y = 0; Y < S.Height; Y++)
                    for (uint32_t I = 0; I < K; I++)
                    {
                        const Value P = Arc(S.At(X, Y), S.At(X + 1, Y), S.At(X + 2, Y), (double)I / K),
                                    Q = Arc(S.At(X, Y), S.At(X + 1, Y), S.At(X + 2, Y), (double)(I + 1) / K),
                                    M = Arc(S.At(X, Y), S.At(X + 1, Y), S.At(X + 2, Y), (I + 0.5) / K);
                        Most = (std::max)(Most, Apart(M, { (P[0] + Q[0]) / 2, (P[1] + Q[1]) / 2, (P[2] + Q[2]) / 2, 0, 0 }));
                    }
            if (Most <= Off) return K;
        }
        return MostSteps;
    }
    Sheet Divided(const Sheet& S, uint32_t K)
    {
        Sheet R{ 0, S.Height, {} };
        for (size_t X = 0; X + 2 < S.Width; X += 2)
            for (uint32_t I = 0; I < K; I++, R.Width++)
                for (size_t Y = 0; Y < S.Height; Y++) R.V.push_back(Arc(S.At(X, Y), S.At(X + 1, Y), S.At(X + 2, Y), (double)I / K));
        for (size_t Y = 0; Y < S.Height; Y++) R.V.push_back(S.At(S.Width - 1, Y));
        R.Width++;
        return R;
    }
    Sheet Dropped(const Sheet& S)
    {
        Sheet R{ 1, S.Height, { S.V.begin(), S.V.begin() + (ptrdiff_t)S.Height } };
        for (size_t X = 1; X < S.Width; X++)
        {
            bool Keep = X + 1 == S.Width;
            for (size_t Y = 0; Y < S.Height && !Keep; Y++)
            {
                const Value &A = R.At(R.Width - 1, Y), &B = S.At(X, Y), &C = S.At(X + 1, Y);
                double Along = 0, Long = 0;
                for (size_t I = 0; I < 3; I++) Along += (B[I] - A[I]) * (C[I] - A[I]), Long += (C[I] - A[I]) * (C[I] - A[I]);
                const double T = Long > 0 ? Along / Long : 0;
                Keep = Apart(B, { A[0] + (C[0] - A[0]) * T, A[1] + (C[1] - A[1]) * T, A[2] + (C[2] - A[2]) * T, 0, 0 }) > OnLine;
            }
            if (!Keep) continue;
            for (size_t Y = 0; Y < S.Height; Y++) R.V.push_back(S.At(X, Y));
            R.Width++;
        }
        return R;
    }
    // The control rows of which S's are K steps an arc (1: straight, the middle row halfway)
    Sheet Control(const Sheet& S, uint32_t K)
    {
        Sheet R{ 0, S.Height, {} };
        for (size_t X = 0; X < S.Width; X += K)
        {
            for (size_t Y = 0; Y < S.Height; Y++) R.V.push_back(S.At(X, Y));
            R.Width++;
            if (X + 1 == S.Width) break;
            for (size_t Y = 0; Y < S.Height; Y++)
            {
                const Value &A = S.At(X, Y), &C = S.At(X + K, Y), &M = S.At(X + K / 2, Y);
                Value B;
                for (size_t I = 0; I < B.size(); I++)
                    B[I] = K == 1 ? (A[I] + C[I]) / 2 : M[I] * (1 + Weight) / Weight - (A[I] + C[I]) / (2 * Weight);
                R.V.push_back(B);
            }
            R.Width++;
        }
        return R;
    }
    bool Same(const Sheet& A, const Sheet& B)
    {
        if (A.Width != B.Width || A.Height != B.Height) return false;
        for (size_t I = 0; I < A.V.size(); I++)
            if (Apart(A.V[I], B.V[I]) > SamePoint || std::fabs(A.V[I][3] - B.V[I][3]) > SameUv || std::fabs(A.V[I][4] - B.V[I][4]) > SameUv) return false;
        return true;
    }
    // The smoothness at which C divides into S, the largest; 0: none
    uint32_t Smoothness(const Sheet& C, const Sheet& S)
    {
        const Sheet Turned = Across(C);
        uint32_t Tried[2] = { 0, 0 };
        for (uint32_t N = MostSmooth; N; N--)
        {
            // (a chord near the limit could fall on its other side in the compiler's floats)
            const uint32_t X = Steps(C, ChordOff * N), Y = Steps(Turned, ChordOff * N);
            const auto Sure = [N](const Sheet& Of, uint32_t K) { return K == Steps(Of, ChordOff * N * 0.98) && K == Steps(Of, ChordOff * N * 1.02); };
            if (!Sure(C, X) || !Sure(Turned, Y)) continue;
            if (X == Tried[0] && Y == Tried[1]) continue;
            Tried[0] = X, Tried[1] = Y;
            // (whether the compiler measures the second direction before or after it divides the first is not known: alike)
            const Sheet Half = Across(Divided(C, X));
            if (Sure(Half, Y) && Same(Across(Dropped(Across(Dropped(Across(Divided(Half, Y)))))), S)) return N;
        }
        return 0;
    }
    // A source's control points lie on a grid: on the coarsest that still gives S
    void Rounded(Sheet& C, const Sheet& S, uint32_t N)
    {
        for (const double Step : { 1.0, 0.5, 0.25, 0.125, 0.0625 })
        {
            Sheet R = C;
            for (Value& V : R.V)
                for (size_t I = 0; I < 3; I++) V[I] = std::round(V[I] / Step) * Step;
            if (Smoothness(R, S) != N) continue;
            C = std::move(R);
            return;
        }
    }
}

bool FindCurve(PatchGrid& G)
{
    if (!G.Divided || (G.Width < 3 && G.Height < 3)) return false;
    for (const PatchCorner& C : G.Ctrl)
        if (!std::equal(C.C, C.C + 4, G.Ctrl[0].C)) return false;
    // every cell must be split the same way
    bool Turned = false, Plain = false;
    for (uint32_t X = 0; X + 1 < G.Width; X++)
        for (uint32_t Y = 0; Y + 1 < G.Height; Y++) (G.Turned[(size_t)X * G.Height + Y] ? Turned : Plain) = true;
    if (Turned && Plain) return false;
    // (turned a quarter, every split is the other)
    Sheet S;
    S.Width = Turned ? G.Height : G.Width, S.Height = Turned ? G.Width : G.Height;
    for (size_t X = 0; X < S.Width; X++)
        for (size_t Y = 0; Y < S.Height; Y++)
        {
            const PatchCorner& C = Turned ? G.Ctrl[(G.Width - 1 - Y) * G.Height + X] : G.Ctrl[X * G.Height + Y];
            S.V.push_back({ C.P[0], C.P[1], C.P[2], C.Uv[0], C.Uv[1] });
        }
    for (uint32_t Kx = MostSteps; Kx; Kx /= 2)
        for (uint32_t Ky = MostSteps; Ky; Ky /= 2)
        {
            if ((Kx == 1 && Ky == 1) || (S.Width - 1) % Kx || (S.Height - 1) % Ky) continue;
            Sheet C = Across(Control(Across(Control(S, Kx)), Ky));
            const uint32_t N = Smoothness(C, S);
            if (!N) continue;
            Rounded(C, S, N);
            G.CurveWidth = (uint32_t)C.Width, G.CurveHeight = (uint32_t)C.Height, G.Smooth = N;
            G.Curve.assign(C.V.size(), G.Ctrl[0]);
            for (size_t I = 0; I < C.V.size(); I++)
                G.Curve[I].P = { C.V[I][0], C.V[I][1], C.V[I][2] }, G.Curve[I].Uv[0] = C.V[I][3], G.Curve[I].Uv[1] = C.V[I][4];
            return true;
        }
    return false;
}
}
