#include "stdafx.h"

#include "Games/IW/IwCamoLayers.h"

#include "ExportNaming.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>

namespace IwCamoLayers
{
    namespace
    {
        using ExportNaming::At;

        // a layer's flags (Black Ops 7's shaders)
        constexpr uint32_t ThroughMask = 0x8, WeightAnimated = 0x20, WeaponMask = 0x40, MaskMultiplies = 0x80, ValuesAnimated = 0x100,
                           MaskWave = 0x600, MaskInverted = 0x800, Fresnel = 0x1000, FresnelInverted = 0x2000;

        // materialanimation: what it animates, each a params asset (its records at Params) and, past the two
        // that give a number themselves, the asset its keys are in. Read in the functions that run it
        // (Black Ops 7 0x7a7eae8 and 0x7a793d0, Modern Warfare 4 0xb59c5d0 and 0xb59c900): record K drives
        // the weapon material's layer K
        enum class KeyType { None, Colour, Uv, Number, Frame };
        struct Target { const char* Track; int64_t Params, Keys; KeyType Type; };
        constexpr Target Weight{ "mask_weight", 0x08, -1, KeyType::None };
        constexpr std::array<Target, 6> Values{ {
            { "emission_intensity", 0x10, -1, KeyType::None },
            { "tint", 0x18, 0x20, KeyType::Colour },
            { "emission", 0x28, 0x30, KeyType::Colour },
            { "uv_offset", 0x38, 0x40, KeyType::Uv },
            { "distortion_amount", 0x48, 0x50, KeyType::Number },
            { "flipbook_frame", 0x58, 0x60, KeyType::Frame },
        } };
        constexpr int64_t RecordSize = 0x88;

        // the fields from the mask's on, moved
        void Move(Layout& L, int64_t Before, int64_t After)
        {
            L.MaskEdge += Before, L.Emission += Before, L.DistortionScroll += Before, L.DistortionScale += Before;
            L.DistortionAmount += After, L.Depth += After, L.FresnelPower += After, L.FresnelScale += After;
            L.SecondaryEmission += After, L.SecondaryRange += After;
        }
        constexpr uint32_t ManyRecords = 64;

        float Real(const ByteView& B, int64_t Pos)
        {
            const float V = At<float>(B, Pos);
            return std::isfinite(V) ? V : 0.0f;
        }
        Json Reals(const ByteView& B, int64_t Pos, int Count)
        {
            Json J = Json::array();
            for (int K = 0; K < Count; K++) J.push_back(Real(B, Pos + 4 * K));
            return J;
        }
        Json Tint(const ByteView& B, int64_t Pos)
        {
            Json J = Json::array();
            for (int K = 0; K < 4; K++) J.push_back(At<uint8_t>(B, Pos + K));
            return J;
        }

        // a materialanimationparams record: a number from 0 to 1 by time (driver), bent (curve), then
        // brought into range. Black Ops 7 0x7a78e30 (driver), 0x7a78c50 (curve), 0x7a78a00 (range)
        Json Drive(const ByteView& B, int64_t Pos, const Layout& L, bool Scaled)
        {
            const auto Byte = [&](int64_t K) { return At<uint8_t>(B, Pos + K + L.RecordBytes); };
            Json J;
            const int Driver = Byte(0x71), Curve = Byte(0x72);
            if (Driver == 0) J["driver"] = "loop";
            else if (Driver == 1) J["driver"] = "ping_pong";
            else if (Driver == 2)
            {
                // sums of gradient noise over ms, about offset
                J["driver"] = "noise";
                J["noise"]["frequency"] = Real(B, Pos + 0x28), J["noise"]["amplitude"] = Real(B, Pos + 0x38);
                J["noise"]["offset"] = Real(B, Pos + 0x48), J["noise"]["persistence"] = Real(B, Pos + 0x58);
                J["noise"]["octaves"] = At<int32_t>(B, Pos + 0x64), J["noise"]["seed"] = At<int32_t>(B, Pos + 0x68);
                J["noise"]["normalized"] = At<uint8_t>(B, Pos + 0x6c) != 0;
            }
            else
            {
                // a value the game sets (which: its number), or the time since it was set
                J["driver"] = At<uint8_t>(B, Pos + 0x70) != 0 ? "game_value" : "since_game_value";
                J["game_value"] = Driver - 3;
            }
            if (Driver < 2 || (Driver > 2 && At<uint8_t>(B, Pos + 0x70) == 0)) J["period_ms"] = At<int32_t>(B, Pos + 0x14);
            // smooth: (1 - cos(pi x)) / 2; triangle: up to 1 at peak, down to 0
            constexpr std::array<const char*, 5> Curves{ "linear", "inverted", "triangle", "smooth", "graph" };
            J["curve"] = Curve < (int)Curves.size() ? Curves[(size_t)Curve] : "zero";
            if (Curve == 2) J["peak"] = Real(B, Pos + 8);
            if (Curve == 4) J["graph"] = std::format("{:016x}", At<uint64_t>(B, Pos + 0x80));
            J["range"] = Reals(B, Pos + 0xc, 2);
            // a range inside one of so many steps, another at random each period
            if (Byte(0x73) != 0) J["random_steps"] = At<int32_t>(B, Pos + 0x18);
            if (Scaled) J["scale"] = Real(B, Pos + L.RecordScale);
            return J;
        }

