#include "stdafx.h"

#include "Games/T6/Blends.h"
#include "Games/T6/Water.h"

#include <algorithm>
#include <cmath>

// From the pixel and vertex shaders of mp_bridge, mp_castaway, monsoon, haiti and zm_nuked (2026-12-19).
// Every colour is squared after the blend (the description's gamma 2).
namespace
{
    bool Has(const std::string& Techset, const char* What) { return Techset.find(What) != std::string::npos; }

    Materials::Map Image(const Materials::Source& M, uint32_t Semantic, int Channel = 0)
    {
        const auto* I = M.BySemantic(Semantic);
        return I ? Materials::Map{ I->Path, Channel, false } : Materials::Map{};
    }

    float Constant(const Materials::Source& M, const char* Name, float Default)
    {
        float V[4];
        return T6Water::Constant(M.Constants, Name, V) ? V[0] : Default;
    }

    // D's colour is First and one layer lies over it
    void Two(Materials::Description& D, const Materials::Map& First, const Materials::Layer& Over)
    {
        D.Albedo = First;
        Materials::Layer L;
        L.Albedo = First;
        D.Layers = { L, Over };
    }

    // sw4_3d_cod7_tile_blend[_spec|_edge]: lerp(Micro_1, Micro_2, m.g^2), m Macro_AO_Mix_Map on the mesh's
    // UVs, each tile on them times Micro_<n>_Scale; the light times saturate(m.r^2 + AO_Diffuse_Adj).
    // Left out: the tiles' own normals under the macro one, _edge's highlight, _spec's specular.
    void Tiles(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map One = Image(M, 0xD568578A), Other = Image(M, 0x9D8A8DA9), Mix = Image(M, 0xED0A4F83, 1);
        if (One.Empty() || Other.Empty()) return;
        float Scale[4] = { 1, 1 };
        if (T6Water::Constant(M.Constants, "Micro_1_Scale", Scale)) std::copy(Scale, Scale + 2, D.AlbedoUVScale);
        Materials::Layer L;
        L.Albedo = Other, L.Over = Materials::Layer::Blend::Cover;
        if (T6Water::Constant(M.Constants, "Micro_2_Scale", Scale)) std::copy(Scale, Scale + 2, L.UVScale);
        L.WeightMap = Mix, L.WeightGamma = 2.0f;
        if (Mix.Empty()) L.WeightValue = 0.0f;
        Two(D, One, L);
        D.Normal = Image(M, 0x13A78442);
        D.Occlusion = Image(M, 0xED0A4F83);
        D.OcclusionGamma = 2.0f, D.OcclusionBias = Constant(M, "AO_Diffuse_Adj", 0.0f);
        D.Specular = D.Roughness = {};
        D.LegacySpecular = false, D.Matte = true, D.Alpha = Materials::AlphaMode::Opaque;
    }

    // cod7wetblend: lerp(A, B, B.a x the vertex's alpha), each on the mesh's UVs times vControlVar3 plus
    // vControlVar4 (xy A's, zw B's), under a film reflecting 0.0204 (its moving waves are left out).
    void Wet(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map A = Image(M, 0xF02FED13), B = Image(M, 0xF02FED10);
        if (A.Empty()) return;
        float Scale[4] = { 1, 1, 1, 1 }, Offset[4] = {};
        T6Water::Constant(M.Constants, "vControlVar3", Scale), T6Water::Constant(M.Constants, "vControlVar4", Offset);
        std::copy(Scale, Scale + 2, D.AlbedoUVScale), std::copy(Offset, Offset + 2, D.AlbedoUVOffset);
        Materials::Layer L;
        L.Albedo = B, L.Over = Materials::Layer::Blend::Alpha, L.VertexAlpha = true;
        std::copy(Scale + 2, Scale + 4, L.UVScale), std::copy(Offset + 2, Offset + 4, L.UVOffset);
        L.Normal = Image(M, 0x9434AE8D);
        if (B.Empty()) D.Albedo = A, D.Layers.clear();
        else Two(D, A, L);
        D.Normal = Image(M, 0x9434AE8E);
        std::copy(Scale, Scale + 2, D.NormalUVScale), std::copy(Offset, Offset + 2, D.NormalUVOffset);
        D.Specular = D.Roughness = {};
        D.LegacySpecular = false, D.RoughnessValue = 0.1f, D.FilmF0 = 0.0204f, D.Alpha = Materials::AlphaMode::Opaque;
    }

