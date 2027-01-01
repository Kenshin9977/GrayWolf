#include "stdafx.h"

#include "Bo3MapEntities.h"

#include "Bo3MapLook.h"
#include "ExportNaming.h"
#include "MapLive.h"
#include "MapSky.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

namespace
{
    using Bo3MapEntities::Source;
    using Maps::Entity;
    using V3 = std::array<double, 3>;
    using M3 = std::array<V3, 3>;   // rows

    constexpr double Degrees = 180.0 / 3.14159265358979323846;

    template <typename T>
    T Get(ByteView Img, int64_t Pos)
    {
        T Out{};
        if (Pos >= 0 && Pos + (int64_t)sizeof(T) <= (int64_t)Img.size()) std::memcpy(&Out, Img.data() + Pos, sizeof(T));
        return Out;
    }

    // a float as its shortest decimal text (0.95, never 0.949999988 nor 1e-05), -0 as 0
    std::string Num(float V)
    {
        if (!std::isfinite(V) || V == 0.0f) return "0";
        char Text[64];
        const auto End = std::to_chars(Text, Text + sizeof(Text), V, std::chars_format::fixed);
        return End.ec == std::errc() ? std::string(Text, End.ptr) : "0";
    }
    std::string Nums(const float* V, int Count)
    {
        std::string Out;
        for (int K = 0; K < Count; K++) Out += (K ? " " : "") + Num(V[K]);
        return Out;
    }
    std::string Nums(ByteView Img, int64_t Pos, int Count)
    {
        float V[8] = {};
        for (int K = 0; K < Count && K < 8; K++) V[K] = Get<float>(Img, Pos + K * 4);
        return Nums(V, Count);
    }
    std::string Whole(float V) { return Num(std::round(V * 1e4f) / 1e4f); }

    // Radiant's "angles" (pitch, yaw, roll) of the axes in A's rows
    std::array<float, 3> AnglesOf(const M3& A)
    {
        const double Flat = std::hypot(A[0][0], A[0][1]);
        const double Pitch = std::atan2(-A[0][2], Flat) * Degrees;
        // (looking straight up or down the yaw is the noise of two near zeros: the turn is all in the other axes)
        if (Flat <= 1e-4) return { (float)Pitch, (float)(std::atan2(-A[1][0], A[1][1]) * Degrees), 0.0f };
        return { (float)Pitch, (float)(std::atan2(A[0][1], A[0][0]) * Degrees), (float)(std::atan2(A[1][2], A[2][2]) * Degrees) };
    }
    void SetAngles(Entity& E, const M3& A)
    {
        auto Ang = AnglesOf(A);
        for (float& V : Ang) V = std::round(V * 1e4f) / 1e4f;
        if (Ang[0] != 0 || Ang[1] != 0 || Ang[2] != 0) E["angles"] = Nums(Ang.data(), 3);
    }
    // three values as the tools write a bone's ("%f"), no -0
    std::string Triple(double X, double Y, double Z)
    {
        const auto Clean = [](double V) { return std::round(V * 1e6) / 1e6 + 0.0; };
        return std::format("{:.6f} {:.6f} {:.6f}", Clean(X), Clean(Y), Clean(Z));
    }
    M3 Axes(ByteView Img, int64_t Pos)
    {
        M3 A{};
        for (int R = 0; R < 3; R++)
            for (int K = 0; K < 3; K++) A[R][K] = Get<float>(Img, Pos + R * 12 + K * 4);
        return A;
    }

    std::string Value(const Entity& E, const char* Key)
    {
        const auto It = E.find(Key);
        return It == E.end() ? std::string() : It->second;
    }

    // ---- exploders: ComWorld names them by the djb2 hash of the lower-case name
    uint32_t Djb2(const std::string& Name)
    {
        uint32_t H = 5381;
        for (const char C : Name) H = H * 33 + (uint8_t)(C >= 'A' && C <= 'Z' ? C + 32 : C);
        return H;
    }
    // The names the zones' own strings do not hold (their scripts build them), each found by its hash in zm_factory or
    // zm_zod
    constexpr const char* ExploderNames[] = {
        "trap_a_red", "trap_a_green", "trap_b_red", "trap_b_green", "trap_c_red", "trap_c_green", "map_lgt_a_red", "map_lgt_a_green",
        "map_lgt_b_red", "map_lgt_b_green", "map_lgt_c_red", "map_lgt_c_green", "map_lgt_pap_red", "map_lgt_pap_green", "quick_revive_lgts",
        "movie_start", "game_start", "lgt_teleporter_a_linked", "lgt_teleporter_b_linked", "lgt_teleporter_c_linked",
        "teleporter_controller_light_1", "teleporter_controller_light_2", "teleporter_controller_light_3", "lgt_vending_mulekick_on",
        "lgt_vending_stamina_up", "lgt_vending_widows_wine_on", "lgt_vending_speed_1_on", "lgt_vending_speed_2_on", "lgt_vending_speed_3_on",
        "lgt_vending_tap_1_on", "lgt_vending_tap_2_on", "lgt_vending_tap_3_on", "lgt_vending_jugg_1_on", "lgt_vending_jugg_2_on",
        "lgt_vending_jugg_3_on", "lgt_robot_callbox_red", "lgt_robot_callbox_green", "lgt_robot_callbox_yellow", "ritual_light_boxer",
        "ritual_light_boxer_fin", "ritual_light_detective", "ritual_light_detective_fin", "ritual_light_femme", "ritual_light_femme_fin",
        "ritual_light_magician", "ritual_light_magician_fin", "ritual_light_pap", "lighthouse_light_spotlight", "lighthouse_light_ring_1",
        "lighthouse_light_ring_2", "lighthouse_light_ring_3", "lighthouse_light_ring_4", "lgt_portal_canal", "lgt_portal_slums",
        "lgt_portal_theater", "lgt_exp_train_canals_debug", "lgt_exp_train_slums_debug", "lgt_exp_train_theater_debug",
        "lgt_sword_altar_underground", "powerbox_1", "powerbox_2", "powerbox_3", "powerbox_4", "powerbox_5", "powerbox_6", "powerbox_7",
        "powerbox_11", "powerbox_12", "powerbox_13", "powerbox_14", "powerbox_15", "powerbox_16", "powerbox_20", "powerbox_21", "powerbox_23",
    };

