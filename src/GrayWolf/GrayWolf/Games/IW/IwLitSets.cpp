#include "stdafx.h"

#include "Games/IW/IwLitSets.h"
#include "Games/IW/BlendedLayer.h"

#include <algorithm>
#include <cstring>
#include <sstream>

namespace IwLit
{
namespace
{
    using Blend = Materials::Layer::Blend;

    const Materials::Source::Image* Real(const Materials::Source& M, const std::string& Slot)
    {
        const auto* I = M.BySemantic(Hash(Slot.c_str()));
        return I != nullptr && !I->Path.empty() ? I : nullptr;
    }

    // "b1c1vl1nl1": letters then a digit, over and over, all of one layer
    bool Parse(const std::string& Text, Token& Out)
    {
        Out = {};
        for (size_t I = 0; I < Text.size();)
        {
            std::string Letters;
            while (I < Text.size() && Text[I] >= 'a' && Text[I] <= 'z') Letters += Text[I++];
            if (Letters.empty() || I >= Text.size() || Text[I] < '0' || Text[I] > '9') return false;
            const int K = Text[I++] - '0';
            if (Out.Layer < 0)
            {
                if (Letters.size() > 2 || (Letters.size() == 2 && Letters != "ba")) return false;
                Out.Op = Letters[0], Out.Layer = K;
            }
            else if (K != Out.Layer) return false;
            else Out.Maps.push_back(Letters);
        }
        return (Out.Has("c") || Out.Has("cx")) && std::strchr("rtbmai", Out.Op) != nullptr;
    }

