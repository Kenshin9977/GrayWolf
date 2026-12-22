#include "stdafx.h"

#include "Games/MWIII/MWIIICamo.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/IW/IwctxReaders.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <unordered_map>

// How a layer is laid, as the weapons' pixel shaders do it (t in seconds):
//   uv the material's first or second set (SecondUv), d = 2 distortion(uv scale + scroll t) - 1;
//   p = turn((uv - 0.5 + d amount) centred + 0.5) scale + offset + scroll t, the flipbook's cell a slice of an array image;
//   weight = the camo mask's channel at the first set, or, with a mask of the layer's own, an edge through it;
//   colour (x its tint, sRGB), reflectance and light mixed by the weight, the normal added, the occlusion the lowest of
//   both, the gloss mixed or combined with the surface's; the layers one after the other.
// The camo's times are milliseconds a turn, a UV unit, a whole sheet (Modern Warfare II's shaders take the rates times
// 1000 t; Modern Warfare 2019's and Vanguard's exes work them out as 1 / ms). Taken for granted: the reflectance's and the gloss's ranges and the normal's strength are whole (the shader scales each
// by a byte no field of the asset holds). Left out: the mask x the weapon's vertex colours, and the weapon's own layers
// that come back where the camo does not go.
namespace MWIIICamo
{
namespace
{
    using Materials::CamoMaterial;
    using IwCamoLook::Json;

    // an image's use as its semantic, in IwCamoLayers::Describe's words
    constexpr std::array<const char*, 5> Uses{ "colour", "normal_gloss_occlusion", "mask", "emissive", "uv_distortion" };
    enum Use : uint32_t { Colour, Nog, Mask, Emissive, Distortion };

    // the camo's flags, a layer's at its place from the first's
    constexpr uint32_t GlossMixed = 0x1000, ThroughMask = 0x8000, WeightDriven = 0x800000, DistortionSecond = 0x4000000;

    void Pair(const Json& J, const char* Key, float (&Out)[2])
    {
        if (const auto It = J.find(Key); It != J.end() && It->is_array() && It->size() >= 2) Out[0] = (*It)[0].get<float>(), Out[1] = (*It)[1].get<float>();
    }
    float Linear(float V) { return V <= 0.04045f ? V / 12.92f : std::pow((V + 0.055f) / 1.055f, 2.4f); }

    // a layer's image of that use in the camo's JSON (the distortion: the camo's), null none
    const Json* ImageOf(const Json& Camo, int Layer, Use U)
    {
        const auto All = Camo.find("images");
        if (All == Camo.end()) return nullptr;
        for (const auto& I : *All)
            if (I.value("usage", std::string()) == Uses[U] && (U == Distortion || I.value("layer", -1) == Layer)) return &I;
        return nullptr;
    }

    class Wear final : public Materials::ICamo
    {
    public:
        Wear(std::shared_ptr<const Json> Camo, std::string Display) : Camo(std::move(Camo)), Display(std::move(Display)) {}

        // one a layer of the camo, its images by their use
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const override
        {
            std::vector<XMaterial_t> Out;
            if (Bases.empty()) return Out;
            for (const auto& L : Camo->value("layers", Json::array()))
            {
                const int Layer = L.value("layer", 0);
                XMaterial_t M(0);
                M.MaterialName = std::format("{}_layer_{}", Camo->value("name", std::string()), Layer);
                for (const Use U : { Colour, Nog, Mask, Emissive, Distortion })
                    if (const Json* I = ImageOf(*Camo, Layer, U))
                        M.Images.emplace_back(ImageUsageType::Unknown, U + 1, ExportWriters::ImageElsewhere, I->value("image", std::string()));
                Out.push_back(std::move(M));
            }
            return Out;
        }

        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model, const std::vector<Materials::Source>& Worn) const override
        {
            const Json All = Camo->value("layers", Json::array());
            if (All.size() != Worn.size()) return nullptr;
            const uint32_t Flags = (uint32_t)std::strtoul(Camo->value("camo_flags", std::string("0")).c_str(), nullptr, 16);
            auto Set = std::make_shared<Materials::CamoSet>();
            Set->Name = Camo->value("name", std::string()), Set->Display = Display;
            for (const Materials::Source& Base : Model)
            {
                const auto* Cover = Base.BySemantic(MaskSlot);
                if (Cover == nullptr || (Base.TakesCamo & Masked) == 0) continue;
                for (size_t N = 0; N < All.size(); N++)
                {
                    const int K = All[N].value("layer", 0);
                    if (K > 2 || (Base.TakesCamo & (Layer << K)) == 0) continue;
                    CamoMaterial M = Laid(All[N], Worn[N], Flags);
                    // the mask's channel: 0 its alpha, then red, green, blue
                    M.Base = Base.Name, M.Mask = { Cover->Path, (int)((Flags >> (2 * K) & 3) + 3) % 4, false };
                    M.SecondUV = (Base.TakesCamo & SecondUv) != 0, M.UVSet = M.SecondUV ? 1 : 0;
                    Set->Materials.push_back(std::move(M));
                }
            }
            return Set->Materials.empty() ? nullptr : Set;
        }