    class Reader
    {
    public:
        Reader(const Source& From, int64_t WorldAt, int64_t ComAt, int64_t ClipAt, const std::string& Text)
            : Src(From), Img(From.Img), World(WorldAt), Com(ComAt), Clip(ClipAt)
        {
            if (!Text.empty() && !Maps::ParseEntities(Text, Out->Entities)) Out->Entities.clear();
        }
        std::shared_ptr<const Maps::MapSource> Read()
        {
            // (the fog and sun records are matched by the planes the compiler gave the entities: before those go)
            Out->Assets = Bo3MapLook::GdtEntries(Src.Img, Src.Follow, World, Out->Entities);
            Exploders();
            Lights();
            Cookies();
            Probes();
            Decals();
            Volumes();
            StaticModels();
            DynamicModels();
            return Out;
        }

    private:
        const Source& Src;
        ByteView Img;
        int64_t World, Com, Clip;
        std::shared_ptr<Maps::MapSource> Out = std::make_shared<Maps::MapSource>();
        // what each light, and each probe (its sun volume and number), hangs on
        std::map<uint32_t, std::string> CookieAt;   // the pictures the lights throw: the number in the array, the name
        std::map<uint32_t, std::vector<std::string>> OfLight;
        std::map<std::pair<uint32_t, uint32_t>, std::vector<std::string>> OfProbe;

        // Whether the entity string keeps an entity of Class at P: one a script moves, whose own keys stand
        Entity* Kept(const char* Class, const float P[3], size_t Own)
        {
            for (size_t K = 0; K < Own; K++)
            {
                Entity& E = Out->Entities[K];
                float O[3];
                if (Value(E, "classname") == Class && Maps::EntityFloats(E, "origin", O, 3) && std::fabs(O[0] - P[0]) < 0.5f &&
                    std::fabs(O[1] - P[1]) < 0.5f && std::fabs(O[2] - P[2]) < 0.5f)
                    return &E;
            }
            return nullptr;
        }

        // ComWorld: the lights' exploders at 0x18, the probes' at 0x48 (0x10 each: name hash, trigger count,
        // triggers). A trigger: the light (u16 at 0x10, after its times) in 0x14 bytes, or the probe and its sun
        // volume, the times and a flag in 0x1c. The times: delay on, delay off, fade in, fade out (ms).
        void Exploders()
        {
            if (Com < 0) return;
            std::unordered_map<uint32_t, std::string> Names;
            for (const char* Name : ExploderNames) Names.emplace(Djb2(Name), Name);
            const auto Named = [&](uint32_t Hash) {
                const auto It = Names.find(Hash);
                return It != Names.end() ? It->second : std::format("exploder_{:08x}", Hash);
            };
            const auto Triggers = [&](int64_t At, int64_t Size, const std::function<void(int64_t, const std::string&)>& Take) {
                const uint32_t Count = (std::min)(Get<uint32_t>(Img, Com + At), 4096u);
                const int64_t List = Src.Follow(Com + At + 8);
                for (uint32_t K = 0; List >= 0 && K < Count; K++)
                {
                    const int64_t X = List + (int64_t)K * 16, First = Src.Follow(X + 8);
                    const uint32_t Of = (std::min)(Get<uint32_t>(Img, X + 4), 4096u);
                    for (uint32_t T = 0; First >= 0 && T < Of; T++) Take(First + T * Size, Named(Get<uint32_t>(Img, X)));
                }
            };
            const auto Index = [&](int64_t Times, int Off, const std::string& Name) {
                return std::format("ver=2 don={} doff={} fin={} fout={} off={} name={}", Get<uint32_t>(Img, Times), Get<uint32_t>(Img, Times + 4),
                                   Get<uint32_t>(Img, Times + 8), Get<uint32_t>(Img, Times + 12), Off, Name);
            };
            // names said in full elsewhere in the zone
            if (Src.Strings)
                for (const std::string& S : *Src.Strings)
                    if (!S.empty()) Names.emplace(Djb2(S), S);
            Triggers(0x18, 0x14, [&](int64_t T, const std::string& Name) {
                OfLight[Get<uint16_t>(Img, T + 0x10)].push_back(Index(T, Get<uint8_t>(Img, T + 0x12) != 0, Name));
            });
            Triggers(0x48, 0x1c, [&](int64_t T, const std::string& Name) {
                OfProbe[{ Get<uint32_t>(Img, T + 4), Get<uint32_t>(Img, T) }].push_back(Index(T + 8, Get<uint32_t>(Img, T + 0x18) != 0, Name));
            });
        }
        static void SetExploders(Entity& E, const std::vector<std::string>& Of)
        {
            if (Of.empty()) return;
            E["exploder_count"] = std::to_string(Of.size());
            for (size_t K = 0; K < Of.size(); K++) E["exploder_index_" + std::to_string(K)] = Of[K];
            E["exploderFade"] = "1";
        }