        // the keys {time, value} of a target's record, the driven number their time: two keys' value
        // between them (interpolate false: the first's), a frame rounded down
        Json Keys(const ByteView& B, int64_t Asset, const Target& T, uint32_t Index, const std::function<int64_t(int64_t)>& At0, bool& Steps)
        {
            Json Out = Json::array();
            const int64_t Field = T.Type == KeyType::Frame ? 0x10 : 8;
            const int64_t List = At0(Asset + Field);
            if (List < 0 || Index >= At<uint32_t>(B, Asset + Field + 8)) return Out;
            const int64_t Rec = List + Index * 0x10;
            const bool Colour = T.Type == KeyType::Colour;
            Steps = Colour && At<uint8_t>(B, Rec) == 0;
            const int64_t First = At0(Rec + (Colour ? 8 : 0));
            const uint32_t Count = First >= 0 ? std::min(At<uint32_t>(B, Rec + (Colour ? 4 : 8)), ManyRecords) : 0;
            const int64_t Size = Colour ? 20 : T.Type == KeyType::Uv ? 12 : 8;
            for (uint32_t I = 0; I < Count; I++)
            {
                const int64_t Key = First + I * Size;
                Json J;
                J["time"] = Real(B, Key);
                if (Colour) J["color"] = Reals(B, Key + 4, 4);
                else if (T.Type == KeyType::Uv) J["offset"] = Reals(B, Key + 4, 2);
                else if (T.Type == KeyType::Frame) J["frame"] = At<int32_t>(B, Key + 4);
                else J["amount"] = Real(B, Key + 4);
                Out.push_back(std::move(J));
            }
            return Out;
        }

        // a target's track of the materialanimation at Pos for a material layer: nothing when it does not
        // drive it
        Json Animated(const ByteView& B, int64_t Pos, const Target& T, uint32_t MaterialLayer, const Layout& L,
                      const std::function<int64_t(int64_t)>& At0)
        {
            if (At<uint64_t>(B, Pos + T.Params) == 0) return {};
            const int64_t Params = At0(Pos + T.Params);
            if (Params < 0) return { { "where", "other zone" } };
            const int64_t List = At0(Params + L.ParamsList);
            if (List < 0 || MaterialLayer >= At<uint32_t>(B, Params + L.ParamsCount)) return {};
            const int64_t Rec = List + MaterialLayer * RecordSize;
            if (At<uint8_t>(B, Rec + 0x6d) == 0) return {};
            Json J = Drive(B, Rec, L, T.Params == 0x10);
            if (T.Keys < 0) return J;
            if (At<uint64_t>(B, Pos + T.Keys) == 0) return {};
            const int64_t Asset = At0(Pos + T.Keys);
            if (Asset < 0) { J["keys_where"] = "other zone"; return J; }
            bool Steps = false;
            J["keys"] = Keys(B, Asset, T, MaterialLayer, At0, Steps);
            if (Steps) J["interpolate"] = false;
            return J;
        }
    }

    const Layout& BlackOps7()
    {
        static const Layout L;
        return L;
    }

    // Black Ops 6 (0x4e0): Black Ops 7's without the seven floats at its 0x350; a params asset's list at 0x10
    const Layout& BlackOps6()
    {
        static const Layout L = [] {
            Layout L;
            Move(L, -0x1c, -0x1c);
            L.ParamsList = 0x10, L.ParamsCount = 0x18;
            return L;
        }();
        return L;
    }

