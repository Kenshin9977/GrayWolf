#pragma once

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
    // colour maps use rgb). Invert: the value is 1 - sample (a gloss map read as roughness).
    struct Map
    {
        std::string Path;
        int Channel = 0;
        bool Invert = false;
        bool Empty() const { return Path.empty(); }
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
    struct ColorTint
    {
        Map Mask;
        float Color[3] = { 1, 1, 1 };
        bool Empty() const { return Mask.Empty(); }
    };

    // Light passing through a thin surface from behind (a leaf, a pod's shell): what comes out on
    // the viewer's side is the light reaching the far side times albedo.rgb * Color * Image[channel]
    // (Invert: the map is a thickness, 1 - sample). Color is linear.
    struct Backlight
    {
        Map Image;
        float Color[3] = { 1, 1, 1 };
        bool Empty() const { return Image.Empty(); }
    };

    // A map that sets the alpha in place of the colour map's: alpha = saturate((Image[channel] at
    // uv * UVScale - Low) / (High - Low)) (a reveal map's soft edge).
    struct Opacity
    {
        Map Image;
        float Low = 0.0f, High = 1.0f;
        float UVScale[2] = { 1, 1 };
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
        float UVScale[2] = { 1, 1 }, MaskUVScale[2] = { 1, 1 };
        float UVRotation = 0.0f;        // radians
        float Tint[3] = { 1, 1, 1 };    // linear
        // the mesh's UV set its maps sample (k: TEXCOORD_k, Cast u<k>); 0 the first
        int UVSet = 0;
        // drawn over the layers below by the vertex's layer weight (MapScene's LayerWeights: 1 G,
        // 2 B, 3 A; Surface::MoreWeights, a composite of more than four layers: 4 to 7 its R, G, B,
        // A, "r1" to "a1" in the sidecar) in place of a mask; -1 none
        int Weight = -1;
        // How it covers the layers below (the sidecar's "blend", omitted for Lerp), w its Weight or
        // Mask, c and a its colour and alpha, all before the colour's gamma (Black Ops' layered
        // shaders, "<op><k>c<k>" in the technique set): Lerp lerp(below, c, w); Alpha ("b")
        // lerp(below, c, a w); Multiply ("m") below * lerp(1, c, w); Test ("t") c where a w >= 0.5;
        // Add ("a") below + c a w
        enum class Blend { Lerp, Alpha, Multiply, Test, Add };
        Blend Over = Blend::Lerp;
        // Black Ops' composites: its specular map, and its Normal, cover the material's own (as
        // stored, before decoding) by the same cover as its colour: lerp by a w (Alpha, Add), w
        // (Lerp, Multiply), a w >= 0.5 (Test); not a detail normal
        Map Specular;
        // its own occlusion, covering the material's by the same cover; none: it covers it by 1
        // (Black Ops: a channel of Specular, when that map packs it)
        Map Occlusion;
    };

    // A water surface, drawn from its shader's constants rather than a colour map: its own colour
    // (linear, Color at a grazing view, Facing seen straight down) unless an Albedo draws it, its
    // Fresnel reflection at normal incidence, its opacity and how its waves (the Normal) repeat:
    // by the world position in each of WorldScale (repeats per game inch, 0 none; their slopes,
    // times Strength, added), or by the UVs times UVScale.
    struct WaterSurface
    {
        bool On = false;
        float Color[3] = { 0, 0, 0 }, Facing[3] = { 0, 0, 0 };
        float F0 = 0.02f, Opacity = 1.0f;
        bool VertexAlpha = false;   // the opacity times the vertex colour's alpha (a shore's fade)
        float WorldScale[2] = { 0, 0 };
        float Strength = 1.0f, UVScale = 1.0f;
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

    struct Description
    {
        std::string Name;
        WaterSurface Water;
        TopCover Cover;                 // empty: none
        Gradient Tint;                  // empty: none
        ColorTint Color;                // empty: none (applied before Tint)
        std::vector<Layer> Layers;      // when set, the colour (and roughness) is theirs; Normal is the base
        Map Albedo;                     // sRGB colour, alpha in a
        // the colour map's encoding when it is not sRGB: 2.0 for Black Ops and BO2's (Treyarch's
        // BO3 ports of the same textures are srgb((c/255)^2), measured on their Zombies Chronicles)
        float AlbedoGamma = 0.0f;
        // drawn over the surface it lies on, by its game's sort key (Black Ops: 9..29, its stains,
        // puddles and nets): coplanar with that surface, drawn as an opaque one they flicker
        bool Decal = false;
        // the colour multiplies what lies under it (a grime decal, a multiply layer: white leaves
        // it as it is), alpha unused
        bool Multiply = false;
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
        Map Specular;                   // sRGB F0 colour, used when Metalness is empty
        // the specular map's encoding when it is not sRGB: 2.0 where the game's shaders square its
        // sample (MW2, MW3, CoD Online, Black Ops, BO2, Ghosts), the value map^2
        float SpecularGamma = 0.0f;
        // A pre-PBR specular map (reflection colour, not F0): F0 = map * SpecularScale, the colour
        // kept whole instead of what the reflection takes from it.
        bool LegacySpecular = false;
        float SpecularScale = 1.0f;
        // The specular map is an intensity (a mask) the material's tint colours: F0 = SpecularTint *
        // map[channel] (Black Ops III's advanced techniques: lit_advanced, the micro tile blends'),
        // SpecularTint linear. False: the map is the F0 colour itself.
        bool SpecularMask = false;
        float SpecularTint[3] = { 1, 1, 1 };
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
        Map Occlusion;
        Map Emissive;                   // sRGB colour
        float EmissiveColor[3] = { 1, 1, 1 };   // the emission times this (linear)
        Backlight Transmission;         // empty: none
        Opacity AlphaMap;               // empty: the colour map's alpha
        AlphaMode Alpha = AlphaMode::Opaque;
        float AlphaCutoff = 0.5f;
        float RoughnessValue = 0.6f;    // without a roughness map
        float MetalnessValue = 0.0f;    // without a metalness or specular map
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
    // range itself when it already has that form.
    inline void GlossRangeAsBo3(const Description& D, float Out[2])
    {
        Out[0] = D.GlossRange[0], Out[1] = D.GlossRange[1];
        if (D.GlossRange[0] < 0.0f || (D.GlossBias == 2.0f && !D.GlossSqrt)) return;
        double Sx = 0, Sy = 0, Sxx = 0, Sxy = 0;
        const int N = 33;
        for (int I = 0; I < N; I++)
        {
            const float G = I / float(N - 1), R = RoughnessFromGloss(G, D);
            const double A2 = double(R) * R * R * R;
            const double Y = std::log2(std::max(2.0 / A2 - 2.0, 1.0));
            Sx += G, Sy += Y, Sxx += double(G) * G, Sxy += G * Y;
        }
        double Slope = (N * Sxy - Sx * Sy) / (N * Sxx - Sx * Sx), Lo = (Sy - Slope * Sx) / N;
        if (Lo < 0.0) Lo = 0.0, Slope = Sxy / Sxx;
        Out[0] = (float)std::clamp(Lo, 0.0, 17.0), Out[1] = (float)std::clamp(Lo + Slope, 0.0, 17.0);
    }

    enum class Role { Unknown, Albedo, Normal, Gloss, Roughness, Specular, Metalness, Occlusion, Emissive, Transmission, Thickness };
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
        const Image* BySemantic(uint32_t Semantic) const;
    };

    // The row a game's zonekit profile gives a technique set in shading.txt (read off the game's
    // pixel shaders): "recipe" and the constant offsets it names; null when none.
    using Recipe = std::map<std::string, std::string>;
    const Recipe* ShadingRecipe(const std::string& Profile, const std::string& Techset);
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
    // else white. Linear.
    void BaseColorFactor(const Description& D, float Rgb[3]);

    // An IW engine material constant (GameReaders::AddIwMaterialConstants: block 0, MaterialConstantDef
    // of 0x20, its name at +4 (char[12]), its float4 at +0x10) by name: false when it has none
    bool IwConstant(const Source& M, const char* Name, float Out[4]);

    struct Sidecar
    {
        std::string Game, Adapter;
        std::vector<Description> Materials;
        std::vector<Source> Sources;    // the raw inputs, parallel to Materials
    };
    std::string SidecarPath(const std::string& ModelPath);  // <dir>/<stem>.materials.json
    // A sidecar as WriteSidecar writes it at Path: a metalness read from the colour map's alpha
    // (MetalEncoding::ReflectanceLinear, IwMaterialAlpha::ColourReflectance) left out where that
    // image's format holds no alpha (ExportWriters::ImageAlpha: BC1, BC4, BC5... decode to alpha 255,
    // which read as full metal: cloth and lenses as chrome), the material a dielectric. Unknown: an
    // image whose format is not known yet (a model's textures the run writes after its sidecar).
    // Out: S's copy, when it changed; the sidecar to write, S or Out.
    const Sidecar& WithColourAlpha(const Sidecar& S, const std::string& Path, Sidecar& Out, bool* Unknown = nullptr);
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
