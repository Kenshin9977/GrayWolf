#include "stdafx.h"

#include "Games/IW/IwCamoRecord.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Games/IW/IwCamoTable.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <sstream>
#include <vector>

// How a layer is laid, as the weapons' pixel shaders do it:
//   p = M ((uv - 0.5) centred + 0.5) scale + offset, uv the first set, M the turn, scale and offset the camo's and
//   the weapon material's together;
//   weight = its mask's red at p x the weapon mask's channel at uv;
//   colour and reflectance mixed by the weight, the normal added times it, the occlusion and the gloss mixed (Vanguard:
//   the lowest occlusion, the gloss both surfaces have together), the layers one after the other.
// The function filling the record moves it: offset += frac(time / ms), turn = rotation + 2 pi frac(time / ms).
// Not followed, and said in CamoMaterial::Unread: the weapon materials whose flags for a layer are not the usual ones
// (about one in a hundred: multiplied or overlaid colour, a worn edge). Nor is the light some weapons' own materials add.
namespace IwCamoRecord
{
namespace
{
    using ExportNaming::At;
    using Materials::CamoMaterial;
    constexpr int Layers = 3;
    constexpr std::array<const char*, Layers> Uses{ "colour", "normal_gloss_occlusion", "mask" };
    enum Use : uint32_t { Colour, Nog, Mask };

    float Real(const ByteView& B, int64_t Pos)
    {
        const float V = At<float>(B, Pos);
        return std::isfinite(V) ? V : 0.0f;
    }
    Json Pair(const ByteView& B, int64_t Pos) { return Json::array({ Real(B, Pos), Real(B, Pos + 4) }); }
    float Scale(const ByteView& B, int64_t Pos, const Layout& L) { return L.Of256 ? (At<uint8_t>(B, Pos) + 1) / 256.0f : At<uint8_t>(B, Pos) / 255.0f; }
    Json Range(const ByteView& B, int64_t Pos, const Layout& L) { return Json::array({ Scale(B, Pos, L), At<uint8_t>(B, Pos + 1) / (L.Of256 ? 256.0f : 255.0f) }); }

    void Take(const Json& J, const char* Key, float (&Out)[2])
    {
        if (const auto It = J.find(Key); It != J.end() && It->is_array() && It->size() >= 2) Out[0] = (*It)[0].get<float>(), Out[1] = (*It)[1].get<float>();
    }
    // the image of a layer's use in a camo's JSON, "" none
    std::string ImageOf(const Json& Camo, int Layer, Use U)
    {
        for (const auto& I : Camo.value("images", Json::array()))
            if (I.value("layer", -1) == Layer && I.value("usage", std::string()) == Uses[U]) return I.value("image", std::string());
        return std::string();
    }

