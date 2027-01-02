#pragma once

#include "LayerStack.h"
#include "ByteView.h"
#include "NormalSlope.h"

// One material description for every game: which file is the colour, normal, roughness or gloss,
// occlusion, specular or metalness, emission, transmission, which channel holds each value, and the
// alpha mode.
// Written beside a model as <model>.materials.json.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>


namespace Materials
{
    enum class AlphaMode
    {
        Opaque,
        Cutout,  // alpha tested at AlphaCutoff (alpha to coverage under MSAA)
        Blend,   // alpha blended
        Auto,    // cutout when the colour map's alpha is used, else opaque (decided on load)
    };

    // XY: x in r, y in g, z rebuilt. AG: x in a, y in g (DXT5nm). XYZ: all three. Oct: the "nog" of
    // Infinite Warfare to Black Ops 7, a hemi-octahedral pair turned 45 degrees: u in g, v in a,
    // x = (u + v) / 2, y = (u - v) / 2, z = 1 - |x| - |y|. Measured 2026-12-13 (C:\tmp\nog-test): the
    // texels fill the square up to r 1.41 on the diagonals (a plain pair stops at 1), and this
    // decoding leaves the least curl in the normals of IW, MW2019, MWIII, Vanguard, BO6 and BO7.
    // Slope: two slopes, the normal normalize(sx, sy, 1) (NormalSlope.h, Description::Slope: CoD2
    // to Ghosts as stored, "patchnormals" off; on, their files are written XYZ).
    enum class NormalEncoding { XY, AG, XYZ, Oct, Slope };

    // A texel's normal (x, y, z unit, z >= 0, y as the game stores it) from its rgba bytes; S: a
    // Slope encoding's channels, scale and bias
    inline void DecodeNormal(NormalEncoding Enc, const NormalSlope::Params& S, const uint8_t* P, float& X, float& Y, float& Z)
    {
        if (Enc == NormalEncoding::Slope)
        {
            NormalSlope::Unit(S, P[S.Channel[0] & 3] / 255.0f, P[S.Channel[1] & 3] / 255.0f, X, Y, Z);
            return;
        }
        if (Enc == NormalEncoding::Oct)
        {
            const float U = P[1] / 127.5f - 1.0f, V = P[3] / 127.5f - 1.0f;
            X = (U + V) * 0.5f, Y = (U - V) * 0.5f;
            Z = std::max(0.0f, 1.0f - std::abs(X) - std::abs(Y));
            const float L = std::sqrt(X * X + Y * Y + Z * Z);
            if (L > 0.0f) X /= L, Y /= L, Z /= L;
            return;
        }
        X = (Enc == NormalEncoding::AG ? P[3] : P[0]) / 127.5f - 1.0f;
        Y = P[1] / 127.5f - 1.0f;
        Z = Enc == NormalEncoding::XYZ ? P[2] / 127.5f - 1.0f : std::sqrt(std::max(0.0f, 1.0f - X * X - Y * Y));
    }
    // a normal component (-1..1) as a byte
    inline uint8_t NormalByte(float C) { return (uint8_t)std::clamp(std::lround((C + 1.0f) * 127.5f), 0L, 255L); }
    // its name in a sidecar ("normal": {"encoding": ...})
    inline const char* NormalEncodingName(NormalEncoding E)
    {
        return E == NormalEncoding::AG ? "ag" : E == NormalEncoding::XYZ ? "xyz" : E == NormalEncoding::Oct ? "oct" : E == NormalEncoding::Slope ? "slope" : "xy";
    }

    // A texture file (relative to the model file) and the channel holding the value (0..3 = rgba;
    // colour maps use rgb). Invert: the value is 1 - sample (a gloss map read as roughness). It is
    // sampled at uv' = (R(UVRotation) (uv - 0.5) + 0.5) * UVScale, the mesh's own UVs by default.
    struct Map
    {
        std::string Path;
        int Channel = 0;
        bool Invert = false;
        float UVScale[2] = { 1, 1 };
        float UVRotation = 0.0f;        // radians
        // a normal map whose file holds its Z in blue: the mean variance the game's image has there (NormalVariance),
        // set as the sidecar is written; < 0: none, the file's blue is the variance
        float Variance = -1.0f;
        bool Empty() const { return Path.empty(); }
    };

    // How the variance of the normals under a texel, v = min((Base blue)^2 / 3, 1), blue the normal map's, roughens a
    // surface or a layer: v (1 - Damp) + Damp, joined by the detail normal's Detail min(blue^2 / 3, 1): V their sum,
    // or their maximum (Max). Gloss: 2^-g' = 2^-g + V, so roughness'^4 = 2 q / (1 + 2 q), q = r^4 / (2 (1 - r^4)) + V
    // (Black Ops III and 4). Roughness: m'^4 = m^4 + (u^3 - u) / (6 u^2 - 2), u = 1 + V, m the map before
    // RoughnessRange, or before Range without a map (Cold War).
    struct NormalVariance
    {
        enum class Model { None, Gloss, Roughness };
        Model How = Model::None;
        float Base = 1.0f, Damp = 0.0f, Detail = 0.0f, Range[2] = { -1.0f, -1.0f };
        bool Max = false;
        bool Empty() const { return How == Model::None; }
    };

    // A colour gradient looked up by the mesh's first UV set: albedo.rgb *= G(U, v), where
    // v = saturate(uv.y + OffsetScale * (2 * Offset[channel] - 1)) and G is Image.rgb (Rgb) or
    // Image[channel] * Color. Color is linear.
    struct Gradient
    {
        Map Image;
        bool Rgb = true;
        float U = 0.5f;
        Map Offset;
        float OffsetScale = 0.0f;
        float Color[3] = { 1, 1, 1 };
        bool Empty() const { return Image.Empty(); }
    };

    // A colour mixed in by a mask: albedo.rgb *= lerp(1, Color, Mask[channel]). Color is linear.
    // Whole: no mask, the colour everywhere (the sidecar's "color_tint" without a "mask").
    // SoftLight: lerp(albedo, soft(albedo, Color), Mask), soft and Branch ObjectColor's
    struct ColorTint
    {
        Map Mask;
        float Color[3] = { 1, 1, 1 };
        bool Whole = false;
        bool Diffuse = false;   // the diffuse colour's alone: not where the colour's alpha (a linear reflectance) is a metal's
        bool SoftLight = false, Branch = false;
        bool Empty() const { return Mask.Empty() && !Whole; }
    };