        // ComPrimaryLight (0x234 each): 527 of 527 on zm_factory equal to the source's keys
        void Lights()
        {
            const uint32_t Count = Com < 0 ? 0 : (std::min)(Get<uint32_t>(Img, Com + 0xc), 65536u);
            const int64_t List = Com < 0 ? -1 : Src.Follow(Com + 0x10);
            const size_t Own = Out->Entities.size();
            for (uint32_t N = 0; List >= 0 && N < Count; N++)
            {
                const int64_t L = List + (int64_t)N * 0x234;
                if (L + 0x234 > (int64_t)Img.size()) break;
                const uint8_t Type = Get<uint8_t>(Img, L + 0x40);
                if (Type != 2 && Type != 4) continue;
                const auto F = [&](int64_t At) { return Get<float>(Img, L + At); };
                const auto U = [&](int64_t At) { return Get<uint32_t>(Img, L + At); };
                const auto B = [&](int64_t At) { return Get<uint8_t>(Img, L + At); };
                const float P[3] = { F(0x48), F(0x4c), F(0x50) };
                if (Kept("light", P, Own)) continue;
                Entity E;
                const auto Unless = [&](const char* Key, float V, float Default) {
                    if (std::isfinite(V) && std::fabs(V - Default) > 1e-5f) E[Key] = Num(V);
                };
                const bool Spot = Type == 2;
                E["classname"] = "light", E["name"] = "light", E["client_server"] = "ClientSide";
                E["PRIMARY_TYPE"] = Spot ? "PRIMARY_SPOT" : "PRIMARY_OMNI";
                E["origin"] = Nums(P, 3);
                const float Radius = F(0x6c), Given = F(0x54);
                // no falloff: the compiler keeps twice the radius for the distance
                const bool Falloff = std::fabs(Given - 2 * Radius) > 1e-3f * (std::max)(1.0f, Radius);
                E["ENABLE_FALLOFF"] = Falloff ? "1" : "0";
                E["falloffdistance"] = Falloff ? Num(Given) : "12";
                E["radius"] = Num(Radius), E["far_edge"] = Num(F(0x74));
                Unless("cut_on", F(0x68), 0), Unless("near_edge", F(0x70), 0);
                const float Rgb[3] = { F(0x58), F(0x5c), F(0x60) };
                const float Bright = (std::max)({ Rgb[0], Rgb[1], Rgb[2] });
                float Hue[3] = { 0, 0, 0 };
                for (int K = 0; K < 3 && Bright > 0; K++)
                {
                    const float C = (std::max)(0.0f, Rgb[K] / Bright);
                    Hue[K] = std::round((C <= 0.0031308f ? 12.92f * C : 1.055f * std::pow(C, 1 / 2.4f) - 0.055f) * 1e4f) / 1e4f;
                }
                E["_color"] = Nums(Hue, 3);
                E["stops"] = Bright > 0 ? Num(std::clamp(std::log2(Bright), -32.0f, 32.0f)) : "-32";   // the editor's range
                if (const float S = F(0x64); S > 0) Unless("spec_comp", Whole2(std::log2(S)), 0);
                // 1: no shadow map; 3 and 4: one
                const bool Shadowless = U(0x84) == 1;
                E["PRIMARY_NOSHADOWMAP"] = Shadowless ? "1" : "0";
                E["excludeDedicated"] = B(0x89) ? "On" : "Off";
                if (F(0x90) > 0) E["pcss_max"] = Num(F(0x90));
                if (F(0x90) > 0 && F(0x8c) > 0) E["pcss_min"] = Num(F(0x8c));
                E["penumbraRadius"] = Num(F(0x94));
                E["shadowUpdate"] = U(0x98) == 2 ? "Never" : U(0x98) == 1 ? "Always" : "AlwaysNoCache";
                E["shadowmapScale"] = U(0x154) == 1 ? "2" : U(0x154) == 3 ? "0.5" : "1";
                E["fov_outer"] = Num(std::round((float)((std::min)(180.0, 2 * std::acos(std::clamp((double)F(0x10c), -1.0, 1.0)) * Degrees)) * 1e3f) / 1e3f);
                E["roundness"] = Num(F(0x114)), E["superellipse"] = Nums(Img, L + 0x118, 4);
                Unless("ortho_effect", F(0x128), 0);
                if (F(0x134) > 0) E["bulbRadius"] = Num(F(0x134));
                if (U(0x78) != 0) E["culling_use_pure_radius"] = "1";
                Unless("culling_falloff", Whole2(F(0x7c) * 1080), 0), Unless("culling_cutoff", Whole2(F(0x80) * 1080), 0);
                for (int S = 0; S < 4; S++) E["lightingstate" + std::to_string(S + 1)] = U(0x158) >> S & 1 ? "1" : "0";
                if (U(0x15c) != 0) E["exploderDisabled"] = "1";
                if (B(0x164)) E["volumetric"] = "1";
                if (B(0x165)) E["volumetricCookies"] = "1";
                E["volumetricSampleCount"] = std::to_string(U(0x168));
                if (const float S = F(0x16c); S > 0) Unless("volumetricIntensityBoost", Whole2(std::log2(S)), 0);
                const std::string Def = Maps::InlineName(Img, L + 0x190, 64);
                E["def"] = Def.empty() ? "white_light" : Def;
                if (const uint32_t Slice = U(0x230); !Def.empty() && Slice > 0) CookieAt.emplace(Slice - 1, Def);
                Unless("def_angle", Whole2((float)(F(0x1d0) * Degrees)), 0), Unless("def_rotation", Whole2((float)(F(0x1d4) * Degrees)), 0);
                E["def_tile"] = Nums(Img, L + 0x1d8, 2);
                for (const auto& [Key, At] : { std::pair<const char*, int64_t>{ "def_scroll", 0x1e0 }, { "def_offset", 0x1e8 } })
                    if (const std::string V = Nums(Img, L + At, 2); V != "0 0") E[Key] = V;
                // a spot shines down its entity's -Z: the record holds its forward and up axes; an omni's are not kept
                if (Spot) SetAngles(E, SpotAxes(L));
                E["spawnflags"] = std::to_string((Spot ? 4 : 2) | (Shadowless ? 16 : 0) | (Falloff ? 64 : 0));
                if (const auto X = OfLight.find(N); X != OfLight.end()) SetExploders(E, X->second);
                Out->Entities.push_back(std::move(E));
                Out->Lights++;
            }
        }
        // The pictures the lights throw: one array of images (GfxWorld 0x258 how many, 0x260 the array), 512 x 512 RGBA8,
        // every picture at its full size first, then the smaller levels; a light holds its picture's number + 1 (0x230)
        void Cookies()
        {
            constexpr uint32_t Side = 512;
            constexpr uint8_t Rgba8 = 28, Rgba8Srgb = 29;   // DXGI_FORMAT_R8G8B8A8_UNORM, _SRGB
            const uint32_t Count = Get<uint32_t>(Img, World + 0x258);
            const int64_t Array = Src.Follow(World + 0x260);
            if (CookieAt.empty() || Array < 0 || Count == 0 || Count > 1024 || Array + 0x108 > (int64_t)Img.size()) return;
            const uint64_t Bytes = Get<uint64_t>(Img, Array + 0xe8), Slice = (uint64_t)Side * Side * 4;
            const uint8_t Format = Get<uint8_t>(Img, Array + 0xf0);
            if (Get<uint16_t>(Img, Array + 0xc0) != Side || Get<uint16_t>(Img, Array + 0xc2) != Side || (Format != Rgba8 && Format != Rgba8Srgb) || Bytes < Slice * Count) return;
            const int64_t Texels = Src.Follow(Array + 0xd8);
            if (Texels < 0 || Texels + (int64_t)Bytes > (int64_t)Img.size()) return;
            for (const auto& [N, Name] : CookieAt)
            {
                if (N >= Count || std::any_of(Out->Assets.begin(), Out->Assets.end(), [&](const auto& A) { return A.Name == Name && A.Gdf == "light.gdf"; })) continue;
                std::vector<uint8_t> Rgb((size_t)Side * Side * 3);
                const uint8_t* From = &Img[(size_t)Texels] + Slice * N;
                for (size_t T = 0; T < (size_t)Side * Side; T++) std::copy(From + T * 4, From + T * 4 + 3, Rgb.begin() + (ptrdiff_t)T * 3);
                Maps::MapSource::Asset A;
                A.Name = Name, A.Gdf = "light.gdf", A.PictureField = "cookieImage";
                if (Maps::RgbPng(Rgb, Side, Side, A.Picture)) Out->Assets.push_back(std::move(A));
            }
        }
        static float Whole2(float V) { return std::round(V * 1e3f) / 1e3f; }
        M3 SpotAxes(int64_t L) const
        {
            const auto Unit = [](V3 V) {
                const double Len = std::sqrt(V[0] * V[0] + V[1] * V[1] + V[2] * V[2]);
                for (double& C : V) C = Len > 1e-9 ? C / Len : 0;
                return V;
            };
            V3 Up, Fwd;
            for (int K = 0; K < 3; K++) Up[K] = Get<float>(Img, L + 0x9c + K * 4), Fwd[K] = Get<float>(Img, L + 0x138 + K * 4);
            Up = Unit(Up);
            // (a light aimed at a target keeps its entity's forward: squared to the axis it shines along)
            double Along = 0;
            for (int K = 0; K < 3; K++) Along += Fwd[K] * Up[K];
            for (int K = 0; K < 3; K++) Fwd[K] -= Along * Up[K];
            if (Fwd[0] * Fwd[0] + Fwd[1] * Fwd[1] + Fwd[2] * Fwd[2] < 1e-9)
            {
                const double S = std::hypot(Up[0], Up[1]);
                Fwd = S > 1e-6 ? V3{ Up[0] / S * Up[2], Up[1] / S * Up[2], -S } : V3{ 1, 0, 0 };
            }
            Fwd = Unit(Fwd);
            const V3 Left = { Up[1] * Fwd[2] - Up[2] * Fwd[1], Up[2] * Fwd[0] - Up[0] * Fwd[2], Up[0] * Fwd[1] - Up[1] * Fwd[0] };
            return { Fwd, Left, Up };
        }

