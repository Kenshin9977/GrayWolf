#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/IW/BlendedLayer.h"
#include "Games/IW3/StoredNormals.h"
#include "Games/Treyarch/CompositeLayers.h"
#include "Games/Treyarch/LitSets.h"

// World at War materials: colour, normal and a pre-PBR specular map (MaterialDescription.h, LegacySpecularAdapter),
// its alpha a gloss as in CoD4 (the pixel shaders: specular power exp2(9.38 a), reflection mip
// 6 - 8 a; unlike Black Ops'), its colour maps sRGB (lit as sampled, no square); the technique set's
// name says how the base layer draws. The normal maps as the image decoder leaves them
// (Games/IW3/StoredNormals.h).
namespace
{
    // The water technique sets, from their shaders (mp_shrine: the pools' PS 0xae8832, VS 0xae825e; the sea's
    // PS 0x98557c, VS 0x98514c). Their colours are display values; their colour map is a placeholder
    // (case64blue, which wc_water never samples) or the sea's foam, no colour of the water's.
    // Both: reflection = waterSkyColor where the reflected ray's |z| > 0.2, else waterGroundColor (the sea:
    // waterSkyColor alone), by saturate(envMapParms.x + .y 2^(.z |n.v|)); body = c lerp(the scene behind, 1, w),
    // the scene taken at 0.3 as Black Ops' wc_water.
    // wc_water: c and w = waterColor and waterParams.w; waves three drifting samples of the normal map, less
    // 1.5, x waterParams.x; opacity 1 - 2^(-depth waterParams.z) x the vertex alpha.
    // wc_water_dynamic: c and w the vertex colour and alpha; waves three samples at 0.04 x the world position /
    // oceanBumpValues.x, weighted t - t^2 of three phases a third apart (together 0.316 of one sample's
    // spread), x waterParams.x; whole past oceanShoreValues.x (1 - .y) inches of depth.
    // Not drawn: the sea's foam and swell, the screen's own reflection, the sun's glint, the refraction.
    void Water(const Materials::Source& M, Materials::Description& D)
    {
        const bool Sea = M.Techset == "wc_water_dynamic";
        if (!Sea && M.Techset != "wc_water" && M.Techset != "mc_water") return;
        float Color[4], Sky[4], Ground[4], Env[4], Params[4], Bump[4] = { 16, 0, 0, 0 }, Shore[4] = { 100, 0.95f, 0, 0 };
        if (!Materials::IwConstant(M, "waterColor", Color) || !Materials::IwConstant(M, "waterSkyColor", Sky) ||
            !Materials::IwConstant(M, "waterGroundColor", Ground) || !Materials::IwConstant(M, "envMapParms", Env) ||
            !Materials::IwConstant(M, "waterParams", Params)) return;
        Materials::IwConstant(M, "oceanBumpValues", Bump), Materials::IwConstant(M, "oceanShoreValues", Shore);
        constexpr float Behind = 0.3f;
        Materials::WaterSurface& W = D.Water;
        W.On = W.Unlit = W.TwoColors = true;
        D.Albedo = D.Specular = D.Emissive = D.Occlusion = D.Roughness = {};
        D.LegacySpecular = false, D.SpecularScale = 1.0f;
        D.GlossRange[0] = D.GlossRange[1] = -1.0f, D.GlossBias = 2.0f;
        D.Alpha = Materials::AlphaMode::Blend, D.Decal = false;
        D.RoughnessValue = 0.1f;
        for (int K = 0; K < 3; K++)
        {
            W.Color[K] = W.Facing[K] = Materials::FromDisplay(Color[K] * (Behind + (1.0f - Behind) * Params[3]));
            W.Sky[K] = Materials::FromDisplay(Sky[K]), W.Ground[K] = Sea ? W.Sky[K] : Materials::FromDisplay(Ground[K]);
            W.Falloff[K] = Env[K];
        }
        W.FalloffKind = 1;
        constexpr float Slope = 1.0f / 4.08f;   // the image holds the slope 4.08 x - 2.08, the shader takes x - 0.5
        if (Sea)
        {
            W.VertexColor = true;
            W.WorldScale[0] = 0.04f / (std::max)(Bump[0], 1e-3f);
            W.Strength = Params[0] * 0.316f * Slope;
            W.DepthFade = 1.0f / (std::max)(Shore[0] * (1.0f - Shore[1]), 1e-3f);
        }
        else
        {
            W.VertexAlpha = true;
            W.Strength = Params[0] * 1.7320508f * Slope;   // three drifting samples for our one
            W.DepthFade = Params[2], W.DepthCurve = true;
        }
    }