    private:
        // a layer as it is on any material
        CamoMaterial Laid(const Json& L, const Materials::Source& From, uint32_t Flags) const
        {
            const auto Image = [&](Use U) {
                const auto* I = From.BySemantic(U + 1);
                return I != nullptr ? I->Path : std::string();
            };
            const int K = L.value("layer", 0);
            CamoMaterial M;
            M.Material = From.Name, M.MaterialLayer = K + 1;
            M.Stacked = M.KeepsBaseNormal = true, M.NormalBlend = 1, M.CombinesGloss = (Flags & (GlossMixed << K)) == 0;

            Materials::UvMotion& U = M.Motion;
            U.Corner = true;
            Pair(L, "uv_centred_scale", U.Centred), Pair(L, "uv_scale", U.Tile), Pair(L, "uv_offset", U.Offset);
            U.Rotate = L.value("uv_rotation", 0.0f) * 57.29577951f;
            M.Push[0] = M.Push[1] = L.value("distortion_amount", 0.0f);
            for (const auto& T : Camo->value("animation", Json::object()).value("tracks", Json::array()))
            {
                const std::string Name = T.value("track", std::string());
                if (Name == "distortion_scroll") Pair(T, "uv_per_second", M.Flow.Motion.Scroll);
                if (T.value("layer", -1) != K) continue;
                if (Name == "uv_rotation") U.TurnRate = 360000.0f / T.value("ms_per_turn", 1.0f);
                else if (Name == "uv_scroll")
                {
                    float Ms[2] = { 0, 0 };
                    Pair(T, "ms_per_unit", Ms);
                    for (int C = 0; C < 2; C++) U.Scroll[C] = Ms[C] != 0 ? 1000.0f / Ms[C] : 0.0f;
                }
                else if (Name == "flipbook")
                {
                    U.Columns = T.value("columns", 1), U.Rows = T.value("rows", 1);
                    U.FrameTime = T.value("ms_per_loop", 0.0f) / 1000.0f / (float)(U.Columns * U.Rows);
                    for (const auto& [Of, One] : { std::pair(Colour, CamoMaterial::OneColour), std::pair(Nog, CamoMaterial::OneNog),
                                                   std::pair(Mask, CamoMaterial::OneThrough), std::pair(Emissive, CamoMaterial::OneLight) })
                        if (const Json* I = ImageOf(*Camo, K, Of); I != nullptr && !I->contains("grid")) M.OneImage |= (uint8_t)One;
                }
            }

            if (const std::string P = Image(Colour); !P.empty())
            {
                M.Surface.Albedo = { P, 0, false };
                M.Surface.MetalEnc = Materials::Description::MetalEncoding::ReflectanceLinear;
                M.Surface.Color.Whole = true;
                const Json Tint = L.value("tint", Json::array());
                for (size_t C = 0; C < 3; C++) M.Surface.Color.Color[C] = C < Tint.size() ? Linear(Tint[C].get<float>() / 255.0f) : 1.0f;
            }
            if (const std::string P = Image(Nog); !P.empty())
            {
                M.Surface.Normal = { P, 0, false }, M.Surface.NormalEnc = Materials::NormalEncoding::Oct;
                M.Surface.Roughness = { P, 0, true }, M.Surface.Occlusion = { P, 2, false };
            }
            if (const std::string P = Image(Emissive); !P.empty())
            {
                Materials::GlowLayer G;
                G.Image = { P, 0, false };
                const Json E = L.value("emission", Json::array());
                for (size_t C = 0; C < 3 && C < E.size(); C++) G.Color[C] = E[C].get<float>();
                M.Glow.push_back(std::move(G));
            }
            if (const std::string P = Image(Mask); !P.empty() && (Flags & (ThroughMask << K)) != 0)
            {
                M.Stack.Through = { P, 0, false }, M.Stack.By = Materials::StackCover::Mode::Edge;
                Pair(L, "mask_edge", M.Stack.Edge);
                if (M.Stack.Driven = (Flags & (WeightDriven << K)) != 0; M.Stack.Driven) M.Unread.push_back("the value its weight waits for");
            }
            if (const std::string P = Image(Distortion); !P.empty() && M.Push[0] != 0)
            {
                M.Flow.Image = { P, 0, false }, M.Flow.BaseUV = (Flags & DistortionSecond) == 0, M.Flow.Motion.Corner = true;
                if (const auto D = Camo->find("distortion"); D != Camo->end()) Pair(*D, "uv_scale", M.Flow.Motion.Tile);
            }
            else M.Flow = {};
            return M;
        }

