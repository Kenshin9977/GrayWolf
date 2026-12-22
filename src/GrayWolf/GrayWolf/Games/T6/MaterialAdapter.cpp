#include "stdafx.h"

#include "MaterialDescription.h"
#include "SettingsManager.h"
#include "Games/T6/Blends.h"
#include "Games/T6/Unlit.h"
#include "Games/T6/Water.h"
#include "Games/Treyarch/CompositeLayers.h"
#include "Games/Treyarch/LitSets.h"

#include <algorithm>
#include <cmath>

// Black Ops II materials: colour, normal and a pre-PBR specular map (MaterialDescription.h, LegacySpecularAdapter),
// its alpha a gloss (the pixel shaders: specular power exp2(13 a), reflection mip 4 - 4 a, Lazarov's
// environment term of the gloss), its colour maps gamma 2.0 (the shaders square the colour and
// specular samples); the technique set's name says how the base layer draws. The normal map (BC5)
// is two slopes, s = 4.015748 v - 2.015748 (`mad r.xy, n.xy, l(4.015748), l(-2.015748)`, 659 of
// mp_castaway's pixel shaders): written as the unit normal when "patchnormals" is on (DiskGame.cpp).
namespace
{
    // A water, from its shaders (Games/T6/Water.h): no colour map, its constants' colours under the
    // reflection of a cube, drawn over what is under it by its depth. Not drawn: the refraction, the
    // sun's glint, the movement, the second wave map (the pools' normalMap01, slopes 0.06 against 0.16;
    // the seas' normalMapLo, 0.3 like the first's but 2048 inches a repeat).
    void Water(const Materials::Source& M, Materials::Description& D)
    {
        const bool Shore = T6Water::Shore(M.Techset), Flow = T6Water::Flow(M.Techset), Own = Shore || Flow;
        if (!Own && !T6Water::Pool(M.Techset)) return;
        const auto Read = [&M](const char* Name, float Out[4]) { return T6Water::Constant(M.Constants, Name, Out); };
        const auto Waves = [&](uint32_t Semantic) {
            const auto* N = M.BySemantic(Semantic);
            D.Normal = N ? Materials::Map{ N->Path, 0, false } : Materials::Map{};
        };
        const Materials::Source::Image* Body = M.BySemantic(T6Water::Body);
        float Color[4] = {}, Facing[4] = {}, V[4];
        if (Own ? !Body && !Read("graywolfColor", Color) : !Read("waterColorN", Color)) return;
        if (!Read(Own ? "graywolfFacing" : "waterColorS", Facing) && !Body) std::copy(Color, Color + 4, Facing);

        // the description is the water's alone
        Materials::WaterSurface& W = D.Water;
        W.On = true;
        D.Albedo = D.Specular = D.Emissive = D.Occlusion = {};
        D.LegacySpecular = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f, D.AlbedoGamma = 0.0f;
        D.Alpha = Materials::AlphaMode::Opaque, D.RoughnessValue = 0.1f;
        if (const auto* E = M.BySemantic(T6Water::Environment)) W.Environment = { E->Path, 0, false };
        if (Body) D.Albedo = { Body->Path, 0, false }, D.AlbedoGamma = 2.0f;
        else std::copy(Color, Color + 3, W.Color), std::copy(Facing, Facing + 3, W.Facing);
        W.F0 = Read(Shore ? "controlVar0" : "waterControlVar0", V) ? V[2] : 0.0204f;
        constexpr float Slope = 4.015748f;   // the image holds the slope 4.015748 x - 2.015748, the shaders take Scale (x - 0.5)
        if (Flow)
        {
            // F0 (Shallow.w), the cube times probeScale, whose w is the opacity (times the vertex
            // alpha), and the fade per inch. Left out: the screen's own reflection, the refraction,
            // the flow map's push and the scroll
            if (Read("waterColorShallow", V)) W.F0 = V[3];
            if (Read("probeScale", V)) std::copy(V, V + 3, W.Reflect), W.Opacity = std::clamp(V[3], 0.0f, 1.0f);
            if (Read("waterColorDeepScatterDelta", V)) W.DepthFade = V[3];
            Waves(T6Water::ShoreWaves);
            if (Read("normalUVScrollA", V)) W.WorldScale[0] = std::fabs(V[0]);
            if (Read("normalUVScrollB", V)) W.WorldScale[1] = std::fabs(V[0]);
            if (Read("flowNormalUVScale", V)) W.WorldScale[0] = std::fabs(V[0]), W.WorldScale[1] = std::fabs(V[2]);
            W.Strength = Read("normalMapScale", V) ? V[0] / Slope : 0.0f;
            W.VertexAlpha = true, D.Alpha = Materials::AlphaMode::Blend;
        }
        else if (Shore)
        {
            // its light is in its colours, and it takes no lightmap
            W.Unlit = true;
            if (const auto* C = M.BySemantic(T6Water::Cover)) W.ReflectMap = { C->Path, 0, false };
            if (const auto* Down = M.BySemantic(T6Water::BodyFacing)) W.FacingMap = { Down->Path, 0, false };
            if (Read("graywolfBody", V)) W.BodyScale = V[0];
            if (Read("customReflectionProbeScale", V)) std::copy(V, V + 3, W.Reflect);
            if (Read("graywolfShown", V)) for (float& R : W.Reflect) R *= V[0];
            float Near[4], Deep[4];
            if (Read("horizonColor", V) && Read("waterColorShallow", Near) && Read("waterColorDeepDelta", Deep))
                std::copy(V, V + 3, W.Horizon), W.HorizonFade[0] = Near[3], W.HorizonFade[1] = Deep[3];
            Waves(T6Water::ShoreWaves);
            if (Read("normalUVcontrol2", V)) W.WorldScale[0] = std::fabs(V[0]);
            if (Read("normalUVcontrol3", V)) W.WorldScale[1] = std::fabs(V[0]);
            W.Strength = Read("normalScaleLoHi", V) ? V[2] / Slope : 0.0f;
            // the sheet near the shore alone lets what is under it through (the far one has no such
            // constant); its shader adds the distance / 2500 to the fade, left out
            if (Read("waterOpacityControl", V))
                W.DepthFade = V[0], W.Opacity = std::clamp(V[3], 0.0f, 1.0f), W.VertexAlpha = true, D.Alpha = Materials::AlphaMode::Blend;
        }
        else
        {
            // Black Ops' cod7water without its far colour (waterColorF is unread): the opacity
            // always times the vertex alpha, the fade per inch and the waves' repeats its constants'
            W.ReflectLit = true;
            if (Read("graywolfReflect", V)) std::copy(V, V + 3, W.Reflect);
            Waves(T6Water::PoolWaves);
            if (Read("waterNormalPositionScale", V)) W.WorldScale[0] = std::fabs(V[0]), W.WorldScale[1] = std::fabs(V[1]);
            W.Strength = Read("waterNormalScale", V) ? V[0] / Slope : 0.0f;
            W.DepthFade = Read("waterControlVar1", V) ? V[3] : 0.0f;
            W.Opacity = std::clamp(Color[3], 0.0f, 1.0f), W.VertexAlpha = true, D.Alpha = Materials::AlphaMode::Blend;
        }
    }

