#include "stdafx.h"

#include "Games/Treyarch/TreyarchMaterials.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <sstream>
#include <string>

// The surface of a gbuffer technique set of Black Ops III, Black Ops 4 and Cold War, by its "gbuffer" row
// (graywolf-tools' zonekit/shading_surface.py: what the pixel shader computes, proved by running it): where each
// map is sampled, the tints, the layers and their covers, the object's colour under a tiled detail, the gloss's
// range or constant, a metal's mask, the strength of the normals, the reveal curve of a blended ground or decal,
// the vertices' colour.
namespace TreyarchMaterials
{
namespace
{
    using Materials::Description;
    using Materials::Layer;
    using Materials::Map;
    using Materials::Recipe;

    // uv' = (R(Turn) (uv - 0.5) + 0.5) * Scale + Offset
    struct Place
    {
        float Scale[2] = { 1, 1 }, Offset[2] = { 0, 0 }, Turn = 0.0f;
        bool Moved() const { return std::abs(Offset[0]) > 1e-4f || std::abs(Offset[1]) > 1e-4f; }
        bool operator==(const Place& O) const
        {
            return Turn == O.Turn && std::equal(Scale, Scale + 2, O.Scale) && std::equal(Offset, Offset + 2, O.Offset);
        }
        Map On(Map M) const
        {
            std::copy_n(Scale, 2, M.UVScale), M.UVRotation = Turn;
            return M;
        }
    };

    class Reader
    {
    public:
        Reader(const Recipe& R, const SurfaceConstants& C, const Materials::Source& M) : R(R), C(C), M(M) {}

        bool Has(const std::string& K) const { return R.count(K) != 0; }
        std::string Field(const std::string& K) const
        {
            const auto It = R.find(K);
            return It == R.end() ? std::string() : It->second;
        }
        // the constant at a field's offset, plus component I
        float At(const std::string& K, int I = 0, float Default = 0.0f) const
        {
            const auto It = R.find(K);
            return It == R.end() ? Default : Number(std::stoull(It->second, nullptr, 0) + 4 * (size_t)I, Default);
        }
        bool On(size_t Offset) const
        {
            uint32_t Bits = 0;
            const auto [Block, P] = Where(Offset);
            if (P + 4 <= Block.size()) std::memcpy(&Bits, Block.data() + P, 4);
            return Bits != 0;
        }
        bool On(const std::string& K) const { return Has(K) && On((size_t)std::stoull(Field(K), nullptr, 0)); }

        // the material's image the shader reads as the map K, its channel K + "_channel"; empty when it has none
        Map Image(const std::string& K) const
        {
            const std::string Semantic = Field(K);
            const Materials::Source::Image* I = Semantic.empty() ? nullptr : M.BySemantic((uint32_t)std::stoul(Semantic, nullptr, 16));
            return I == nullptr ? Map{} : Map{ I->Path, ChannelOf(Field(K + "_channel")), false };
        }

        // where the map of the fields P + "scale", "rotate"... is sampled
        Place Of(const std::string& P) const
        {
            Place O;
            if (Has(P + "scale1")) O.Scale[0] = O.Scale[1] = At(P + "scale1", 0, 1.0f);
            if (Has(P + "scale")) O.Scale[0] = At(P + "scale", 0, 1.0f), O.Scale[1] = At(P + "scale", 1, 1.0f);
            const auto Turned = [&O](float X, float Y, float (&To)[2]) {
                To[0] = std::cos(O.Turn) * X + std::sin(O.Turn) * Y, To[1] = std::cos(O.Turn) * Y - std::sin(O.Turn) * X;
            };
            if (Has(P + "zoom"))    // R(degrees)((uv - 0.5 + move) scale) / zoom + 0.5
            {
                O.Turn = At(P + "degrees") * 0.01745329252f;
                const float A = At(P + "zoom", 0, 1.0f), B = At(P + "zoom", 1, 1.0f);
                const float Zoom = A + (B - A) * (0.5f - (Has(P + "zoom_by_turn") ? 0.5f * O.Turn : 0.0f));
                float T[2];
                Turned(At(P + "move", 0) * O.Scale[0], At(P + "move", 1) * O.Scale[1], T);
                for (int I = 0; I < 2; I++)
                {
                    O.Scale[I] /= std::abs(Zoom) > 1e-5f ? Zoom : 1.0f;
                    O.Offset[I] = T[I] / (std::abs(Zoom) > 1e-5f ? Zoom : 1.0f) + 0.5f - 0.5f * O.Scale[I];
                }
                return O;
            }
            O.Turn = At(P + "rotate");
            const float X = At(P + "offset", 0), Y = At(P + "offset", 1);
            const std::string First = Field(P + "first");
            if (First == "scale")   // R((uv + offset) scale - 0.5) + 0.5
            {
                Turned((X + 0.5f) * O.Scale[0] - 0.5f, (Y + 0.5f) * O.Scale[1] - 0.5f, O.Offset);
                for (int I = 0; I < 2; I++) O.Offset[I] += 0.5f - 0.5f * O.Scale[I];
            }
            else if (First == "offset")
            {
                Turned(X, Y, O.Offset);
                for (int I = 0; I < 2; I++) O.Offset[I] *= O.Scale[I];
            }
            else O.Offset[0] = X, O.Offset[1] = Y;
            return O;
        }