    // An object's own colour b under a tiled detail c, both linear, the material's albedo (tinted) the detail
    // unless Over (then Image is the detail, over the albedo). Multiply: c b (Amount: c lerp(1, b, Amount));
    // SoftLight: lerp(b, s, Amount), s = (1 - 2 c) b^2 + 2 c b, or, with Branch and where c's mean is over
    // 0.5, max(2 c - 1, 0) sqrt(b) + 2 b (1 - c).
    struct ObjectColor
    {
        enum class Mode { Multiply, SoftLight };
        Map Image;
        Mode How = Mode::Multiply;
        bool Branch = false, Over = false;
        bool TintAfter = false;         // the material's colour tint covers the result, not the albedo alone
        float Amount = 1.0f;
        int Layers = 0;                 // over the first layers alone, the others laid on the result (0: all)
        bool Empty() const { return Image.Empty(); }
    };

    // A tree canopy's own light, as World at War's to Black Ops II's shaders give it to a placed model's
    // leaves (their treeCanopy* constants): by the normal N' = normalize(lerp(N, P, Bend)), P the vertex's
    // direction from Up inches under the model's origin; the level's light toward N', no less than Floor,
    // times O = lerp(1, the vertex's alpha, Occlusion); the sun, where the game adds it to that light,
    // SunScale sat(N'.L) + SunBias (OccludesSun: times O too). Scatter (Black Ops II's; none: white, one
    // side lit): a lamp lights both sides, |N'.L|, times lerp(Scatter, 1, (1 -+ N'.V) / 2) seen from its own side, or
    // from the other
    struct CanopyLight
    {
        bool On = false, OccludesSun = false;
        float Bend = 0, Up = 0, Occlusion = 0, Floor = 0, SunScale = 1, SunBias = 0;
        float Scatter[3] = { -1, -1, -1 };
        // Black Ops: the grid's sun x lerp(this, 1, 0.5 + 0.5 sign(N'.v) sqrt|N'.v|), v to the eye
        float SunThrough[3] = { -1, -1, -1 };
    };

    // Light passing through a thin surface from behind (a leaf, a pod's shell): what comes out on
    // the viewer's side is the light reaching the far side times albedo.rgb * Color * Image[channel]
    // (Invert: the map is a thickness, 1 - sample). Color is linear. Power: the albedo's (a tree's leaves:
    // its square root; 0: not times it; Hue: then times it over its brightest channel). Whole: no map, the same
    // everywhere. Srgb: the map is read as a colour.
    struct Backlight
    {
        Map Image;
        float Color[3] = { 1, 1, 1 }, Power = 1.0f;
        bool Whole = false, Srgb = false, Hue = false;
        bool Empty() const { return Image.Empty() && !Whole; }
    };

    // A pane of glass over what lies behind it, as Treyarch's glass shaders write it: its opacity a (Opacity, < 0:
    // the colour map's alpha) carried to 1 at a grazing view, a' = a + (1 - a)(1 - n.v)^3.4; its body's
    // colour lit times a' (HasBody: Body in place of the colour map's), the frame behind times (1 - a') T, its
    // reflection whole. T: 1, or a thick pane's 1 + a' (Transmit e^(-Absorb thickness / n.v) - 1),
    // Thickness[channel] the thickness (Thick; no map: 1).
    struct GlassPane
    {
        bool On = false, HasBody = false, Thick = false;
        float Opacity = -1.0f, Body[3] = { 0, 0, 0 }, Absorb[3] = { 0, 0, 0 }, Transmit = 1.0f;
        Map Thickness;
    };

    // A map that sets the alpha in place of the colour map's: alpha = saturate((Image[channel] at
    // uv * UVScale - Low) / (High - Low)) (a reveal map's soft edge). Fades: Low and High are a vertex's of
    // alpha 1, and move with its alpha V along Darkening's curve (Soft, Ramp).
    struct Opacity
    {
        Map Image;
        float Low = 0.0f, High = 1.0f;
        float UVScale[2] = { 1, 1 }, UVOffset[2] = { 0, 0 }, UVRotation = 0.0f;   // Map's turn and scale, then + UVOffset
        bool Fades = false;
        float Soft = 0.0f, Ramp = 1.0f;
        // > 0: the reveal is saturate((2 V^2 - Image[channel]) Sharp) in its place (the Infinity Ward engine
        // since Advanced Warfare). Times: the alpha is the reveal times this map's channel too
        float Sharp = 0.0f;
        Map Times;
        bool Empty() const { return Image.Empty(); }
    };

    // What a NormalOnly decal does to the colour under it: times lerp(1, Color, w), w the cover of the
    // reveal map v (Image at uv * UVScale + UVOffset) by the vertex alpha V (Black Ops 4, Cold War):
    // a = saturate(0.998 V + 0.001), w = saturate((v - lo) / (hi - lo)), lo = saturate(1 - a - Soft a^Ramp),
    // hi = saturate(1 - a + Soft (1 - a)^Ramp)
    struct Darkening
    {
        Map Image;
        float Color[3] = { 1, 1, 1 };   // linear
        float Soft = 0.0f, Ramp = 1.0f;
        float UVScale[2] = { 1, 1 }, UVOffset[2] = { 0, 0 };
        bool Empty() const { return Image.Empty(); }
    };