    // What a lit set reflects of its cube, by its base's token (mp_raid's pixel shaders, 2026-12-19):
    // "s0" its specular map; "x0" a grey 0.2, squared, the gloss g in the colour map's alpha
    // (0.0275 g + 0.015 + g min(0.475 g, 2^(-9.28 n.v)), which is the specular sets' formula at that
    // 0.04); neither nor a layer with one: the cube is never sampled.
    void Reflection(const Materials::Source& M, Materials::Description& D)
    {
        const std::string Base = Composites::Base(M.Techset);
        if (Base.empty() || !D.Specular.Empty() || Composites::Samples(Base, 's')) return;
        if (Composites::Samples(Base, 'x'))
        {
            if (D.Albedo.Empty()) return;
            D.Roughness = { D.Albedo.Path, 3, true };
            D.GlossRange[0] = 0.0f, D.GlossRange[1] = 13.0f;
            return;
        }
        for (int K = 1; K <= 3; K++)
            if (const std::string Own = Composites::Token(M.Techset, K); Composites::Samples(Own, 's') || Composites::Samples(Own, 'x')) return;
        D.Matte = true;
    }

    class Adapter final : public Materials::IAdapter
    {
    public:
        const char* Name() const override { return Inner().Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            // characters' skin (mc_sw4_3d_char_skin_*) also reads a rim light mask, named like a colour
            // map and listed before it ("c_gen_arm_rim_mask_c"): left out, or the skin is that mask
            constexpr uint32_t Diffuse = 0xF039EC2D, RimMask = 0x85FD017C;
            const auto Reads = [&](uint32_t Semantic) {
                return std::any_of(M.Images.begin(), M.Images.end(), [&](const auto& I) { return I.Semantic == Semantic; });
            };
            Materials::Source Lit;
            const bool Skin = Reads(RimMask) && Reads(Diffuse);
            if (Skin)
            {
                Lit = M;
                std::erase_if(Lit.Images, [](const auto& I) { return I.Semantic == RimMask; });
            }
            Materials::Description D = Inner().Describe(Skin ? Lit : M);
            // the tree canopy shaders write alpha saturate(2 a) (`add_sat o0.w, r0.w, r0.w`) to the 0.5
            // alpha test: cut at a 0.25, as Black Ops'
            if (M.Techset.find("treecanopy") != std::string::npos && (D.Alpha == Materials::AlphaMode::Cutout || D.Alpha == Materials::AlphaMode::Auto))
                D.Alpha = Materials::AlphaMode::Cutout, D.AlphaCutoff = 0.25f;
            LitSets::VertexColor(M, D);
            LitSets::Detail(M, D);
            LitSets::Fade(M, D);
            // a canopy: its normal by treeCanopyLightingParms.x, the grid's light no less than 0.1, times the
            // vertex alpha, the sun through treeCanopyScatterColor (vs 9af8276677758052, 4cbe46a0a9a08e8d of the sha1
            // listings), its colour times colorTint. None of its pixel shaders samples a probe (434 read)
            if (LitSets::Canopy(M.Techset))
            {
                float V[4];
                D.Canopy.On = true, D.Canopy.Occlusion = 1;
                if (D.Specular.Empty()) D.Matte = true;
                if (M.Techset.rfind("mlv_", 0) != 0) D.Canopy.Floor = 0.1f;
                if (LitSets::Constant(M, "treeCanopyLightingParms", V)) D.Canopy.Bend = V[0];
                if (LitSets::Constant(M, "treeCanopyScatterColor", V)) std::copy(V, V + 3, D.Canopy.Scatter);
                LitSets::Tint(M, D);
            }
            Composites::Layers(M, D, Composites::Shaders::BlackOps2);
            Reflection(M, D);
            T6Blends::Describe(M, D);
            T6Unlit::Describe(M, D);
            Water(M, D);
            Materials::SlopeNormals(D, NormalSlope::Bo2, Materials::NormalsPatched());
            return D;
        }
    private:
        static const Materials::IAdapter& Inner() { return Materials::LegacySpecularAdapter(false, true, Materials::LegacyGloss::Treyarch); }
    };
    const Adapter Bo2;
    const Materials::AdapterRegistration Registered("T6", Bo2);
}
