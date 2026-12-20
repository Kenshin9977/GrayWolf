#pragma once

// GfxStateBits' first word, the blend and the alpha test of a pass (CoD4, MW2, MW3): source blend
// (D3DBLEND) bits 0-3, destination 4-7, no alpha test bit 11, else its function 12-13 (3: alpha >= 128,
// the t technique sets')

#include "CoDAssetType.h"

namespace IwState
{
    inline void Apply(XMaterial_t& Material, uint32_t Bits)
    {
        const uint32_t Src = Bits & 0xf, Dst = (Bits >> 4) & 0xf;
        // ZERO 1, ONE 2, SRCCOLOR 3, DESTCOLOR 9 (hdrportal_lighten: 9 x 3, twice the product)
        Material.MultipliesTarget = (Src == 9 && (Dst == 1 || Dst == 3)) || (Src == 1 && Dst == 3);
        Material.AddsTarget = Dst == 2;
        Material.BlendsTarget = Src == 5 && Dst == 6;   // SRCALPHA 5, INVSRCALPHA 6
        Material.AlphaTested = (Bits & 0x800) == 0 && ((Bits >> 12) & 3) == 3;
    }
}
