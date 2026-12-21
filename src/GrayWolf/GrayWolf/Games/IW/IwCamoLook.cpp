#include "stdafx.h"

#include "Games/IW/IwCamoLook.h"
#include "CoDAssetType.h"
#include "ExportWriters.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>

// What is not read in the shaders or the exe, and taken for granted: the camo's times are milliseconds (the shader
// multiplies by a rate the asset does not hold); the gloss is its map's red and the reflectance its colour's alpha,
// whole (the shader's scales for them are in no field of the asset); a value the game sets stays at GameValue. The time
// since such a value was set is long past: the game then reads 0 (Black Ops 7 0x7a78f64).
namespace IwCamoLook
{
namespace
{
    using Materials::CamoMaterial;
    using Materials::Map;
    using Materials::UvMotion;
    using Materials::ValueTrack;

    // what stands for every value the game sets, of 0 to 1
    constexpr float GameValue = 0.5f;

    // an image's use as its semantic, in IwCamoLayers::Describe's words
    constexpr std::array<const char*, 6> Uses{ "colour", "normal_gloss_occlusion", "mask", "emissive", "secondary", "uv_distortion" };
    enum Use : uint32_t { Colour, Nog, Mask, Emissive, Secondary, Distortion };

    // a layer's flags (IwCamoLayers.cpp, Black Ops 7's shaders)
    constexpr uint32_t WeightDriven = 0x20, WeaponMask = 0x40, Band = 0x200, AboveLight = 0x10000, KillCount = 0x60000, NormalWhole = 0x40000;
    // the camo's: its distortion map laid by the second UV set
    constexpr uint32_t DistortionSecond = 0x100;

    uint32_t Hex(const Json& J, const char* Key) { return (uint32_t)std::strtoul(J.value(Key, std::string("0")).c_str(), nullptr, 16); }
    void Pair(const Json& J, const char* Key, float (&Out)[2])
    {
        if (const auto It = J.find(Key); It != J.end() && It->is_array() && It->size() >= 2) Out[0] = (*It)[0].get<float>(), Out[1] = (*It)[1].get<float>();
    }
    float Linear(float V) { return V <= 0.04045f ? V / 12.92f : std::pow((V + 0.055f) / 1.055f, 2.4f); }

    bool Holds(const Json& Camo, int Layer, const char* Use)
    {
        for (const auto& I : Camo.value("images", Json::array()))
            if (I.value("usage", std::string()) == Use && I.value("layer", -1) == Layer) return true;
        return false;
    }
    // the kill counters' digits (what the game prints there is not in the camo) are left out
    // as Black Ops 7 numbers them
    uint32_t FlagsOf(const Json& Layer, const Slots& Where)
    {
        const uint32_t F = Hex(Layer, "flags");
        return Where.FlagsMoved ? (F & 0x3fff) | (F >> 1 & ~0x3fffu) : F;
    }
    bool Drawn(const Json& Layer, const Slots& Where) { return (FlagsOf(Layer, Where) & KillCount) != 0x20000; }

