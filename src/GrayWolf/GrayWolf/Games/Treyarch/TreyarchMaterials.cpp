#include "stdafx.h"

#include "Games/Treyarch/TreyarchMaterials.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace TreyarchMaterials
{
namespace
{
    std::string Field(const Materials::Recipe& R, const std::string& Key)
    {
        const auto It = R.find(Key);
        return It == R.end() ? std::string() : It->second;
    }

    const Materials::Source::Image* ImageOf(const Materials::Recipe& R, const std::string& Key, const Materials::Source& M)
    {
        const std::string Semantic = Field(R, Key);
        return Semantic.empty() ? nullptr : M.BySemantic((uint32_t)std::stoul(Semantic, nullptr, 16));
    }

    // A perceptualRoughnessRange at Key, as the shaders take it: sat(map (max(y, x + 0.001) - x) + x), x at
    // least 0.001; none for a whole one
    void RoughnessRange(const Materials::Recipe& R, const std::string& Key, ByteView Data, float Out[2])
    {
        const float Lo = Materials::RecipeFloat(R, Key, Data, 0, -1.0f), Hi = Materials::RecipeFloat(R, Key, Data, 1, -1.0f);
        if (Lo < 0.0f || Hi < 0.0f || (Lo <= 0.001f && Hi >= 1.0f)) return;
        Out[0] = std::clamp(Lo, 0.001f, 1.0f), Out[1] = std::clamp(Hi, Out[0], 1.0f);
    }
}

namespace
{
    // a switch is an integer or a float: on when its bits are not all 0
    bool Switch(const Materials::Recipe& R, const char* Key, ByteView Data)
    {
        uint32_t Bits = 0;
        const std::string Place = Field(R, Key);
        const size_t P = Place.empty() ? Data.size() : (size_t)std::stoull(Place, nullptr, 0);
        if (P + 4 <= Data.size()) std::memcpy(&Bits, Data.data() + P, 4);
        return Bits != 0;
    }
}

int ChannelOf(const std::string& C)
{
    const size_t I = std::string("rgba").find(C.empty() ? 'r' : C[0]);
    return I == std::string::npos ? 0 : (int)I;
}

void DescribeColorTint(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D, bool KeepWhite)
{
    const Materials::Source::Image* Mask = ImageOf(R, "tint_mask", M);
    if (Mask == nullptr) return;
    float Color[3];
    bool White = true;
    for (int c = 0; c < 3; c++)
    {
        Color[c] = Materials::RecipeFloat(R, "tint_color", Blob, c, 1.0f);
        White = White && std::abs(Color[c] - 1.0f) < 1e-4f;
    }
    const bool OwnAlpha = Mask->Semantic == ColorMap;
    // the colour map's alpha is the tint's mask and no shader drops a texel by it: no cutout (a white
    // tint too: an alpha nothing decided is not guessed from the map)
    if (OwnAlpha && Field(R, "alpha") == "opaque" && (!White || D.Alpha == Materials::AlphaMode::Auto)) D.Alpha = Materials::AlphaMode::Opaque;
    if (White && (!KeepWhite || OwnAlpha)) return;
    D.Color.Mask = { Mask->Path, ChannelOf(Field(R, "tint_mask_channel")), false };
    for (int c = 0; c < 3; c++) D.Color.Color[c] = Color[c];
}

void DescribeState(const Materials::Recipe& R, Materials::Description& D, const Materials::Source* M)
{
    using Materials::AlphaMode;
    if (!Field(R, "normal_only").empty()) D.NormalOnly = true;
    const std::string Blend = Field(R, "blend");
    if (Blend == "opaque") D.Alpha = AlphaMode::Opaque;
    else if (Blend == "alpha") D.Alpha = AlphaMode::Blend, D.VertexAlpha = !Field(R, "vertex_alpha").empty();
    // its shader drops a texel under 0.5
    else if (Blend == "cutout") D.Alpha = AlphaMode::Cutout, D.AlphaCutoff = 0.5f, D.VertexAlpha = !Field(R, "vertex_alpha").empty();
    if (Blend == "cutout" && M != nullptr && D.AlphaMap.Empty())
        if (const Materials::Source::Image* Cut = ImageOf(R, "cut_map", *M)) D.AlphaMap.Image = { Cut->Path, ChannelOf(Field(R, "cut_channel")), false };
    else if (Blend == "multiply") D.Multiply = true, D.Alpha = AlphaMode::Blend;
    else if (Blend == "add")
    {
        D.Additive = true, D.AdditiveSolid = !Field(R, "solid").empty(), D.Alpha = AlphaMode::Blend;
        if (D.Emissive.Empty() || Field(R, "emissive_color").empty()) return;
        // what it adds is its emission, the colour map unread
        D.Albedo = D.Emissive, D.Emissive = {};
        for (int c = 0; c < 2; c++) D.AlbedoUVScale[c] = D.EmissiveUVScale[c], D.EmissiveUVScale[c] = 1.0f;
        D.Color = {};
        D.Color.Whole = true;
        for (int c = 0; c < 3; c++) D.Color.Color[c] = D.EmissiveColor[c], D.EmissiveColor[c] = 1.0f, D.BaseColor[c] = -1.0f;
    }
}

void DescribeDarkening(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D)
{
    const Materials::Source::Image* Map = ImageOf(R, "darken_map", M);
    const auto At = [&](const char* K, int c, float Default) { return Materials::RecipeFloat(R, K, Blob, c, Default); };
    const auto On = [&](const char* K) { return Switch(R, K, Blob); };
    Materials::Darkening W;
    for (int c = 0; c < 3; c++) W.Color[c] = std::clamp(At("darken_color", c, 1.0f), 0.0f, 1.0f);
    if (!D.NormalOnly || Map == nullptr || (W.Color[0] >= 1.0f && W.Color[1] >= 1.0f && W.Color[2] >= 1.0f)) return;
    if (At("darken_rotation", 0, 0.0f) != 0.0f) return;   // a turned map: not described
    W.Image = { Map->Path, (int)std::string("rgba").find(Field(R, "darken_channel").empty() ? 'r' : Field(R, "darken_channel")[0]), On("darken_invert") };
    W.Soft = At("darken_soft", 0, 0.0f), W.Ramp = std::clamp(At("darken_ramp", 0, 1.0f), 0.0f, 1.0f);
    const bool Tiled = On("darken_tile_on");
    for (int c = 0; c < 2; c++)
    {
        const float Scale = At("darken_scale", c, 1.0f);
        W.UVScale[c] = Scale * (Tiled ? At("darken_tile", c, 1.0f) : 1.0f);
        W.UVOffset[c] = Scale * At("darken_offset", c, 0.0f);
    }
    D.Darken = W;
}

void DescribeRoughness(const Materials::Recipe& R, ByteView Data, Materials::Description& D)
{
    if (!D.Roughness.Empty()) RoughnessRange(R, "rough_range", Data, D.RoughnessRange);
    else if (const float V = Materials::RecipeFloat(R, "rough_value", Data, 0, -1.0f); V >= 0.0f) D.RoughnessValue = std::clamp(V, 0.001f, 1.0f);
}

void DescribeEmission(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D)
{
    if (Field(R, "emissive_color").empty()) return;
    if (const Materials::Source::Image* Map = ImageOf(R, "emissive_map", M)) D.Emissive = { Map->Path, 0, false };
    if (D.Emissive.Empty()) return;
    for (int c = 0; c < 3; c++) D.EmissiveColor[c] = std::max(Materials::RecipeFloat(R, "emissive_color", Blob, c, 1.0f), 0.0f);
    // an animated picture (rows, columns), its first one: frac(uv) / (columns, rows)
    for (int c = 0; c < 2; c++)
        if (const float N = Materials::RecipeFloat(R, "emissive_frames", Blob, 1 - c, 1.0f); N >= 1.0f && N <= 64.0f) D.EmissiveUVScale[c] = 1.0f / N;
    if (!Field(R, "emissive_scale").empty())
    {
        D.EmissiveScale = std::max(Materials::RecipeFloat(R, "emissive_scale", Blob, 0, 1.0f), 0.0f);
        D.EmissiveRelative = Switch(R, "emissive_relative", Blob);
        D.EmissiveFalloff = std::clamp(Materials::RecipeFloat(R, "emissive_falloff", Blob, 0, 0.0f), 0.0f, 100.0f);
        D.EmissiveFalloffInvert = Switch(R, "emissive_invert", Blob);
    }
    if (!Field(R, "emissive_times_alpha").empty()) D.EmissiveTimesAlpha = true;
    if (!Field(R, "emissive_covers").empty()) D.EmissiveCovers = true;
    // its shader samples no colour map: it only glows
    if (D.Albedo.Empty() && D.Layers.empty())
        for (float& C : D.BaseColor) C = 0.0f;
}

bool DescribeGlass(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D)
{
    if (Field(R, "glass").empty()) return false;
    const auto Float = [&](const char* K, int C, float Default) { return Materials::RecipeFloat(R, K, Constants, C, Default); };
    D.Alpha = Materials::AlphaMode::Blend;
    Materials::GlassPane& G = D.Glass;
    G.On = true;
    if (Field(R, "glass_tint").empty()) return true;   // by its colour map's alpha
    G.Opacity = D.OpacityValue = std::clamp(0.08f + (0.92f * Float("glass_tint", 0, 0.0f)), 0.0f, 1.0f);
    G.HasBody = true;
    if (const Materials::Source::Image* Map = ImageOf(R, "glass_map", M))
    {
        G.Thick = true;
        G.Thickness = { Map->Path, 0, false };
        G.Transmit = std::max(Float("glass_transmit", 0, 1.0f), 0.0f);
        const float Depth = 2.0f * std::max(Float("glass_thickness", 0, 0.0f), 0.0f) * std::max(Float("glass_absorption", 0, 0.0f), 0.0f);
        for (int c = 0; c < 3; c++) G.Absorb[c] = Depth * std::max(Float("glass_absorb", c, 0.0f), 0.0f), G.Body[c] = std::clamp(Float("glass_body", c, 0.0f), 0.0f, 1.0f);
    }
    return true;
}

void DescribeThrough(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D)
{
    if (Field(R, "scatter_color").empty() || !D.Transmission.Empty()) return;
    Materials::Backlight T;
    float Most = 0.0f;
    for (int c = 0; c < 3; c++) T.Color[c] = std::max(Materials::RecipeFloat(R, "scatter_color", Constants, c, 0.0f), 0.0f), Most = std::max(Most, T.Color[c]);
    const Materials::Source::Image* Map = ImageOf(R, "scatter_map", M);
    if (Most < 0.004f || (Map == nullptr && !Field(R, "scatter_map").empty())) return;   // (black: none)
    if (Map != nullptr) T.Image = { Map->Path, ChannelOf(Field(R, "scatter_channel")), true };
    else T.Whole = true;
    const std::string Power = Field(R, "scatter_power");
    T.Power = Power.empty() ? 1.0f : std::stof(Power);
    D.Transmission = T;
}

bool DescribeWater(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D)
{
    constexpr uint32_t FlowMap = 0x06592A6E, ColorRamp = 0x4E82BD61;
    const Materials::Source::Image* Body = ImageOf(R, "water_color", M);
    const Materials::Source::Image* Ramp = M.BySemantic(ColorRamp);
    const Materials::Source::Image* Control = ImageOf(R, "water_control", M);   // a sea and its shore
    const auto Float = [&](const char* K, int C, float Default) { return Materials::RecipeFloat(R, K, Constants, C, Default); };
    const float Reach = Float("water_reach", 0, 0.0f);
    const bool Sea = !Field(R, "water_sea").empty();
    if (!Sea && (Body == nullptr || (Control == nullptr && (Ramp == nullptr || Reach <= 0.0f)))) return false;

    const Materials::Map Normal = D.Normal;
    const std::string Name = D.Name;
    D = {};
    D.Name = Name;
    D.Normal = Normal;
    D.Alpha = Control != nullptr ? Materials::AlphaMode::Opaque : Materials::AlphaMode::Blend;
    Materials::WaterSurface& W = D.Water;
    W.On = true;
    W.Opacity = std::clamp(Float("water_opacity", 0, 1.0f), 0.0f, 1.0f);
    if (Sea)
    {
        W.Sea = true;
        W.SeaDepth = std::max(Float("sea_depth", 2, 1500.0f), 1.0f);
        W.DepthFade = 1.0f / W.SeaDepth;
    }
    else if (Control != nullptr)
    {
        W.Control = { Control->Path, 0, false };
        D.Albedo = { Body->Path, 0, false };
        for (int c = 0; c < 3; c++)
        {
            W.Body[0][c] = Float("water_shallow", c, 0.0f), W.Body[1][c] = Float("water_deep", c, 0.0f);
            W.Scatter[0][c] = Float("water_shallow_scatter", c, 0.0f), W.Scatter[1][c] = Float("water_deep_scatter", c, 0.0f);
        }
        for (int c = 0; c < 4; c++) W.BedScale[c] = Float("water_bed", c, 0.0f);
        W.F0 = std::clamp(Float("water_f0", 0, 0.02f), 0.0f, 1.0f);
        W.Mirror = std::max(Float("water_mirror", 0, 0.0f), 0.0f);
    }
    else
    {
        W.DepthFade = 1.0f / Reach;
        W.Ramp = { Ramp->Path, 0, false };
        if (Body->Semantic == ColorMap) W.View = { Body->Path, 0, false };
        else
        {
            D.Albedo = { Body->Path, 0, false };
            for (int c = 0; c < 4; c++) W.Tint[c] = Float("water_tint", c, 1.0f);
        }
    }
    for (int c = 0; c < 2; c++) W.UVScale[c] = Float("water_tile", c, 1.0f);

    // the waves' slopes: the map's x and y times a scale, plus a bias, z 1
    const float Scale = Float("water_slope", 0, 2.0f), Bias = Float("water_slope", 1, -1.0f);
    D.NormalEnc = Materials::NormalEncoding::Slope;
    D.Slope = { { 0, 1 }, { Scale, Scale }, { Bias, Bias } };
    if (!Field(R, "wave_lo").empty())
    {
        // laid on the world: the map's, and a finer map's twice, their slopes the next two constants
        constexpr uint32_t NormalMapHi = 0x1ACA7F0E;
        if (const Materials::Source::Image* Hi = M.BySemantic(NormalMapHi)) W.WavesHi = { Hi->Path, 0, false };
        const char* const Places[3] = { "wave_lo", "wave_hi0", "wave_hi1" };
        for (int K = 0; K < 3; K++)
            for (int c = 0; c < 4; c++) W.Waves[K][c] = Float(Places[K], c, 0.0f);
        for (int c = 0; c < 2; c++) W.HiSlope[c] = Float("water_slope", 2 + c, 0.0f);
    }
    uint32_t ByFlow = 0;
    if (const std::string At = Field(R, "water_flow_on"); !At.empty())
        if (const size_t O = std::stoull(At, nullptr, 0); O + 4 <= Constants.size()) std::memcpy(&ByFlow, Constants.data() + O, 4);
    if (const Materials::Source::Image* Flow = M.BySemantic(FlowMap); Flow != nullptr && ByFlow != 0)
    {
        W.Flow = { Flow->Path, 0, false };
        for (int c = 0; c < 2; c++) W.FlowScale[c] = Float("water_flow", c, (float)(1 - c));
    }

    if (Sea)
    {
        D.RoughnessValue = 0.1f;   // the shaders' own floor: a squared alpha of 0.0001
        return true;
    }
    if (Control != nullptr)
    {
        // the sun's highlight is (n.h)^power: the GGX lobe as wide has alpha^2 = 2 / (power + 2)
        D.RoughnessValue = std::pow(2.0f / (std::max(Float("water_power", 0, 20000.0f), 1.0f) + 2.0f), 0.25f);
        return true;
    }
    // the roughness of the heavier of its two lobes, whose y is the squared alpha
    const int Lobe = Float("water_lobe_weight", 1, 0.0f) > Float("water_lobe_weight", 0, 1.0f) ? 1 : 0;
    D.RoughnessValue = std::sqrt(std::sqrt(std::clamp(Float("water_lobe", (2 * Lobe) + 1, 0.0f), 0.0f, 1.0f)));
    return true;
}

void DescribeLayers(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D)
{
    const int Count = std::atoi(Field(R, "layers").c_str());
    std::vector<Materials::Layer> Layers;
    for (int I = 1; I <= Count; I++)
    {
        const std::string N = "layer" + std::to_string(I) + "_";
        const auto Path = [&](const char* K) { const auto* Image = ImageOf(R, N + K, M); return Image ? Image->Path : std::string(); };
        const auto Float = [&](const char* K, int C, float Default) { return Materials::RecipeFloat(R, N + K, Blob, C, Default); };
        Materials::Layer L;
        L.Albedo.Path = Path("color");
        if (L.Albedo.Empty()) return;
        for (int c = 0; c < 3; c++) L.Tint[c] = Float("tint", c, 1.0f);
        for (int c = 0; c < 2; c++) L.UVScale[c] = Float("scale", c, 1.0f);
        L.UVRotation = Float("rotate", 0, 0.0f);
        L.Normal.Path = Path("normal");
        L.NormalScale = Float("height", 0, 1.0f);
        if (const std::string Gloss = Path("gloss"); !Gloss.empty()) L.Roughness = { Gloss, 0, true };
        if (const std::string Rough = Path("rough"); !Rough.empty())
        {
            L.Roughness = { Rough, 0, false };
            RoughnessRange(R, N + "rough_range", Blob, L.RoughnessRange);
        }
        if (I > 1)
        {
            L.Mask = { Path("mask"), ChannelOf(Field(R, N + "mask_channel")), false };
            if (L.Mask.Empty()) return;
            for (int c = 0; c < 2; c++) L.MaskUVScale[c] = Float("mask_scale", c, 1.0f);
            if (!Field(R, N + "mask_levels").empty())
                for (int c = 0; c < 4; c++) L.MaskLevels[c] = Float("mask_levels", c, (float)(c & 1));
        }
        Layers.push_back(std::move(L));
    }
    if (Layers.size() < 2) return;
    D.Layers = std::move(Layers);
    // the gbuffer shader writes an opaque surface: the colour maps' alpha is their tint mask
    D.Alpha = Materials::AlphaMode::Opaque;
}
}
