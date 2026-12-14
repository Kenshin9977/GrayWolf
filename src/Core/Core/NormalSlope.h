#pragma once

// A normal map stored as two slopes, as the pre-PBR games' lit pixel shaders read it: each texel's
// x and y are sx = Scale[0] * v[Channel[0]] + Bias[0], sy = Scale[1] * v[Channel[1]] + Bias[1]
// (v the channel 0..1 as decoded to unsigned 8 bits), and the shader's normal is
// normalize(N + sx T + sy B): the tangent-space normal normalize(sx, sy, 1), not a unit vector's
// x and y with z rebuilt. The one formula of it in C++ (Image's patch, MaterialDescription's
// decode); the preview's HLSL and the Blender script read the same parameters from the sidecar.
// Read off each game's shaders 2026-12-13 (graywolf-tools docs/rendering-kb/specular-gloss-roughness.md).

#include <cmath>

namespace NormalSlope
{
    struct Params
    {
        int Channel[2];         // where x and y are: 0..3 = r, g, b, a
        float Scale[2], Bias[2];
    };

    // CoD4, World at War, MW2, Black Ops, MW3, CoD Online: DXT5nm, x in alpha, y in green;
    // `def c, 4.08, 4.06452, -2.08, -2.06452` then `mad r.xy, n.wy, c.xy, c.zw` (zero at alpha
    // 130 / 255 and at the 6-bit green 32 / 63; slopes -2.08..2)
    inline constexpr Params IwDxt5nm{ { 3, 1 }, { 4.08f, 4.0645161f }, { -2.08f, -2.0645161f } };
    // Black Ops II: two channels, r and g, s = 4.015748 v - 2.015748 (zero at 128)
    inline constexpr Params Bo2{ { 0, 1 }, { 4.015748f, 4.015748f }, { -2.015748f, -2.015748f } };
    // Ghosts: BC5 signed, s = 2 n (`add r.xy, n, n`); decoded unsigned as v = n / 2 + 1 / 2,
    // so s = 4 v - 2
    inline constexpr Params Ghosts{ { 0, 1 }, { 4.0f, 4.0f }, { -2.0f, -2.0f } };
    // Call of Duty 2: DXT5nm (x in alpha, y in green), its vertex shader's tangent and binormal
    // doubled and subtracted from the normal (lib/normalmap.hlsl): s = 2 v - 1
    inline constexpr Params Cod2{ { 3, 1 }, { 2.0f, 2.0f }, { -1.0f, -1.0f } };

    // The unit tangent-space normal of a texel (Vx, Vy its x and y channels, 0..1)
    inline void Unit(const Params& P, float Vx, float Vy, float& X, float& Y, float& Z)
    {
        const float Sx = P.Scale[0] * Vx + P.Bias[0], Sy = P.Scale[1] * Vy + P.Bias[1];
        const float L = 1.0f / std::sqrt(Sx * Sx + Sy * Sy + 1.0f);
        X = Sx * L, Y = Sy * L, Z = L;
    }
}