    // One surface layer. Its maps are sampled at uv' = (R(UVRotation) * (uv - 0.5) + 0.5) * UVScale;
    // its colour is tinted by its own alpha (rgb *= lerp(1, Tint, a)); its normal is a detail
    // normal whose xy, times NormalScale, add to the base normal's. A layer after the first covers
    // the result below it by lerp with Mask[channel], sampled at uv * MaskUVScale.
    struct Layer
    {
        Map Albedo, Normal, Roughness, Mask;
        float NormalScale = 1.0f;
        float RoughnessValue = -1.0f;   // < 0: none (the material's own roughness)
        float RoughnessRange[2] = { -1.0f, -1.0f };   // as Description::RoughnessRange
        NormalVariance Variance;        // Base of the material's normal map, Detail of the layer's; empty: none
        float GlossRange[2] = { -1.0f, -1.0f };       // as Description::GlossRange (bias 2)
        float UVScale[2] = { 1, 1 }, MaskUVScale[2] = { 1, 1 };
        float UVRotation = 0.0f;        // radians
        float Tint[3] = { 1, 1, 1 };    // linear
        ColorTint Color;                // its own colour's, its mask sampled as its Albedo; empty: none
        // the mask's levels: saturate((m - [0]) / ([1] - [0])) * ([3] - [2]) + [2]
        float MaskLevels[4] = { 0, 1, 0, 1 };
        // the mesh's UV set its maps sample (k: TEXCOORD_k, Cast u<k>); 0 the first
        int UVSet = 0;
        // drawn over the layers below by the vertex's layer weight (MapScene's LayerWeights: 0 R, 1 G,
        // 2 B, 3 A; Surface::MoreWeights, a composite of more than four layers: 4 to 7 its R, G, B,
        // A, "r1" to "a1" in the sidecar) in place of a mask; -1 none
        int Weight = -1;
        // How it covers the layers below (the sidecar's "blend", omitted for Lerp), w its Weight or
        // Mask, c and a its colour and alpha, all before the colour's gamma (Black Ops' layered
        // shaders, "<op><k>c<k>" in the technique set): Lerp lerp(below, c, w); Alpha ("b")
        // lerp(below, c, a w); Multiply ("m") below * lerp(1, c, w); Test ("t") c where a w >= 0.5;
        // Add ("a") below + c a w; Cover ("b" whose alpha is a gloss) lerp(below, c, w)
        // A Lerp layer with a Mask and VertexAlpha: w the mask times the vertices' alpha V, or with a Reveal
        // {k, e} the curve below, a the mask and w = saturate(0.998 V + 0.001) (Black Ops 4, Cold War)
        enum class Blend { Lerp, Alpha, Multiply, Test, Add, Cover };
        Blend Over = Blend::Lerp;
        // Alpha's cover in place of a w, {k, e} (Black Ops II's alphaRevealParms; k 0: none): the layer
        // appears where its alpha is highest first, saturate((a - lo) / (hi - lo)),
        // lo = saturate(1 - w - k w^e), hi = saturate(1 - w + k (1 - w)^e)
        float Reveal[2] = { 0, 0 };
        // its opacity a in place of its colour's alpha; the map its Reveal is read of, its cover then a times
        // the reveal: Reveal's curve, or RevealSharp k: saturate((2 w^2 - v) k). MultiplyAlpha: Multiply's w is a w
        Map OpacityMap, RevealMap;
        float RevealSharp = 0.0f;
        bool MultiplyAlpha = false;
        // its own reflectance (as the material's MetalEnc), else MetalnessValue (< 0: the material's stays) by the same
        // cover; a "blend" layer's Roughness covers the material's before its gloss curve
        Map Metalness;
        float MetalnessValue = -1.0f;
        float SpecularValue = -1.0f;   // without a Specular map: the texel its cover puts in place of the material's (< 0: none)
        // a "blend" layer's maps at uv * UVScale + UVOffset, its cover times WeightValue (a screen's)
        // (a Lerp layer's too, after its turn; MaskUVOffset, MaskUVRotation its Mask's)
        float UVOffset[2] = { 0, 0 }, WeightValue = 1.0f;
        float MaskUVOffset[2] = { 0, 0 }, MaskUVRotation = 0.0f;
        // its cover also times a map's channel to a power, on the mesh's UVs (two-tile rocks, embers);
        // its colour times ColorScale (before the colour's gamma) and, when set, another map's channel
        bool VertexAlpha = false;   // its cover times the vertex colour's alpha too
        char VertexChannel = 'a';   // or, for a Lerp layer, times this channel of the vertex colour, linear (Black Ops III's flags: r)
        Map WeightMap, ColorMap;
        float WeightGamma = 1.0f, ColorScale[3] = { 1, 1, 1 };
        // Black Ops' composites: its specular map, and its Normal, cover the material's own (as
        // stored, before decoding) by the same cover as its colour: lerp by a w (Alpha, Add), w
        // (Lerp, Multiply), a w >= 0.5 (Test); not a detail normal
        Map Specular;
        // Specular is a metal's mask, and what it reflects (Description::SpecularMetal)
        bool SpecularMetal = false;
        float SpecularTint[3] = { 1, 1, 1 };
        // its own occlusion, covering the material's by the same cover; none: it covers it by 1
        // (Black Ops: a channel of Specular, when that map packs it)
        Map Occlusion;
    };

    // A water surface, drawn from its shader's constants rather than a colour map: its own colour
    // (linear, Color at a grazing view, Facing seen straight down) unless an Albedo draws it, its
    // Fresnel reflection at normal incidence, its opacity and how its waves (the Normal) repeat:
    // by the world position in each of WorldScale (repeats per game inch, 0 none; their slopes,
    // times Strength, added), or by the UVs times UVScale, then turned by UVTurn (degrees); the slope
    // drawn is slope * SlopeScale + SlopeBias.
    // With an Environment (a panorama of what the water reflects, its texels as stored), what is drawn is
    //   colour = e (body (1 - F) + R) + (1 - e) Far, R = texel^2 Reflect F (x ReflectMap), or R added
    //   unlit (ReflectLit false: the colour takes the baked light, the reflection does not),
    //   F = F0 + (1 - F0)(1 - n.v)^5, or Fresnel false: F = 1 over the whole body, e = exp(-min(1, distance FarFade)).
    // With a HorizonFade, texel^2 is first lerp(Horizon, texel^2, min(1, 2^(HorizonFade[0] distance + HorizonFade[1]))).
    // Its opacity: Opacity (x the vertex alpha, the albedo's alpha, the OpacityMap's: step(v > Cut)
    // (Scale v + Bias)) x the fade by the depth d of water the view crosses (game inches):
    // saturate(DepthFade d), or DepthCurve: 1 - 2^(-DepthFade d).
    struct WaterSurface
    {
        bool On = false;
        float Color[3] = { 0, 0, 0 }, Facing[3] = { 0, 0, 0 };
        float F0 = 0.02f, Opacity = 1.0f;
        bool VertexAlpha = false;   // the opacity times the vertex colour's alpha (a shore's fade)
        float WorldScale[2] = { 0, 0 };
        float Strength = 1.0f, UVScale[2] = { 1, 1 }, UVTurn = 0.0f;
        float SlopeScale[2] = { 1, 1 }, SlopeBias[2] = { 0, 0 };
        float Far[3] = { 0, 0, 0 }, FarFade = 0.0f;
        Map Environment, ReflectMap;
        Map FacingMap;              // the Albedo is what is seen at a grazing view, this straight down (read as it is)
        float BodyScale = 1.0f;     // both times this
        float Reflect[3] = { 1, 1, 1 };
        float Horizon[3] = { 0, 0, 0 }, HorizonFade[2] = { 0, 0 };   // the fade's slope per game inch, 0: none
        bool ReflectLit = false, Fresnel = true;
        // what it reflects without a panorama: Sky where the reflected ray r leaves its plane by |r.z| > 0.2,
        // Ground where it grazes (World at War; display values made linear)
        bool TwoColors = false;
        float Sky[3] = { 0, 0, 0 }, Ground[3] = { 0, 0, 0 };
        // how much it reflects, in place of F0 + (1 - F0)(1 - n.v)^5: 1 saturate(x + y 2^(z n.v)) (World at
        // War), 2 saturate(lerp(x, y, (1 - n.v)^z)) (Call of Duty 4)
        int FalloffKind = 0;
        float Falloff[3] = { 0, 0, 0 };
        Map ByAngle;                // its body's colour, a strip read at u = (1 - n.v)^2, squared (the Infinity Ward seas)
        float ByAngleScale = 1.0f;  // that colour times this (WWII's seas: 0.2 to 0.45)
        bool VertexColor = false;   // its body is the vertices' colour, whole where their alpha is 1 (a sea)
        float DepthFade = 0.0f;     // per game inch, 0: none
        bool DepthCurve = false;
        bool AlbedoAlpha = false;
        Map OpacityMap;
        float OpacityScale = 1.0f, OpacityBias = 0.0f, OpacityCut = -1.0f;
        bool Unlit = false;         // its colour is drawn as it is (linear)
        // light added to what is under it: the albedo squared. Atlas: an animation's cells (columns, rows),
        // its first one drawn, as the shader samples a padded cell: ((frac(uv') - 0.5) / 2 + 0.5) / Atlas
        bool Additive = false;
        float Atlas[2] = { 0, 0 };
        // Treyarch's since Black Ops III. Ramp: what a depth d of water (game inches, 1 / DepthFade at most)
        // lets through, its rgb, and how much of the body's colour it shows, its a, at u = log2(2 d + 1) / 12.
        // The body's colour: View, at u = n.v (rgb and a), else the albedo times Tint (rgba).
        Map Ramp, View;
        float Tint[4] = { 1, 1, 1, 1 };
        // the waves times (FlowScale[0] + FlowScale[1] * |2 Flow.rg - 1|)
        Map Flow;
        float FlowScale[2] = { 1, 0 };
        // a sea and its shore, opaque (Black Ops III). Control: r from shallow to deep, g how much of the bed (the
        // albedo, at uv * BedScale.xy + BedScale.zw) shows in place of the water. The water's colour goes from
        // Scatter to Body by F0 + (1 - F0)(1 - n.v)^5, [0] shallow, [1] deep; Mirror: what it reflects, at any angle
        Map Control;
        float Body[2][3] = {}, Scatter[2][3] = {}, BedScale[4] = { 1, 1, 0, 0 }, Mirror = 0.0f;
        // an open sea (Black Ops 4, Cold War): no colour of its own, the level's water seen through its depth, at most
        // SeaDepth game inches (the scene's extras.sea: what it absorbs and scatters)
        bool Sea = false;
        float SeaDepth = 1500.0f;
        // the waves laid on the world, Waves[0] the normal map's and, when WavesHi is set, [1] and [2] that
        // map's, their slopes times HiSlope[0] + HiSlope[1]: {scale x, y, c, s}: uv = (sx x c - sy y s, sx x s + sy y c),
        // c and s the first's; the slopes along that frame. Waves[0][0] = 0: by the UVs
        float Waves[3][4] = {}, HiSlope[2] = { 0, 0 };
        Map WavesHi;
    };

