#include "stdafx.h"

#include "Games/T6/Unlit.h"
#include "Games/T6/Water.h"
#include "MapScene.h"
#include "MapSky.h"

#include <algorithm>
#include <cmath>

// From the pixel shaders of mp_raid and mp_hijacked (read 2026-12-19). c, a: the texel; v: the vertex
// colour. The frame holds sqrt(light x hdrControl0.x), as the lit shaders write it, so a light here
// is in the baked light's unit; a value written without hdrControl0 is the frame's own ("display").
namespace
{
    bool Has(const std::string& Techset, const char* What) { return Techset.find(What) != std::string::npos; }

    float Constant(const Materials::Source& M, const char* Name, float Default)
    {
        float V[4];
        return T6Water::Constant(M.Constants, Name, V) ? V[0] : Default;
    }

    // what a screen writes: no lamp on it, its maps no reflection (its faint mirror is left out)
    void Glows(Materials::Description& D)
    {
        D.Unlit = true;
        D.Specular = D.Emissive = D.Occlusion = {};
        D.LegacySpecular = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f;
    }

    // sw4_3d_unlit_<n>layer: layer n's c a, then each layer down to 1 over it by its alpha times
    // Layer<k>Alpha (and 1 - scriptVector0, a script's: 0 taken), all times hdrAmount, squared. Three
    // and four layers write alpha sqrt(sat(the sum of the a Alpha)), read when the state blends.
    // A layer's uv: (uv - Origin + Offset) Scale + Origin at time 0; its turns, whole in nearly all, its
    // scroll and its parallax (Depth) are left out.
    bool Screen(const Materials::Source& M, Materials::Description& D, int Count)
    {
        constexpr uint32_t Maps[4] = { 0xDD64512E, 0xDD64DD0D, 0xDD65596C, 0xDD6A264B };   // Layer1Map..4
        std::vector<Materials::Layer> Layers;   // the bottom one first
        for (int K = Count; K >= 1; K--)
        {
            const auto* Image = M.BySemantic(Maps[K - 1]);
            if (!Image || Image->Path.empty()) return false;
            const std::string Name = "Layer" + std::to_string(K);
            Materials::Layer L;
            L.Albedo = { Image->Path, 0, false };
            L.Over = Materials::Layer::Blend::Alpha;
            L.WeightValue = Constant(M, (Name + "Alpha").c_str(), 1.0f);
            float Scale[4] = { 1, 1 }, Offset[4] = {}, Origin[4] = {};
            T6Water::Constant(M.Constants, (Name + "Scale").c_str(), Scale);
            T6Water::Constant(M.Constants, (Name + "Offset").c_str(), Offset);
            T6Water::Constant(M.Constants, (Name + "Origin").c_str(), Origin);
            for (int J = 0; J < 2; J++)
                L.UVScale[J] = Scale[J], L.UVOffset[J] = (Offset[J] - Origin[J]) * Scale[J] + Origin[J];
            Layers.push_back(L);
        }
        const Materials::Layer& Bottom = Layers[0];
        D.Albedo = Bottom.Albedo;
        D.AlbedoTimesAlpha = true;
        for (int J = 0; J < 2; J++) D.AlbedoUVScale[J] = Bottom.UVScale[J], D.AlbedoUVOffset[J] = Bottom.UVOffset[J];
        D.Alpha = Materials::AlphaMode::Opaque;
        if (Count >= 3 && M.BlendsTarget) D.Alpha = Materials::AlphaMode::Blend, D.LayersAlpha = Bottom.WeightValue;
        Layers[0] = {};
        Layers[0].Albedo = D.Albedo;
        D.Layers.clear();
        if (Count > 1) D.Layers = Layers;
        return true;
    }

    // sw4_3d_advertisement_<n>layer (mp_vertigo's light strips): LayerAMap's c a, LayerBMap then LayerC over it by
    // their alpha times Layer<k>Alpha (and 1 - scriptVector0: 0 taken), times EmissiveBrightness, squared.
    // Left out: the scroll, the faint mirror, and that LayerC's c and a are squared first.
    bool Strip(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t Maps[3] = { 0xDD80D4FE, 0xDD813FDD, 0xF54AD460 };   // LayerAMap, LayerBMap, LayerC
        std::vector<Materials::Layer> Layers;
        for (int K = 0; K < (Has(M.Techset, "advertisement_3layer") ? 3 : 2); K++)
        {
            const auto* Image = M.BySemantic(Maps[K]);
            if (!Image || Image->Path.empty()) return false;
            const std::string Name = std::string("Layer") + char('A' + K);
            float Scale[4] = { 1, 1 };
            T6Water::Constant(M.Constants, (Name + "Scale").c_str(), Scale);
            Materials::Layer L;
            L.Albedo = { Image->Path, 0, false };
            for (int J = 0; J < 2; J++) L.UVScale[J] = Scale[J];
            if (K) L.Over = Materials::Layer::Blend::Alpha, L.WeightValue = Constant(M, (Name + "Alpha").c_str(), 1.0f);
            Layers.push_back(L);
        }
        D.Albedo = Layers[0].Albedo, D.AlbedoTimesAlpha = true, D.Alpha = Materials::AlphaMode::Opaque;
        for (int J = 0; J < 2; J++) D.AlbedoUVScale[J] = Layers[0].UVScale[J];
        D.Layers = Layers;
        return true;
    }

