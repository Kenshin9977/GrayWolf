#pragma once

// What Call of Duty 4's, Modern Warfare 2's and 3's materials say besides their maps (every build): the
// state of their colour pass (their ReadXMaterial), where the technique set's name does not tell it, and
// the layers that only bend what lies behind them.

#include "MaterialDescription.h"
#include "Games/IW/BlendedLayer.h"

#include <string>

namespace Iw4Family
{
    class StateAdapter final : public Materials::IAdapter
    {
    public:
        explicit StateAdapter(const Materials::IAdapter& Inner) : Inner(Inner) {}
        const char* Name() const override { return Inner.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner.Describe(M);
            // an alpha test the name leaves out (wc_unlit_replace_lin: MW3's vista mountains and
            // treelines, their outline in the colour map's alpha)
            if (M.AlphaTested && D.Alpha == Materials::AlphaMode::Auto) D.Alpha = Materials::AlphaMode::Cutout;
            // hdrportal_lighten, hdrportal_darken (wc_unlit_distfalloff_replace, $white): the product
            // of what lies behind by 2 c, c from 0.5 (no change) within 30 units of the portal's
            // centre to its far tint at 200: no white sheet. Drawn at its near value everywhere.
            if (M.MultipliesTarget && M.Techset.find("unlit") != std::string::npos) D.Multiply = D.Decal = true;
            // an additive card (wc_unlit_falloff_add_lin, wc_unlit_add_lin: god rays, dust): its shader
            // writes a c^2, added to the target; its fade by the view's angle is not drawn
            if (M.AddsTarget)
            {
                D.Additive = true;
                if (D.Alpha == Materials::AlphaMode::Auto) D.Alpha = Materials::AlphaMode::Blend;
            }
            IwBlended::Fade(M, D);
            // a distortion layer (wc_distortion_scale_ua over a pond): its colour map offsets the
            // screen behind it and is no colour; a colour map that is its normal map is drawn as nothing
            if (M.Techset.find("distortion") != std::string::npos && !D.Albedo.Empty()) D.Normal = D.Albedo, D.Decal = true;
            return D;
        }
    private:
        const Materials::IAdapter& Inner;
    };
}