    class Wear final : public Materials::ICamo
    {
    public:
        Wear(std::shared_ptr<const Json> Camo, std::string Display, const Layout& L, Places Of)
            : Camo(std::move(Camo)), Display(std::move(Display)), Where(L), Of(std::move(Of))
        {
        }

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
                for (const Use U : { Colour, Nog, Mask })
                    if (std::string I = ImageOf(*Camo, Layer, U); !I.empty()) M.Images.emplace_back(ImageUsageType::Unknown, U + 1, ExportWriters::ImageElsewhere, std::move(I));
                Out.push_back(std::move(M));
            }
            return Out;
        }

        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model, const std::vector<Materials::Source>& Worn) const override
        {
            const Json All = Camo->value("layers", Json::array());
            if (All.size() != Worn.size()) return nullptr;
            auto Set = std::make_shared<Materials::CamoSet>();
            Set->Name = Camo->value("name", std::string()), Set->Display = Display;
            for (const Materials::Source& Base : Model)
            {
                const auto* Cover = Base.BySemantic(Where.WeaponMask);
                if (Cover == nullptr) continue;
                std::istringstream Own(Of ? Of(Base.Name) : std::string());
                std::array<Place, Layers> At;
                for (Place& P : At)
                    if (Place Q; Own >> Q.Flags >> Q.Scale[0] >> Q.Scale[1] >> Q.Offset[0] >> Q.Offset[1]) P = Q;
                for (size_t N = 0; N < All.size(); N++)
                {
                    // a material takes the layers it has a colour slot for
                    const int Layer = All[N].value("layer", 0);
                    if (Base.BySemantic(Where.Colour + (uint32_t)Layer) == nullptr) continue;
                    CamoMaterial M = Laid(All[N], Worn[N]);
                    M.MixesOcclusion = !Where.Combines, M.CombinesGloss = Where.Combines;
                    if (M.Stack.Through.Empty()) continue;
                    const Place& P = At[(size_t)std::clamp(Layer, 0, Layers - 1)];
                    for (int C = 0; C < 2; C++) M.Motion.Tile[C] *= P.Scale[C], M.Motion.Offset[C] += P.Offset[C];
                    if (P.Flags != 0 && P.Flags != Where.Flags) M.Unread.push_back(std::format("the weapon material's own way of laying it (flags {:x})", P.Flags));
                    M.Base = Base.Name, M.Mask = { Cover->Path, All[N].value("weapon_mask_channel", 0), false };
                    Set->Materials.push_back(std::move(M));
                }
            }
            return Set->Materials.empty() ? nullptr : Set;
        }

    private:
        // a weapon material's own of a layer
        struct Place
        {
            uint32_t Flags = 0;   // 0: not said
            float Scale[2] = { 1, 1 }, Offset[2] = { 0, 0 };
        };
        // a layer as it is on any material
        static CamoMaterial Laid(const Json& L, const Materials::Source& Worn)
        {
            const auto Image = [&](Use U) {
                const auto* I = Worn.BySemantic(U + 1);
                return I != nullptr ? I->Path : std::string();
            };
            CamoMaterial M;
            M.Material = Worn.Name, M.MaterialLayer = L.value("layer", 0) + 1;
            M.Stacked = M.KeepsBaseNormal = true, M.UVSet = 0, M.NormalBlend = 1;

            Materials::UvMotion& U = M.Motion;
            U.Corner = true;
            Take(L, "uv_centred_scale", U.Centred), Take(L, "uv_scale", U.Tile), Take(L, "uv_offset", U.Offset);
            U.Rotate = L.value("uv_rotation", 0.0f) * 57.29577951f;
            if (const float Ms = L.value("ms_per_turn", 0.0f); Ms != 0) U.TurnRate = 360000.0f / Ms;
            float Ms[2] = { 0, 0 };
            Take(L, "ms_per_unit", Ms);
            for (int C = 0; C < 2; C++) U.Scroll[C] = Ms[C] != 0 ? 1000.0f / Ms[C] : 0.0f;
            if (const int Cells = L.value("columns", 1) * L.value("rows", 1); Cells > 1)
            {
                // (the last cell is shown for no time: trunc((cells - 1) frac(time / ms)))
                U.Columns = L.value("columns", 1), U.Rows = L.value("rows", 1);
                U.FrameTime = L.value("ms_per_loop", 1000.0f) / 1000.0f / (float)Cells;
            }

            if (const std::string P = Image(Colour); !P.empty())
            {
                M.Surface.Albedo = { P, 0, false };
                M.Surface.MetalEnc = Materials::Description::MetalEncoding::ReflectanceLinear;
                M.Surface.Color.Whole = true;
                const Json Tint = L.value("tint", Json::array());
                for (size_t C = 0; C < 3; C++) M.Surface.Color.Color[C] = C < Tint.size() ? Tint[C].get<float>() / 255.0f : 1.0f;
                Take(L, "reflectance_range", M.ReflectanceRange);
            }
            if (const std::string P = Image(Nog); !P.empty())
            {
                M.Surface.Normal = { P, 0, false }, M.Surface.NormalEnc = Materials::NormalEncoding::Oct;
                M.Surface.Roughness = { P, 0, true }, M.Surface.Occlusion = { P, 2, false };
                Take(L, "gloss_range", M.GlossRange);
                M.NormalScale = L.value("normal_strength", 1.0f);
            }
            M.Stack.Through = { Image(Mask), 0, false };
            return M;
        }

        std::shared_ptr<const Json> Camo;
        std::string Display;
        Layout Where;
        Places Of;
    };
}

