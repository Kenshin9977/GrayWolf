#include "stdafx.h"

#include "MaterialDescription.h"
#include "MapRadiantLayers.h"
#include "Games/IW3/StoredNormals.h"

#include <regex>

// Black Ops materials: colour, normal and a pre-PBR specular map (LegacySpecularAdapter): its alpha a
// roughness (exp2(13 - 13 a), mip 8 a), colour maps gamma 2.0, the alpha mode from the technique set.
// The normal maps as the image decoder leaves them (Games/IW3/StoredNormals.h).
// A base token with "x0" (wc_l_sm_r0c0n0s0x0) is the simple dielectric shader: F0 the constant 0.04,
// the specular map's g an occlusion of the diffuse light and the reflection (its pixel shaders, read
// 2026-12-18: graywolf-tools docs/games/T5.md). The other technique sets take F0 = spec.rgb^2.
namespace
{
    const StoredNormals::Adapter Legacy(Materials::LegacySpecularAdapter(true, true, Materials::LegacyGloss::Treyarch));

    bool SimpleDielectric(const std::string& Techset)
    {
        static const std::regex Base(R"((^|_)[rtbm]0c0(?:d0)?(?:n0)?s0x0(_|$))");
        return std::regex_search(Techset, Base);
    }

    // A world composite's layers over its base (the map compiler's blend of decals and terrain:
    // Kino's paper litter "eb_ter_trashpile_blend" on 67 floor composites), as its technique set
    // names them ("l_sm_r0c0n0s0x0_b1c1n1s1_b2c2n2s2x2": a token "<op><k>c<k>..." per layer k). The
    // layered lightmap shaders (pimp_shader_layer_lmap_*, read 2026-12-18 in zombie_theater) sample
    // colorMap<k> at TEXCOORD_k and weigh it by the vertex's layer weight w (G, B, A: k 1..3), before
    // squaring the colour: "b" lerp(base, c, c.a w), "m" base * lerp(1, c, w), "t" c where
    // c.a w >= 0.5, "a" base + c c.a w. Their normal and specular maps (normalMap<k>, specularMap<k>
    // at TEXCOORD_k) cover the base's by the same cover (the shaders lerp the decoded slopes and the
    // specular texels by c.a w, or select them where c.a w >= 0.5: Materials::Layer::Specular).
    void Layers(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t LayerColor[3] = { 0xB60D1850, 0xB60D1853, 0xB60D1852 };      // colorMap1..3
        constexpr uint32_t LayerNormal[3] = { 0x9434AEDE, 0x9434AEDD, 0x9434AEDC };     // normalMap1..3
        constexpr uint32_t LayerSpecular[3] = { 0xD2866322, 0xD2866321, 0xD2866320 };   // specularMap1..3
        using Blend = Materials::Layer::Blend;
        std::vector<Materials::Layer> Upper;
        for (int K = 1; K <= 3; K++)
        {
            const char Op = Maps::LayerOp(M.Techset, K + 1);
            const Materials::Source::Image* Color = M.BySemantic(LayerColor[K - 1]);
            if (!Color || Color->Path.empty()) continue;
            Materials::Layer L;
            L.Over = Op == 'b' ? Blend::Alpha : Op == 'm' ? Blend::Multiply : Op == 't' ? Blend::Test : Op == 'a' ? Blend::Add : Blend::Lerp;
            if (L.Over == Blend::Lerp) continue;   // an op not read
            L.Albedo = { Color->Path, 0, false };
            if (const auto* N = M.BySemantic(LayerNormal[K - 1]); N && !N->Path.empty()) L.Normal = { N->Path, 0, false };
            if (const auto* S = M.BySemantic(LayerSpecular[K - 1]); S && !S->Path.empty())
            {
                // "s<k>x<k>": it packs an occlusion (g) as the base's x0 does. Any other layer covers
                // the base's by 1: lrp(cover, envMapParms1 = 1, base.g) (theater's 0x271b757)
                L.Specular = { S->Path, 0, false };
                if (M.Techset.find("s" + std::to_string(K) + "x" + std::to_string(K)) != std::string::npos) L.Occlusion = { S->Path, 1, false };
            }
            L.UVSet = K, L.Weight = K;
            Upper.push_back(L);
        }
        if (Upper.empty() || D.Albedo.Empty()) return;
        Materials::Layer First;
        First.Albedo = D.Albedo;
        D.Layers = { First };
        D.Layers.insert(D.Layers.end(), Upper.begin(), Upper.end());
    }

