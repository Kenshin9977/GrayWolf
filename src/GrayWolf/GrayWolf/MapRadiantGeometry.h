#pragma once

// The vector and polygon helpers the Radiant export's parts share

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Maps::RadiantGeometry
{
    using V3 = std::array<double, 3>;

    inline V3 Sub(const V3& A, const V3& B) { return { A[0] - B[0], A[1] - B[1], A[2] - B[2] }; }
    inline V3 Add(const V3& A, const V3& B) { return { A[0] + B[0], A[1] + B[1], A[2] + B[2] }; }
    inline V3 Mul(const V3& A, double S) { return { A[0] * S, A[1] * S, A[2] * S }; }
    inline double Dot(const V3& A, const V3& B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }
    inline V3 Cross(const V3& A, const V3& B)
    {
        return { A[1] * B[2] - A[2] * B[1], A[2] * B[0] - A[0] * B[2], A[0] * B[1] - A[1] * B[0] };
    }
    inline double Length(const V3& A) { return std::sqrt(Dot(A, A)); }

    // The part of a convex polygon behind the plane (N . p <= D), a point within Eps on it
    inline std::vector<V3> Clip(const std::vector<V3>& W, const V3& N, double D, double Eps)
    {
        std::vector<V3> Out;
        const size_t Count = W.size();
        for (size_t K = 0; K < Count; K++)
        {
            const V3& A = W[K];
            const V3& B = W[(K + 1) % Count];
            const double Da = Dot(N, A) - D, Db = Dot(N, B) - D;
            if (Da <= Eps) Out.push_back(A);
            if ((Da > Eps && Db < -Eps) || (Da < -Eps && Db > Eps))
                Out.push_back(Add(A, Mul(Sub(B, A), Da / (Da - Db))));
        }
        return Out;
    }

    // a planar polygon's area
    inline double Area(const std::vector<V3>& W)
    {
        V3 Sum = { 0, 0, 0 };
        for (size_t K = 1; K + 1 < W.size(); K++) Sum = Add(Sum, Cross(Sub(W[K], W[0]), Sub(W[K + 1], W[0])));
        return Length(Sum) / 2;
    }

    // how thin a planar polygon is: its area over its longest edge
    inline double Thinness(const std::vector<V3>& W)
    {
        double Longest = 0;
        for (size_t K = 0; K < W.size(); K++) Longest = (std::max)(Longest, Length(Sub(W[(K + 1) % W.size()], W[K])));
        return Longest > 0 ? Area(W) / Longest : 0;
    }

    // a corner's place to a thousandth of a unit: corners with one key are one
    inline std::array<int64_t, 3> CornerKey(const V3& P) { return { std::llround(P[0] * 1000.0), std::llround(P[1] * 1000.0), std::llround(P[2] * 1000.0) }; }

    // a cell of a grid (its place over the cell's size, floored) as one number
    inline uint64_t CellKey(int64_t X, int64_t Y, int64_t Z)
    {
        constexpr int64_t Bias = 1 << 20;
        return ((uint64_t)(X + Bias) << 42) | ((uint64_t)(Y + Bias) << 21) | (uint64_t)(Z + Bias);
    }
}