namespace
{
    float Half(uint32_t V)
    {
        const float M = (float)(V & 0x3ff) / 1024.0f;
        const int E = (int)(V >> 10 & 31);
        const float F = E == 0 ? std::ldexp(M, -14) : std::ldexp(1.0f + M, E - 15);
        return V & 0x8000 ? -F : F;
    }
    // a layer's placement among a material's constants: {u32 flags, halves cos and sin, scale, offset}
    struct Constants { uint32_t Flags, Turn, Scale, Offset; };
    bool Placement(const Constants& C)
    {
        const float A = Half(C.Turn & 0xffff), B = Half(C.Turn >> 16);
        return std::abs(A * A + B * B - 1) < 0.01f && C.Flags < 0x10000;
    }
    std::string Said(const std::vector<Constants>& Of, uint32_t Usual)
    {
        std::string Out;
        bool Other = false;
        for (const Constants& C : Of)
        {
            Other = Other || C.Flags != Usual || C.Scale != 0x3c003c00 || C.Offset != 0;
            Out += std::format("{} {} {} {} {} ", C.Flags, Half(C.Scale & 0xffff), Half(C.Scale >> 16), Half(C.Offset & 0xffff), Half(C.Offset >> 16));
        }
        return Other ? Out : std::string();
    }
}

// Its pixel constants (material 0x68, a buffer 0x110 bytes: the pixel stage's size 0xc and bytes 0x28): the placements
// met in order, the first the base's
std::string PlacesModernWarfare2019(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& To)
{
    std::vector<Constants> Found;
    const int64_t Buffer = At<uint8_t>(Zone, Material + 0x1e) != 0 ? To(Material + 0x68) : -1;
    const int64_t Bytes = Buffer >= 0 ? To(Buffer + 0x28) : -1;
    const int64_t Size = Bytes >= 0 ? At<uint32_t>(Zone, Buffer + 0xc) : 0;
    if (Bytes < 0 || Bytes + Size > (int64_t)Zone.size()) return std::string();
    for (int64_t P = 16; P + 16 <= Size && Found.size() <= (size_t)Layers; P += 16)
        if (const auto C = At<Constants>(Zone, Bytes + P); Placement(C)) Found.push_back(C);
    if (Found.size() < 2) return std::string();
    Found.erase(Found.begin());
    return Said(Found, ModernWarfare2019().Flags);
}
// Its constants (material 0x40, count u8 0x1d): {u32 index, 16 bytes}, the index k of a placement its layer, 0 the base's
std::string PlacesVanguard(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& To)
{
    std::vector<Constants> Found;
    const int64_t List = To(Material + 0x40), Count = At<uint8_t>(Zone, Material + 0x1d);
    if (List < 0 || List + 20 * Count > (int64_t)Zone.size()) return std::string();
    for (uint32_t Layer = 1; Layer <= (uint32_t)Layers; Layer++)
        for (int64_t K = 0; K < Count; K++)
            if (At<uint32_t>(Zone, List + 20 * K) == Layer && Found.size() + 1 == Layer)
                if (const auto C = At<Constants>(Zone, List + 20 * K + 4); Placement(C)) Found.push_back(C);
    return Found.empty() ? std::string() : Said(Found, Vanguard().Flags);
}

const Layout& ModernWarfare2019()
{
    static const Layout L;
    return L;
}
const Layout& Vanguard()
{
    // (0x24 more before the placement)
    static const Layout L{ .Placement = 0x64, .Rotation = 0x94, .CentredScale = 0xd0, .TurnTime = 0xe8, .ScrollTime = 0xf4, .FlipbookTime = 0x10c,
                           .Columns = 0x118, .Rows = 0x11b, .MaskChannels = 0x11e, .NogMap = 9, .Mask = 0x19, .Of256 = false, .Combines = true, .Flags = 0x83f, .WeaponMask = 0x9f };
    return L;
}