    // a track of the camo's materialanimation; false: one the shader moves by itself
    bool Driven(const Json& T, ValueTrack& Out)
    {
        static constexpr std::array<std::pair<const char*, ValueTrack::Target>, 8> Targets{ {
            { "mask_weight", ValueTrack::Target::Weight }, { "mask_wave", ValueTrack::Target::Weight },
            { "emission_intensity", ValueTrack::Target::Emission }, { "tint", ValueTrack::Target::Tint },
            { "emission", ValueTrack::Target::EmissionColor }, { "uv_offset", ValueTrack::Target::UvOffset },
            { "distortion_amount", ValueTrack::Target::Distortion }, { "flipbook_frame", ValueTrack::Target::Frame },
        } };
        const std::string Name = T.value("track", std::string());
        const auto It = std::find_if(Targets.begin(), Targets.end(), [&](const auto& K) { return Name == K.first; });
        if (It == Targets.end() || !T.contains("source")) return false;
        Out.On = It->second;
        const std::string By = T.value("driver", std::string()), Curve = T.value("curve", std::string());
        Out.By = By == "loop" ? ValueTrack::Driver::Loop : By == "ping_pong" ? ValueTrack::Driver::PingPong
               : By == "noise" ? ValueTrack::Driver::Noise : ValueTrack::Driver::Game;
        Out.GameValue = T.value("game_value", -1), Out.Fixed = By == "since_game_value" ? 0.0f : GameValue;
        Out.Period = T.value("period_ms", 1000.0f) / 1000.0f;
        Out.Shape = Curve == "inverted" ? ValueTrack::Curve::Inverted : Curve == "triangle" ? ValueTrack::Curve::Triangle
                  : Curve == "smooth" ? ValueTrack::Curve::Smooth : ValueTrack::Curve::Linear;
        Out.Peak = T.value("peak", 0.5f), Out.Scale = T.value("scale", 1.0f);
        float Range[2] = { 0, 1 };
        Pair(T, "range", Range);
        Out.Low = Range[0], Out.High = Range[1], Out.RandomSteps = T.value("random_steps", 0);
        if (const auto N = T.find("noise"); N != T.end())
        {
            auto& W = Out.Noise;
            W.Frequency = N->value("frequency", 1.0f), W.Amplitude = N->value("amplitude", 1.0f), W.Offset = N->value("offset", 0.0f);
            W.Persistence = N->value("persistence", 0.5f), W.Octaves = N->value("octaves", 1), W.Seed = N->value("seed", 0), W.Normalized = N->value("normalized", false);
        }
        Out.Steps = !T.value("interpolate", true);
        for (const auto& K : T.value("keys", Json::array()))
        {
            ValueTrack::Key Key;
            Key.Time = K.value("time", 0.0f);
            if (const auto C = K.find("color"); C != K.end())
                for (size_t I = 0; I < 4 && I < C->size(); I++) Key.Value[I] = I < 3 ? Linear((*C)[I].get<float>()) : (*C)[I].get<float>();
            else if (const auto O = K.find("offset"); O != K.end()) Key.Value[0] = (*O)[0].get<float>(), Key.Value[1] = (*O)[1].get<float>();
            else if (K.contains("frame")) Key.Value[0] = K["frame"].get<float>();
            else Key.Value[0] = K.value("amount", 0.0f);
            Out.Keys.push_back(Key);
        }
        return true;
    }
}

std::vector<XMaterial_t> Wear::MaterialsFor(const std::vector<std::string>& Bases) const
{
    std::vector<XMaterial_t> Out;
    if (Bases.empty()) return Out;
    for (const auto& L : Camo->value("layers", Json::array()))
    {
        const int Layer = L.value("layer", 0);
        XMaterial_t M(0);
        M.MaterialName = std::format("{}_layer_{}", Camo->value("name", std::string()), Layer);
        for (const auto& I : Camo->value("images", Json::array()))
        {
            const auto It = std::find(Uses.begin(), Uses.end(), I.value("usage", std::string()));
            if (It == Uses.end() || *It == Uses[Secondary] || (*It != Uses[Distortion] && I.value("layer", -1) != Layer)) continue;
            if (Drawn(L, Where)) M.Images.emplace_back(ImageUsageType::Unknown, (uint32_t)(It - Uses.begin()) + 1, ExportWriters::ImageElsewhere, I.value("image", std::string()));
        }
        Out.push_back(std::move(M));
    }
    return Out;
}

std::shared_ptr<Materials::CamoSet> Wear::Describe(const std::vector<Materials::Source>& Model, const std::vector<Materials::Source>& Worn) const
{
    auto Set = std::make_shared<Materials::CamoSet>();
    Set->Name = Camo->value("name", std::string()), Set->Display = Display;
    const Json Layers = Camo->value("layers", Json::array()), Tracks = Camo->value("animation", Json::object()).value("tracks", Json::array());
    if (Layers.size() != Worn.size()) return nullptr;
    const uint32_t CamoFlags = Hex(*Camo, "camo_flags");

    // each layer as it is on any material
    struct Plain
    {
        CamoMaterial M;
        bool KeptToWorn = false;   // shown through the material's own mask
    };
    std::vector<Plain> Laid;
    for (size_t N = 0; N < Layers.size(); N++)
    {
        const Json& L = Layers[N];
        const int Layer = L.value("layer", 0);
        const uint32_t Flags = FlagsOf(L, Where);
        const auto Image = [&](Use U) {
            const auto* I = Worn[N].BySemantic(U + 1);
            return I != nullptr ? I->Path : std::string();
        };
        if (!Drawn(L, Where)) continue;
        CamoMaterial M;
        M.Material = Worn[N].Name, M.MaterialLayer = L.value("material_layer", 1);
        M.Stacked = true, M.UVSet = 0, M.KeepsBaseNormal = true, M.NormalBlend = 1, M.ReplacesNormal = (Flags & NormalWhole) != 0;

        UvMotion& U = M.Motion;
        U.Corner = true;
        Pair(L, "uv_centred_scale", U.Centred), Pair(L, "uv_scale", U.Tile), Pair(L, "uv_offset", U.Offset);
        U.Rotate = L.value("uv_rotation", 0.0f) * 57.29577951f, U.Parallax = L.value("depth", 0.0f);
        M.Push[0] = M.Push[1] = L.value("distortion_amount", 0.0f);

        // its surface: without its colour it leaves the colour below as it is (and so with AboveLight)
        if (!(Flags & AboveLight) && !Image(Colour).empty())
        {
            M.Surface.Albedo = { Image(Colour), 0, false };
            M.Surface.MetalEnc = Materials::Description::MetalEncoding::ReflectanceLinear;
            if (const auto T = L.find("tint"); T != L.end() && T->size() >= 3)
            {
                M.Surface.Color.Whole = true;   // (a byte over 255, squared in the shader)
                for (int C = 0; C < 3; C++) M.Surface.Color.Color[C] = (float)std::pow((*T)[C].get<float>() / 255.0f, 2);
            }
        }
        if (const std::string P = Image(Nog); !P.empty())
        {
            M.Surface.Normal = { P, 0, false }, M.Surface.NormalEnc = Materials::NormalEncoding::Oct;
            M.Surface.Roughness = { P, 0, true }, M.Surface.Occlusion = { P, 2, false };
        }
        if (!(Flags & AboveLight) && !Image(Emissive).empty())
        {
            Materials::GlowLayer G;
            G.Image = { Image(Emissive), 0, false };
            if (const auto E = L.find("emission"); E != L.end())
                for (int C = 0; C < 3; C++) G.Color[C] = (*E)[C].get<float>();
            M.Glow.push_back(std::move(G));
        }

        // how much of it shows
        auto& S = M.Stack;
        if (const std::string By = L.value("mask", std::string()); !By.empty())
        {
            S.Through = { Image(Mask), 0, false };
            S.By = By == "wave" ? Materials::StackCover::Mode::Wave : By == "edge" ? Materials::StackCover::Mode::Edge : Materials::StackCover::Mode::Multiply;
            S.Inverted = L.value("mask_inverted", false), S.Band = By == "edge" && (Flags & Band) != 0;
            S.Driven = (Flags & WeightDriven) != 0;
            Pair(L, "mask_edge", S.Edge);
        }
        if (const float P = L.value("fresnel_power", 0.0f); P != 0)
            S.ViewPower = P, S.ViewScale = L.value("fresnel_scale", 1.0f), S.ViewInverse = L.value("fresnel_inverted", false);

        for (const auto& T : Tracks)
        {
            ValueTrack K;
            if (T.value("layer", -1) == -1 && T.value("track", std::string()) == "distortion_scroll") Pair(T, "uv_per_second", M.Flow.Motion.Scroll);
            if (T.value("layer", -1) != Layer) continue;
            if (Driven(T, K))
            {
                M.Tracks.push_back(std::move(K));
                continue;
            }
            const std::string Name = T.value("track", std::string());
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
            }
        }
        // a weight it waits for that nothing drives: none, as the game starts them
        if (S.Driven && !S.Through.Empty() && std::none_of(M.Tracks.begin(), M.Tracks.end(), [](const ValueTrack& K) { return K.On == ValueTrack::Target::Weight; }))
            M.Tracks.push_back({ .On = ValueTrack::Target::Weight, .By = ValueTrack::Driver::Game, .High = 0 });
        if (const std::string P = Image(Distortion); !P.empty() && (M.Push[0] != 0 || std::any_of(M.Tracks.begin(), M.Tracks.end(), [](const ValueTrack& K) { return K.On == ValueTrack::Target::Distortion; })))
        {
            M.Flow.Image = { P, 0, false }, M.Flow.BaseUV = !(CamoFlags & DistortionSecond), M.Flow.Motion.Corner = true;
            if (const auto D = Camo->find("distortion"); D != Camo->end()) Pair(*D, "uv_scale", M.Flow.Motion.Tile);
        }
        else M.Flow = {};
        if (Holds(*Camo, Layer, Uses[Secondary])) M.Unread.push_back("its secondary image");
        Laid.push_back({ std::move(M), (Flags & WeaponMask) != 0 });
    }
    std::stable_sort(Laid.begin(), Laid.end(), [](const Plain& A, const Plain& B) { return A.M.MaterialLayer < B.M.MaterialLayer; });

    for (const Materials::Source& Base : Model)
        for (const auto& [L, KeptToWorn] : Laid)
        {
            const auto* Cover = L.MaterialLayer >= 1 && L.MaterialLayer <= Where.Layers ? Base.BySemantic(Where.Cover + Where.Step * (L.MaterialLayer - 1)) : nullptr;
            if (Cover == nullptr) continue;
            CamoMaterial M = L;
            M.Base = Base.Name, M.Mask = { Cover->Path, 0, false };
            if (const auto* Own = KeptToWorn ? Base.BySemantic(Where.Worn) : nullptr; Own != nullptr) M.Stack.Worn = { Own->Path, 0, false };
            Set->Materials.push_back(std::move(M));
        }
    return Set->Materials.empty() ? nullptr : Set;
}
}