    // Modern Warfare 4 (0x510, the 2026-12-04 update): two more pointers before the layers, two more
    // floats before the distortion amounts; its layers laid by the same code
    // (weapon shaders 46f8b532b860516b, 1b2fe0e3fb42cff3)
    const Layout& ModernWarfare4()
    {
        static const Layout L = [] {
            Layout L;
            L.MaterialLayer += 0x10, L.Flags += 0x10, L.CamoFlags += 0x10, L.Tint += 0x10, L.Placement += 0x10, L.Rotation += 0x10;
            L.CentredScale += 0x10, L.TurnTime += 0x10, L.ScrollTime += 0x10, L.FlipbookTime += 0x10, L.Columns += 0x10, L.Rows += 0x10;
            Move(L, 0x10, 0x18);
            L.Animation = 0x138, L.RecordBytes = 1, L.RecordScale = 0x7c;   // its flags renumbered from the fifth image's on (bit 15, not 14)
            return L;
        }();
        return L;
    }

    // Modern Warfare III (0x1d0): the same fields for three layers (its camos use two) of four images,
    // the flags the camo's alone; no camo holds a materialanimation
    const Layout& ModernWarfareIII()
    {
        static const Layout L = [] {
            Layout L;
            L.Layers = 3, L.Kinds = 4, L.Images = 0x10, L.Distortion = 0x70;
            L.MaterialLayer = -1, L.Flags = -1, L.CamoFlags = 0xc, L.Tint = 0x78, L.Placement = 0x84, L.Rotation = 0xb4;
            L.CentredScale = 0xf0, L.TurnTime = 0x108, L.ScrollTime = 0x114, L.FlipbookTime = 0x12c, L.Columns = 0x138, L.Rows = 0x13b;
            L.MaskEdge = 0x140, L.Emission = 0x158, L.DistortionScroll = 0x180, L.DistortionScale = 0x188, L.DistortionAmount = 0x190;
            L.Depth = -1, L.FresnelPower = -1, L.FresnelScale = -1, L.SecondaryEmission = -1, L.SecondaryRange = -1;
            L.NamedFlags = false, L.Animation = 0x1c8, L.ReadsAnimation = false;
            return L;
        }();
        return L;
    }