void Describe(const ByteView& Image, int64_t Pos, const Layout& L, Json& Out)
{
    if (Pos < 0 || Pos + L.MaskChannels + 1 > (int64_t)Image.size()) return;
    std::array<bool, Layers> Holds{};
    if (const auto Slots = Out.find("images"); Slots != Out.end())
        for (auto& I : *Slots)
        {
            const uint32_t S = (uint32_t)std::strtoul(I.value("semantic", std::string("0")).c_str(), nullptr, 16);
            for (const auto& [First, U] : { std::pair(L.Colour, Colour), std::pair(L.NogMap, Nog), std::pair(L.Mask, Mask) })
                if (S >= First && S < First + Layers) I["usage"] = Uses[U], I["layer"] = S - First, Holds[S - First] = true;
        }
    Json All = Json::array();
    for (int K = 0; K < Layers; K++)
    {
        if (!Holds[K]) continue;
        Json J;
        J["layer"] = K;
        J["uv_scale"] = Pair(Image, Pos + L.Placement + 16 * K), J["uv_offset"] = Pair(Image, Pos + L.Placement + 16 * K + 8);
        J["uv_rotation"] = Real(Image, Pos + L.Rotation + 4 * K), J["uv_centred_scale"] = Pair(Image, Pos + L.CentredScale + 8 * K);
        const int64_t Tint = Pos + L.Tint + 4 * K;
        J["tint"] = Json::array({ At<uint8_t>(Image, Tint), At<uint8_t>(Image, Tint + 1), At<uint8_t>(Image, Tint + 2) });
        J["reflectance_range"] = Range(Image, Pos + L.Reflectance + 4 * K, L), J["gloss_range"] = Range(Image, Pos + L.Nog + 4 * K, L);
        J["normal_strength"] = Scale(Image, Pos + L.Nog + 4 * K + 2, L);
        J["weapon_mask_channel"] = At<uint8_t>(Image, Pos + L.MaskChannels) >> (2 * K) & 3;
        if (const float Ms = Real(Image, Pos + L.TurnTime + 4 * K); Ms != 0) J["ms_per_turn"] = Ms;
        if (Real(Image, Pos + L.ScrollTime + 8 * K) != 0 || Real(Image, Pos + L.ScrollTime + 8 * K + 4) != 0) J["ms_per_unit"] = Pair(Image, Pos + L.ScrollTime + 8 * K);
        if (const int C = At<uint8_t>(Image, Pos + L.Columns + K), R = At<uint8_t>(Image, Pos + L.Rows + K); C * R > 1)
            J["columns"] = C, J["rows"] = R, J["ms_per_loop"] = Real(Image, Pos + L.FlipbookTime + 4 * K);
        All.push_back(std::move(J));
    }
    if (!All.empty()) Out["layers"] = std::move(All);
}

bool OfVehicle(const std::string& Camo) { return ExportNaming::Lower(Camo).find("veh") != std::string::npos; }

IwCamoBook::Maker Wears(const Layout& L, bool ByGame, Places Of)
{
    IwCamoBook::Maker M;
    M.Make = [L, Of = std::move(Of)](std::shared_ptr<const Json> Camo, std::string Display) -> std::shared_ptr<const Materials::ICamo> {
        return std::make_shared<Wear>(std::move(Camo), std::move(Display), L, Of);
    };
    // (its layers it has a colour slot for: how it lays them plays no part)
    M.Takes = [L](const Materials::Source& Base) {
        std::string Out;
        if (Base.BySemantic(L.WeaponMask) == nullptr) return Out;
        for (int K = 0; K < Layers; K++)
            if (Base.BySemantic(L.Colour + (uint32_t)K) != nullptr) Out += (char)('0' + K);
        return Out;
    };
    // Warzone's weapons of Cold War (t9) and of Vanguard (s4) take those games' camos, by the names (not read in a rule of the game)
    M.Suits = [ByGame](const std::string& Model, const Json& Camo) {
        const std::string Name = Camo.value("name", std::string());
        return !OfVehicle(Name) && (!ByGame || std::string_view(IwCamoTable::GameOf(Model, "")) == IwCamoTable::GameOf(Name, ""));
    };
    return M;
}
}