    private:
        const Recipe& R;
        const SurfaceConstants& C;
        const Materials::Source& M;

        std::pair<ByteView, size_t> Where(size_t Offset) const
        {
            constexpr size_t Globals = 0x100000;    // those of $Globals, beside the instance data (Cold War)
            return Offset >= Globals ? std::pair(C.Globals, Offset - Globals) : std::pair(C.Main, Offset);
        }
        float Number(size_t Offset, float Default) const
        {
            const auto [Block, P] = Where(Offset);
            if (P + 4 > Block.size()) return Default;
            float V;
            std::memcpy(&V, Block.data() + P, 4);
            return std::isfinite(V) ? V : Default;
        }
    };

    // a gloss on the 0..17 scale as a roughness
    float OfGloss(float G)
    {
        return std::pow(2.0f / (std::exp2(std::clamp(G, 0.17f, 17.0f)) + 2.0f), 0.25f);
    }

    // sat(map (max(y, x + 0.001) - x) + x), x at least 0.001
    bool Span(const Reader& S, const std::string& K, float (&Out)[2])
    {
        const float Lo = std::clamp(S.At(K), 0.001f, 1.0f), Hi = std::clamp(S.At(K, 1, 1.0f), Lo, 1.0f);
        if (Lo <= 0.001f && Hi >= 1.0f) return false;
        Out[0] = Lo, Out[1] = Hi;
        return true;
    }

    // a layer's gloss or roughness: its map, the map's range or the constant without one (Value < 0: not read)
    void Gloss(const Reader& S, const std::string& P, Map& To, float (&GlossRange)[2], float (&RoughRange)[2], float& Value)
    {
        if (S.Has(P + "gloss"))
        {
            To = S.Of(P + "gloss_").On(S.Image(P + "gloss"));
            To.Invert = !To.Empty();
            const float Lo = S.At(P + "range"), Hi = S.At(P + "range", 1);
            if (Lo >= 0.0f && Hi >= Lo && Hi <= 17.0f) GlossRange[0] = Lo, GlossRange[1] = Hi;
        }
        else if (S.Has(P + "rough"))
        {
            To = S.Of(P + "rough_").On(S.Image(P + "rough"));
            if (S.Has(P + "range")) Span(S, P + "range", RoughRange);
        }
        else if (S.Has(P + "gloss_value")) To = {}, Value = OfGloss(S.At(P + "gloss_value"));
        else if (S.Has(P + "gloss_fixed")) To = {}, Value = OfGloss(std::strtof(S.Field(P + "gloss_fixed").c_str(), nullptr));
        else if (S.Has(P + "rough_value")) To = {}, Value = std::clamp(S.At(P + "rough_value"), 0.03f, 1.0f);
    }