    // A second colour covering the upward faces (snow on crates and rocks): its colour map, laid by
    // the world position xy times TileScale (repeats per game inch), over the material's own by
    // t = saturate(Amplitude (sqrt(x^0.1353 (1 - (1 - x)^7.389)) - 0.5) + 0.5), x = saturate(the world
    // normal's z + (2 a - 1) Noise + Phase), a the map's alpha at the UVs times NoiseUVScale.
    struct TopCover
    {
        Map Albedo;
        float Gamma = 0.0f;   // as AlbedoGamma
        float TileScale[2] = { 1, 1 }, NoiseUVScale = 1.0f, Noise = 0.0f, Phase = 0.0f, Amplitude = 1.0f;
        bool Empty() const { return Albedo.Empty(); }
    };

    // A level-wide cover (moss, snow, dust: Black Ops III's volume_weathergrime) on what faces one way: its colour
    // times Tint, gloss (GlossRange) and normal over the material's own by
    // w = BreakUp[channel] saturate((saturate(N . Direction)^Harshness - Threshold) / max(1 - Threshold, 0.0001)),
    // N the bumped world normal. Linear; the maps at Map's placement.
    struct WeatherCover
    {
        Map Albedo, Roughness, Normal, BreakUp;
        float Tint[3] = { 1, 1, 1 }, Direction[3] = { 0, 0, 1 };
        float Threshold = 0.0f, Harshness = 1.0f, GlossRange[2] = { -1.0f, -1.0f }, NormalStrength = 1.0f;
        bool Empty() const { return Albedo.Empty() || BreakUp.Empty(); }
    };

    // The material as the Black Ops III Mod Tools' own: its game's material type (materialType, a techsetdef of
    // the tools), the image each of its slots names and its other fields, none of them guessed (Black Ops III:
    // Games/T7/ToolsMaterial.h). The GDT writes it as it is (MaterialGdt.h)
    struct ToolsMaterial
    {
        struct Slot { std::string Field; Map Image; std::string Semantic; };   // colorMap01, its file, image.gdf's semantic
        std::string Type, Category;      // Type empty: none
        bool Decal = false;              // the type lies on what it marks
        std::vector<Slot> Slots;
        std::vector<std::pair<std::string, std::string>> Values;
        bool Empty() const { return Type.empty(); }
    };