    // sw4_3d_burning_embers_nuketown: lit, the colour lerp(Diffuse, 6 Ember m.r F, m.g), m
    // Embers_Super_Map, F at random between the two flickers: their mean. Its sibling glows through
    // two maps and a reveal: its colour alone is drawn.
    void Embers(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Diffuse = Image(M, 0xF039EC2D), Ember = Image(M, 0xD79D71FE), Mask = Image(M, 0xA6D7F513, 1);
        if (Diffuse.Empty()) return;
        D.Albedo = Diffuse, D.Emissive = {};
        if (Ember.Empty() || Mask.Empty()) return;
        Materials::Layer L;
        L.Albedo = Ember, L.Over = Materials::Layer::Blend::Cover;
        L.UVScale[0] = L.UVScale[1] = Constant(M, "Ember_Scale", 1.0f);
        L.WeightMap = Mask, L.ColorMap = { Mask.Path, 0, false };
        std::fill_n(L.ColorScale, 3, 6.0f * 0.5f * (Constant(M, "Flicker_Min", 1.0f) + Constant(M, "Flicker_Max", 1.0f)));
        Two(D, Diffuse, L);
    }

    // The reflectance of a water running over a surface, of one colour or grey, and how it shines
    void Film(const Materials::Source& M, Materials::Description& D, float F0)
    {
        D.Specular = {}, D.LegacySpecular = false;
        D.FilmF0 = std::clamp(F0 * Constant(M, "ReflectionAmount", 1.0f), 0.0f, 1.0f);
        D.FilmHighlight = Constant(M, "SpecularAmount", 1.0f) > 0.0f;
        if (D.FilmF0 == 0.0f) D.Matte = true;
    }

