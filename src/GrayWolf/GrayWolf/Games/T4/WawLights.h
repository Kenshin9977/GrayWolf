#pragma once

// World at War's lamps: the primary light a world surface or a light grid's point names when it is not
// the sun, as the lit shaders add it (mp_shrine's wc_l_sm_r0c0n0s0_sco, ps_3_0 at 0x9afeba for an omni,
// 0x9acdf9 for a spot): its colour x its falloff image at sat(distance / radius) x sat(n . l), x the
// cone's sat((l . dir - outer) / (inner - outer)) ^ exponent for a spot. Display values.

#include <cstdint>
#include <vector>

namespace WawLights
{
    // ComPrimaryLight (0x48) and the falloff row of its light definition (r, g, b from the lamp out)
    struct Lamp
    {
        uint8_t Type = 0, Exponent = 0;   // 2 spot, 3 omni
        float Color[3] = {}, Dir[3] = {}, Origin[3] = {}, Radius = 0, CosOuter = 0, CosInner = 0;
        std::vector<float> Falloff;
    };

    // its light on a face of normal N at P; false for none
    bool At(const Lamp& L, const float P[3], const float N[3], float Out[3]);
    // the falloff row of an .iwi file (Infinity Ward's version 6: RGB 2, L8 4; the largest level last), or empty
    std::vector<float> Row(const uint8_t* Iwi, size_t Size);
}