        // The sun volumes' (0x11b8 each) reflection probes, a set per lighting state (0x28 each from 0x6b0: probes
        // 0x10, blend volumes 0x18, their counts 0x20 and 0x24). The first probe is the sky's and not counted. A
        // probe reached by several volumes or states is in each: written once. 165 of 165 on zm_factory.
        void Probes()
        {
            const uint32_t Suns = (std::min)(Get<uint32_t>(Img, World + 0xe8), 64u);
            const int64_t List = Src.Follow(World + 0xf0);
            const size_t Own = Out->Entities.size();
            std::map<std::string, size_t> Seen;   // what a probe is -> its entity
            size_t Named = 0;
            for (uint32_t V = 0; List >= 0 && V < Suns; V++)
                for (int State = 0; State < 4; State++)
                {
                    const int64_t S = List + (int64_t)V * 0x11b8 + 0x6b0 + (int64_t)State * 0x28;
                    const int64_t Records = Src.Follow(S + 0x10), Volumes = Src.Follow(S + 0x18);
                    const uint32_t Count = (std::min)(Get<uint32_t>(Img, S + 0x20), 16384u), Blends = Get<uint32_t>(Img, S + 0x24);
                    if (Records < 0 || Volumes < 0) continue;
                    for (uint32_t N = 1; N <= Count; N++)
                    {
                        const int64_t P = Records + (int64_t)N * 0x148;
                        if (P + 0x148 > (int64_t)Img.size()) break;
                        const uint32_t First = Get<uint16_t>(Img, P + 0x28), Of = Get<uint16_t>(Img, P + 0x2a);
                        // (an unlit state has one probe without a volume)
                        if (Of == 0 || First + Of > Blends) continue;
                        std::string Key = Bytes(P + 0x2c, 12);
                        for (uint32_t K = 0; K < Of; K++) Key += BlendKey(Volumes + (int64_t)(First + K) * 0x25c);
                        const auto X = OfProbe.find({ V, N });
                        const auto [It, New] = Seen.emplace(std::move(Key), Out->Entities.size());
                        if (!New)
                        {
                            if (X != OfProbe.end() && It->second < Out->Entities.size() && !Out->Entities[It->second].count("exploder_count"))
                                SetExploders(Out->Entities[It->second], X->second);
                            continue;
                        }
                        const float At[3] = { Get<float>(Img, P + 0x2c), Get<float>(Img, P + 0x30), Get<float>(Img, P + 0x34) };
                        std::string Target;
                        if (Of > 1) Target = "probe_volumes_" + std::to_string(++Named);
                        if (Entity* Mine = Kept("reflection_probe", At, Own))
                        {
                            It->second = SIZE_MAX;
                            if (Of > 1 && !Value(*Mine, "targetname").empty()) Target = Value(*Mine, "targetname");
                            else if (Of > 1) (*Mine)["targetname"] = Target;
                        }
                        else
                        {
                            Entity E = Probe(P, Volumes + (int64_t)First * 0x25c);
                            for (uint32_t K = 0, Planes = (std::min)(Get<uint32_t>(Img, P + 0x2c + 0x8c), 6u); K < Planes; K++)
                                E["targetPlane" + std::to_string(K)] = Nums(Img, P + 0x2c + 0x90 + K * 16, 4);
                            if (Of > 1) E["targetname"] = Target;
                            if (X != OfProbe.end()) SetExploders(E, X->second);
                            Out->Entities.push_back(std::move(E));
                        }
                        for (uint32_t K = 1; K < Of; K++)
                        {
                            Entity E = Probe(P, Volumes + (int64_t)(First + K) * 0x25c);
                            E["target"] = Target;
                            float O[3];
                            if (Maps::EntityFloats(E, "origin", O, 3) && Kept("reflection_probe", O, Own)) continue;
                            Out->Entities.push_back(std::move(E));
                        }
                    }
                }
        }
        std::string Bytes(int64_t Pos, size_t Size) const
        {
            if (Pos < 0 || Pos + (int64_t)Size > (int64_t)Img.size()) return {};
            return std::string((const char*)Img.data() + Pos, Size);
        }
        static constexpr uint32_t MostFaces = 24;
        // (only the faces in use: the rest of their room is leftover memory)
        std::string BlendKey(int64_t B) const
        {
            const uint32_t Faces = (std::min)(Get<uint32_t>(Img, B + 0x60), MostFaces);
            return Bytes(B, 0x64) + Bytes(B + 0x64, Faces * 16) + Bytes(B + 0x1e4, Faces * 4) + Bytes(B + 0x258, 1);
        }
        // Probe record P (its settings from 0x2c on) with its blend volume B: origin, axes, half sizes, blends, faces
        // (planes about its origin, none for a box) and their blends
        Entity Probe(int64_t P, int64_t B) const
        {
            const int64_t S = P + 0x2c;
            const auto F = [&](int64_t At) { return Get<float>(Img, S + At); };
            Entity E;
            E["classname"] = "reflection_probe", E["name"] = "probe", E["client_server"] = "ClientSide";
            E["origin"] = Nums(Img, B, 3);
            SetAngles(E, Axes(Img, B + 0xc));
            E["size_min"] = Nums(Img, B + 0x30, 3), E["size_max"] = Nums(Img, B + 0x3c, 3);
            E["blend_mins"] = Nums(Img, B + 0x48, 3), E["blend_maxs"] = Nums(Img, B + 0x54, 3);
            const uint32_t Faces = (std::min)(Get<uint32_t>(Img, B + 0x60), MostFaces);
            E["box"] = Faces == 0 ? "1" : "0";
            for (uint32_t K = 0; K < Faces; K++)
            {
                E["facePlane" + std::to_string(K)] = Nums(Img, B + 0x64 + K * 16, 4);
                E["faceBlend" + std::to_string(K)] = Num(Get<float>(Img, B + 0x1e4 + K * 4));
            }
            if (Get<uint8_t>(Img, B + 0x258)) E["subtract"] = "1";
            E["resolution"] = Num(F(0x58)) + "x";
            E["ao_range"] = Num(F(0x74)), E["ao_strength"] = Num(F(0x78));
            E["ao_strength_double_sided"] = Num(F(0x7c)), E["ao_power"] = Num(F(0x80));
            E["inpaint_occluded_rays"] = Get<uint8_t>(Img, S + 0x84) ? "1" : "0";
            if (F(0x6c) != 0) E["evcomp"] = Num(F(0x6c));
            if (Get<uint8_t>(Img, S + 0xf6)) E["override"] = "1";
            // the tools' defaults, which every shipped probe carries
            E["placement_offset"] = "72", E["grid_density"] = "0", E["high_detail"] = "1", E["in_play_space"] = "1";
            E["adaptive_quality_boost"] = "Off", E["debugColor"] = "1 1 1";
            return E;
        }