    // sw4_3d_water_wall_enhanced[2] (mp_drone's pixel shader, 2026-12-20: its river, mp_express' aqueduct,
    // dripping walls): ColorMap lit, under two sheets of WaterNormalMap times WaterHeight sliding over each
    // other, SpecularColor^2 the reflectance, GlossAmount the gloss. Left out: the second sheet, the warp,
    // the shift of the colour under the waves (WaterRefraction).
    void Wall(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xA0AB1041);
        if (Color.Empty()) return;
        float Spec[4] = {}, Scale[4] = { 1, 1 };
        T6Water::Constant(M.Constants, "SpecularColor", Spec), T6Water::Constant(M.Constants, "WaterScale1", Scale);
        D.Albedo = Color, D.AlbedoGamma = 2.0f;
        D.Normal = Image(M, 0x8B49FEDA), D.NormalStrength = Constant(M, "WaterHeight", 1.0f);
        std::copy(Scale, Scale + 2, D.NormalUVScale);
        D.Roughness = {}, D.RoughnessValue = std::pow(2.0f / (std::exp2(13.0f * Constant(M, "GlossAmount", 0.0f)) + 2.0f), 0.25f);
        Film(M, D, (Spec[0] * Spec[0] + Spec[1] * Spec[1] + Spec[2] * Spec[2]) / 3.0f);
    }

    // sw4_3d_water_on_surface_simple (mp_uplink's, the same day): a lit surface in the rain, its gloss the
    // r of GlossMap, its reflectance SpecularAmount^2. Left out: the rain's ripples.
    void Rained(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xA0AB1041), Gloss = Image(M, 0x6D0A6C98);
        if (Color.Empty()) return;
        D.Albedo = Color, D.AlbedoGamma = 2.0f;
        D.Normal = Image(M, 0x59D30D0F), D.NormalStrength = Constant(M, "NormalHeight", 1.0f);
        D.Roughness = {};
        if (!Gloss.Empty()) D.Roughness = { Gloss.Path, 0, true }, D.GlossRange[0] = 0.0f, D.GlossRange[1] = 13.0f;
        const float Spec = Constant(M, "SpecularAmount", 0.0f);
        Film(M, D, Spec * Spec);
    }

    // sw4_3d_vehicle_paint* (mp_raid's shaders, 2026-12-20): lerp(ColorMap, PaintColorMap at the UVs times
    // Paint_Map_Scale, PaintMaskMap.r), a two-tone's paint times its gradient at n.v; the lit sets'
    // specular. Left out: the sparkles, ReflectionAmount and SpecularAmount, the gloss by n.v.
    void Paint(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xA0AB1041), Over = Image(M, 0x661B41C3), Mask = Image(M, 0x2E736ACA);
        if (Color.Empty()) return;
        D.Albedo = Color, D.AlbedoGamma = 2.0f;
        if (const Materials::Map Spec = Image(M, 0x8C297E80); !Spec.Empty())
        {
            D.Specular = Spec, D.LegacySpecular = true, D.SpecularScale = 1.0f, D.SpecularGamma = 2.0f;
            D.Roughness = { Spec.Path, 3, true };
            D.GlossRange[0] = 0.0f, D.GlossRange[1] = 13.0f;
        }
        float Tone[4] = { 1, 1, 1 };
        const bool TwoTone = M.BySemantic(T6Blends::PaintGradient) != nullptr;
        if (Over.Empty() || Mask.Empty() || (TwoTone && !T6Water::Constant(M.Constants, "graywolfPaint", Tone))) return;
        Materials::Layer L;
        L.Albedo = Over, L.Over = Materials::Layer::Blend::Cover, L.WeightMap = Mask;
        L.UVScale[0] = L.UVScale[1] = Constant(M, "Paint_Map_Scale", 1.0f);
        std::copy(Tone, Tone + 3, L.ColorScale);
        Two(D, Color, L);
    }

    // sw4_3d_phong_emissive[_alcatraz] (mp_vertigo's and zm_prison's pixel shaders, 2026-12-20): a lit
    // surface plus (Glow_Map's c a Emissive_Push^2 hdrAmount)^2; specular (SpecularAndGloss' c
    // Specular_Push)^2, gloss its a times Gloss_Push. Left out: ReflectionAmount, SpecularAmount.
    void Glowing(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xA0AB1041), Spec = Image(M, 0x8C297E80), Glow = Image(M, 0x6CC85B10);
        if (Color.Empty()) return;
        D.Albedo = Color, D.AlbedoGamma = 2.0f, D.Alpha = Materials::AlphaMode::Opaque;
        D.Normal = Image(M, 0x942CBFF0);
        if (!Spec.Empty())
        {
            const float Push = Constant(M, "Specular_Push", 1.0f);
            D.Specular = Spec, D.LegacySpecular = true, D.SpecularScale = Push * Push, D.SpecularGamma = 2.0f;
            D.Roughness = { Spec.Path, 3, true };
            D.GlossRange[0] = 0.0f, D.GlossRange[1] = 13.0f * Constant(M, "Gloss_Push", 1.0f);
        }
        const float Push = Constant(M, "Emissive_Push", 1.0f), Light = Push * Push * Constant(M, "hdrAmount", 1.0f);
        if (Glow.Empty() || Light <= 0.0f) return;
        D.Emissive = Glow, D.EmissiveGamma = 2.0f, D.EmissiveTimesAlpha = true;
        std::fill(D.EmissiveColor, D.EmissiveColor + 3, Light * Light);
    }

    // sw4_3d_phong_rawnormal[_alpha] (la_2's opaque glass walls, the same day): ColorMap lit and opaque, its
    // normal times NormalHeightMultiplier, SpecularAndGloss2's c^2 the reflectance, its a the gloss.
    // Left out: ReflectionAmount, SpecularAmount.
    void RawNormal(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xA0AB1041), Spec = Image(M, 0x11594EB2);
        if (Color.Empty() || Spec.Empty()) return;
        D.Albedo = Color, D.AlbedoGamma = 2.0f, D.Alpha = Materials::AlphaMode::Opaque;
        D.Normal = Image(M, 0x942CBFF0), D.NormalStrength = Constant(M, "NormalHeightMultiplier", 1.0f);
        D.Specular = Spec, D.LegacySpecular = true, D.SpecularScale = 1.0f, D.SpecularGamma = 2.0f;
        D.Roughness = { Spec.Path, 3, true };
        D.GlossRange[0] = 0.0f, D.GlossRange[1] = 13.0f;
    }

    // sw4_3d_cod7_tile_with_ao2[_no_spec] (afghanistan's, the same day): diffuse_map at the UVs times
    // micro_tile_amt, under macro_normal_map on the UVs; the light times saturate(ao^2 + AO_Diffuse_Adj).
    // Left out: the tile's own normal, and the specular of the sets that have one.
    void TiledRock(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Tile = Image(M, 0xF039EC2D);
        if (Tile.Empty()) return;
        float Scale[4] = { 1, 1 };
        T6Water::Constant(M.Constants, "micro_tile_amt", Scale);
        D.Albedo = Tile, D.AlbedoGamma = 2.0f, D.Alpha = Materials::AlphaMode::Opaque;
        std::copy(Scale, Scale + 2, D.AlbedoUVScale);
        D.Normal = Image(M, 0x888C421D);   // the sets spell the constant two ways
        D.NormalStrength = Constant(M, "macro_normal_intesity", Constant(M, "macro_normal_intensity", 1.0f));
        D.Occlusion = Image(M, 0xEA0AA86D), D.OcclusionGamma = 2.0f, D.OcclusionBias = Constant(M, "AO_Diffuse_Adj", 0.0f);
        D.Specular = D.Roughness = {};
        D.LegacySpecular = false, D.Matte = true;
    }

    // sw4_3d_cod7_tile_simple_ao (mp_hijacked's hull and cabins, ps 158ff50819d43ced of the sha1 listings): colour,
    // specular and gloss (SpecularGlossMap) and normal (micro_normal_map x micro_normal_intensity) all at the UVs
    // times micro_tile_amt; the light times saturate(ao^2 + AO_Diffuse_Adj) on the mesh's UVs, the reflection
    // times that and reflection_amount (left out: 1 on every material met)
    void TiledPaint(const Materials::Source& M, Materials::Description& D)
    {
        Materials::Map Tile = Image(M, 0xF039EC2D), Gloss = Image(M, 0xB5440557, 3), Bumps = Image(M, 0xEF281E15);
        if (Tile.Empty()) return;
        float Scale[4] = { 1, 1 };
        T6Water::Constant(M.Constants, "micro_tile_amt", Scale);
        for (Materials::Map* Each : { &Gloss, &D.Specular }) std::copy(Scale, Scale + 2, Each->UVScale);
        D.Albedo = Tile, D.AlbedoGamma = 2.0f, D.Alpha = Materials::AlphaMode::Opaque;
        std::copy(Scale, Scale + 2, D.AlbedoUVScale), std::copy(Scale, Scale + 2, D.NormalUVScale);
        if (!Bumps.Empty()) D.Normal = Bumps, D.NormalStrength = Constant(M, "micro_normal_intensity", 1.0f);
        if (!Gloss.Empty()) Gloss.Invert = true, D.Roughness = Gloss;
        D.Occlusion = Image(M, 0xEA0AA86D), D.OcclusionGamma = 2.0f, D.OcclusionBias = Constant(M, "AO_Diffuse_Adj", 0.0f);
        D.LitVertexColor = true;
    }
}