    // a layer's tint: false when it changes nothing
    bool TintOf(const Reader& S, const std::string& P, Materials::ColorTint& T)
    {
        bool White = true;
        if (S.Has(P + "tint_world"))    // a colour of the vertex shader between two of the material's: their middle
            for (int I = 0; I < 3; I++) T.Color[I] = 0.5f * (S.At(P + "world_start", I, 1.0f) + S.At(P + "world_end", I, 1.0f));
        else if (S.Has(P + "tint"))
            for (int I = 0; I < 3; I++) T.Color[I] = S.At(P + "tint", I, 1.0f);
        T.SoftLight = S.Field(P + "tint_mode") == "soft", T.Branch = S.Has(P + "tint_branch");
        for (const float C : T.Color) White = White && std::abs(C - (T.SoftLight ? 0.5f : 1.0f)) < 1e-4f;
        if (White) return false;
        if (!S.Has(P + "tint_mask")) return T.Whole = true;
        T.Mask = S.Image(P + "tint_mask");
        T.Mask.Channel = ChannelOf(S.Field(P + "tint_channel"));
        return !T.Mask.Empty();
    }

    // a metal's mask and what it reflects; false when the layer has none
    bool MetalOf(const Reader& S, const std::string& P, Map& Mask, float (&Tint)[3])
    {
        if (!S.Has(P + "metal") || !S.Has(P + "spec") || !S.Has(P + "spec_tint") || S.On(P + "spec_color_on")) return false;
        Mask = S.Of(P + "spec_").On(S.Image(P + "spec"));
        for (int I = 0; I < 3; I++) Tint[I] = std::clamp(S.At(P + "spec_tint", I, 1.0f), 0.0f, 1.0f);
        return !Mask.Empty();
    }

    // how the normals' variance roughens a layer (Base: the strength of the material's normal map)
    void VarianceOf(const Reader& S, const std::string& P, Materials::NormalVariance& V)
    {
        if (!S.Has(P + "variance")) return;
        const bool Rough = S.Has(P + "rough") || S.Has(P + "rough_value");
        V.How = Rough ? Materials::NormalVariance::Model::Roughness : Materials::NormalVariance::Model::Gloss;
        V.Max = S.Field(P + "variance") == "max";
        V.Base = std::clamp(S.At("s_normal_height", 0, 1.0f), 0.0f, 8.0f);
        V.Damp = std::clamp(S.At(P + "damp"), 0.0f, 1.0f);
        if (S.Has(P + "detail")) V.Detail = std::clamp(S.At(P + "detail_height", 0, 1.0f), 0.0f, 8.0f);
        if (S.Has(P + "rough_value"))
            V.Range[0] = std::clamp(S.At(P + "rough_value"), 0.001f, 1.0f), V.Range[1] = std::clamp(S.At(P + "rough_value", 1, 1.0f), V.Range[0], 1.0f);
    }

    Layer LayerOf(const Reader& S, int N)
    {
        const std::string P = "s" + std::to_string(N) + "_";
        Layer L;
        L.Albedo = S.Image(P + "color");
        const Place Own = S.Of(P);
        std::copy_n(Own.Scale, 2, L.UVScale), L.UVRotation = Own.Turn;
        if (Own.Moved()) std::copy_n(Own.Offset, 2, L.UVOffset);
        Materials::ColorTint T;
        if (TintOf(S, P, T))
        {
            if (!T.SoftLight && T.Mask.Channel == 3 && T.Mask.Path == L.Albedo.Path) std::copy_n(T.Color, 3, L.Tint);
            else L.Color = T;
        }
        Gloss(S, P, L.Roughness, L.GlossRange, L.RoughnessRange, L.RoughnessValue);
        VarianceOf(S, P, L.Variance);
        L.Roughness.UVScale[0] = L.Roughness.UVScale[1] = 1.0f, L.Roughness.UVRotation = 0.0f;  // sampled as the layer
        if (S.Has(P + "detail") && S.Of(P + "detail_") == Own)
            L.Normal = S.Image(P + "detail"), L.NormalScale = S.At(P + "detail_height", 0, 1.0f);
        if (MetalOf(S, P, L.Specular, L.SpecularTint))
            L.SpecularMetal = true, L.Specular.UVScale[0] = L.Specular.UVScale[1] = 1.0f, L.Specular.UVRotation = 0.0f;
        if (N == 1) return L;
        L.Mask = S.Image(P + "mask");
        const Place Of = S.Of(P + "mask_");
        std::copy_n(Of.Scale, 2, L.MaskUVScale), L.MaskUVRotation = Of.Turn;
        if (Of.Moved()) std::copy_n(Of.Offset, 2, L.MaskUVOffset);
        if (S.Has(P + "mask_levels"))
            for (int I = 0; I < 4; I++) L.MaskLevels[I] = S.At(P + "mask_levels", I, (float)(I & 1));
        L.VertexAlpha = S.Has(P + "mask_vertex");
        if (const auto C = S.Field(P + "mask_vertex"); C == "r" || C == "g" || C == "b") L.VertexChannel = C[0];
        if (S.Has(P + "mask_soft"))
            L.Reveal[0] = std::max(S.At(P + "mask_soft"), 1e-4f), L.Reveal[1] = std::clamp(S.At(P + "mask_ramp", 0, 1.0f), 0.0f, 1.0f);
        return L;
    }