    // The two water families, from their pixel shaders (mp_crisis, mp_cracked, read 2026-12-18).
    // cod7water (wc_cod7water_vg, _cp: seas, pools) has no colour map: lit, it is the lightmap's light
    // times lerp(waterColorN, waterColorS, n.v), under the reflection by F = 0.0204 + 0.9796 (1 - n.v)^5
    // (waterControlVar0 zw); its waves are normalMap00 and 01 at the world position / 2048 and / 512,
    // each slope (sample - 0.5), and it is opaque past some 20 inches of water (x waterColorN.w, _vg x
    // the vertex alpha). waterflow (wc_sw_waterflow_fresnel: rivers, puddles, falls) draws its
    // Diffuse_Map (not squared) at the UVs x World_Scale, under the reflection by Reflection_Amt +
    // (1 - Reflection_Amt) (1 - n.v)^5, the reflection x Dbg_Env_Amt, its probe's mip EnvBlurLevel.
    void Water(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t Wave = 0x1ACA8A8E, Diffuse = 0x25D709F9, Normal = 0x9C4C1944;   // normalMap00, Diffuse_Map, Normal_Map
        constexpr float Opaque = 1.0f;
        const auto Value = [&M](const char* Name, float Default) {
            float V[4];
            return Materials::IwConstant(M, Name, V) ? V[0] : Default;
        };
        const auto Waves = [&](uint32_t Semantic) {
            const auto* N = M.BySemantic(Semantic);
            D.Normal = N ? Materials::Map{ N->Path, 0, false } : Materials::Map{};
            Materials::SlopeNormals(D, NormalSlope::IwDxt5nm, StoredNormals::Patching());
        };
        Materials::WaterSurface& W = D.Water;
        if (M.Techset.find("cod7water") != std::string::npos)
        {
            float N[4], S[4];
            if (!Materials::IwConstant(M, "waterColorN", N)) return;
            if (!Materials::IwConstant(M, "waterColorS", S)) std::copy(N, N + 4, S);
            W.On = true;
            std::copy(N, N + 3, W.Color), std::copy(S, S + 3, W.Facing);
            W.F0 = 0.0204f, W.Opacity = std::clamp(N[3], 0.0f, Opaque);
            W.VertexAlpha = M.Techset.find("_vg") != std::string::npos;
            W.WorldScale[0] = 1.0f / 2048.0f, W.WorldScale[1] = 1.0f / 512.0f;
            W.Strength = 1.0f / 4.08f;   // the image holds the slope 4.08 x - 2.08, the shader takes x - 0.5
            D.Albedo = {}, D.AlbedoGamma = 0.0f;
            D.RoughnessValue = 0.1f;
            D.Alpha = W.VertexAlpha || W.Opacity < Opaque ? Materials::AlphaMode::Blend : Materials::AlphaMode::Opaque;
            Waves(Wave);
        }
        else if (M.Techset.find("sw_waterflow") != std::string::npos)
        {
            const auto* C = M.BySemantic(Diffuse);
            if (!C || M.Constants.empty()) return;
            W.On = true;
            W.F0 = std::clamp(Value("Reflection_Amt", 0.02f) * std::min(Value("Dbg_Env_Amt", 1.0f), 1.0f), 0.0f, 0.95f);
            W.UVScale = Value("World_Scale", 1.0f);
            D.Albedo = { C->Path, 0, false }, D.AlbedoGamma = 1.0f;
            // the probe's mip as the other shaders take it of a gloss g, mip 8 (1 - g), power exp2(13 g)
            const float Gloss = 1.0f - std::clamp(Value("EnvBlurLevel", 0.0f) / 8.0f, 0.0f, 1.0f);
            D.RoughnessValue = std::max(std::pow(2.0f / (std::exp2(13.0f * Gloss) + 2.0f), 0.25f), 0.1f);
            D.Alpha = Materials::AlphaMode::Opaque;
            Waves(Normal);
        }
    }