    // Foliage (mp_shrine, ps_3_0): the mc_ambient sets (0x638a3) take the colour map, its light and the vertices'
    // colour, no normal map, no highlight and no reflection; mc_treecanopy (0x45ce4) reflects nothing either: its
    // sun glint (the specular map) and the light through its leaves are left out
    void Foliage(const Materials::Source& M, Materials::Description& D)
    {
        const bool Ambient = M.Techset.rfind("mc_ambient", 0) == 0;
        // by the normal between the vertex's and its direction from 400 inches under the model's origin; all of
        // the light times 1 + treeCanopyAmbientOcclusion.x (alpha - 1), the sun lerp(1, sat(n.l),
        // treeCanopyLightingAmount.x) (vs 3d90d617554281a6, ps 0a19070e37bb924d of the sha1 listings)
        if (LitSets::Canopy(M.Techset))
        {
            float V[4];
            D.Canopy.On = D.Canopy.OccludesSun = true, D.Canopy.Bend = 0.5f, D.Canopy.Up = 400;
            if (LitSets::Constant(M, "treeCanopyAmbientOcclusion", V)) D.Canopy.Occlusion = V[0];
            if (LitSets::Constant(M, "treeCanopyLightingAmount", V)) D.Canopy.SunScale = V[0], D.Canopy.SunBias = 1 - V[0];
        }
        if (!Ambient && !D.Canopy.On) return;
        if (Ambient) D.Normal = {};
        D.Specular = D.Roughness = {};
        D.LegacySpecular = false, D.SpecularScale = 1.0f, D.Matte = true;
        D.GlossRange[0] = D.GlossRange[1] = -1.0f, D.GlossBias = 2.0f;
    }

    // What the colour pass's state says where the technique set's name does not (sky_noncubemap, unlit and
    // falloff cards): an alpha test, light added, and the unlit sets' colour: the colour map times the
    // vertices' colour and alpha, no light on it (mc_unlit, nazi_zombie_prototype's ps_3_0 at 0x31fa09; the
    // sky model's mc_sky_noncubemap, nazi_zombie_factory's at 0x38a3787)
    void State(const Materials::Source& M, Materials::Description& D)
    {
        const bool Unlit = M.Techset.find("_unlit") != std::string::npos || M.Techset.find("sky_noncubemap") != std::string::npos;
        if (M.AlphaTested && D.Alpha == Materials::AlphaMode::Auto) D.Alpha = Materials::AlphaMode::Cutout;
        if (M.MultipliesTarget && Unlit) D.Multiply = D.Decal = D.MultiplyDisplay = true;
        if (M.AddsTarget)
        {
            D.Additive = true;
            if (D.Alpha == Materials::AlphaMode::Auto) D.Alpha = Materials::AlphaMode::Blend;
            // wc_unlit_falloff_add (ch_godray01: vs be63dc993ed4a69e of the sha1 listings): fading as its card turns away
            if (float P[4], A[4], B[4]; M.Techset.find("falloff_add") != std::string::npos && LitSets::Constant(M, "falloffParms", P) &&
                LitSets::Constant(M, "falloffBeginColor", A) && LitSets::Constant(M, "falloffEndColor", B))
            {
                D.FacingFade.Scale = P[2], D.FacingFade.Bias = P[3];
                std::copy(A, A + 3, D.FacingFade.Begin), std::copy(B, B + 3, D.FacingFade.End);
            }
        }
        else if (Unlit && !D.Multiply)
        {
            D.Unlit = D.UnlitVertexColor = true;
            D.Alpha = M.BlendsTarget ? Materials::AlphaMode::Blend : M.AlphaTested ? Materials::AlphaMode::Cutout : Materials::AlphaMode::Opaque;
            D.VertexAlpha = M.BlendsTarget;
        }
        else if (D.Alpha == Materials::AlphaMode::Auto && M.BlendsTarget) D.Alpha = Materials::AlphaMode::Blend;
    }

    class WaterAdapter final : public Materials::IAdapter
    {
    public:
        const char* Name() const override { return Inner.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner.Describe(M);
            State(M, D);
            // the composites' layers (lm_r0c0n0s0b1c1n1s1_nc_sm3, b17ddf88b813e8cc): Black Ops' operations and
            // semantics, on display values: the colours mixed as stored, before their gamma
            if (Composites::Layers(M, D, Composites::Shaders::BlackOps); !D.Layers.empty()) D.AlbedoGamma = 2.2f;
            LitSets::VertexColor(M, D);
            LitSets::Detail(M, D);
            LitSets::Reflection(M, D);
            if (float V[4]; !D.Specular.Empty() && LitSets::Constant(M, "envMapParms", V)) std::copy(V, V + 3, D.Reflect);
            IwBlended::Fade(M, D);   // reads the alpha mode State sets
            Foliage(M, D);
            Water(M, D);
            return D;
        }
    private:
        const StoredNormals::Adapter Inner{ Materials::LegacySpecularAdapter(false, false, Materials::LegacyGloss::Iw) };
    };
    const WaterAdapter Adapter;
    const Materials::AdapterRegistration Registered("T4", Adapter);
}