    // the opacity of a blended ground or a decal: saturate((map - lo) / (hi - lo)), lo and hi moved by the vertex alpha
    void RevealOf(const Reader& S, Description& D)
    {
        Map Image = S.Image("s_reveal_map");
        if (Image.Empty()) return;
        Image.Channel = ChannelOf(S.Field("s_reveal_channel")), Image.Invert = S.On("s_reveal_invert");
        auto& A = D.AlphaMap;
        A = {};
        A.Image = Image;
        A.Fades = true;
        A.Soft = S.At("s_reveal_soft"), A.Ramp = std::clamp(S.At("s_reveal_ramp", 0, 1.0f), 0.0f, 1.0f);
        constexpr float X = 0.999f;     // a vertex of alpha 1
        A.Low = std::clamp(1.0f - X - A.Soft * std::pow(X, A.Ramp), 0.0f, 1.0f);
        A.High = std::clamp(1.0f - X + A.Soft * std::pow(1.0f - X, A.Ramp), 0.0f, 1.0f);
        const Place O = S.Of("s_reveal_");
        std::copy_n(O.Scale, 2, A.UVScale), A.UVRotation = O.Turn;
        if (O.Moved()) std::copy_n(O.Offset, 2, A.UVOffset);
        D.Alpha = Materials::AlphaMode::Blend, D.VertexAlpha = false;
    }