    // sw4_3d_dual_auto_blend (zombie_coast's crates, rocks, icebergs: its lit pixel shader, read
    // 2026-12-18): the Base_* maps at the UVs, under the Blend_* maps on the faces that look up
    // (Materials::TopCover, the formula there). The generic reading took the snow for the whole
    // colour, and its roughness maps (a Beckmann m) for a gloss.
    void AutoBlend(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t BaseColor = 0xC0566AC7, BaseNormal = 0x53A8EF1A, BaseRough = 0xF38E6A25, TopColor = 0x78A3C753;
        if (M.Techset.find("dual_auto_blend") == std::string::npos) return;
        const auto* Base = M.BySemantic(BaseColor);
        const auto* Top = M.BySemantic(TopColor);
        if (!Base || !Top) return;
        Materials::TopCover& C = D.Cover;
        C.Albedo = { Top->Path, 0, false }, C.Gamma = 2.0f;
        float V[4];
        if (Materials::IwConstant(M, "Tile_Scale", V)) C.TileScale[0] = V[0], C.TileScale[1] = V[1];
        if (Materials::IwConstant(M, "Falloff_UV_Scale", V)) C.NoiseUVScale = V[0];
        if (Materials::IwConstant(M, "Falloff_Noise_Strength", V)) C.Noise = V[0];
        if (Materials::IwConstant(M, "Falloff_Phase", V)) C.Phase = V[0];
        if (Materials::IwConstant(M, "Falloff_Amplitude", V)) C.Amplitude = V[0];
        D.Albedo = { Base->Path, 0, false }, D.AlbedoGamma = 2.0f;
        if (const auto* N = M.BySemantic(BaseNormal)) D.Normal = { N->Path, 0, false };
        if (const auto* R = M.BySemantic(BaseRough)) D.Roughness = { R->Path, 0, false }, D.GlossRange[0] = D.GlossRange[1] = -1.0f;
        D.Alpha = Materials::AlphaMode::Opaque;
    }

    // A Black Ops world material of the decal sort keys (9 to 15: bottom, static, middle) lies on
    // another surface, cut out or not (decal_papers_german, mtl_sumpf_decal_thatch_1: key 12,
    // wc_l_sm_t0c0x0; the generic reading leaves cut-outs out): the game draws it after and over it,
    // Blender, at the very same depth, drew its cut-out texels as black
    bool WorldDecal(const Materials::Source& M)
    {
        return M.Techset.rfind("wc_", 0) == 0 && M.SortKey >= 9 && M.SortKey <= 15;
    }

    class Adapter final : public Materials::IAdapter
    {
    public:
        const char* Name() const override { return Legacy.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Legacy.Describe(M);
            Layers(M, D);
            if (WorldDecal(M)) D.Decal = true;
            // the tree canopy shaders write alpha sat(2 a) to the 0.5 alpha test: cut at a 0.25
            if (D.Alpha == Materials::AlphaMode::Cutout && M.Techset.find("treecanopy") != std::string::npos) D.AlphaCutoff = 0.25f;
            AutoBlend(M, D);
            Water(M, D);
            if (D.Water.On) return D;
            // an unlit technique set (mc_unlit_replace, wc_unlit_replace, mc_sw4_3d_animated_unlit,
            // *_unlitdecalblend_add: lamps' glass, screens, glows) draws its colour as it is: its
            // emission; a multiply decal (unlitdecalblend_multiply) darkens and emits nothing; so does an
            // effect's ("effect", "effect_add": the projector screen of a map's placed effects), unless lit
            const bool Unlit = M.Techset.find("unlit") != std::string::npos ||
                               (M.Techset.rfind("effect", 0) == 0 && M.Techset.find("lit") == std::string::npos);
            // hdrportal_lighten (Kino's skylights, wc_unlit, white) doubles what is behind it: no white sheet
            if (Unlit && M.MultipliesTarget) D.Multiply = D.Decal = true;
            if (Unlit && !D.Multiply && M.Techset.find("multiply") == std::string::npos && D.Emissive.Empty())
                D.Emissive = D.Albedo;
            if (D.Specular.Empty()) return D;
            // no technique set (a material another zone defines): the converter's composite name,
            // red and blue $black, says the same (zombie_theater: 671 of 672 such maps on x0 sets)
            const std::string File = D.Specular.Path.substr(D.Specular.Path.find_last_of("/\\") + 1);
            const bool Packed = File.rfind("~$black-r&", 0) == 0 && File.find("-r&$black-r&") != std::string::npos;
            if (M.Techset.empty() ? !Packed : !SimpleDielectric(M.Techset)) return D;
            if (D.Occlusion.Empty()) D.Occlusion = { D.Specular.Path, 1, false };
            D.Specular = {};
            D.LegacySpecular = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f;
            return D;
        }
    };
    const Adapter Instance;
    const Materials::AdapterRegistration Registered("T5", Instance);
}
