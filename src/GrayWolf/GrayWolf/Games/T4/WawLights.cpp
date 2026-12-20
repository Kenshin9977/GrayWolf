#include "stdafx.h"

#include "WawLights.h"

#include <algorithm>
#include <cmath>
#include <cstring>

bool WawLights::At(const Lamp& L, const float P[3], const float N[3], float Out[3])
{
    const float D[3] = { L.Origin[0] - P[0], L.Origin[1] - P[1], L.Origin[2] - P[2] };
    const float Distance = std::sqrt(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
    const size_t Count = L.Falloff.size() / 3;
    if ((L.Type != 2 && L.Type != 3) || Distance <= 0 || L.Radius <= 0 || !Count) return false;
    float Light = std::clamp((N[0] * D[0] + N[1] * D[1] + N[2] * D[2]) / Distance, 0.0f, 1.0f);
    if (L.Type == 2)
    {
        const float Along = (L.Dir[0] * D[0] + L.Dir[1] * D[1] + L.Dir[2] * D[2]) / Distance, Width = L.CosInner - L.CosOuter;
        const float Cone = Width > 0 ? std::clamp((Along - L.CosOuter) / Width, 0.0f, 1.0f) : Along >= L.CosOuter ? 1.0f : 0.0f;
        Light *= Cone > 0 ? std::pow(Cone, (float)L.Exponent) : 0.0f;
    }
    if (Light <= 0) return false;
    // the row's first texel at the lamp, its last at the radius and past it
    const float X = (std::min)(Distance / L.Radius, 1.0f) * (float)(Count - 1);
    const size_t A = (size_t)X, B = (std::min)(A + 1, Count - 1);
    for (size_t K = 0; K < 3; K++) Out[K] = L.Color[K] * Light * (L.Falloff[A * 3 + K] + (L.Falloff[B * 3 + K] - L.Falloff[A * 3 + K]) * (X - (float)A));
    return Out[0] > 0 || Out[1] > 0 || Out[2] > 0;
}

std::vector<float> WawLights::Row(const uint8_t* Iwi, size_t Size)
{
    if (!Iwi || Size < 28 || std::memcmp(Iwi, "IWi", 3) != 0 || Iwi[3] != 6) return {};
    const size_t Texel = Iwi[4] == 2 ? 3 : Iwi[4] == 4 ? 1 : 0, Width = (size_t)(Iwi[6] | Iwi[7] << 8);
    if (!Texel || !Width || Size < 28 + Width * Texel) return {};
    const uint8_t* T = Iwi + Size - Width * Texel;
    std::vector<float> Out(Width * 3);
    for (size_t K = 0; K < Width; K++)
        for (size_t C = 0; C < 3; C++) Out[K * 3 + C] = T[K * Texel + (Texel == 3 ? 2 - C : 0)] / 255.0f;
    return Out;
}