namespace
{
    // cod7debrisflow (mp_overflow's canal, the same day): debrisMap laid by the world (T6Water::DebrisTile),
    // squared, lit, under a reflection of debrisFlowControlVar0.z (its two lobes' powers x and y: the first, the sharper). Left out: the flow, and
    // debrisFlowFilterColor, white on the one map that has it.
    void Muddy(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xC1928497);
        if (Color.Empty()) return;
        float Tile[4] = { 1, 1 }, Fresnel[4] = { 4998, 0, 0.0203f };
        T6Water::Constant(M.Constants, "graywolfTile", Tile), T6Water::Constant(M.Constants, "debrisFlowControlVar0", Fresnel);
        D.Albedo = Color, D.AlbedoGamma = 2.0f, D.Alpha = Materials::AlphaMode::Opaque;
        D.Normal = Image(M, 0x59D30D0F);
        for (int K = 0; K < 2; K++) D.AlbedoUVScale[K] = D.NormalUVScale[K] = Tile[K];
        D.Roughness = {}, D.RoughnessValue = std::pow(2.0f / ((std::max)(Fresnel[0], 0.0f) + 2.0f), 0.25f);
        Film(M, D, Fresnel[2]);
    }
}

namespace
{
    // sw4_3d_charring (panama's green barrel, the same day): DiffuseAndGloss burning to BurntMap under EmberMap
    // and FireMap as a script's value grows (cb0[94].x, by RevealSpeed); drawn at rest, the value 0: unburnt
    void Charring(const Materials::Source& M, Materials::Description& D)
    {
        const Materials::Map Color = Image(M, 0xD50E4161);
        if (Color.Empty()) return;
        D.Albedo = Color, D.AlbedoGamma = 2.0f, D.Emissive = {};
    }
}

