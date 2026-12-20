#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/IW3/StoredNormals.h"
#include "Games/IW3/Water.h"
#include "Games/IW4/StateAdapter.h"

// Call of Duty 4 materials: colour, normal and a pre-PBR specular map (MaterialDescription.h, LegacySpecularAdapter),
// its alpha a gloss (the pixel shaders: specular power exp2(9.38 a), reflection mip 6 - 8 a), its colour
// maps sRGB (the shaders light them as sampled, no square); the technique set's name says how the
// base layer draws, the state of its colour pass the rest. The normal maps as the image decoder leaves them (Games/IW3/StoredNormals.h).
namespace
{
    const StoredNormals::Adapter Legacy(Materials::LegacySpecularAdapter(false, false, Materials::LegacyGloss::Iw));
    const Iw4Family::StateAdapter State(Legacy);
    // a stain (wc_, mc_unlit_multiply): what lies behind it times lerp(1, colour times the vertices', their
    // alpha), display values, the map's alpha unread (vertcol_mul_fog, mp_crash_snow ps_3_0 at 0x131d50c)
    // Lit lamps and windows, screens, the snowy trees' needles (wc_, mc_unlit, _replace, _alphatest, _nofog):
    // the colour map times the vertices' as it is, no light on it (vertcol_simple_fog, mp_crash_snow ps_3_0 at
    // 0x89db05, 0x5f68db), over what its state says
    class UnlitAdapter final : public Materials::IAdapter
    {
    public:
        const char* Name() const override { return State.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = State.Describe(M);
            if (M.Techset.find("_unlit_multiply") != std::string::npos) D.MultiplyFades = D.MultiplyDisplay = true;
            else if (M.Techset.find("_unlit") != std::string::npos && M.Techset.find("falloff") == std::string::npos && !D.Multiply && !D.Additive)
            {
                D.Unlit = D.UnlitVertexColor = true;
                D.Alpha = M.BlendsTarget ? Materials::AlphaMode::Blend : M.AlphaTested ? Materials::AlphaMode::Cutout : Materials::AlphaMode::Opaque;
                D.VertexAlpha = M.BlendsTarget;
            }
            // lit: the colour map times the vertices' (all 215 r0, b0 and t0 pixel shaders of common_mp: lp_b0c0_sm3 at 0x13b756d)
            else if (!D.Multiply && !D.Additive) D.LitVertexColor = true;
            return D;
        }
    };
    const UnlitAdapter Unlit;
    const Iw3Water::Adapter Adapter(Unlit);
    const Materials::AdapterRegistration Registered("IW3", Adapter);
}