    struct Description
    {
        std::string Name;
        WaterSurface Water;
        WeatherCover Weather;           // empty: none
        TopCover Cover;                 // empty: none
        Gradient Tint;                  // empty: none
        ColorTint Color;                // empty: none (applied before Tint)
        ObjectColor Object;             // empty: none (applied after them)
        std::vector<Layer> Layers;      // when set, the colour (and roughness) is theirs; Normal is the base
        bool LayersLinear = false;      // "blend" layers mixed after the colours' gamma, not before
        LayerStack Stack;               // empty: none (LayerStack.h)
        Map Albedo;                     // sRGB colour, alpha in a
        // the colour map's encoding when it is not sRGB: 2.0 for Black Ops and BO2's (Treyarch's
        // BO3 ports of the same textures are srgb((c/255)^2), measured on their Zombies Chronicles)
        float AlbedoGamma = 0.0f;
        // the colour map at uv * AlbedoUVScale + AlbedoUVOffset (a flipbook's first cell), its colour
        // times its alpha when AlbedoTimesAlpha (Black Ops II's screens), before the gamma
        float AlbedoUVScale[2] = { 1, 1 }, AlbedoUVOffset[2] = { 0, 0 };
        bool AlbedoTimesAlpha = false;
        // the alpha from the layers: sqrt(saturate(the colour map's a * LayersAlpha + the upper
        // layers' covers)); -1: the colour map's own
        float LayersAlpha = -1.0f;
        // drawn over the surface it lies on, by its game's sort key (Black Ops: 9..29, its stains,
        // puddles and nets): coplanar with that surface, drawn as an opaque one they flicker
        bool Decal = false;
        // the opacity times the vertex colour's alpha (Call of Duty 1 and 2: snow, mud, grass over one another)
        bool VertexAlpha = false;
        // the opacity is the first layer's own weight (MapScene's LayerWeights, R): a composite drawn over another
        // that covers the rest (Ghosts' "*a71n_72dn" over its "*r71n_72dn")
        bool WeightAlpha = false;
        // the opacity to this power, last (Black Ops and II's blended sets write its square root)
        float AlphaPower = 1.0f;
        // World at War's reflection: the probe's texel times the specular map's times x + y 2^(z |n.v|)
        // (envMapParms), display values; y < 0 and x < 0: another game's
        float Reflect[3] = { -1, -1, 0 };
        CanopyLight Canopy;
        // the game gives it no highlight and no reflection (Call of Duty 1 and 2: no specular map; Black
        // Ops II's lit sets without a specular map or a gloss)
        bool Matte = false;
        // a decal whose shader writes no colour: it changes the normals (and the gloss) of what lies under it
        bool NormalOnly = false;
        Darkening Darken;               // empty: none known
        // the colour multiplies what lies under it (a grime decal, a multiply layer: white leaves
        // it as it is), alpha unused
        bool Multiply = false;
        // that multiply layer fades by its vertices' alpha a: lerp(1, its colour times theirs, a)
        bool MultiplyFades = false;
        // the multiply layer's fade is on display values, its map's alpha unread (Call of Duty 2's)
        bool MultiplyDisplay = false;
        // the multiply layer read in Black Ops II's shaders, on what the frame holds (the square
        // root of the light): 1 lerp(1, c v, a), c and v its colour and its vertices', a the product of
        // their alphas; 2 (c v)^2, alpha unread; 0 not one
        int MultiplyFrame = 0;
        // the colour times its alpha is added to what lies behind it, unlit (god rays, dust, glows)
        bool Additive = false;
        // that colour is lit as the surface under it (its lightmap), its alpha unread, and added on
        // display values (Call of Duty 2's light stains and snow)
        bool AdditiveLit = false;
        // an additive colour added on display values, unlit (Black Ops II's); Solid: its alpha unread
        bool AdditiveDisplay = false, AdditiveSolid = false;
        // an additive card's colour times f lerp(End, Begin, f), f = saturate((n.v)^2 Scale + Bias), display
        // values (World at War's god rays: falloffParms.zw, falloffBeginColor, falloffEndColor); Scale 0: none
        struct { float Scale = 0, Bias = 0, Begin[3] = { 1, 1, 1 }, End[3] = { 1, 1, 1 }; } FacingFade;
        // a lit colour is the colour map's times the vertices', on display values (Call of Duty 4's)
        bool LitVertexColor = false;
        bool VertexColorLinear = false;   // times the vertices' as they are, on the linear colour (WWII's)
        // the colour is drawn as it is, no light nor shadow on it (a backdrop's cloud card)
        bool Unlit = false;
        // an unlit or additive colour's light in a map: the colour (times the vertices' when
        // UnlitVertexColor) times UnlitScale, in the baked light's unit, or when UnlitDisplay > 0 the
        // colour times it is the square of what the game writes to the frame, past the exposure
        bool UnlitVertexColor = false;
        float UnlitScale = 1.0f, UnlitDisplay = 0.0f;
        // > 0: that colour (an unlit or additive one's) times this is light in the unit of the game's sun and lamps
        // (MapScene::LampUnit), the import script's to turn into the scene's
        float UnlitLight = 0.0f;
        // added to the colour on display values: colour + (texel - 0.5), its texture at uv * DetailScale
        Map Detail;
        float DetailScale[2] = { 1, 1 };
        // the specular map's highlight is the sun's alone, its colour added on display values, its
        // width read in the map's alpha (Call of Duty 2's lib/phong.hlsl)
        bool SunHighlight = false;
        Map Normal;
        NormalEncoding NormalEnc = NormalEncoding::XY;
        NormalSlope::Params Slope = NormalSlope::IwDxt5nm;   // NormalEnc Slope: x and y's channels, scale and bias
        bool NormalFlipY = false;
        Map Roughness;
        Map Metalness;                  // metal workflow
        // How the metalness map reads. Linear: metal = value, a non-metal's F0 0.04. Reflectance
        // (WWII's specular map r, read off its pixel shaders): v = value^2, metal = saturate((v -
        // 0.1) / 0.9), F0 = metal * albedo + min(v, 0.1), the diffuse albedo * (1 - metal).
        // ReflectanceLinear: the same with v = value (Infinite Warfare's colour alpha, Drobot,
        // "Rendering of Call of Duty: Infinite Warfare", 2017, slides 109-111; measured to Black
        // Ops 7: dielectric 8-12 of 255, metal ~250). FromReflectance below.
        enum class MetalEncoding { Linear, Reflectance, ReflectanceLinear };
        MetalEncoding MetalEnc = MetalEncoding::Linear;
        // the reflectance is the map's value * [0] + [1] (Modern Warfare 2019 on: a colour map's alpha has
        // its range; [10/255, 0] under a colour map without an alpha, a non-metal)
        float ReflectanceRange[2] = { 1.0f, 0.0f };
        bool HasReflectanceRange() const { return ReflectanceRange[0] != 1.0f || ReflectanceRange[1] != 0.0f; }
        Map Specular;                   // sRGB F0 colour, used when Metalness is empty
        // the specular map's encoding when it is not sRGB: 2.0 where the game's shaders square its
        // sample (MW2, MW3, CoD Online, Black Ops, BO2, Ghosts), the value map^2
        float SpecularGamma = 0.0f;
        // A pre-PBR specular map (reflection colour, not F0): F0 = map * SpecularScale, the colour
        // kept whole instead of what the reflection takes from it.
        bool LegacySpecular = false;
        float SpecularScale = 1.0f;     // a reflectance that is not legacy may have one too (Ghosts)
        // The specular map is an intensity (a mask) the material's tint colours: F0 = SpecularTint *
        // map[channel] (Black Ops III's advanced techniques: lit_advanced, the micro tile blends'),
        // SpecularTint linear. False: the map is the F0 colour itself.
        bool SpecularMask = false;
        float SpecularTint[3] = { 1, 1, 1 };
        // That mask m is a metal's: the diffuse is the albedo times 1 - m, F0 = lerp(0.04, SpecularTint, m)
        // (Treyarch's gbuffer shaders). False: only F0 = SpecularTint * m is drawn
        bool SpecularMetal = false;
        // The gloss (a roughness map read inverted) the map's 0..1 spans, on Black Ops III's 0..17
        // scale (its glossRange: min, max; log2 of the specular power, as its gbuffer shader reads
        // it): the material's constants (BO3, BO4), else the power the game's lit shaders take of
        // the gloss (pre-PBR exp2(13 g) Black Ops; the IW games' Phong exp2(9.3775 g) + 7 as the Blinn
        // power 4 (exp2(9.3775 g) + 7): 2..11.3775, bias 30; AW, MWR exp2(16 g); WWII 17 for its
        // exp2(18 g)). A roughness map not inverted with a range: its gloss is 1 - the sample (Black
        // Ops' specular alpha, RoughnessFromSample). GlossRange[0] < 0: not known (the full range)
        float GlossRange[2] = { -1.0f, -1.0f };
        // The rest of the game's curve, read in its lit shaders (RoughnessFromGloss): GGX alpha^2 =
        // 2 / (p + GlossBias) (WWII 1, the IW games 30, the others 2); GlossSqrt: the map stores
        // 1 - (1 - g)^2, the shader takes g = 1 - sqrt(1 - stored) (Infinite Warfare, Modern Warfare 2019)
        float GlossBias = 2.0f;
        bool GlossSqrt = false;
        // > 0: it mirrors its cube by this one reflectance, and shows no light's highlight (a wet film)
        // unless FilmHighlight (water running over a surface)
        float FilmF0 = 0.0f;
        bool FilmHighlight = false;
        // the roughness a roughness map's 0..1 spans, linearly (Cold War's perceptualRoughnessRange); [0] < 0: the map's.
        // An inverted map's (a gloss g): what 1 - g spans (GlossSpan)
        float RoughnessRange[2] = { -1.0f, -1.0f };
        Map Occlusion;
        // the occlusion is saturate(map^OcclusionGamma + OcclusionBias)
        float OcclusionGamma = 1.0f, OcclusionBias = 0.0f;
        bool OcclusionReflections = false;   // it darkens what the surface reflects, not its diffuse colour
        // the normal map at uv * NormalUVScale + NormalUVOffset, its slopes times NormalStrength
        float NormalUVScale[2] = { 1, 1 }, NormalUVOffset[2] = { 0, 0 }, NormalStrength = 1.0f;
        // a tiled normal map whose slopes, times its strength, add to the normal map's (encoded as it is)
        Map DetailNormal;
        float DetailNormalStrength = 1.0f;
        NormalVariance Variance;        // Detail of the detail normal; empty: none
        Map Emissive;                   // sRGB colour
        float EmissiveColor[3] = { 1, 1, 1 };   // the emission times this (linear)
        float EmissiveUVScale[2] = { 1, 1 };    // its map at uv * this (an animated picture's first one)
        // its shader writes the emission to the frame as a display value, past the scene's exposure:
        // in a map it is worth this much of the scene's light, over the map's exposure (0: it is light)
        float EmissiveDisplay = 0.0f;
        // > 0: the map as stored, times its alpha when EmissiveTimesAlpha, to this power, added to the
        // lit surface (Black Ops II's glow maps); 0: an sRGB colour
        float EmissiveGamma = 0.0f;
        bool EmissiveTimesAlpha = false;
        // the emission is also its map's alpha times this map, and covers what lies behind it: its
        // luminance is added to the opacity (Black Ops III's screens and holograms)
        bool EmissiveCovers = false;
        // what the shader multiplies it by (hdrScale; < 0: not known): in the unit of the map's light, or
        // relative to the frame's own exposure (EmissiveRelative); and a falloff by the view's angle,
        // (n.v)^p or, inverted, (1 - n.v)^p (0: none)
        float EmissiveScale = -1.0f, EmissiveFalloff = 0.0f;
        bool EmissiveRelative = false, EmissiveFalloffInvert = false;
        Backlight Transmission;         // empty: none
        GlassPane Glass;
        Opacity AlphaMap;               // empty: the colour map's alpha
        AlphaMode Alpha = AlphaMode::Opaque;
        float AlphaCutoff = 0.5f;
        float OpacityValue = -1.0f;     // a film with no colour of its own (Black Ops III's tinted glass): its whole
                                        // opacity, the colour map not drawn; < 0: none
        float BaseColor[3] = { -1, -1, -1 };   // without a colour map: its flat colour (linear); < 0: not known
        float RoughnessValue = 0.6f;    // without a roughness map
        float MetalnessValue = 0.0f;    // without a metalness or specular map
        ToolsMaterial Tools;            // empty: not a material of the Mod Tools' game
    };