void T6Blends::PaintColor(T6Water::Blocks& Constants, const T6Water::Texels& Gradient)
{
    float Low[4] = {}, High[4] = { 1 };
    if (Gradient.Empty()) return;
    T6Water::Constant(Constants, "PaintGradientMin", Low), T6Water::Constant(Constants, "PaintGradientMax", High);
    constexpr int Steps = 32;   // of equal seen area: n.v^2 even
    float Tone[3] = {};
    for (int S = 0; S < Steps; S++)
    {
        const float Facing = std::sqrt((S + 0.5f) / Steps), Wide = High[0] - Low[0];
        const float T = std::clamp(Wide != 0 ? (Facing - Low[0]) / Wide : 1.0f, 0.0f, 1.0f), At = T * T * (3 - 2 * T);
        const size_t X = (std::min)((size_t)(At * Gradient.W), (size_t)Gradient.W - 1);
        const float* Texel = &Gradient.Rgba[((size_t)(Gradient.H / 2) * Gradient.W + X) * 4];
        for (int K = 0; K < 3; K++) Tone[K] += Texel[K] * Texel[K] / Steps;
    }
    for (float& V : Tone) V = std::sqrt(V);
    T6Water::SetConstant(Constants, "graywolfPaint", Tone);
}

void T6Blends::Describe(const Materials::Source& M, Materials::Description& D)
{
    if (Has(M.Techset, "cod7_tile_blend")) Tiles(M, D);
    else if (Has(M.Techset, "cod7wetblend")) Wet(M, D);
    else if (Has(M.Techset, "sw4_3d_burning_embers")) Embers(M, D);
    else if (Painted(M.Techset)) Paint(M, D);
    else if (Has(M.Techset, "water_wall_enhanced")) Wall(M, D);
    else if (Has(M.Techset, "water_on_surface_simple")) Rained(M, D);
    else if (Has(M.Techset, "sw4_3d_phong_emissive")) Glowing(M, D);
    else if (Has(M.Techset, "cod7_tile_with_ao2")) TiledRock(M, D);
    else if (Has(M.Techset, "cod7_tile_simple_ao")) TiledPaint(M, D);
    else if (Has(M.Techset, "sw4_3d_phong_rawnormal")) RawNormal(M, D);
    else if (Has(M.Techset, "cod7debrisflow")) Muddy(M, D);
    else if (Has(M.Techset, "sw4_3d_charring")) Charring(M, D);
}