    // zmb_smoke_pillar (zm_tomb's vista): adds (C hdrAmount)^2, C the sum of two scrolling copies of c times
    // that of two of AlphaMap, times AlphaMap2, its mask and Color.a; at time 0 both copies are the same texel
    // (the two maps one image). Its fade over FadeFactor units before what stands behind is left out.
    bool Smoke(const Materials::Source& M, Materials::Description& D)
    {
        const auto* Tile = M.BySemantic(0xA0AB1041);   // ColorMap
        const auto* Alpha = M.BySemantic(0x5032DB1A);  // AlphaMap2
        const auto* Mask = M.BySemantic(0x95ED3C8E);   // AlphaMap2Mask
        if (!M.AddsTarget || !Tile || !Alpha || !Mask || Tile->Path.empty() || Alpha->Path.empty() || Mask->Path.empty()) return false;
        float Scale[4] = { 1, 1 }, Scale2[4] = { 1, 1 }, MaskScale[4] = { 1, 1 }, Offset[4] = {}, Color[4] = { 1, 1, 1, 1 };
        T6Water::Constant(M.Constants, "ColorScale", Scale);
        T6Water::Constant(M.Constants, "AlphaScale", Scale2);
        T6Water::Constant(M.Constants, "AlphaMaskScale", MaskScale);
        T6Water::Constant(M.Constants, "AlphaMaskOffset", Offset);
        T6Water::Constant(M.Constants, "Color", Color);
        D.Albedo = { Tile->Path, 0, false };
        for (int J = 0; J < 2; J++) D.AlbedoUVScale[J] = Scale[J];
        std::vector<Materials::Layer> Layers(4);
        Layers[0].Albedo = Layers[1].Albedo = D.Albedo;
        Layers[2].Albedo = { Alpha->Path, 0, false }, Layers[3].Albedo = { Mask->Path, 0, false };
        for (int K = 1; K < 4; K++) Layers[K].Over = Materials::Layer::Blend::Multiply;
        for (int J = 0; J < 2; J++)
        {
            Layers[1].UVScale[J] = Scale[J], Layers[2].UVScale[J] = Scale2[J];
            Layers[3].UVScale[J] = MaskScale[J], Layers[3].UVOffset[J] = Offset[J] * (1 - MaskScale[J]);
        }
        D.Layers = Layers;
        const float K = 4.0f * Color[3] * Constant(M, "hdrAmount", 1.0f);
        D.UnlitScale = K * K;
        D.Additive = D.AdditiveDisplay = D.AdditiveSolid = true, D.Alpha = Materials::AlphaMode::Blend;
        return true;
    }
}

