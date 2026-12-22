#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/Treyarch/CompositeLayers.h"
#include "Games/Treyarch/LitSets.h"
#include "Games/IW3/StoredNormals.h"
#include "Games/T5/Water.h"

#include <algorithm>
#include <cmath>
#include <cstring>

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

    // The water technique sets, from their lit pixel shaders (mp_crisis, mp_cracked, mp_cairo, mp_villa,
    // mp_gridlock, mp_stadium; read 2026-12-18 and 19). d: the scene's depth less the water's, in
    // inches along the view axis; probe: the reflection cube's texel squared; light: the lightmap's.
    // Not drawn: the refraction (10 pixels of wave), the screen's own reflection the game takes before
    // the probe where its ray stays on the screen, the sun's glint, the animation.
    //
    // cod7water (_vg, _cp: seas, pools): no colour map. body = light x lerp(waterColorN, waterColorS,
    // n.v), reflection = light x probe x 8 (_cp: its own cube x waterCustomReflectionProbeScale),
    // F = waterControlVar0.z + .w (1 - n.v)^5, all faded to light x waterColorF by exp(-sat(distance x
    // waterColorF.w)); the result over the scene behind by sat(0.045 d) x waterColorN.w (_vg x the
    // vertex alpha). Waves: normalMap00 and 01 at the world position / 2048 and / 512, twice each (the
    // two drift apart), slope (sample x waterNormalScale + its bias).
    // sw_waterflow (rivers, puddles, falls): Diffuse_Map (not squared) x light, under probe x 8 x
    // Dbg_Env_Amt x Puddle.x by F = Reflection_Amt + (1 - Reflection_Amt)(1 - n.v)^5, the probe's mip
    // EnvBlurLevel; opacity sat(d x Muddiness / FeatherDist). Puddle: lerp(Puddle0, Puddle1,
    // Puddle_Map.g), here their mean. Waves: Normal_Map x Debris_Amt, and two moving ripple maps
    // multiplied, x Puddle.y x Puddle_Height_Scale: here a quarter of that on Normal_Map.
    // sw_water_stagnant (puddles, buckets): Diffuse_Map^2 x light + probe x 8 x Dbg_Env_Amt x
    // Specular_Map, opacity the diffuse's alpha; its normal's x is a constant and its y decoded twice
    // (here at the diffuse's scale, without the detail's waves).
    // sw_rainfall_ledge (fountains): no colour of its own, probe x 8 (1 + Reflection_Amt) x
    // Specular_Color; opacity sat(Darken.x g + Darken.y) where g, Depth_Color_Map's green at the UVs x
    // Spill_Scale turned 18 degrees, is over 0.3. Its normal's x is that green too (here Normal_Map's).
    // wc_water (mp_gridlock, mp_radiation; not CoD4's nor World at War's formula): its colours display values (the square of what it
    // shows, x 8, is the scene's light): waterColor x lerp(the scene behind, 1, waterParams.w), the
    // scene taken at 0.3; opacity 1 - 2^(-d waterParams.z); the screen's reflection x 0.1 to 0.2, here
    // the probe x 12.
    // sw4_3d_caustics_above_animated: light added to what is under it, the animation's texel squared.
    void Water(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t Wave = 0x1ACA8A8E, Diffuse = 0x25D709F9, Normal = 0x9C4C1944;   // normalMap00, Diffuse_Map, Normal_Map
        constexpr uint32_t DepthColor = 0xCB3AF018, Specular = 0x728848F8, NormalOld = 0x59D30D0F, Padded = 0xCE4C3259;
        constexpr float Opaque = 1.0f, ProbeScale = 8.0f;
        const auto Value = [&M](const char* Name, float Default, int Component = 0) {
            float V[4];
            return Materials::IwConstant(M, Name, V) ? V[Component] : Default;
        };
        const auto Waves = [&](uint32_t Semantic) {
            const auto* N = M.BySemantic(Semantic);
            D.Normal = N ? Materials::Map{ N->Path, 0, false } : Materials::Map{};
            Materials::SlopeNormals(D, NormalSlope::IwDxt5nm, StoredNormals::Patching());
        };
        // the description is the water's alone
        const auto Start = [&D](Materials::AlphaMode Alpha) -> Materials::WaterSurface& {
            D.Water.On = true;
            D.Albedo = D.Specular = D.Emissive = D.Occlusion = {};
            D.LegacySpecular = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f, D.AlbedoGamma = 0.0f;
            D.Alpha = Alpha;
            return D.Water;
        };
        const auto Reflection = [&](float R, float G, float B) {
            if (const auto* E = M.BySemantic(T5Water::Environment)) D.Water.Environment = { E->Path, 0, false };
            D.Water.Reflect[0] = R, D.Water.Reflect[1] = G, D.Water.Reflect[2] = B;
        };
        if (T5Water::Cod7(M.Techset))
        {
            float N[4], S[4], F[4] = { 0, 0, 0, 0 }, Custom[4];
            if (!Materials::IwConstant(M, "waterColorN", N)) return;
            if (!Materials::IwConstant(M, "waterColorS", S)) std::copy(N, N + 4, S);
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Opaque);
            std::copy(N, N + 3, W.Color), std::copy(S, S + 3, W.Facing);
            if (Materials::IwConstant(M, "waterColorF", F)) std::copy(F, F + 3, W.Far), W.FarFade = (std::max)(F[3], 0.0f);
            W.F0 = 0.0204f, W.Opacity = std::clamp(N[3], 0.0f, Opaque), W.DepthFade = 0.045f;
            W.VertexAlpha = M.Techset.find("_vg") != std::string::npos;
            W.WorldScale[0] = 1.0f / 2048.0f, W.WorldScale[1] = 1.0f / 512.0f;
            // waterNormalScale (its name cut as waterNormalSpeed's is: the one with the negative biases)
            float Scale = 1.0f;
            for (size_t At = 0; !M.Constants.empty() && At + 0x20 <= M.Constants[0].size(); At += 0x20)
            {
                float V[4];
                std::memcpy(V, M.Constants[0].data() + At + 0x10, 16);
                if (std::memcmp(M.Constants[0].data() + At + 4, "waterNormalS", 12) == 0 && V[1] < 0) Scale = (V[0] + V[2]) / 2;
            }
            // the image holds the slope 4.08 x - 2.08, the shader takes x - 0.5; two drifting samples
            // of each scale for our one: 2^0.5 times its spread
            W.Strength = 1.41421356f * Scale / 4.08f;
            D.RoughnessValue = 0.1f;
            if (W.VertexAlpha || W.Opacity < Opaque) D.Alpha = Materials::AlphaMode::Blend;
            Waves(Wave);
            W.ReflectLit = true;
            if (M.BySemantic(T5Water::CustomReflection) && Materials::IwConstant(M, "waterCustomR", Custom)) Reflection(Custom[0], Custom[1], Custom[2]);
            else Reflection(ProbeScale, ProbeScale, ProbeScale);
        }
        else if (T5Water::Flow(M.Techset))
        {
            const auto* C = M.BySemantic(Diffuse);
            if (!C || M.Constants.empty()) return;
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Opaque);
            D.Albedo = { C->Path, 0, false }, D.AlbedoGamma = 1.0f;
            W.UVScale[0] = W.UVScale[1] = Value("World_Scale", 1.0f);
            const float Env = Value("Dbg_Env_Amt", 1.0f), Amount = std::clamp(Value("Reflection_Amt", 0.02f), 0.0f, 1.0f);
            const float Ripple = (Value("Puddle0_Para", 1.0f, 1) + Value("Puddle1_Para", 1.0f, 1)) / 2 * Value("Puddle_Heigh", 0.0f);
            const float Amt = ProbeScale * Env * (Value("Puddle0_Para", 1.0f) + Value("Puddle1_Para", 1.0f)) / 2;
            Reflection(Amt, Amt, Amt);
            W.F0 = W.Environment.Empty() ? std::clamp(Amount * std::min(Env, 1.0f), 0.0f, 0.95f) : Amount;
            W.Strength = Value("Debris_Amt", 1.0f) + 0.25f * Ripple;
            W.DepthFade = Value("Muddiness", 1.0f) / (std::max)(Value("FeatherDist", 1.0f), 1e-3f);
            // the probe's mip as the other shaders take it of a gloss g, mip 8 (1 - g), power exp2(13 g)
            const float Gloss = 1.0f - std::clamp(Value("EnvBlurLevel", 0.0f) / 8.0f, 0.0f, 1.0f);
            D.RoughnessValue = std::max(std::pow(2.0f / (std::exp2(13.0f * Gloss) + 2.0f), 0.25f), 0.1f);
            Waves(Normal);
        }
        else if (T5Water::Stagnant(M.Techset))
        {
            const auto* C = M.BySemantic(Diffuse);
            if (!C) return;
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Blend);
            D.Albedo = { C->Path, 0, false }, D.AlbedoGamma = 2.0f;
            W.AlbedoAlpha = true, W.Fresnel = false, W.F0 = 0.02f;
            W.UVScale[0] = W.UVScale[1] = Value("World_Scale", 1.0f);
            const float Amt = ProbeScale * Value("Dbg_Env_Amt", 1.0f), Depth = Value("Normal_Amt", 1.0f), All = Depth + Value("Detail_Amt", 0.0f);
            Reflection(Amt, Amt, Amt);
            if (const auto* S = M.BySemantic(Specular)) W.ReflectMap = { S->Path, 0, false };
            W.SlopeScale[0] = 0.0f, W.SlopeScale[1] = 4.0645161f * Depth, W.SlopeBias[0] = -2.08f * All, W.SlopeBias[1] = -2.0645161f * All;
            D.RoughnessValue = 0.1f;
            Waves(Normal);
        }
        else if (T5Water::Ledge(M.Techset))
        {
            const auto* C = M.BySemantic(DepthColor);
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Blend);
            W.Fresnel = false, W.F0 = 0.02f;
            float Scale[4] = { 1, 1, 1, 1 }, Tint[4] = { 1, 1, 1, 1 };
            if (Materials::IwConstant(M, "Spill_Scale", Scale)) W.UVScale[0] = Scale[0], W.UVScale[1] = Scale[1];
            W.UVTurn = -18.0f;
            Materials::IwConstant(M, "Specular_Col", Tint);
            const float Amt = ProbeScale * (1.0f + Value("Reflection_A", 0.0f));
            Reflection(Amt * Tint[0], Amt * Tint[1], Amt * Tint[2]);
            W.Strength = Value("Splash_Amts", 1.0f);
            W.OpacityScale = Value("Darken_Param", 0.2f), W.OpacityBias = Value("Darken_Param", 0.2f, 1), W.OpacityCut = 0.3f;
            if (C) W.OpacityMap = { C->Path, 1, false };
            else W.Opacity = W.OpacityBias;
            D.RoughnessValue = 0.1f;
            Waves(Normal);
        }
        else if (T5Water::Old(M.Techset))
        {
            float C[4], P[4] = { 0.1f, 60, 1, 0.5f };
            if (!Materials::IwConstant(M, "waterColor", C)) return;
            Materials::IwConstant(M, "waterParams", P);
            constexpr float Behind = 0.3f;
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Opaque);
            for (int K = 0; K < 3; K++)
            {
                const float Shown = C[K] * (Behind + (1.0f - Behind) * P[3]);
                W.Color[K] = W.Facing[K] = ProbeScale * Shown * Shown;
            }
            W.Unlit = true, W.Fresnel = false, W.F0 = 0.13f;
            W.DepthFade = P[2], W.DepthCurve = true;
            W.Strength = P[0] * 1.7320508f / 4.08f;   // three drifting samples for our one
            D.RoughnessValue = 0.1f;
            Reflection(12.0f, 12.0f, 12.0f);
            Waves(NormalOld);
        }
        else if (T5Water::Caustics(M.Techset))
        {
            const auto* C = M.BySemantic(Padded);
            if (!C) return;
            Materials::WaterSurface& W = Start(Materials::AlphaMode::Blend);
            D.Normal = {};
            D.Albedo = { C->Path, 0, false }, D.AlbedoGamma = 2.0f;
            W.Additive = true, W.Unlit = true;
            W.UVScale[0] = W.UVScale[1] = Value("Scale", 1.0f);
            W.Atlas[0] = Value("Grid", 1.0f), W.Atlas[1] = Value("Grid", 1.0f, 1);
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
            Composites::Layers(M, D, Composites::Shaders::BlackOps);
            if (WorldDecal(M)) D.Decal = true;
            // the tree canopy shaders write alpha sat(2 a) to the 0.5 alpha test: cut at a 0.25
            if (D.Alpha == Materials::AlphaMode::Cutout && M.Techset.find("treecanopy") != std::string::npos) D.AlphaCutoff = 0.25f;
            LitSets::VertexColor(M, D);
            LitSets::Detail(M, D);
            LitSets::Reflection(M, D);
            // what it reflects x envMapParms.x (ps 2a1ee345d00f33a9): 0.1 on mp_nuked's street lights, whose map is white
            if (float V[4]; !D.Specular.Empty() && LitSets::Constant(M, "envMapParms", V) && V[0] != 1) D.Reflect[0] = V[0], D.Reflect[1] = D.Reflect[2] = 0;
            LitSets::Fade(M, D);
            // a canopy: its normal by treeCanopyLightingParms.y, the grid's light times 1 + .x (alpha - 1), the
            // sun sat(n.l) treeCanopyLightingAmount.x + .y (vs 028d95c52490db2c, ps 794ce397fb3c91a1 of the sha1
            // listings), its colour times colorTint. No canopy pixel shader samples a probe (103 read;
            // the script skips them), nor draws a highlight without a specular map.
            if (LitSets::Canopy(M.Techset))
            {
                float V[4];
                D.Canopy.On = true;
                if (D.Specular.Empty()) D.Matte = true;
                if (LitSets::Constant(M, "treeCanopyLightingParms", V)) D.Canopy.Occlusion = V[0], D.Canopy.Bend = V[1];
                if (LitSets::Constant(M, "treeCanopyLightingAmount", V)) D.Canopy.SunScale = V[0], D.Canopy.SunBias = V[1];
                // what the leaf lets through of the sun, by the view (vs 651f5a3ee01eba22, its COLOR output): 0 on
                // mp_nuked's lawn, whose sun is 0.75 of itself seen at n.v 0.25
                if (LitSets::Constant(M, "treeCanopyScatterColor", V)) std::copy(V, V + 3, D.Canopy.SunThrough);
                LitSets::Tint(M, D);
            }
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
            {
                D.Emissive = D.Albedo;
                // effect*, unlit_*, unlitdecalblend_* and sw4_3d_animated_unlit* write their texel t to the
                // frame as it is, where the lit shaders write sqrt(light x exposure / 8): t is worth
                // 8 t^2 / exposure of light. sw4_3d_unlit_scroll writes as the lit ones do
                // (projected_decal_unlit: not read, left as light)
                if (M.Techset.find("unlit_scroll") == std::string::npos && M.Techset.find("projected_decal") == std::string::npos)
                    D.EmissiveDisplay = 8.0f;
            }
            if (D.Specular.Empty()) return D;
            // "sc0x0" (cars, weapons: ps 0cae02849bd578c2 of the sha1 listings): the specular map's red is paint, its green
            // an occlusion, its alpha the roughness; F0 = lerp(colour, 0.2, red)^2, diffuse (red x colour)^2:
            // a metal where red is 0. Read as F0 it made mp_nuked's bus and tyres mirrors
            if (M.Techset.find("s0sc0x0") != std::string::npos)
            {
                if (D.Occlusion.Empty()) D.Occlusion = { D.Specular.Path, 1, false };
                D.Metalness = { D.Specular.Path, 0, true };
                D.Specular = {};
                D.LegacySpecular = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f;
                return D;
            }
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
