#pragma once

// What Call of Duty 4's, Modern Warfare 2's and 3's materials say besides their maps (every build): the
// state of their colour pass (their ReadXMaterial), where the technique set's name does not tell it, and
// the layers that only bend what lies behind them.

#include "MaterialDescription.h"
#include "Games/IW/BlendedLayer.h"
#include "Games/IW/IwLitSets.h"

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

    // What Modern Warfare 2's and 3's shaders do with it besides (every build; Call of Duty 4's are its adapter's own): the
    // colour map times the vertices' colour, then squared, lit or not (lm_fog_r0c0n0s0_sm3: `mul r2, r2, v0; mul r2, r2, r2`);
    // an unlit set shows it as it is (vertcol_simple_fog_lin); a stain is lerp(1, it, the vertices' alpha), its map's
    // alpha unread (mul.hlsl); "d0" adds a detail map less a half before the square, at uv detailScale.xy
    // (lm_fog_r0c0d0n0s0o0_sm3)
    class SurfaceAdapter final : public Materials::IAdapter
    {
    public:
        explicit SurfaceAdapter(const Materials::IAdapter& Inner) : Inner(Inner) {}
        const char* Name() const override { return Inner.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner.Describe(M);
            const auto Has = [&M](const char* Part) { return M.Techset.find(Part) != std::string::npos; };
            const bool Vertices = IwLit::TakesVertexColor(M.Techset);
            if (Has("_unlit_multiply")) D.Multiply = D.MultiplyFades = true;
            if (D.Multiply || D.Additive || Has("distortion") || D.Albedo.Empty()) return D;
            if (Has("_unlit") && !Has("falloff"))
            {
                D.Unlit = true, D.UnlitVertexColor = Vertices;
                D.Alpha = M.BlendsTarget ? Materials::AlphaMode::Blend : M.AlphaTested ? Materials::AlphaMode::Cutout : Materials::AlphaMode::Opaque;
                D.VertexAlpha = M.BlendsTarget && Vertices;
                return D;
            }
            const IwLit::Token Base = IwLit::TokenOf(M.Techset, 0);
            if (Base.Op == 0) return D;
            if (Vertices && !Has("_nc")) D.LitVertexColor = true;
            IwLit::DetailNormal(M, D);
            const auto* Detail = Base.Has("d") ? M.BySemantic(IwLit::Hash("detailMap")) : nullptr;
            if (float S[4]; Detail != nullptr && IwLit::Constant(M, "detailScale", S) && S[0] > 0.0f && S[1] > 0.0f)
                D.Detail = { Detail->Path, 0, false }, D.DetailScale[0] = S[0], D.DetailScale[1] = S[1];
            return D;
        }
    private:
        const Materials::IAdapter& Inner;
    };
}