    bool Tint(const Materials::Source& M, const std::string& Name, float Out[3])
    {
        float C[4];
        if (!Constant(M, Name.c_str(), C)) return false;
        std::copy_n(C, 3, Out);
        return std::abs(C[0] - 1) > 0.002f || std::abs(C[1] - 1) > 0.002f || std::abs(C[2] - 1) > 0.002f;
    }
}

bool Token::Has(const char* Map) const { return std::find(Maps.begin(), Maps.end(), Map) != Maps.end(); }
bool Token::Kind(char First) const
{
    return std::any_of(Maps.begin(), Maps.end(), [First](const std::string& S) { return S[0] == First; });
}

Token TokenOf(const std::string& Techset, int Layer)
{
    std::istringstream Parts(Techset);
    for (std::string Part; std::getline(Parts, Part, '_');)
        if (Token T; Parse(Part, T) && T.Layer == Layer) return T;
    return {};
}

bool TakesVertexColor(const std::string& Techset)
{
    const std::string Prefix = Techset.substr(0, Techset.find('_'));
    return !Prefix.empty() && Prefix.size() <= 5 && std::strchr("wm", Prefix[0]) != nullptr && Prefix.find('c') != std::string::npos;
}

bool Constant(const Materials::Source& M, const char* Name, float Out[4]) { return Constant(M, Hash(Name), Out); }
bool Constant(const Materials::Source& M, uint32_t H, float Out[4])
{
    if (M.Constants.empty()) return false;
    const std::vector<uint8_t>& B = M.Constants[0];
    for (size_t At = 0; At + 0x20 <= B.size(); At += 0x20)
        if (std::memcmp(B.data() + At, &H, 4) == 0)
        {
            std::memcpy(Out, B.data() + At + 0x10, 16);
            return true;
        }
    return false;
}

// The base first, then each layer over what is below it, by its vertex weight w (G, B, A) and its colour's alpha a:
// 'b' lerps by f = a w, or by f = a R with a reveal R ("v", "vl"); 't' takes the layer where f >= 0.5; 'm', and Infinite
// Warfare's "cx", multiply by lerp(1, c, w) (Infinite Warfare: by f). The normals, the reflectances and the glosses go by f,
// a layer without a specular map ("sl") bringing none. The colours are mixed squared (linear), each times its
// colorTint<k> where the shader takes it (Ghosts, Infinite Warfare, the others' "ct"). lmo_sm_l0n_r0c0nl0sl0_b1c1v1nl1sl1 and
// its like. Left out: the layer's tangent frame turned to the base's, the reflections' own envMapParms<k>.
bool Layers(const Materials::Source& M, Materials::Description& D, const Title& T)
{
    if (D.Albedo.Empty()) return false;
    std::vector<Materials::Layer> Upper;
    for (int K = 1; K <= 3; K++)
    {
        const std::string N = std::to_string(K);
        const Token Own = TokenOf(M.Techset, K);
        const auto* Color = Real(M, "colorMap" + N);
        if (Own.Op == 0 || Color == nullptr) continue;
        Materials::Layer L;
        L.UVSet = L.Weight = K;
        L.Albedo = { Color->Path, 0, false };
        const bool Multiplies = Own.Op == 'm' || Own.Has("cx");
        L.Over = Multiplies ? Blend::Multiply : Own.Op == 't' ? Blend::Test : Own.Op == 'a' ? Blend::Add : Blend::Alpha;
        L.MultiplyAlpha = Multiplies && T.Packed;
        Tint(M, "colorTint" + N, L.ColorScale);
        const bool Spec = Own.Kind('s'), Reveal = Own.Kind('v');
        const auto* Normal = Real(M, "normalMap" + N);
        if (Own.Kind('n') && Normal != nullptr) L.Normal = { Normal->Path, 0, false };
        const auto* Specular = Real(M, "specularMap" + N);
        if (T.Packed)
        {
            const auto* Cover = Real(M, "specOcclusionMap" + N);
            if (Own.Has("p") || Own.Has("pa"))   // a reflectance in the colour's alpha, the gloss and the occlusion with the normal
            {
                L.Metalness = { Color->Path, 3, false };
                if (Normal != nullptr) L.Roughness = { Normal->Path, 0, true };
                if (Own.Kind('o') && Normal != nullptr) L.Occlusion = { Normal->Path, 2, false };
                if ((Own.Has("pa") || Own.Has("v")) && Cover != nullptr) L.OpacityMap = { Cover->Path, 0, false };
                else L.Over = Multiplies ? L.Over : Blend::Cover, L.MultiplyAlpha = false;   // by the weight alone ("p")
                if (Own.Has("v") && Cover != nullptr) L.RevealMap = { Cover->Path, 1, false };
            }
            else
            {
                if (!Multiplies || Own.Has("cx")) L.MetalnessValue = Spec ? 0.04f : 0.0f;   // its own F0 map: a non-metal's
                if (Own.Has("sl") && Specular != nullptr) L.Roughness = { Specular->Path, 3, true };
                if (Own.Kind('o') && Cover != nullptr) L.Occlusion = { Cover->Path, 0, false };
            }
        }
        else if (T.SpecularReflectance)   // (its g an occlusion)
        {
            if (Spec && Specular != nullptr) L.Metalness = { Specular->Path, 0, false }, L.Roughness = { Specular->Path, 2, true };
            else if (!Multiplies) L.MetalnessValue = 0.0f;
        }
        else if (Spec && Specular != nullptr)
        {
            // Modern Warfare 2 Campaign Remastered packs some ("os": the F0, the gloss, the occlusion in r, g, b): over a
            // base packed the same way only, the texels being mixed
            const bool Packs = Own.Has("os");
            if (Packs == TokenOf(M.Techset, 0).Has("os")) L.Specular = { Specular->Path, 0, false };
            if (Packs) L.Occlusion = { Specular->Path, 2, false };
        }
        else if (!Multiplies)
            L.SpecularValue = 0.0f;
        if (!T.Packed && (Own.Has("oml") || Own.Has("om") || Own.Has("o")))
            if (const auto* O = Real(M, "occlusionMap" + N)) L.Occlusion = { O->Path, 0, false };
        if (Reveal && L.RevealMap.Empty())
            if (const auto* R = Real(M, "revealMap" + N)) L.RevealMap = { R->Path, T.Packed ? 0 : T.RevealChannel, false };
        if (float V[4]; !L.RevealMap.Empty())
        {
            if (!Constant(M, ("revealParams" + N).c_str(), V)) L.RevealMap = {};
            else if (T.RevealCurve) L.Reveal[0] = V[0], L.Reveal[1] = T.Packed ? 0.5f : V[1];
            else L.RevealSharp = V[0];
        }
        Upper.push_back(L);
    }
    if (Upper.empty()) return false;
    Materials::Layer First;
    First.Albedo = D.Albedo;
    if (T.LayersTinted && Tint(M, "colorTint", D.Color.Color)) D.Color.Whole = true;
    if (!D.Color.Empty()) First.Color = D.Color, D.Color = {};   // the base's own tint, under the others
    D.Layers = { First };
    D.Layers.insert(D.Layers.end(), Upper.begin(), Upper.end());
    D.LayersLinear = T.Linear;
    D.VertexAlpha = D.LitVertexColor = false;   // its vertices' colours are weights
    return true;
}

// opacity = a R, a the colour's alpha (Infinite Warfare: specOcclusionMap.r), R the reveal by the vertices' alpha A (1 for
// a set without vertex colours): saturate((2 A^2 - reveal) revealParams.x), or the curve; without a reveal a A
void Opacity(const Materials::Source& M, Materials::Description& D, const Title& T)
{
    const Token Base = TokenOf(M.Techset, 0);
    if (Base.Op == 0 || D.Alpha != Materials::AlphaMode::Blend || D.Additive || D.Multiply || !D.Layers.empty()) return;
    const bool Reveals = Base.Kind('v');
    const bool Packed = T.Packed && (Base.Has("p") || Base.Has("pa"));
    const auto* Cover = Packed && (Base.Has("pa") || Base.Has("v")) ? Real(M, "specOcclusionMap") : nullptr;
    const auto* Reveal = !Reveals ? nullptr : Cover != nullptr && Base.Has("v") ? Cover : Real(M, "revealMap");
    float V[4];
    if (Reveal != nullptr && Constant(M, "revealParams", V))
    {
        D.AlphaMap = {};
        D.AlphaMap.Image = { Reveal->Path, Cover == Reveal ? 1 : T.Packed ? 0 : T.RevealChannel, false };
        D.AlphaMap.Times = Cover != nullptr ? Materials::Map{ Cover->Path, 0, false } : Materials::Map{ D.Albedo.Path, 3, false };
        if (T.RevealCurve) D.AlphaMap.Fades = true, D.AlphaMap.Soft = V[0], D.AlphaMap.Ramp = T.Packed ? 0.5f : V[1];
        else D.AlphaMap.Sharp = V[0], D.AlphaMap.High = 1.0f;
        D.VertexAlpha = false;
        return;
    }
    if (Cover != nullptr) D.AlphaMap = {}, D.AlphaMap.Image = { Cover->Path, 0, false };
    else if (Packed) D.AlphaMap = {}, D.AlphaMap.Image = { D.Albedo.Path, 3, false }, D.AlphaMap.Low = -1.0f, D.AlphaMap.High = 0.0f;   // whole: its alpha is a reflectance
    if (TakesVertexColor(M.Techset)) D.VertexAlpha = true;
}

// ocean_l0n_fog_depth_ssr_displace_detail_flatdn_hdr: the waves two reads of one map (a unit normal, its height) by the
// world's xy times oceanUVAnimParms.x, the reflection of a sky of its own times the environment's response to F0
// envMapParms.x, the opacity saturate(the water crossed / depthBlendParms.x) by the vertices' alpha. Its body gives
// back no light, but for the "sdif" ones, the sun's by the colour map read at (1 - n.v)^2. Left out: the ripples of the
// second map, the waves' relief, the foam, the haze of what is under (depthBlendFogColor).
bool Ocean(const Materials::Source& M, Materials::Description& D)
{
    constexpr uint32_t Waves = 0x8CB95536, FirstUV = 0x470F6C9A, SecondUV = 0x470F6C9B, Depth = 0xE8A62BF0;
    if (M.Techset.find("_ocean_") == std::string::npos) return false;
    const auto* Map = M.BySemantic(Waves);
    float First[4], Second[4], Env[4], Through[4];
    if (Map == nullptr || !Constant(M, FirstUV, First)) return false;
    const Materials::Map Color = D.Albedo;
    Materials::Description W;
    W.Name = D.Name;
    if (M.Techset.find("_arrayatlas") != std::string::npos)
    {
        // WWII (ocean_fplus_lmap_sm_bmclust_alfog_depth_tcac_ssr_displace3d_tab_atlas_arrayatlas_foam_c): the first picture
        // of its animated waves at the UVs times oceanUVAnimParms0.xy, its body the colour map at (1 - n.v)^2 times
        // oceanOptions.z, F0 oceanSpecParams.x, whole where depth / depthBlendParms.x is 1. No foam
        float Options[4], Spec[4];
        W.Water.On = W.Water.VertexAlpha = true;
        W.Water.ByAngle = Color;
        if (Constant(M, 0xDCDC22B6, Options)) W.Water.ByAngleScale = Options[2];
        W.Water.F0 = Constant(M, 0x3ECE14FE, Spec) ? std::clamp(Spec[0], 0.02f, 0.1f) : 0.02f;
        W.Water.UVScale[0] = First[0], W.Water.UVScale[1] = First[1];
        if (Constant(M, Depth, Through) && Through[0] > 0.0f) W.Water.DepthFade = 1.0f / Through[0];
        W.Normal = D.Normal.Empty() ? Materials::Map{ Map->Path, 0, false } : D.Normal;
        W.NormalEnc = D.Normal.Empty() ? Materials::NormalEncoding::XY : D.NormalEnc;
        W.Alpha = Materials::AlphaMode::Blend;
        W.RoughnessValue = 0.1f;
        D = W;
        return true;
    }
    if (!Constant(M, SecondUV, Second)) return false;
    W.Water.On = W.Water.VertexAlpha = true;
    W.Water.F0 = Constant(M, "envMapParms", Env) ? std::clamp(Env[0], 0.02f, 0.1f) : 0.02f;
    if (M.Techset.find("_sdif") != std::string::npos) W.Water.ByAngle = Color;
    W.Water.WorldScale[0] = First[0], W.Water.WorldScale[1] = Second[0];
    W.Water.Strength = 0.5f;   // the mean of the two
    if (Constant(M, Depth, Through) && Through[0] > 0.0f) W.Water.DepthFade = 1.0f / Through[0];
    W.Normal = { Map->Path, 0, false };
    W.NormalEnc = Materials::NormalEncoding::XYZ;
    W.Alpha = Materials::AlphaMode::Blend;
    W.RoughnessValue = 0.1f;
    D = W;
    return true;
}

void DetailNormal(const Materials::Source& M, Materials::Description& D)
{
    const Token Base = TokenOf(M.Techset, 0);
    const auto* Detail = Base.Has("q") || Base.Has("ql") ? Real(M, "detailMap") : nullptr;
    float S[4];
    if (Detail == nullptr || D.Normal.Empty() || !Constant(M, "detailScale", S) || S[0] <= 0.0f || S[1] <= 0.0f) return;
    D.DetailNormal = { Detail->Path, 0, false };
    D.DetailNormal.UVScale[0] = S[0], D.DetailNormal.UVScale[1] = S[1];
}

// "_sst" (Advanced Warfare, both Remastered, WWII; lpo_sm_sst_..._l0d_t0c0n0s0om0): the colour x the sun x transmittanceColor x
// the transmission map's red x (1 + sssTransmittanceParams.w) x ((1 - v.l') / 2)^z, toward the sun behind: its peak kept, its
// narrowing left out. Infinite Warfare's "t0" (lprobe_specenv_..._abs0_t0): the light from behind x absorptionScale x
// saturate(subsurfaceParams.x), times its absorption map when the set has one
void Through(const Materials::Source& M, Materials::Description& D)
{
    constexpr uint32_t Transmission = 0xDAD98818, Absorption = 0xE103721D, Tint = 0x5525080A;
    float C[4], P[4];
    if (M.Techset.find("_sst") != std::string::npos)
    {
        const auto* Map = M.BySemantic(Transmission);
        if (Map == nullptr || !Constant(M, Tint, C)) return;
        const float K = Constant(M, 0x886FAA58, P) ? 1.0f + P[3] : 1.0f;
        D.Transmission.Image = { Map->Path, 0, false };
        for (int J = 0; J < 3; J++) D.Transmission.Color[J] = std::min(C[J] * K, 1.0f);
    }
    else if (TokenOf(M.Techset, 0).Has("t") && Constant(M, "absorptionScale", C) && Constant(M, 0x52A7FB8D, P) && P[0] > 0.0f)
    {
        if (const auto* Map = TokenOf(M.Techset, 0).Has("am") ? M.BySemantic(Absorption) : nullptr) D.Transmission.Image = { Map->Path, 1, false };   // (three colours: its green)
        else D.Transmission.Whole = true;
        for (int J = 0; J < 3; J++) D.Transmission.Color[J] = C[J] * std::min(P[0], 1.0f);
    }
}

// what the surface gives: the emissive map squared, times emissiveParams.x (Infinite Warfare: 1 to 75)
void Glow(const Materials::Source& M, Materials::Description& D)
{
    if (float E[4]; !D.Emissive.Empty()) D.EmissiveScale = Constant(M, "emissiveParams", E) && E[0] > 0.0f ? E[0] : 1.0f;
}

void Lit(const Materials::Source& M, Materials::Description& D, const Title& T)
{
    if (D.Multiply || D.Additive || D.Unlit || D.NormalOnly || Ocean(M, D)) return;
    if (Layers(M, D, T)) return;
    if (D.WeightAlpha)   // (a patch of one layer: its vertices' alpha)
    {
        D.WeightAlpha = false, D.VertexAlpha = true;
        D.AlphaMap.Image = { D.Albedo.Path, 3, false }, D.AlphaMap.Low = -1.0f, D.AlphaMap.High = 0.0f;   // its map's alpha unread
        return;
    }
    Opacity(M, D, T);
    DetailNormal(M, D);
    Glow(M, D);
    Through(M, D);
    // the colour map times the vertices' colour, on display values (both squared): the map compiler puts a world
    // material's colorTint in them
    if (TokenOf(M.Techset, 0).Op != 0 && TakesVertexColor(M.Techset)) D.LitVertexColor = true;
}

void State(const Materials::Source& M, Materials::Description& D)
{
    const auto Has = [&M](const char* Part) { return M.Techset.find(Part) != std::string::npos; };
    if (Has("distortion"))   // its colour map, a normal map, offsets the screen behind it and is no colour
    {
        if (!D.Albedo.Empty()) D.Normal = D.Albedo, D.Decal = true;
        return;
    }
    // rain's ripples (wc_raindrop_sm_v0_cprm, raindrop_lm_l0n_fog_cprm_v0): the colour map holds two slope pairs, never
    // read as a colour; the film shows rippleDiffuse (black) by a tenth, the moving rings more: its normals alone
    if (Has("raindrop"))
    {
        D.NormalOnly = D.Decal = true, D.Alpha = Materials::AlphaMode::Blend;
        return;
    }
    if (M.LiesOnOthers && D.Alpha != Materials::AlphaMode::Cutout) D.Decal = true;
    if (M.MultipliesTarget)
    {
        // lerp(1, c v, A), v and A the vertices' colour and alpha; the portals (distfalloff) write 0.5 near them over
        // a blend that doubles it: no change
        D.Multiply = D.Decal = true;
        D.MultiplyFades = !Has("distfalloff");
        return;
    }
    const bool Unlit = Has("unlit");
    // "cso": the colour times hdrColorParms.x (its .y, 0 in all but the skies, added); light as the sun and the lamps are.
    // The others' colour is that light itself (Infinite Warfare: times its colorTint, up to 75)
    if (float H[4]; Unlit || M.AddsTarget) D.UnlitLight = Constant(M, "hdrColorParms", H) && H[0] > 0.0f ? H[0] : 1.0f;
    // a lit surface added to one it shares its patch with ("*a71n_72dn", colour times its weight, over "*r71n_72dn", its
    // colour times the rest): the lit surface over the other, by its weight
    if (M.AddsTarget && TokenOf(M.Techset, 0).Op == 'r')
    {
        D.Alpha = Materials::AlphaMode::Blend, D.Decal = true;
        D.WeightAlpha = true;
        return;
    }
    if (M.AddsTarget || (M.BlendsTarget && Unlit && Has("_add_")))   // (Infinite Warfare's adds: ONE, 1 - an alpha of 0)
    {
        D.Additive = true, D.Alpha = Materials::AlphaMode::Blend;
        return;
    }
    if (M.BlendsTarget && D.Layers.empty()) D.Alpha = Materials::AlphaMode::Blend;
    if (!Unlit) return;
    D.Unlit = true;
    if (TakesVertexColor(M.Techset)) D.UnlitVertexColor = true, D.VertexAlpha = D.Alpha == Materials::AlphaMode::Blend;
    if (D.Alpha == Materials::AlphaMode::Auto && !Has("_ct_") && !Has("_atest_")) D.Alpha = Materials::AlphaMode::Opaque;
    else if (D.Alpha != Materials::AlphaMode::Blend) D.Alpha = Materials::AlphaMode::Cutout;
}
}