        // GfxWorld's volume decals (0xb8 each at 0x5c8) and the atlas of what was painted of them (0x5d8): 431 of
        // 431 on zm_factory. The sort at 0xa0 is the editor's order when the decal had one, else its layer's, plus one:
        // the layer under an editor's order is not kept, and is written as the layer of that number.
        void Decals()
        {
            static constexpr const char* Layers[] = {
                "Debris", "Damage - New", "Paper", "Water", "Snow", "Ice", "Foliage", "Grass", "Mud", "Sand", "Gravel", "Dirt", "Signage - New", "Carpet",
                "Grunge", "Damage - Old", "Signage - Old", "Plaster", "Concrete", "Brick", "Rock", "Asphalt" };
            const uint32_t Count = (std::min)(Get<uint32_t>(Img, World + 0x5c8), 100000u);
            const int64_t List = Src.Follow(World + 0x5d0), Atlas = Src.Follow(World + 0x5d8);
            const uint32_t Wide = Atlas < 0 ? 0 : Get<uint16_t>(Img, Atlas + 0xc0), High = Atlas < 0 ? 0 : Get<uint16_t>(Img, Atlas + 0xc2);
            const int64_t Pixels = Atlas < 0 ? -1 : Src.Follow(Atlas + 0xd8);
            for (uint32_t N = 0; List >= 0 && N < Count; N++)
            {
                const int64_t D = List + (int64_t)N * 0xb8;
                if (D + 0xb8 > (int64_t)Img.size()) break;
                std::string Name = Src.Material(D + 0x98);
                if (Name.empty()) continue;
                if (Name.rfind("vd/", 0) == 0) Name.erase(0, 3);   // the compiler's volume variant of the material
                Entity E;
                E["classname"] = "misc_volume_decal", E["model"] = "vol_decal_cube", E["modeloverridematerial"] = Name;
                E["origin"] = Nums(Img, D + 0x24, 3);
                SetAngles(E, Axes(Img, D));
                E["decalsize"] = Nums(Img, D + 0x60, 3);
                for (int K = 0; K < 3; K++)
                    if (const float V = Whole2(1 - Get<float>(Img, D + 0x6c + K * 4)); V > 0) E[std::string("edgeFeather") + "XYZ"[K]] = Num(V);
                E["textureTiling"] = "1 1", E["uvBaseAndScale"] = Nums(Img, D + 0x88, 4);
                const int Sort = (int)Get<uint8_t>(Img, D + 0xa0) - 1;
                const bool Known = Sort >= 0 && Sort < (int)std::size(Layers);
                E["decalLayerSort"] = Known ? Layers[Sort] : "", E["decalLayerSortEnum"] = std::to_string(Known ? Sort : -1);
                E["decalEditorSortEnum"] = "-1";
                E["revealDataSize"] = "revealAll";
                const auto Texel = [&](int64_t At, uint32_t Size) { return (uint32_t)std::lround(std::clamp(Get<float>(Img, D + At), 0.0f, 1.0f) * (float)Size); };
                const uint32_t X = Texel(0x78, Wide), Y = Texel(0x7c, High), W = Texel(0x80, Wide), H = Texel(0x84, High);
                if (Pixels >= 0 && W == H && (W == 4 || W == 8 || W == 16) && X + W <= Wide && Y + H <= High &&
                    Pixels + (int64_t)Wide * High <= (int64_t)Img.size())
                {
                    std::string Data;
                    bool All = true;
                    for (uint32_t J = 0; J < H; J++)
                        for (uint32_t I = 0; I < W; I++)
                        {
                            const uint8_t T = Img[(size_t)(Pixels + (int64_t)(Y + J) * Wide + X + I)];
                            All = All && T == 255;
                            Data += (Data.empty() ? "" : " ") + std::to_string(T);
                        }
                    if (!All) E["revealDataSize"] = std::format("{}x{}", W, H), E["revealData"] = Data;
                }
                Out->Entities.push_back(std::move(E));
                Out->Decals++;
            }
        }