    void Describe(const ByteView& B, int64_t Pos, const Layout& L, const std::function<int64_t(int64_t Field)>& At0, Json& Out)
    {
        // each image slot's use: Kinds arrays, one image a layer
        constexpr std::array<const char*, 5> Usages{ "colour", "normal_gloss_occlusion", "mask", "emissive", "secondary" };
        const bool Distorts = At<uint64_t>(B, Pos + L.Distortion) != 0;
        for (auto& Image : Out["images"])
        {
            const int64_t Offset = std::stoll(Image.value("offset", "0"), nullptr, 16);
            const int64_t Index = (Offset - L.Images) / 8;
            if (Offset == L.Distortion) Image["usage"] = "uv_distortion";
            else if (Index >= 0 && Index < (int64_t)L.Kinds * L.Layers)
                Image["usage"] = Usages[(size_t)(Index / L.Layers)], Image["layer"] = Index % L.Layers;
        }

        Json Layers = Json::array(), Tracks = Json::array();
        const auto Track = [&](const char* Name, int Layer) {
            Json T;
            T["track"] = Name;
            if (Layer >= 0) T["layer"] = Layer;
            return T;
        };
        const int64_t Animation = L.ReadsAnimation && At<uint64_t>(B, Pos + L.Animation) != 0 ? At0(Pos + L.Animation) : -1;
        for (int K = 0; K < L.Layers; K++)
        {
            const uint32_t MaterialLayer = L.MaterialLayer >= 0 ? At<uint32_t>(B, Pos + L.MaterialLayer + 4 * K) : 0;
            bool Held = MaterialLayer != 0;
            for (int I = 0; I < L.Kinds && L.MaterialLayer < 0; I++) Held |= At<uint64_t>(B, Pos + L.Images + 8 * (I * L.Layers + K)) != 0;
            if (!Held) continue;
            const auto Scalar = [&](int64_t Field) { return Field < 0 ? 0.0f : Real(B, Pos + Field + 4 * K); };
            Json J;
            J["layer"] = K;
            if (L.MaterialLayer >= 0) J["material_layer"] = MaterialLayer;
            J["tint"] = Tint(B, Pos + L.Tint + 4 * K);
            J["uv_scale"] = Reals(B, Pos + L.Placement + 16 * K, 2);
            J["uv_offset"] = Reals(B, Pos + L.Placement + 16 * K + 8, 2);
            J["uv_rotation"] = Scalar(L.Rotation);
            J["uv_centred_scale"] = Reals(B, Pos + L.CentredScale + 8 * K, 2);
            J["emission"] = Reals(B, Pos + L.Emission + 12 * K, 3);
            const float Amount = Scalar(L.DistortionAmount);
            if (Amount != 0) J["distortion_amount"] = Amount;
            if (const float V = Scalar(L.Depth); V != 0) J["depth"] = V;
            if (const float V = Scalar(L.FresnelPower); V != 0) J["fresnel_power"] = V, J["fresnel_scale"] = Scalar(L.FresnelScale);
            if (const float V = Scalar(L.SecondaryEmission); V != 0) J["secondary_emission"] = V;
            if (L.SecondaryRange >= 0 && Real(B, Pos + L.SecondaryRange + 8 * K) != 1) J["secondary_range"] = Reals(B, Pos + L.SecondaryRange + 8 * K, 2);
            J["mask_edge"] = Reals(B, Pos + L.MaskEdge + 8 * K, 2);
            const uint32_t Flags = L.Flags >= 0 ? At<uint32_t>(B, Pos + L.Flags + 4 * K) : 0;
            if (L.Flags >= 0) J["flags"] = std::format("{:08x}", Flags);
            if (L.NamedFlags)
            {
                if (Flags & ThroughMask)
                    J["mask"] = Flags & MaskMultiplies ? "multiply" : (Flags & MaskWave) == MaskWave ? "wave" : "edge";
                J["mask_inverted"] = (Flags & MaskInverted) != 0;
                J["weapon_mask"] = (Flags & WeaponMask) != 0;
                J["weight_animated"] = (Flags & WeightAnimated) != 0;
                J["values_animated"] = (Flags & ValuesAnimated) != 0;
                if (Flags & (Fresnel | FresnelInverted)) J["fresnel_inverted"] = (Flags & FresnelInverted) != 0;
            }
            Layers.push_back(std::move(J));

            // what the shader moves from its clock
            if (const float V = Scalar(L.TurnTime); V != 0) Tracks.push_back(Track("uv_rotation", K)), Tracks.back()["ms_per_turn"] = V;
            if (Real(B, Pos + L.ScrollTime + 8 * K) != 0 || Real(B, Pos + L.ScrollTime + 8 * K + 4) != 0)
                Tracks.push_back(Track("uv_scroll", K)), Tracks.back()["ms_per_unit"] = Reals(B, Pos + L.ScrollTime + 8 * K, 2);
            const int Columns = At<uint8_t>(B, Pos + L.Columns + K), Rows = At<uint8_t>(B, Pos + L.Rows + K);
            if (Columns * Rows > 1)
            {
                Json T = Track("flipbook", K);
                T["columns"] = Columns, T["rows"] = Rows, T["ms_per_loop"] = Scalar(L.FlipbookTime);
                Tracks.push_back(std::move(T));
            }
            // what its materialanimation gives in place of the layer's own (Modern Warfare 4's flags are
            // not read: every active record is written)
            if (Animation < 0 || MaterialLayer == 0) continue;
            const auto Add = [&](const Target& T, const char* Name) {
                Json Read = Animated(B, Animation, T, MaterialLayer, L, At0);
                if (Read.empty()) return;
                Tracks.push_back(Track(Name, K));
                Tracks.back()["source"] = "materialanimation";
                Tracks.back().update(Read);
            };
            if (!L.NamedFlags || (Flags & WeightAnimated))
                Add(Weight, L.NamedFlags && (Flags & MaskWave) == MaskWave ? "mask_wave" : Weight.Track);
            if (!L.NamedFlags || (Flags & ValuesAnimated))
                for (const auto& T : Values) Add(T, T.Track);
        }
        Out["camo_flags"] = std::format("{:08x}", At<uint32_t>(B, Pos + L.CamoFlags));
        Out["layers"] = std::move(Layers);
        if (Distorts)
        {
            Out["distortion"]["uv_scale"] = Reals(B, Pos + L.DistortionScale, 2);
            if (Real(B, Pos + L.DistortionScroll) != 0 || Real(B, Pos + L.DistortionScroll + 4) != 0)
                Tracks.push_back(Track("distortion_scroll", -1)), Tracks.back()["uv_per_second"] = Reals(B, Pos + L.DistortionScroll, 2);
        }
        const bool Elsewhere = L.ReadsAnimation && Animation < 0 && At<uint64_t>(B, Pos + L.Animation) != 0;
        if (Tracks.empty() && !Elsewhere) return;
        Json J;
        J["tracks"] = std::move(Tracks);
        if (Elsewhere) J["materialanimation"] = "other zone";
        Out["animation"] = std::move(J);
    }
}