    // What an exporter or a model file knows about one material: the input of an adapter.
    // Thickness: a transmission map read inverted (as Gloss is a roughness map read inverted).
    // A metalness map's value (0..1 as stored) as its metal fraction and a non-metal's F0
    inline void FromReflectance(Description::MetalEncoding E, float V, float& Metal, float& F0)
    {
        if (E == Description::MetalEncoding::Linear)
        {
            Metal = V, F0 = 0.04f;
            return;
        }
        const float R = E == Description::MetalEncoding::Reflectance ? V * V : V;
        Metal = std::clamp((R - 0.1f) / 0.9f, 0.0f, 1.0f);
        F0 = std::min(R, 0.1f);
    }
    // A gloss g (0..1) as the roughness glTF and Blender take (alpha = roughness^2), by the gloss's
    // range (Description::GlossRange, log2 of the specular power): power p = 2^(lo + g (hi - lo)),
    // GGX alpha^2 = 2 / (p + 2), the peak match of Blinn-Phong Treyarch gave (Chan, "Material
    // Advances in Call of Duty: WWII", 2018, slide 6; AW 2015 eq. 4-5): roughness (2 / (p + 2))^(1/4).
    // The bias and the sqrt decode (Description::GlossBias, GlossSqrt) as each game's lit pixel
    // shaders do it: WWII 2 / (1 + exp2(18 g)); Infinite Warfare and Modern Warfare 2019
    // g' = 1 - sqrt(1 - g), 2 / (exp2(20 g') + 2) (their DXBC, 2026-12). The IW games' (CoD4 to
    // CoD Online) light a Phong lobe of power exp2(9.3775 g) + 7 (R.L, their sun-lit ps_3_0): as a
    // Blinn power, the usual factor 4 (an approximation), p = exp2(2 + 9.3775 g) + 28, so range
    // 2..11.3775 and bias 2 + 28 = 30: roughness 0.49 / 0.35 / 0.17 at g 0 / 0.5 / 1.
    // A range not known (lo < 0): 1 - g. At g 0.5: WWII 0.25, AW 0.30, IW 0.35, Black Ops 0.38, IW7 0.43.
    inline float RoughnessFromGloss(float G, const float Range[2], float Bias = 2.0f, bool Sqrt = false)
    {
        if (Range[0] < 0.0f) return 1.0f - G;
        if (Sqrt) G = 1.0f - std::sqrt(std::max(1.0f - G, 0.0f));
        const float P = std::exp2(Range[0] + G * (Range[1] - Range[0]));
        return std::pow(2.0f / (P + Bias), 0.25f);
    }
    inline float RoughnessFromGloss(float G, const Description& D)
    {
        return RoughnessFromGloss(G, D.GlossRange, D.GlossBias, D.GlossSqrt);
    }
    // A gloss under a scale and a bias (Modern Warfare 2019 on: roughness 1 - (map * Scale + Bias)) as the
    // RoughnessRange of its inverted map
    inline void GlossSpan(float Scale, float Bias, float (&Range)[2])
    {
        Range[0] = std::max(1.0f - Scale - Bias, 0.0f), Range[1] = std::clamp(1.0f - Bias, 0.0f, 1.0f);
    }
    // A roughness map's sample (0..1) as the roughness: Invert, the sample is a gloss g, else a
    // roughness-like value whose gloss is 1 - it (Black Ops' specular alpha); through the gloss curve
    // when the range is known, else 1 - g
    inline float RoughnessFromSample(float V, bool Invert, const float Range[2], float Bias = 2.0f, bool Sqrt = false)
    {
        if (Range[0] < 0.0f) return Invert ? 1.0f - V : V;
        return RoughnessFromGloss(Invert ? V : 1.0f - V, Range, Bias, Sqrt);
    }
    // The curve as Black Ops III's linear one (alpha^2 = 2 / (exp2(lo + g (hi - lo)) + 2), its
    // glossRange): the least-squares line through log2(2 / alpha^2 - 2) over g, within 0..17 (a
    // line whose lo falls below 0 fitted again through lo = 0, the best line the range can hold:
    // Infinite Warfare's sqrt curve [0, 14.33], not the free fit's hi with its lo cut off). The
    // range itself when it already has that form. A RoughnessRange (linear in the map's value, 1 - g)
    // the same way, its powers held to BO3's top, 2^17: a roughness of 0 (a range from 0) is an infinite
    // power, whose line was not a number.
    inline void GlossRangeAsBo3(const Description& D, float Out[2])
    {
        Out[0] = D.GlossRange[0], Out[1] = D.GlossRange[1];
        const bool Linear = D.RoughnessRange[0] >= 0.0f;
        if (!Linear && (D.GlossRange[0] < 0.0f || (D.GlossBias == 2.0f && !D.GlossSqrt))) return;
        double Sx = 0, Sy = 0, Sxx = 0, Sxy = 0;
        const int N = 33;
        for (int I = 0; I < N; I++)
        {
            const float G = I / float(N - 1);
            const float R = Linear ? D.RoughnessRange[1] + G * (D.RoughnessRange[0] - D.RoughnessRange[1]) : RoughnessFromGloss(G, D);
            const double A2 = double(R) * R * R * R;
            const double Top = std::exp2(17.0);
            const double Power = Linear ? (A2 > 2.0 / Top ? std::min(2.0 / A2 - 2.0, Top) : Top) : 2.0 / A2 - 2.0;
            const double Y = std::log2(std::max(Power, 1.0));
            Sx += G, Sy += Y, Sxx += double(G) * G, Sxy += G * Y;
        }
        double Slope = (N * Sxy - Sx * Sy) / (N * Sxx - Sx * Sx), Lo = (Sy - Slope * Sx) / N;
        if (Lo < 0.0) Lo = 0.0, Slope = Sxy / Sxx;
        // (a curve that gave no number: BO3's full range)
        const bool Known = std::isfinite(Lo) && std::isfinite(Slope);
        Out[0] = Known ? (float)std::clamp(Lo, 0.0, 17.0) : 0.0f, Out[1] = Known ? (float)std::clamp(Lo + Slope, 0.0, 17.0) : 17.0f;
    }