        // ---- the volumes
        using Plane = std::array<float, 4>;   // inside where n . p <= d
        void Volumes()
        {
            struct Tool
            {
                const char *Class, *Material;
                int64_t List, Planes;   // the GfxWorld's own record of the class's one volume, and its planes; 0: none
            };
            // the tool materials of Treyarch's maps. (The weather grime's list goes on with the fog volumes' planes:
            // only its first is the volume's.)
            static constexpr Tool Tools[] = {
                { "volume_sun", "sun_volume", 0, 0 },           { "volume_litfog", "litfog_volume", 0, 0 },
                { "volume_worldfog", "fog", 0, 0 },             { "volume_exposure", "exposure_volume", 0, 0 },
                { "volume_fpstool", "volume_fpstool", 0, 0 },   { "volume_outdoor", "outdoorbounds_volume", OutdoorVolumes, OutdoorPlanes },
                { "volume_weathergrime", "weathergrime_volume", GrimeVolumes, GrimePlanes },
                { "volume_vista", "vista_volume", 0, 0 },       { "export_volume", "volume", 0, 0 },
            };
            std::vector<Entity> Left;
            for (Entity& E : Out->Entities)
            {
                const std::string Class = Value(E, "classname");
                const auto T = std::find_if(std::begin(Tools), std::end(Tools), [&](const Tool& K) { return Class == K.Class; });
                float Origin[3] = { 0, 0, 0 };
                Maps::EntityFloats(E, "origin", Origin, 3);
                std::vector<Plane> Sides;
                if (T != std::end(Tools))
                {
                    Sides = KeyPlanes(E, "plane", nullptr);
                    if (Sides.empty()) Sides = KeyPlanes(E, "targetPlane", Origin);
                    if (Sides.empty() && T->List != 0) Sides = WorldPlanes(T->List, T->Planes, Origin);
                    if (Sides.empty()) Sides = ModelBox(Value(E, "model"));
                }
                // what the compiler added: no source map nor the tools' definitions have them
                for (auto It = E.begin(); It != E.end();)
                    It = Added(It->first, Class) ? E.erase(It) : std::next(It);
                if (Sides.size() >= 4)
                {
                    Maps::Brush B;
                    B.Contents = 1;
                    for (const Plane& P : Sides) B.Sides.push_back({ { P[0], P[1], P[2] }, P[3], T->Material, 1, 0 });
                    E["model"] = "!" + std::to_string(Out->Volumes.size());
                    Out->Volumes.push_back({ std::move(B) });
                }
                // a volume whose shape is gone (Umbra's, a flat vista): as a point it is nothing, and the compiler
                // takes a brush of each
                else if (Class == "umbra_volume" || Class == "volume_vista")
                {
                    Out->ShapeLost++;
                    continue;
                }
                Left.push_back(std::move(E));
            }
            Out->Entities = std::move(Left);
        }
        static constexpr int64_t OutdoorVolumes = 0x110, OutdoorPlanes = 0x120, GrimeVolumes = 0x1b0, GrimePlanes = 0x1c0;
        static bool Added(const std::string& Key, const std::string& Class)
        {
            if (Key == "guid" || Key == "invalid_s_m_i_d" || Key == "target_noprefabprefix" || Key == "targetOrigin") return true;
            const auto Numbered = [&](const char* Start) {
                const size_t N = std::strlen(Start);
                return Key.size() > N && Key.compare(0, N, Start) == 0 && Key.find_first_not_of("0123456789", N) == std::string::npos;
            };
            return Numbered("plane") || (Class != "reflection_probe" && Numbered("targetPlane"));
        }
        // "planeN": n . (p - origin) <= d; "targetPlaneN" (World set): n . p + d <= 0 in the world
        static std::vector<Plane> KeyPlanes(const Entity& E, const char* Start, const float* InWorld)
        {
            std::vector<Plane> Found;
            for (int K = 0; K < 64; K++)
            {
                Plane P;
                if (!Maps::EntityFloats(E, (Start + std::to_string(K)).c_str(), P.data(), 4)) break;
                if (P[0] == 0 && P[1] == 0 && P[2] == 0) continue;
                if (InWorld) P[3] = About(P, InWorld);
                Found.push_back(P);
            }
            return Found;
        }
        static float About(const Plane& P, const float O[3]) { return -P[3] - (P[0] * O[0] + P[1] * O[1] + P[2] * O[2]); }
        std::vector<Plane> WorldPlanes(int64_t VolumesAt, int64_t PlanesAt, const float Origin[3]) const
        {
            std::vector<Plane> Found;
            const int64_t V = Src.Follow(World + VolumesAt), List = Src.Follow(World + PlanesAt);
            if (V < 0 || List < 0) return Found;
            const uint32_t First = Get<uint32_t>(Img, V), Count = Get<uint32_t>(Img, V + 4);
            for (uint32_t K = 0; K < Count && Count <= 64; K++)
            {
                Plane P = Get<Plane>(Img, List + ((int64_t)First + K) * 16);
                P[3] = About(P, Origin);
                Found.push_back(P);
            }
            return Found;
        }
        // A brush model's drawn box (GfxWorld's, 0x40 each at 0x2b8: about its origin), of a volume that draws nothing
        std::vector<Plane> ModelBox(const std::string& Model) const
        {
            if (Model.size() < 2 || Model[0] != '*') return {};
            const int64_t N = std::strtol(Model.c_str() + 1, nullptr, 10), List = Src.Follow(World + 0x2b8);
            if (List < 0 || N <= 0 || N >= Get<uint32_t>(Img, World + 0x2b0)) return {};
            std::vector<Plane> Found;
            for (int A = 0; A < 3; A++)
            {
                const float Lo = Get<float>(Img, List + N * 0x40 + 0x20 + A * 4), Hi = Get<float>(Img, List + N * 0x40 + 0x2c + A * 4);
                if (!(Lo < Hi)) return {};
                Plane P{ 0, 0, 0, Hi };
                P[A] = 1, Found.push_back(P);
                P[A] = -1, P[3] = -Lo, Found.push_back(P);
            }
            return Found;
        }