// The pixel shader (2026-12-20): g = emissiveRemap at (Hi.a Lo.a + noise.g v.b diffuseFilter.w, smoothstep(v.r +
// (noise.a - 0.5) / 4)) emissiveRemapUV.xy + zw, its light g^2 (emissiveFilter + diffuseFilter n.v). Baked at
// v 0 (the crust) and v 1 (the flows), mixed by v.r (v.b taken as v.r: so on
// mp_magma's flows; 0 on its world sheets, a little too hot there). Choices: n.v 0.5, and emissiveMapLo at Hi's scale in place of its own (0.35 for 0.5), so that the image repeats.
bool T6Unlit::LavaImage(Maps::MapScene& Scene, Maps::Material& Material, const T6Water::Texels& Hi, const T6Water::Texels& Lo,
    const T6Water::Texels& Noise, const T6Water::Texels& Gradient)
{
    float Remap[4], Glow[4], Facing[4], Scale[4] = { 1, 1 }, Own[4] = { 1, 1 };
    if (Hi.Empty() || Lo.Empty() || Noise.Empty() || Gradient.Empty() || !T6Water::Constant(Material.Constants, "emissiveRemapUV", Remap) ||
        !T6Water::Constant(Material.Constants, "emissiveFilter", Glow) || !T6Water::Constant(Material.Constants, "diffuseFilter", Facing))
        return false;
    T6Water::Constant(Material.Constants, "emissiveUVScale", Scale), T6Water::Constant(Material.Constants, "diffuseUVControl", Own);
    float Light[3], Most = 0;
    for (int K = 0; K < 3; K++) Light[K] = (std::max)(0.0f, Glow[K] + 0.5f * Facing[K]), Most = (std::max)(Most, Light[K]);
    if (!(Most > 0)) return false;
    const auto At = [](const T6Water::Texels& T, float U, float V) {
        const auto Place = [](float X, uint32_t N) { return (size_t)std::clamp(X * N, 0.0f, N - 1.0f); };
        return &T.Rgba[(Place(V, T.H) * T.W + Place(U, T.W)) * 4];
    };
    for (const uint32_t Kind : { LavaCold, Lava })
    {
        const float Vertex = Kind == Lava ? 1.0f : 0.0f;
        std::vector<uint8_t> Rgb((size_t)Hi.W * Hi.H * 3);
        for (uint32_t Y = 0; Y < Hi.H; Y++)
            for (uint32_t X = 0; X < Hi.W; X++)
            {
                const float U = (X + 0.5f) / Hi.W, V = (Y + 0.5f) / Hi.H;
                const float* N = At(Noise, U, V);
                const float Heat = At(Hi, U, V)[3] * At(Lo, U, V)[3] + N[1] * Vertex * Facing[3], T = std::clamp(Vertex + (N[3] - 0.5f) * 0.25f, 0.0f, 1.0f);
                const float* Texel = At(Gradient, Heat * Remap[0] + Remap[2], T * T * (3 - 2 * T) * Remap[1] + Remap[3]);
                for (int K = 0; K < 3; K++)
                    Rgb[((size_t)Y * Hi.W + X) * 3 + K] = (uint8_t)std::lround(std::clamp(Texel[K] * std::sqrt(Light[K] / Most), 0.0f, 1.0f) * 255);
            }
        const std::string Name = Material.Name + (Kind == Lava ? "_glow" : "_crust");
        if (!Maps::RgbPng(Rgb, Hi.W, Hi.H, Scene.Images[Name].Png)) { Scene.Images.erase(Name); return false; }
        Material.Textures.push_back({ Kind, Name });
        Material.ColorMap = Name;
    }
    Material.Colors = Maps::VertexColors::LayerWeights;
    const float Drawn[3] = { Most, Scale[0] * Own[0], Scale[1] * Own[1] };
    T6Water::SetConstant(Material.Constants, "graywolfLava", Drawn);
    return true;
}

