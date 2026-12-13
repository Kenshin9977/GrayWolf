#pragma once

#include "ByteView.h"

// One material description for every game: which file is the colour, normal, roughness or gloss,
// occlusion, specular or metalness, emission, transmission, which channel holds each value, and the
// alpha mode.
// Written beside a model as <model>.materials.json.

#include <algorithm>
#include <cmath>
#include <cstdint>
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
    enum class NormalEncoding { XY, AG, XYZ, Oct };

    // A texel's normal (x, y, z unit, z >= 0, y as the game stores it) from its rgba bytes
    inline void DecodeNormal(NormalEncoding Enc, const uint8_t* P, float& X, float& Y, float& Z)
    {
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
        return E == NormalEncoding::AG ? "ag" : E == NormalEncoding::XYZ ? "xyz" : E == NormalEncoding::Oct ? "oct" : "xy";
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
    };

    struct Description
    {
        std::string Name;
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
        // the gloss (pre-PBR exp2(9.3775 g) IW, exp2(13 g) Black Ops; AW, MWR exp2(16 g); WWII 17 for
        // its exp2(18 g)); GlossRange[0] < 0: not known (the full range)
        float GlossRange[2] = { -1.0f, -1.0f };
        // The rest of the game's curve, read in its lit shaders (RoughnessFromGloss): GGX alpha^2 =
        // 2 / (p + GlossBias) (WWII 1, the others 2); GlossSqrt: the map stores 1 - (1 - g)^2, the
        // shader takes g = 1 - sqrt(1 - stored) (Infinite Warfare, Modern Warfare 2019)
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
    // g' = 1 - sqrt(1 - g), 2 / (exp2(20 g') + 2) (their DXBC, 2026-12).
    // A range not known (lo < 0): 1 - g. At g 0.5: WWII 0.25, AW 0.30, Black Ops 0.38, IW7 0.43.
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
    // The curve as Black Ops III's linear one (alpha^2 = 2 / (exp2(lo + g (hi - lo)) + 2), its
    // glossRange): the least-squares line through log2(2 / alpha^2 - 2) over g, within 0..17. The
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
        const double Slope = (N * Sxy - Sx * Sy) / (N * Sxx - Sx * Sx), Lo = (Sy - Slope * Sx) / N;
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
    // colour maps are gamma 2.0), the alpha mode from the technique set's name (r0 opaque, t0 cut
    // out, b0 blended, *_multiply multiplied): a game registers it as its own adapter. Gloss: the
    // specular power its lit pixel shaders take of the gloss, the description's GlossRange (0..max):
    // Iw exp2(9.3775 g) (CoD4, WaW, MW2, MW3, CoD Online), Treyarch exp2(13 g) (Black Ops, BO2).
    enum class LegacyGloss { Iw, Treyarch };
    const IAdapter& LegacySpecularAdapter(bool AlphaIsRoughness, bool ColourGamma2, LegacyGloss Gloss);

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

    struct Sidecar
    {
        std::string Game, Adapter;
        std::vector<Description> Materials;
        std::vector<Source> Sources;    // the raw inputs, parallel to Materials
    };
    std::string SidecarPath(const std::string& ModelPath);  // <dir>/<stem>.materials.json
    bool WriteSidecar(const std::string& Path, const Sidecar& S);   // a file already holding it is left alone
    bool SidecarHolds(const std::string& Path, const Sidecar& S);   // the file holds exactly what WriteSidecar writes
    bool ReadSidecar(const std::string& Path, Sidecar& S);
    // Every file path a sidecar holds (its descriptions' maps, its sources' images), to read or change
    void ForEachPath(Sidecar& S, const std::function<void(std::string& Path)>& F);
}