    // the level's cover on what faces its direction (the level's own maps are among the material's images then)
    void WeatherOf(const Reader& S, ByteView Level, Materials::WeatherCover& W)
    {
        if (!S.Has("s_cover_color") || Level.size() < 6 * sizeof(float)) return;
        W.Albedo = S.Of("s_cover_").On(S.Image("s_cover_color"));
        W.BreakUp = S.Of("s_cover_break_").On(S.Image("s_cover_break"));
        W.Roughness = S.Of("s_cover_").On(S.Image("s_cover_gloss"));
        W.Roughness.Invert = !W.Roughness.Empty();
        W.Normal = S.Of("s_cover_").On(S.Image("s_cover_normal"));
        std::memcpy(W.Direction, Level.data(), sizeof(W.Direction));
        std::memcpy(W.Tint, Level.data() + sizeof(W.Direction), sizeof(W.Tint));
        W.Threshold = S.At("s_cover_threshold"), W.Harshness = S.At("s_cover_harshness", 0, 1.0f), W.NormalStrength = S.At("s_cover_height", 0, 1.0f);
        for (int I = 0; I < 2; I++) W.GlossRange[I] = std::clamp(S.At("s_cover_range", I, 17.0f * (float)I), 0.0f, 17.0f);
    }
}

bool DescribeSurface(const Materials::Recipe* R, const SurfaceConstants& C, const Materials::Source& M, Materials::Description& D)
{
    if (R == nullptr || C.Main.empty() || D.NormalOnly) return false;
    const Reader S(*R, C, M);
    if (const std::string Size = S.Field("s_blob"); !Size.empty() && std::stoull(Size, nullptr, 0) != C.Main.size()) return false;
    std::stringstream Off(S.Field("s_unless"));     // the switches the row was read with off
    for (std::string K; std::getline(Off, K, ',');)
        if (S.On((size_t)std::stoull(K, nullptr, 0))) return false;
    const int Count = std::atoi(S.Field("surf").c_str());
    if (Count < 1 || S.Image("s1_color").Empty()) return false;

    const Place Own = S.Of("s1_");
    std::vector<Layer> Layers;
    for (int N = 1; (Count > 1 || Own.Moved()) && N <= Count; N++)
    {
        Layers.push_back(LayerOf(S, N));
        // a layer or a mask the material has no image of: it stays as it was read before
        if (Layers.back().Albedo.Empty() || (N > 1 && Layers.back().Mask.Empty() && S.Has("s" + std::to_string(N) + "_mask"))) return false;
    }
    const bool Known = D.Color.Empty();
    if (!Layers.empty())
    {
        D.Layers = std::move(Layers);
        D.Color = {};
        if (std::any_of(D.Layers.begin(), D.Layers.end(), [](const Layer& L) { return L.SpecularMetal; })) D.Specular = {}, D.SpecularMask = false;
        // the colour maps' alpha is their tints' mask, or their cover
        if (!S.Has("s_alpha") && !S.Has("s_drops")) D.Alpha = Materials::AlphaMode::Opaque;
    }
    else
    {
        D.Layers.clear();
        D.Albedo = Own.On({ S.Image("s1_color").Path, 0, false });
        Materials::ColorTint T;
        if (TintOf(S, "s1_", T))
        {
            T.Mask = (T.Mask.Path == D.Albedo.Path ? Own : S.Of("s1_tint_")).On(T.Mask);
            D.Color = T;
        }
        else if (Known || D.Color.Mask.Path == D.Albedo.Path) D.Color = {};
        float Value = -1.0f;
        Gloss(S, "s1_", D.Roughness, D.GlossRange, D.RoughnessRange, Value);
        if (Value >= 0.0f) D.RoughnessValue = Value;
        VarianceOf(S, "s1_", D.Variance);
        if (S.On("s1_spec_color_on"))       // the map is what it reflects
            D.Specular = S.Of("s1_spec_").On({ S.Image("s1_spec").Path, 0, false }), D.SpecularMask = false;
        else if (MetalOf(S, "s1_", D.Specular, D.SpecularTint)) D.SpecularMask = D.SpecularMetal = true;
        if (const Map Detail = S.Image("s1_detail"); !Detail.Empty())
            D.DetailNormal = S.Of("s1_detail_").On(Detail), D.DetailNormalStrength = S.At("s1_detail_height", 0, 1.0f);
        if (!S.Has("s_alpha") && !S.Has("s_drops") && D.Alpha == Materials::AlphaMode::Auto) D.Alpha = Materials::AlphaMode::Opaque;
    }
    if (const Map Object = S.Image("s_object"); !Object.Empty())
    {
        auto& O = D.Object;
        O.Image = S.Of("s_object_").On(Object);
        O.How = S.Field("s_object_mode") == "soft" ? Materials::ObjectColor::Mode::SoftLight : Materials::ObjectColor::Mode::Multiply;
        O.Branch = S.Has("s_object_branch"), O.Over = S.Has("s_object_over"), O.TintAfter = S.Has("s_object_tint_after");
        O.Layers = std::atoi(S.Field("s_object_layers").c_str());
        O.Amount = std::clamp(S.At("s_object_amount", 0, 1.0f), 0.0f, 1.0f);
    }
    if (S.Has("s_normal_height") && !D.Normal.Empty())
        D.NormalStrength = std::clamp(S.At("s_normal_height", 0, 1.0f), 0.0f, 8.0f) * (1.0f - std::clamp(S.At("s1_damp"), 0.0f, 1.0f));
    if (S.Has("s_vertex_color")) D.LitVertexColor = true;
    WeatherOf(S, C.Weather, D.Weather);
    if (S.Field("s_state") == "alpha" && S.Field("s_alpha") == "reveal") RevealOf(S, D);
    // a decal projected in a box, drawn on a mesh whose vertices' alpha is its fade
    else if (S.Has("s_projected") && S.Field("s_alpha") == "map") D.Alpha = Materials::AlphaMode::Blend, D.VertexAlpha = true;
    return true;
}
}