void T6Unlit::Describe(const Materials::Source& M, Materials::Description& D)
{
    using Materials::AlphaMode;
    const std::string& T = M.Techset;
    if (D.Multiply)
    {
        // the frame times lerp(1, c v, a v.a), or times (c v)^2 (decal_damage_wall_fillet, pb_decal_wall_fillet)
        if (Has(T, "unlitdecalblend_multiply")) D.MultiplyFrame = 1;
        else if (Has(T, "_unlit_multiply")) D.MultiplyFrame = 2;
        return;
    }
    if (Has(T, "unlitdecalblend_add"))
    {
        // the frame plus c v a luma(c v): c v^2 a for a grey, which gamma 4 gives where a is 1
        D.Additive = D.AdditiveDisplay = D.Decal = true;
        D.AlbedoGamma = 4.0f, D.UnlitDisplay = 1.0f, D.Alpha = AlphaMode::Blend;
        return;
    }
    if (Has(T, "_unlit_replace") || Has(T, "_unlit_add") || Has(T, "_unlit_blend") || Has(T, "_unlit_alphatest"))
    {
        // (c v)^2 scaleRGB; an additive one's alpha unread, the alpha test a v.a >= 0.502
        D.UnlitScale = Constant(M, "scaleRGB", 1.0f);
        if (M.AddsTarget) D.Additive = D.AdditiveDisplay = D.AdditiveSolid = true, D.Alpha = AlphaMode::Blend;
        else
        {
            Glows(D);
            D.UnlitVertexColor = true;
            D.Alpha = M.BlendsTarget ? AlphaMode::Blend : M.AlphaTested ? AlphaMode::Cutout : AlphaMode::Opaque;
            D.VertexAlpha = M.BlendsTarget;
        }
        return;
    }
    if (Has(T, "sw4_3d_neon_sign") && !Has(T, "neon_sign_hdr"))
    {
        // the frame's own 7 c a F, F at random between the two constants: their mean
        Glows(D);
        const float F = 7.0f * 0.5f * (Constant(M, "Flicker_Min", 0.09f) + Constant(M, "Flicker_Max", 0.09f));
        D.AlbedoTimesAlpha = true, D.UnlitDisplay = F * F, D.Alpha = AlphaMode::Opaque;
        return;
    }
    if (Has(T, "zmb_smoke_pillar") && Smoke(M, D)) return;
    if (Has(T, "sw4_3d_bar_lights"))
    {
        // karma's club (2026-12-20): the columns (c hdrAmount)^2, a script's vector at rest (it moves them
        // toward EmissiveAmount); the wall (c lerp(Color1, Color2, 0.5) hdrAmount)^2, its wave at time 0
        const auto* Image = M.BySemantic(Has(T, "_dynamic") ? 0xA0AB1041 : 0xCC202075);
        if (!Image || Image->Path.empty()) return;
        Glows(D);
        const float Hdr = Constant(M, "hdrAmount", 1.0f);
        D.Albedo = { Image->Path, 0, false }, D.AlbedoGamma = 2.0f, D.Alpha = AlphaMode::Opaque, D.UnlitScale = Hdr * Hdr;
        if (float A[4], B[4]; !Has(T, "_dynamic") && T6Water::Constant(M.Constants, "Color1", A) && T6Water::Constant(M.Constants, "Color2", B))
        {
            Materials::Layer Base, Lit;
            Base.Albedo = Lit.Albedo = D.Albedo, Lit.Over = Materials::Layer::Blend::Cover;
            for (int K = 0; K < 3; K++) Lit.ColorScale[K] = 0.5f * (A[K] + B[K]);
            D.Layers = { Base, Lit };
        }
        return;
    }
    if (float Drawn[4]; Molten(T) && M.BySemantic(Lava) && M.BySemantic(LavaCold) && T6Water::Constant(M.Constants, "graywolfLava", Drawn))
    {
        Glows(D);
        Materials::Layer Crust, Flow;
        Crust.Albedo = { M.BySemantic(LavaCold)->Path, 0, false }, Flow.Albedo = { M.BySemantic(Lava)->Path, 0, false };
        Flow.Over = Materials::Layer::Blend::Cover, Flow.Weight = 0;
        for (int K = 0; K < 2; K++) D.AlbedoUVScale[K] = Crust.UVScale[K] = Flow.UVScale[K] = Drawn[K + 1];
        D.Albedo = Crust.Albedo, D.AlbedoGamma = 2.0f, D.Alpha = AlphaMode::Opaque, D.Layers = { Crust, Flow };
        D.UnlitScale = Drawn[0];
        return;
    }
    if (Has(T, "sw4_3d_advertisement_") && Strip(M, D))
    {
        Glows(D);
        const float Light = Constant(M, "EmissiveBrightness", 1.0f);
        D.UnlitScale = Light * Light;
        return;
    }
    bool Read = false;
    if (Has(T, "sw4_3d_animated_unlit"))
    {
        // a film strip of Grid cells, the first at time 0: ((frac uv - 0.5) Padding + 0.5) / Grid
        float Grid[4] = { 1, 1 };
        T6Water::Constant(M.Constants, "Grid", Grid);
        const float Padding = Constant(M, "Padding", 1.0f);
        for (int J = 0; J < 2; J++)
            if (Grid[J] >= 1) D.AlbedoUVScale[J] = Padding / Grid[J], D.AlbedoUVOffset[J] = 0.5f * (1 - Padding) / Grid[J];
        D.Alpha = AlphaMode::Opaque, Read = true;
    }
    else if (Has(T, "sw4_3d_scrolling_zfeather"))
    {
        // zm_highrise's cloud sheets: the texel at uv ColorScale (its scroll at time 0), alpha sqrt(a v.a); its
        // fade over FadeFactor units before what stands behind is left out
        float Scale[4] = { 1, 1 };
        T6Water::Constant(M.Constants, "ColorScale", Scale);
        for (int J = 0; J < 2; J++) D.AlbedoUVScale[J] = Scale[J];
        D.Alpha = M.BlendsTarget ? AlphaMode::Blend : AlphaMode::Opaque;
        if (M.BlendsTarget) D.LayersAlpha = 1.0f, D.VertexAlpha = true;
        Read = true;
    }
    else if (Has(T, "sw4_3d_model_unlit_screen")) D.AlbedoTimesAlpha = Read = true, D.Alpha = AlphaMode::Opaque;
    else
        for (int Count = 1; Count <= 4 && !Read; Count++)
            if (Has(T, ("sw4_3d_unlit_" + std::to_string(Count) + "layer").c_str())) Read = Screen(M, D, Count);
    if (!Read) return;
    Glows(D);
    const float Hdr = Constant(M, "hdrAmount", 1.0f);
    D.UnlitScale = Hdr * Hdr;
}
