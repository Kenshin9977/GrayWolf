#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/IW/BlendedLayer.h"

// Modern Warfare Remastered materials (MaterialDescription.h): the semantics the live
// reader names (GameModernWarfareRM::ReadXMaterial): colour, normal (BC5, x,y), the specular map,
// rgb the specular colour and alpha the gloss, as Advanced Warfare's: its images are packed
// "<x>_spc-rgb&<x>_cos-l" (the specular in rgb, the cosine power map's luminance in alpha; alpha
// mean 73/255, spread 31 over mp_shipment's 38, measured 2026-11-12), and the occlusion map
// (6001F931, the images named "_occ", grey, mean 198/255) in its r.
namespace
{
    std::vector<Materials::SemanticRole> Table()
    {
        std::vector<Materials::SemanticRole> R = Materials::SpecularGlossTable();
        R.push_back({ 0x6001F931, Materials::Role::Occlusion, 0 });
        return R;
    }
    // the gloss's specular power, exp2(16 g), then GGX's alpha^2 = 2 / (power + 2) (the lit pixel
    // shaders, code_post_gfx_mp, as Advanced Warfare's): Black Ops III's gloss scale (log2 of the power), glossRange 0..16
    class RemasteredMaterials final : public Materials::SemanticAdapter
    {
    public:
        RemasteredMaterials() : SemanticAdapter("mwr", Table()) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool) const override
        {
            // its technique set's letter, as the older games' (the state bits of mp_shipment's material books:
            // 5 995 r0 without an alpha test, 171 t0 with one, no exception)
            Materials::AlphaFromTechset(M.Techset, D);
            // what its state says (GameModernWarfareRM::StateOf), not its name
            if (M.LiesOnOthers) D.Decal = true;
            // (its stains, wc_unlit_multiply_lin_ndw_cltrans: the shader writes a (1 - (c v)^2), v and a the
            // vertices' colour and alpha, and the target keeps 1 - that)
            if (M.MultipliesTarget) D.Multiply = D.MultiplyFades = D.Decal = true;
            if (M.AddsTarget) D.Additive = true;
            if (M.BlendsTarget || M.AddsTarget) D.Alpha = Materials::AlphaMode::Blend;
            if (M.BlendsTarget && !D.Additive && !D.Multiply && IwBlended::FadesByVertex(M.Techset)) D.VertexAlpha = true;
            // a cloud card (wc_unlit_blend_lin): no light nor shadow on it
            if (M.BlendsTarget && M.Techset.find("unlit") != std::string::npos) D.Unlit = true;
            if (!D.Roughness.Empty() && D.Roughness.Invert) D.GlossRange[0] = 0.0f, D.GlossRange[1] = 16.0f;
        }
    };
    const RemasteredMaterials Adapter;
    const Materials::AdapterRegistration Registered("H1", Adapter);
}