    enum class Role { Unknown, Albedo, Normal, Gloss, Roughness, Specular, Metalness, Occlusion, Emissive, Transmission, Thickness, Detail };
    struct Source
    {
        struct Image
        {
            std::string Path;           // as the model file refers to it
            Role Hint = Role::Unknown;  // the usage the game reader gave it
            uint32_t Semantic = 0;      // the game's semantic hash, 0 when unknown
        };
        std::string Name, Techset;
        std::vector<Image> Images;
        std::vector<std::vector<uint8_t>> Constants;   // the game's constant bytes, by its own block index
        int SortKey = -1;                               // the game's sort key, -1 when unknown
        bool MultipliesTarget = false;                  // XMaterial_t::MultipliesTarget
        bool AlphaTested = false;                       // XMaterial_t::AlphaTested
        bool AddsTarget = false;                        // XMaterial_t::AddsTarget
        bool BlendsTarget = false;                      // XMaterial_t::BlendsTarget
        bool LiesOnOthers = false;                      // XMaterial_t::LiesOnOthers
        uint8_t TakesCamo = 0;                          // XMaterial_t::TakesCamo
        const Image* BySemantic(uint32_t Semantic) const;
    };

    // The row a game's zonekit profile gives a technique set in shading.txt (read off the game's
    // pixel shaders): "recipe" and the constant offsets it names; null when none.
    using Recipe = std::map<std::string, std::string>;
    const Recipe* ShadingRecipe(const std::string& Profile, const std::string& Techset);
    // Its row of the surfaces' block (graywolf-tools' zonekit/shading_surface.py, "gbuffer" rows, several
    // technique sets a row): how the gbuffer shader makes its colour, gloss, reflectance and normal
    const Recipe* SurfaceRecipe(const std::string& Profile, const std::string& Techset);
    // The float at a recipe field's offset in Block (the field a decimal or 0x offset), else Default.
    float RecipeFloat(const Recipe& R, const std::string& Field, ByteView Block, int Component, float Default);

    // One per game (Games/<game>/MaterialAdapter.cpp): its materials as a Description.
    class IAdapter
    {
    public:
        virtual ~IAdapter() = default;
        virtual const char* Name() const = 0;
        virtual Description Describe(const Source& Material) const = 0;
    };
    struct AdapterRegistration
    {
        AdapterRegistration(const char* Engine, const IAdapter& Adapter);   // the game's Games/<ENGINE>
    };
    const IAdapter& AdapterFor(const std::string& Engine);   // the engine's, else the default
    // whether anything of D is drawn by its mesh's vertex colours (materials.py's wants_vertex_alpha)
    bool ReadsVertexColors(const Description& D);
    const IAdapter& DefaultAdapter();                  // texture name suffixes
    // The pre-PBR games' (colorMap, normalMap, specularMap, its alpha a gloss or, AlphaIsRoughness,
    // a roughness (Black Ops: the BO3 gloss of the same textures is 255 - alpha); ColourGamma2: the
    // colour and specular maps are gamma 2.0, their shaders square both samples), the alpha mode
    // from the technique set's name (r0 opaque, t0 cut out, b0 blended, *_multiply multiplied): a
    // game registers it as its own adapter. Gloss: the specular power its lit pixel shaders take of
    // the gloss, the description's GlossRange and GlossBias: Iw a Phong exp2(9.3775 g) + 7 (CoD4,
    // WaW, MW2, MW3, CoD Online; RoughnessFromGloss), Treyarch a Blinn exp2(13 g) (Black Ops, BO2).
    // The specular map's strength: Iw a reflection colour, F0 = map * 0.2 (a dielectric-like
    // strength for their common white "$white-rgb"), MW2, MW3 and CoD Online's the material's
    // envMapParms.x (their constant table, GameReaders::AddIwMaterialConstants) on map^2;
    // Treyarch F0 = map^2 itself (Lazarov's model,
    // BO1's layered shaders: F = s^2 + (1 - s^2) ...).
    enum class LegacyGloss { Iw, Treyarch };
    const IAdapter& LegacySpecularAdapter(bool AlphaIsRoughness, bool ColourGamma2, LegacyGloss Gloss);
    // Whether the normal maps are written as unit x, y, z: "patchnormals" on, and an image format that
    // decodes them (DDS keeps the game's own blocks, the patch not applied: ExportWriters::WriteImage)
    bool NormalsPatched();
    // A game whose shaders read its normal maps as slopes (NormalSlope.h): the description's normal
    // as the file is written, "xyz" when the image was patched (unit X, Y, Z, "patchnormals" on),
    // else "slope" with the game's channels, scale and bias
    inline void SlopeNormals(Description& D, const NormalSlope::Params& S, bool Patched)
    {
        if (D.Normal.Empty()) return;
        D.NormalEnc = Patched ? NormalEncoding::XYZ : NormalEncoding::Slope;
        D.Slope = S;
    }