        std::shared_ptr<const Json> Camo;
        std::string Display;
    };
}

void Grids(const ByteView& Image, int64_t Camo, const std::function<int64_t(int64_t Field)>& At, Json& Out)
{
    const auto Slots = Out.find("images");
    if (Slots == Out.end()) return;
    for (auto& I : *Slots)
    {
        // (an image's record: slices u16 0x26, their columns and rows u8 0x28, 0x29)
        const int64_t Record = At(Camo + (int64_t)std::strtoul(I.value("offset", std::string("0")).c_str(), nullptr, 16));
        if (Record < 0 || Record + 0x2a > (int64_t)Image.size()) continue;
        const int Columns = ExportNaming::At<uint8_t>(Image, Record + 0x28), Rows = ExportNaming::At<uint8_t>(Image, Record + 0x29);
        if (Columns * Rows > 1 && ExportNaming::At<uint16_t>(Image, Record + 0x26) == Columns * Rows) I["grid"] = Json::array({ Columns, Rows });
    }
}

std::string NameOf(uint64_t Hash)
{
    constexpr uint64_t Mask = (1ull << 60) - 1;
    static const auto Names = [] {
        std::unordered_map<uint64_t, std::string> Out;
        const auto Add = [&](std::string Name) {
            const uint64_t H = IwctxReaders::AssetHash(Name) & Mask;
            Out.emplace(H, std::move(Name));
        };
        for (const char* Family : { "jup_camo_", "jup_camo_ob_", "jup_camo_ob_iw9_" })
        {
            for (int N = 1; N <= 40; N++)
                for (char C = 'a'; C <= 'z'; C++) Add(std::format("{}{:02}{}", Family, N, C));
            for (int N = 1; N <= 9; N++) Add(std::format("{}comp_{:02}", Family, N));
        }
        for (const char* Family : { "jup_camo_special", "jup_camo_ranked", "jup_camo_events", "jup_camo_eventsa", "jup_camo_special_01" })
            for (char C = 'a'; C <= 'z'; C++) Add(std::format("{}{}", Family, C));
        for (int N = 1; N <= 9; N++) Add(std::format("camo_comp_{:02}", N));
        return Out;
    }();
    const auto Found = Names.find(Hash & Mask);
    return Found != Names.end() ? Found->second : std::string();
}

// (956 of the 988 named camos of Modern Warfare III: 617 by jup_camos/, 339 by camos/; its four masteries have no such
// key: named by their challenges' ones, in the order gold, platinum, element, orion of Modern Warfare II's)
std::vector<std::string> NameKeys(const std::string& Camo)
{
    const std::string Name = ExportNaming::Lower(Camo);
    std::vector<std::string> Out{ "jup_camos/" + Name, "camos/" + Name };
    for (const auto& [Of, Key] : { std::pair("jup_camo_comp_01", "cas/gold_jup_mp"), std::pair("jup_camo_comp_02", "cas/platinum_jup_mp"),
                                   std::pair("jup_camo_comp_03", "cas/element_jup_mp"), std::pair("jup_camo_comp_04", "cas/orion_jup_mp") })
        if (Name == Of) Out.push_back(Key);
    return Out;
}

const std::vector<std::string>& NameZones()
{
    static const std::vector<std::string> Zones{ "global_stream_mp", "global_shared_mp", "frontend_ui", "global" };
    return Zones;
}

IwCamoBook::Maker Wears()
{
    IwCamoBook::Maker M;
    M.Make = [](std::shared_ptr<const Json> Camo, std::string Display) -> std::shared_ptr<const Materials::ICamo> {
        return std::make_shared<Wear>(std::move(Camo), std::move(Display));
    };
    M.Takes = [](const Materials::Source& Base) {
        const int Of = (Base.TakesCamo & Masked) != 0 && Base.BySemantic(MaskSlot) != nullptr ? Base.TakesCamo & 7 * Layer : 0;
        return Of != 0 ? std::to_string(Of) : std::string();
    };
    return M;
}
}