        // ---- the placements' keys
        // GfxWorld's static models (0x98 each at 0x438): posed bones (0x78, 0x40 each: the bone's skinning matrix in the
        // model's space, rows of four; count 0x80), the number the siege anims' list knows them by (0x68)
        void StaticModels()
        {
            const uint32_t Count = Get<uint32_t>(Img, World + 0x2fc);
            const int64_t List = Src.Follow(World + 0x438);
            if (List < 0 || List + (int64_t)Count * 0x98 > (int64_t)Img.size()) return;
            std::unordered_map<uint32_t, uint32_t> Playing;
            const int64_t Plays = Src.Follow(World + 0x590), Names = Src.Follow(World + 0x580);
            for (uint32_t K = 0; Plays >= 0 && K < Get<uint32_t>(Img, World + 0x588); K++)
                Playing.emplace(Get<uint32_t>(Img, Plays + (int64_t)K * 0x14), Get<uint32_t>(Img, Plays + (int64_t)K * 0x14 + 4));
            std::unordered_map<int64_t, Skeleton> Known;
            for (uint32_t N = 0; N < Count; N++)
            {
                const int64_t R = List + (int64_t)N * 0x98;
                Entity Keys;
                if (const auto P = Playing.find(Get<uint32_t>(Img, R + 0x68)); P != Playing.end() && Names >= 0 && P->second < Get<uint32_t>(Img, World + 0x578))
                    if (const int64_t Asset = Src.Follow(Names + (int64_t)P->second * 8); Asset >= 0)
                        if (const std::string S = Maps::InlineName(Img, Src.Follow(Asset), 256); !S.empty()) Keys["siege_anim"] = S;
                if (const uint32_t Bones = Get<uint32_t>(Img, R + 0x80); Bones > 0)
                    if (const int64_t Model = Src.Follow(R + 0x58); Model >= 0)
                    {
                        auto [It, New] = Known.try_emplace(Model);
                        if (New) It->second = SkeletonOf(Model);
                        if (It->second.Bones.size() == Bones) Pose(It->second, Src.Follow(R + 0x78), Keys);
                    }
                if (!Keys.empty()) Out->Placements.emplace("smodel_" + std::to_string(N), std::move(Keys));
            }
        }
        struct Bone
        {
            std::string Name;
            int Parent = -1;
            M3 Turn{};
            V3 At{};
        };
        struct Skeleton
        {
            std::vector<Bone> Bones;
        };
        // XModel: bone counts (all 8, roots 9), names' slots 0x10, parents 0x18 (how many bones back, past the
        // roots), bind placements 0x38 (0x20 each: a quaternion, an offset, in the model's space)
        Skeleton SkeletonOf(int64_t Model) const
        {
            Skeleton S;
            const uint32_t All = Get<uint8_t>(Img, Model + 8), Roots = Get<uint8_t>(Img, Model + 9);
            const int64_t Slots = Src.Follow(Model + 0x10), Parents = Src.Follow(Model + 0x18), Bind = Src.Follow(Model + 0x38);
            if (Slots < 0 || Bind < 0 || (Parents < 0 && All > Roots) || !Src.Strings) return S;
            for (uint32_t K = 0; K < All; K++)
            {
                Bone B;
                if (const uint32_t Slot = Get<uint32_t>(Img, Slots + (int64_t)K * 4); Slot < Src.Strings->size()) B.Name = (*Src.Strings)[Slot];
                if (K >= Roots) B.Parent = (int)K - (int)Get<uint8_t>(Img, Parents + (int64_t)K - Roots);
                if (B.Parent >= (int)K) return {};
                const auto Q = Get<std::array<float, 7>>(Img, Bind + (int64_t)K * 0x20);
                const double X = Q[0], Y = Q[1], Z = Q[2], W = Q[3];
                B.Turn = { V3{ 1 - 2 * (Y * Y + Z * Z), 2 * (X * Y - Z * W), 2 * (X * Z + Y * W) },
                           V3{ 2 * (X * Y + Z * W), 1 - 2 * (X * X + Z * Z), 2 * (Y * Z - X * W) },
                           V3{ 2 * (X * Z - Y * W), 2 * (Y * Z + X * W), 1 - 2 * (X * X + Y * Y) } };
                B.At = { Q[4], Q[5], Q[6] };
                S.Bones.push_back(std::move(B));
            }
            return S;
        }
        static M3 Times(const M3& A, const M3& B)
        {
            M3 R{};
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 3; J++)
                    for (int K = 0; K < 3; K++) R[I][J] += A[I][K] * B[K][J];
            return R;
        }
        static V3 Times(const M3& A, const V3& V)
        {
            V3 R{};
            for (int I = 0; I < 3; I++)
                for (int K = 0; K < 3; K++) R[I] += A[I][K] * V[K];
            return R;
        }
        static M3 Flip(const M3& A)
        {
            M3 R{};
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 3; J++) R[I][J] = A[J][I];
            return R;
        }
        static V3 Less(const V3& A, const V3& B) { return { A[0] - B[0], A[1] - B[1], A[2] - B[2] }; }
        // "bt.<bone>": how far the pose moves it in its parent's space; "br.<bone>": the angles it turns it by
        void Pose(const Skeleton& S, int64_t Matrices, Entity& Keys) const
        {
            if (Matrices < 0) return;
            std::vector<std::pair<M3, V3>> Posed;
            for (size_t N = 0; N < S.Bones.size(); N++)
            {
                const Bone& B = S.Bones[N];
                M3 Skin{};
                V3 Shift{};
                for (int R = 0; R < 3; R++)
                {
                    for (int K = 0; K < 3; K++) Skin[R][K] = Get<float>(Img, Matrices + (int64_t)N * 0x40 + R * 16 + K * 4);
                    Shift[R] = Get<float>(Img, Matrices + (int64_t)N * 0x40 + R * 16 + 12);
                }
                M3 Turn = Times(Skin, B.Turn);
                V3 At = Times(Skin, B.At);
                for (int K = 0; K < 3; K++) At[K] += Shift[K];
                Posed.push_back({ Turn, At });
                M3 Rest = B.Turn;
                V3 RestAt = B.At;
                if (B.Parent >= 0)
                {
                    const auto& [PTurn, PAt] = Posed[B.Parent];
                    const Bone& Up = S.Bones[B.Parent];
                    At = Times(Flip(PTurn), Less(At, PAt)), Turn = Times(Flip(PTurn), Turn);
                    RestAt = Times(Flip(Up.Turn), Less(RestAt, Up.At)), Rest = Times(Flip(Up.Turn), Rest);
                }
                const V3 Moved = Less(At, RestAt);
                if (!B.Name.empty() && (std::max)({ std::fabs(Moved[0]), std::fabs(Moved[1]), std::fabs(Moved[2]) }) > 2e-3)
                    Keys["bt." + B.Name] = Triple(Moved[0], Moved[1], Moved[2]);
                // (AnglesOf takes the axes in rows, these are columns)
                const auto Ang = AnglesOf(Flip(Times(Flip(Rest), Turn)));
                if (!B.Name.empty() && (std::max)({ std::fabs(Ang[0]), std::fabs(Ang[1]), std::fabs(Ang[2]) }) > 0.05f)
                    Keys["br." + B.Name] = Triple(Ang[0], Ang[1], Ang[2]);
            }
        }

        // The clip map's dynamic entities (0x98 each): what a dyn_model needs beyond its placement
        void DynamicModels()
        {
            for (int L = 0; Clip >= 0 && L < 2; L++)
            {
                const uint32_t Count = Get<uint16_t>(Img, Clip + 0x1ba + L * 2);
                const int64_t List = Src.Follow(Clip + 0x1c8 + L * 8);
                for (uint32_t N = 0; List >= 0 && N < Count; N++)
                {
                    const int64_t D = List + (int64_t)N * 0x98;
                    if (Src.Follow(D + 0x20) < 0) continue;
                    Out->Placements.emplace("dynent_" + std::to_string(L) + "_" + std::to_string(N),
                                            Entity{ { "classname", "dyn_model" }, { "USE_PHYSICS", "1" }, { "damping_angular", "1" }, { "damping_linear", "1" },
                                                    { "health", std::to_string(Get<int32_t>(Img, D + 0x80)) }, { "spawnflags", "32" } });
                }
            }
        }
    };
}

std::shared_ptr<const Maps::MapSource> Bo3MapEntities::Read(const Source& Src, int64_t World, int64_t Com, int64_t Clip, const std::string& MapEnts)
{
    return Reader(Src, World, Com, Clip, MapEnts).Read();
}