    // The role a file name's suffix gives (_c colour, _n normal, _g gloss, _s specular, _o
    // occlusion, _e emissive and their long forms), a "-<hash>" tail ignored.
    Role RoleFromName(const std::string& FileName);
    // Hair, beard, fur, cards, foliage, decals: names of alpha-tested surfaces.
    bool LooksAlphaTested(const std::string& Name);
    int AlphaSelfTest(std::string& Failures);   // MaterialAlpha.Tests.cpp

    // For games whose materials give each texture a semantic hash: the roles those semantics
    // mean (one semantic may feed two roles, e.g. a specular map's alpha read as gloss). Images
    // whose semantic is not in the table are left out; alpha is Cutout for an alpha-tested name
    // (material or colour map), else Auto.
    struct SemanticRole
    {
        uint32_t Semantic;
        Role Use;
        int Channel = 0;
    };
    Description DescribeBySemantic(const Source& Material, const std::vector<SemanticRole>& Table);
    // The IW engine's colorMap, normalMap and specularMap (rgb the specular colour, alpha the gloss):
    // the pre-PBR games', Ghosts' and Advanced Warfare's table.
    const std::vector<SemanticRole>& SpecularGlossTable();

    // The adapter of a game whose materials give each texture a semantic: its table read
    // (DescribeBySemantic), the names read instead when the game says so and the table matched
    // nothing (a material with no semantics: a map's, an older exporter's), then what the game adds.
    // A game with a table only is an instance; one that adds more derives and overrides the hooks.
    class SemanticAdapter : public IAdapter
    {
    public:
        enum class Unmatched { Empty, Names };   // what a material the table does not match is described by
        SemanticAdapter(const char* Name, std::vector<SemanticRole> Table, Unmatched Else = Unmatched::Empty)
            : AdapterName(Name), Rows(std::move(Table)), Else(Else) {}
        const char* Name() const final { return AdapterName; }
        Description Describe(const Source& Material) const final;
    protected:
        // the table for this material (a game whose slots depend on its images builds it here)
        virtual std::vector<SemanticRole> TableFor(const Source&) const { return Rows; }
        // whether the table described the material: a colour or a normal map found
        virtual bool Matched(const Description& D) const { return !D.Albedo.Empty() || !D.Normal.Empty(); }
        // what the game adds (alpha, tints, layers...); BySemantic false when the names described it
        virtual void Refine(const Source&, Description&, bool /*BySemantic*/) const {}
    private:
        const char* AdapterName;
        std::vector<SemanticRole> Rows;
        Unmatched Else;
    };

    // What a format with a colour factor only (glTF's baseColorFactor) multiplies the colour map by:
    // the colour tint whole, its mask left out (exact where the mask is 1, as on a white colour map),
    // else white; without a colour map the emission's colour or BaseColor, when known. Linear.
    void BaseColorFactor(const Description& D, float Rgb[3]);

    // A display value (sRGB) as light
    inline float FromDisplay(float V) { return V <= 0.04045f ? V / 12.92f : std::pow((V + 0.055f) / 1.055f, 2.4f); }

    // How a technique set's name says its base layer draws (MaterialDescription.cpp): false, D as it was,
    // when it says nothing
    bool AlphaFromTechset(const std::string& Techset, Description& D);

    // An IW engine material constant (GameReaders::AddIwMaterialConstants: block 0, MaterialConstantDef
    // of 0x20, its name at +4 (char[12]), its float4 at +0x10) by name: false when it has none
    bool IwConstant(const Source& M, const char* Name, float Out[4]);

    struct CamoSet;
    struct Sidecar
    {
        std::string Game, Adapter;
        std::vector<Description> Materials;
        std::vector<Source> Sources;    // the raw inputs, parallel to Materials
        std::shared_ptr<CamoSet> Camo;  // the camo the model wears (CamoDescription.h); null: none asked
    };
    std::string SidecarPath(const std::string& ModelPath);  // <dir>/<stem>.materials.json
    // A sidecar as WriteSidecar writes it at Path: a metalness read from the colour map's alpha
    // (MetalEncoding::ReflectanceLinear, IwMaterialAlpha::ColourReflectance) left out where that
    // image's format holds no alpha (ExportWriters::ImageAlpha: BC1, BC4, BC5... decode to alpha 255,
    // which read as full metal: cloth and lenses as chrome), the material a dielectric. Unknown: an
    // image whose format is not known yet (a model's textures the run writes after its sidecar).
    // Out: S's copy, when it changed; the sidecar to write, S or Out.
    const Sidecar& WithColourAlpha(const Sidecar& S, const std::string& Path, Sidecar& Out, bool* Unknown = nullptr);
    // What an earlier export measured of its images as it wrote them (a normal map's variance, a colour map's alpha),
    // from the sidecar at Path it left, told again for the descriptions of the same materials written over it
    // (ExportWriters::NoteImageVariance, NoteImageAlpha): no image is read
    void KeepMeasures(const Sidecar& Before, const Sidecar& Now, const std::string& Path);
    bool WriteSidecar(const std::string& Path, const Sidecar& S);   // a file already holding it is left alone
    bool SidecarHolds(const std::string& Path, const Sidecar& S);   // the file holds exactly what WriteSidecar writes
    // The sidecars WriteSidecar wrote while an image of theirs was not written yet, done again now
    // (WithColourAlpha in the file, the rest as written): once the run's images are all written,
    // before a pass reads them (MaterialGdt, MaterialSplit, ModelImages). The materials changed.
    size_t SettleSidecars();
    // Image: a colour map a sidecar of this process lost its metalness for (it holds no alpha)
    bool LostMetalness(const std::filesystem::path& Image);
    bool ReadSidecar(const std::string& Path, Sidecar& S);
    // Every file path a sidecar holds (its descriptions' maps, its sources' images), to read or change
    void ForEachPath(Sidecar& S, const std::function<void(std::string& Path)>& F);
    // One description's map paths
    void ForEachPath(Description& D, const std::function<void(std::string& Path)>& F);
}
