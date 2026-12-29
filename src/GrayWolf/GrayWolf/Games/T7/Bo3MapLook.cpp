#include "stdafx.h"

#include "Bo3MapLook.h"

#include "ExportNaming.h"
#include "MapLive.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
    using ExportNaming::At;
    using Bo3MapLook::Source;
    using Json = Maps::Look::Json;
    using Section = Maps::Look::Section;

    // GfxWorld: the lighting volumes (0x11b8 each, state S's SSI fields at + S x 0xf4), the fog volumes (0x270) and their
    // planes, the lit fog volumes (0x168) and theirs, the colour table's material; the fog where no volume holds the eye
    constexpr int64_t WorldLightVolumes = 0xe8, SsiStride = 0xf4, LightVolumeSize = 0x11b8;
    constexpr int64_t WorldNoFog = 0x44, WorldFog = 0x148, WorldFogPlanes = 0x160, FogSize = 0x270, FogBanks = 0x30, BankSize = 0x90;
    constexpr int64_t WorldLitFog = 0x5a8, WorldLitFogPlanes = 0x5c0, LitFogSize = 0x168, LitFogBanks = 0x38, LitBankSize = 0x4c;
    constexpr int64_t WorldTable = 0x530;
    constexpr uint32_t MaxVolumes = 1024;
    constexpr float Degree = 0.01745329f, Ln2 = 0.69314718f, Pi = 3.14159265f;

    // A fog record (0x90), as the Mod Tools' fog.gdt names its values; which of the two fogs draws: the atmosphere's
    // when extinctionstrength > 0, else the world's
    struct Fog
    {
        float Color[3], Opacity, Intensity, BaseDist, HalfDist, BaseHeight, HalfHeight, SkyHalfHeight, ProbeScale;
        float Sun[3], SunOpacity, SunIntensity, Inner, Outer, Pitch, Yaw;
        float Air[3], Density, Haze[3], HazeBase, HazeFade, HazeDensity, HazeSpread, InScatter, Extinction, SunOn, Pbr, SkySize;
        bool Drawn() const { return Extinction > 0 || (HalfDist != 0 && (Opacity > 0 || SunOpacity > 0)); }
    };
    static_assert(sizeof(Fog) == BankSize);

    template <typename T>
    T Get(ByteView Img, int64_t Pos)
    {
        T Out{};
        if (Pos < 0 || Pos + (int64_t)sizeof(T) > (int64_t)Img.size()) return Out;
        uint8_t* To = reinterpret_cast<uint8_t*>(&Out);
        for (size_t K = 0; K < sizeof(T); K++) To[K] = Img[(size_t)Pos + K];
        return Out;
    }

    Json Bits(uint32_t Mask, int First)
    {
        Json Out = Json::array();
        for (int K = 0; K < 4; K++)
            if (Mask >> K & 1) Out.push_back(K + First);
        return Out;
    }

    // A volume's planes (n, d), inside where n . p + d <= 0
    using Planes = std::vector<std::array<float, 4>>;
    // (Within: the list keeps them the other way, inside where n . p <= d, as the lit fog volumes' does)
    Planes PlanesOf(const Source& Src, int64_t List, int64_t Record, bool Within = false)
    {
        Planes Out;
        const uint32_t First = At<uint32_t>(Src.Img, Record), Count = At<uint32_t>(Src.Img, Record + 4);
        for (uint32_t K = 0; List >= 0 && K < Count && K < 64; K++)
            if (const int64_t P = List + ((int64_t)First + K) * 16; P + 16 <= (int64_t)Src.Img.size()) Out.push_back(Get<std::array<float, 4>>(Src.Img, P));
        if (Within)
            for (auto& Pl : Out) Pl[3] = -Pl[3];
        return Out;
    }
    bool Holds(const Planes& In, const float* P)
    {
        for (const auto& Pl : In)
            if (Pl[0] * P[0] + Pl[1] * P[1] + Pl[2] * P[2] + Pl[3] > 0) return false;
        return !In.empty();
    }
    // Its box, when its planes are the six of one
    void AddBounds(Section& To, const Planes& In)
    {
        float Lo[3], Hi[3];
        int Found = 0;
        for (const auto& Pl : In)
            for (int A = 0; A < 3; A++)
                if (std::fabs(Pl[A]) > 0.9999f) (Pl[A] > 0 ? Hi[A] = -Pl[3] : Lo[A] = Pl[3]), Found |= 1 << (A * 2 + (Pl[A] > 0));
        if (Found == 63 && In.size() == 6)
        {
            To.Set("mins", Lo, 3, "game units").Set("maxs", Hi, 3, "game units");
            return;
        }
        Json List = Json::array();
        for (const auto& Pl : In) List.push_back(Json(Pl));
        To.Values["planes"] = List, To.Units["planes"] = "inside where x a + y b + z c + d <= 0, game units";
    }

    std::string Value(const Maps::Entity& E, const char* Key)
    {
        const auto It = E.find(Key);
        return It == E.end() ? std::string() : It->second;
    }

    // The entity of a class whose planes are a volume's (the list is not in the entities' order; an entity's planes are
    // about its origin, n . (p - origin) <= d, the origin in whole units)
    const Maps::Entity* EntityOf(const std::vector<Maps::Entity>& Ents, const char* Class, const Planes& In)
    {
        for (const Maps::Entity& E : Ents)
        {
            if (Value(E, "classname") != Class) continue;
            float Origin[3] = { 0, 0, 0 };
            Maps::EntityFloats(E, "origin", Origin, 3);
            size_t Same = 0;
            for (size_t K = 0; K < In.size(); K++)
            {
                float Pl[4];
                // (a volume of light's are the record's own, in the world)
                const bool InWorld = !Maps::EntityFloats(E, ("plane" + std::to_string(K)).c_str(), Pl, 4);
                if (InWorld && !Maps::EntityFloats(E, ("targetPlane" + std::to_string(K)).c_str(), Pl, 4)) break;
                const float D = InWorld ? Pl[3] : -Pl[3] - Pl[0] * Origin[0] - Pl[1] * Origin[1] - Pl[2] * Origin[2];
                Same += std::any_of(In.begin(), In.end(), [&](const std::array<float, 4>& R) {
                    return std::fabs(R[0] - Pl[0]) + std::fabs(R[1] - Pl[1]) + std::fabs(R[2] - Pl[2]) < 0.01f && std::fabs(R[3] - D) < 2.0f;
                });
            }
            if (Same == In.size() && Same > 0) return &E;
        }
        return nullptr;
    }

    // an entity's keys, but its planes and the editor's own
    Json Keys(const Maps::Entity& E)
    {
        Json Out = Json::object();
        for (const auto& [Key, V] : E)
            if (Key.rfind("plane", 0) != 0 && Key != "guid" && Key != "model") Out[Key] = V;
        return Out;
    }

    void FogValues(Section& S, const Fog& F)
    {
        const char* Light = "linear, times the intensity in the light unit of the sun and lamps";
        S.Flag("drawn", F.Drawn());
        S.Set("color", F.Color, 3, Light).Set("opacity", F.Opacity).Set("intensity", F.Intensity);
        S.Set("basedist", F.BaseDist, "game units").Set("halfdist", F.HalfDist, "game units").Set("baseheight", F.BaseHeight, "game units");
        S.Set("halfheight", F.HalfHeight, "game units").Set("skyhalfheightoffset", F.SkyHalfHeight, "game units");
        S.Set("probebakeworldfogdensityscaler", F.ProbeScale);
        S.Set("sunfogcolor", F.Sun, 3, Light).Set("sunfogopacity", F.SunOpacity).Set("sunfogintensity", F.SunIntensity);
        S.Set("sunfoginner", F.Inner, "degrees").Set("sunfogouter", F.Outer, "degrees");
        S.Set("sunfogpitchoffset", F.Pitch, "degrees").Set("sunfogyawoffset", F.Yaw, "degrees");
        S.Set("atmospherefogcolor", F.Air, 3, "linear").Set("atmospherefogdensity", F.Density).Set("atmospherehazecolor", F.Haze, 3, "linear");
        S.Set("atmospherehazebasedist", F.HazeBase, "game units").Set("atmospherehazefadedist", F.HazeFade, "game units");
        S.Set("atmospherehazedensity", F.HazeDensity).Set("atmospherehazespread", F.HazeSpread);
        S.Set("atmosphereinscatterstrength", F.InScatter, "stops").Set("atmosphereextinctionstrength", F.Extinction);
        S.Flag("atmospheresunenabled", F.SunOn != 0).Set("atmospherepbramount", F.Pbr).Set("worldfogskysize", F.SkySize, "game units");
    }

    // The fog as the import script draws it: the game's constants (exe 0x1c42a40) and its global light shader's formulas
    Maps::Fog Drawn(const Fog& F, float Pitch, float Yaw)
    {
        Maps::Fog Out;
        Out.Set = Out.Boxed = Out.LightUnit = true;
        const float Per = F.HalfDist < 1 ? 1.0f : 1.0f / F.HalfDist, Sky = F.HalfHeight + F.SkyHalfHeight;
        Out.HalfDistance = 1 / Per, Out.HalfHeight = (std::max)(F.HalfHeight, 1.0f), Out.BaseHeight = F.BaseHeight;
        Out.SkyHalfHeight = (std::max)(Sky, 1.0f), Out.SkyRise = F.SkySize;
        const float P = (Pitch + F.Pitch) * Degree, Y = (Yaw + F.Yaw) * Degree;
        const float Travel[3] = { std::cos(P) * std::cos(Y), std::cos(P) * std::sin(Y), -std::sin(P) };
        if (F.Extinction > 0)
        {
            Out.Atmosphere = true;
            const float Hazy = F.SunOn != 0 ? F.HazeDensity : 0.0f;
            float Total[3], Mean = 0;
            for (int K = 0; K < 3; K++)
            {
                Out.Air[K] = F.Air[K] * F.Density * (1 - Hazy), Out.Haze[K] = F.Haze[K] * F.Density * Hazy;
                Total[K] = (std::max)(Out.Air[K] + Out.Haze[K], 1e-4f), Mean += Total[K] * 0.333f;
                Out.InScatter[K] = std::exp2(F.InScatter);
                Out.SunDir[K] = Travel[K];
            }
            for (int K = 0; K < 3; K++) Out.Extinction[K] = Ln2 * (Mean + (Total[K] - Mean) * F.Pbr);
            Out.Opacity = F.Extinction;
            Out.DistanceScale = Per * Ln2, Out.Start = Per * F.BaseDist;
            Out.SkyDistance = F.SkySize * Out.DistanceScale - Out.Start;
            Out.HazeSpread = 0.99999f * (1 - F.HazeSpread);
            Out.HazeStart = F.HazeBase, Out.HazeFade = F.HazeFade;
            Out.AirEven = F.SunOn == 0;
            return Out;
        }
        Out.Linear = true;
        Out.Start = F.BaseDist, Out.Opacity = F.Opacity, Out.SunOpacity = F.SunOpacity;
        const float Inner = std::cos(F.Inner * Degree), Outer = std::cos(F.Outer * Degree);
        // the shader: lerp(sun fog, fog, sat((outer - cos) / (inner - outer))); equal cosines: a step there
        Out.SunCos[0] = Outer, Out.SunCos[1] = Inner != Outer ? 2 * Outer - Inner : Outer < 0.99999f ? Outer - 1e-4f : Outer;
        for (int K = 0; K < 3; K++)
        {
            Out.LinearColor[K] = F.Color[K] * F.Intensity, Out.SunColor[K] = F.Sun[K] * F.SunIntensity, Out.SunDir[K] = -Travel[K];
            // (as a script gives a colour: what a reader without the linear block shows)
            Out.Color[K] = std::pow(std::clamp(F.Color[K], 0.0f, 1.0f), 1 / 2.2f);
        }
        return Out;
    }

    // The fog volumes, each with its banks, and the one to draw: the state's and bank 1's that holds the most placed
    // models (the game takes, at the eye, the first of its list; nothing in the map says where that eye is)
    void Fogs(const Source& Src, int64_t World, int State, const std::vector<Maps::Entity>& Ents, float Pitch, float Yaw, Maps::MapScene& Scene)
    {
        const uint32_t Count = (std::min)(At<uint32_t>(Src.Img, World + WorldFog), MaxVolumes);
        const int64_t List = Src.Follow(World + WorldFog + 8), PlaneList = Src.Follow(World + WorldFogPlanes);
        struct Volume
        {
            Planes In;
            bool Shown = false;
            size_t Held = 0, Row = 0;   // the models in it; its first row in the file's list
            Fog First{};
        };
        std::vector<Volume> All;
        auto& Out = Scene.Look.Fog;
        for (uint32_t V = 0; List >= 0 && V < Count; V++)
        {
            const int64_t R = List + (int64_t)V * FogSize;
            if (R + FogSize > (int64_t)Src.Img.size()) break;
            Volume One;
            One.In = PlanesOf(Src, PlaneList, R);
            const uint32_t States = At<uint32_t>(Src.Img, R + 0x28), Banks = At<uint32_t>(Src.Img, R + 0x2c);
            const Maps::Entity* E = EntityOf(Ents, "volume_worldfog", One.In);
            One.Shown = (States >> State & 1) && (Banks & 1);
            One.First = Get<Fog>(Src.Img, R + FogBanks), One.Row = Out.size();
            for (int B = 0; B < 4; B++)
            {
                if (!(Banks >> B & 1)) continue;
                const Fog F = Get<Fog>(Src.Img, R + FogBanks + B * BankSize);
                Section S;
                S.Kind = F.Extinction > 0 ? "atmosphere" : "height";
                S.From = "gfx_map fog volume " + std::to_string(V) + ", bank " + std::to_string(B + 1);
                S.Whole("volume", V).Whole("bank", B + 1);
                S.Values["lighting_states"] = Bits(States, 0);
                if (E)
                {
                    if (const std::string Name = Value(*E, "name"); !Name.empty()) S.Text("name", Name);
                    if (const std::string Name = Value(*E, ("fsi_" + std::to_string(B + 1)).c_str()); !Name.empty()) S.Text("fsi", Name);
                }
                if (const float Rate = At<float>(Src.Img, R + 0x20); Rate > 0) S.Set("fogtime", 0.001f / Rate, "seconds");
                AddBounds(S, One.In);
                FogValues(S, F);
                Out.push_back(std::move(S));
            }
            All.push_back(std::move(One));
        }
        const Fog None = Get<Fog>(Src.Img, World + WorldNoFog);
        Section Rest;
        Rest.Kind = None.Extinction > 0 ? "atmosphere" : "height", Rest.From = "gfx_map, the fog outside every volume";
        FogValues(Rest, None);
        const size_t RestAt = Out.size();
        Out.push_back(std::move(Rest));

        size_t Outside = 0;
        for (const auto* Placed : { &Scene.StaticInstances, &Scene.DynamicInstances })
            for (const Maps::Instance& In : *Placed)
            {
                const auto It = std::find_if(All.begin(), All.end(), [&](const Volume& V) { return V.Shown && Holds(V.In, In.Origin); });
                if (It == All.end()) Outside++;
                else It->Held++;
            }
        const Volume* Most = nullptr;
        for (const Volume& V : All)
            if (V.Shown && (V.Held > 0 || V.In.empty()) && (!Most || V.Held > Most->Held)) Most = &V;
        if (Most && Outside > Most->Held && None.Drawn()) Most = nullptr;
        const Fog& Use = Most ? Most->First : None;
        Out[Most ? Most->Row : RestAt].Flag("drawn_in_blender", Use.Drawn(), true);
        Scene.Fog = Use.Drawn() ? Drawn(Use, Pitch, Yaw) : Maps::Fog();
    }

    void LitFogs(const Source& Src, int64_t World, const std::vector<Maps::Entity>& Ents, Maps::MapScene& Scene)
    {
        const uint32_t Count = (std::min)(At<uint32_t>(Src.Img, World + WorldLitFog), MaxVolumes);
        const int64_t List = Src.Follow(World + WorldLitFog + 8), PlaneList = Src.Follow(World + WorldLitFogPlanes);
        for (uint32_t V = 0; List >= 0 && V < Count; V++)
        {
            const int64_t R = List + (int64_t)V * LitFogSize;
            if (R + LitFogSize > (int64_t)Src.Img.size()) break;
            const uint32_t Flags = At<uint32_t>(Src.Img, R + 0x2c);
            const Planes In = PlanesOf(Src, PlaneList, R, true);
            const Maps::Entity* E = EntityOf(Ents, "volume_litfog", In);
            for (int B = 0; B < 4; B++)
            {
                if (!(Flags >> B & 1)) continue;
                const int64_t K = R + LitFogBanks + B * LitBankSize;
                Section S;
                S.Kind = "lit fog", S.From = "gfx_map lit fog volume " + std::to_string(V) + ", bank " + std::to_string(B + 1);
                S.Whole("volume", V).Whole("bank", B + 1);
                S.Values["lighting_states"] = Bits(Flags >> 12, 0);
                S.Flag("enable_sun", (Flags & 0x20) != 0).Flag("enable_lights", (Flags & 0x40) != 0).Flag("enable_probe_lookup", (Flags & 0x80) != 0, true);
                S.Set("priority", At<float>(Src.Img, R + 0x34));
                if (E)
                {
                    if (const std::string Name = Value(*E, "name"); !Name.empty()) S.Text("name", Name);
                    if (const std::string Name = Value(*E, ("fsi_" + std::to_string(B + 1)).c_str()); !Name.empty()) S.Text("fsi", Name);
                }
                AddBounds(S, In);
                const auto F = Get<std::array<float, 19>>(Src.Img, K);
                S.Set("litfogextinctioncolor", &F[0], 3, "linear").Set("sunoverridecolor", &F[3], 3, "linear").Flag("sunoverride", At<uint32_t>(Src.Img, K + 0x18) != 0);
                const char* Names[] = { "basedist", "halfdist", "baseheight", "halfheight", "probebakelitfogdensityscaler", "distribution", "albedo",
                                        "densityscaler", "probecontributionscaler", "sunintensity", "maxlitsunfogdistance", "maxlitomnispotfogdistance" };
                for (int N = 0; N < 12; N++) S.Set(Names[N], F[7 + N], N < 4 || N > 9 ? "game units" : N == 9 ? "a factor (2^stops)" : "");
                Scene.Look.Volumetrics.push_back(std::move(S));
            }
        }
    }

    // The colour table: 32 tables of 32^3 one under the other in one image, a table's slices of blue side by side. The
    // game mixes the ones its scripts choose; the map does not say which: the first is written, the state of a map no
    // script touched
    void Table(const Source& Src, int64_t World, Maps::MapScene& Scene)
    {
        auto& G = Scene.Look.Grading;
        std::string Material, Name;
        std::vector<uint32_t> Texels;
        uint32_t W = 0, H = 0;
        if (!Src.Table(World + WorldTable, Material, Name, W, H, Texels))
        {
            if (!Material.empty()) G.About.From = "gfx_map colour table", G.About.Text("material", Material);
            return;
        }
        constexpr uint32_t Side = 32;
        G.Name = Name, G.About.From = "gfx_map colour table";
        G.About.Text("material", Material);
        if (W != Side * Side || H < Side || H % Side || Texels.size() < (size_t)W * H) return;
        const auto TexelOf = [&](uint32_t T, uint32_t R, uint32_t Gr, uint32_t B) { return Texels[(size_t)(T * Side + Gr) * W + B * Side + R]; };
        Json Made = Json::array();
        for (uint32_t T = 0; T < H / Side; T++)
        {
            // an empty table (black) or one that gives back what it is given is not told
            float Off = 0;
            uint32_t Any = 0;
            for (uint32_t K = 0; K < Side * Side * Side; K++)
            {
                const uint32_t At[3] = { K % Side, K / Side % Side, K / Side / Side };
                const uint32_t X = TexelOf(T, At[0], At[1], At[2]);
                Any |= X & 0x3fffffff;
                for (int C = 0; C < 3; C++) Off = (std::max)(Off, std::fabs((float)(X >> C * 10 & 1023) / 1023.0f - (float)At[C] / (Side - 1)));
            }
            if (Any && Off > 0.003f) Made.push_back(T);
        }
        G.About.Whole("table", 0, true).Whole("tables", H / Side);
        G.About.Values["tables_that_change_colours"] = Made;
        G.Size = Side;
        for (uint32_t K = 0; K < Side * Side * Side; K++)
        {
            const uint32_t X = TexelOf(0, K % Side, K / Side % Side, K / Side / Side);
            for (int C = 0; C < 3; C++) G.Rgb.push_back((float)(X >> C * 10 & 1023) / 1023.0f);
        }
        // the final composite's pixel shader (core_patch): the film curve is in it, not in the map
        G.Input = "x = scene light * exposure; t = sat(0.072703 log2(x + 0.00873) + 0.598206); "
                  "sat(((((7.712947 t - 19.311527) t + 14.275167) t - 2.490045) t + 0.878083) t - 0.066910)";
        G.Output = "rec709";
    }

    void Lights(const Source& Src, int64_t World, int State, const std::vector<Maps::Entity>& Ents, Maps::MapScene& Scene, float& Pitch, float& Yaw)
    {
        Maps::Look& L = Scene.Look;
        const int64_t Volumes = Src.Follow(World + WorldLightVolumes + 8);
        if (Volumes < 0 || At<uint32_t>(Src.Img, World + WorldLightVolumes) == 0 || Volumes + LightVolumeSize > (int64_t)Src.Img.size()) return;
        const int64_t S = Volumes + State * SsiStride;
        const auto F = [&](int64_t At0) { return At<float>(Src.Img, S + At0); };
        Pitch = F(0x4c), Yaw = F(0x50);
        const auto Color = Get<std::array<float, 3>>(Src.Img, S + 0x54);
        L.Sun.From = "gfx_map lighting volume 0, state " + std::to_string(State);
        L.Sun.Whole("lighting_state", State);
        const Maps::Entity* Sun = nullptr;
        for (const Maps::Entity& E : Ents)
            if (!Sun && Value(E, "classname") == "volume_sun") Sun = &E;
        if (Sun)
        {
            const std::string Key = "ssi" + std::to_string(State + 1);
            const std::string Run = Value(*Sun, (Key + "_runtime_override").c_str()), Baked = Value(*Sun, Key.c_str());
            if (!Run.empty() || !Baked.empty()) L.Sun.Text("ssi", Run.empty() ? Baked : Run);
            if (!Run.empty() && !Baked.empty()) L.Sun.Text("ssi_baked", Baked);
        }
        L.Sun.Set("pitch", Pitch, "degrees, the way the light goes").Set("yaw", Yaw, "degrees").Set("color", Color.data(), 3, "linear");
        L.Sun.Set("intensity", F(0x60), "the light unit of the map's lamps, probes and fog (2^stops)").Set("spec_comp", F(0x64), "a factor (2^stops)", true);
        L.Sun.Set("penumbra_inches", F(0x68), "inches");
        L.Sun.Text("skyboxmodel", Maps::InlineName(Src.Img, S + 0x6c, 64));
        L.Sun.Whole("bounceCount", At<uint32_t>(Src.Img, S + 0xbc)).Set("sunCookieIntensity", F(0xc0));
        if (const std::string Cookie = Maps::InlineName(Src.Img, S + 0xc4, 64); !Cookie.empty()) L.Sun.Text("sunCookieLightDef", Cookie);
        const float Scroll[2] = { F(0x118), F(0x11c) };
        L.Sun.Set("sunCookieScale", F(0x104)).Set("sunCookieScroll", Scroll, 2);

        L.Exposure.From = L.Sun.From;
        L.Exposure.Set("evcmp", F(0xb0), "EV").Set("evmin", F(0xb4), "EV").Set("evmax", F(0xb8), "EV");
        L.Exposure.Text("formula", "a camera's key = clamp(probe exposure 2^evcmp, 0.18 2^(evmin - 3), 0.18 2^(evmax - 3)), the light shown times 0.18 / key; "
                                   "a probe's exposure: reflection_probes");
        Json In = Json::array();
        for (const Maps::Entity& E : Ents)
            if (Value(E, "classname") == "volume_exposure")
            {
                Json One = Keys(E);
                for (int K = 0; K < 32; K++)
                    if (const std::string Pl = Value(E, ("plane" + std::to_string(K)).c_str()); !Pl.empty()) One["planes"].push_back(Pl);
                In.push_back(std::move(One));
            }
        if (!In.empty()) L.Exposure.Values["volume_exposure"] = std::move(In), L.Exposure.Units["volume_exposure"] = "the entities' own keys, planes about the origin";
    }
}

namespace
{
    using Fields = std::vector<std::pair<std::string, std::string>>;

    std::string Stops(float V) { return ExportNaming::Num(V > 0 ? std::log2(V) : 0, 5); }
    std::string Srgb(const float* C)
    {
        std::string Out;
        for (int K = 0; K < 3; K++)
            Out += ExportNaming::Num(C[K] <= 0.0031308f ? 12.92f * C[K] : 1.055f * std::pow(C[K], 1 / 2.4f) - 0.055f, 6) + " ";
        return Out + "1";
    }
    void Set(Fields& To, const char* Key, const std::string& V)
    {
        for (auto& [K, Old] : To)
            if (K == Key) Old = V;
    }
    void Set(Fields& To, const char* Key, float V) { Set(To, Key, ExportNaming::Num(V, 6)); }

    // fog.gdt's "default", its keys in order
    Fields DefaultFog()
    {
        return { { "albedo", "1" }, { "atmosphereextinctionstrength", "0" }, { "atmospherefog", "0" }, { "atmospherefogcolor", "0.11 0.49 0.84 1" },
                 { "atmospherefogdensity", "1" }, { "atmospherehazebasedist", "0" }, { "atmospherehazecolor", "0.87 0.49 0.08 1" },
                 { "atmospherehazedensity", "0.5" }, { "atmospherehazefadedist", "0" }, { "atmospherehazespread", "0.01" },
                 { "atmosphereinscatterstrength", "17" }, { "atmospherepbramount", "1" }, { "atmospheresunenabled", "1" }, { "basedist", "0" },
                 { "baseheight", "1" }, { "densityscaler", "1" }, { "distribution", "0" }, { "extcolor", "1 1 1 1" }, { "fogcolor", "1 1 1 1" },
                 { "fogintensity", "1" }, { "fogopacity", "0" }, { "halfdist", "1024" }, { "halfheight", "1" }, { "litfog", "0" },
                 { "maxlitomnispotfogdistance", "2000" }, { "maxlitsunfogdistance", "2000" }, { "probebakelitfogdensityscaler", "1" },
                 { "probebakeworldfogdensityscaler", "1" }, { "probecontributionscaler", "1" }, { "skyhalfheightoffset", "0" },
                 { "suncoloroverride", "1 1 1 1" }, { "suncoloroverridenenabled", "0" }, { "sunfog", "0" }, { "sunfogcolor", "1 1 1 1" },
                 { "sunfoginner", "0" }, { "sunfogintensity", "1" }, { "sunfogopacity", "0" }, { "sunfogouter", "45" }, { "sunintensityscale", "0" },
                 { "sunpitchoffset", "0" }, { "sunyawoffset", "0" }, { "type", "fog" }, { "worldfog", "0" }, { "worldfogskysize", "65000" } };
    }
    Fields FogFields(const Fog& F)
    {
        Fields E = DefaultFog();
        Set(E, "atmospherefog", F.Extinction > 0 ? "1" : "0"), Set(E, "worldfog", F.Extinction > 0 ? "0" : "1");
        Set(E, "sunfog", F.SunOpacity > 0 ? "1" : "0");
        Set(E, "atmosphereextinctionstrength", F.Extinction), Set(E, "atmosphereinscatterstrength", F.InScatter);
        Set(E, "atmospherefogcolor", Srgb(F.Air)), Set(E, "atmospherehazecolor", Srgb(F.Haze));
        Set(E, "atmospherefogdensity", F.Density), Set(E, "atmospherehazedensity", F.HazeDensity);
        Set(E, "atmospherehazebasedist", F.HazeBase), Set(E, "atmospherehazefadedist", F.HazeFade), Set(E, "atmospherehazespread", F.HazeSpread);
        Set(E, "atmospherepbramount", F.Pbr), Set(E, "atmospheresunenabled", F.SunOn != 0 ? "1" : "0");
        Set(E, "basedist", F.BaseDist), Set(E, "halfdist", F.HalfDist), Set(E, "baseheight", F.BaseHeight), Set(E, "halfheight", F.HalfHeight);
        Set(E, "skyhalfheightoffset", F.SkyHalfHeight), Set(E, "worldfogskysize", F.SkySize);
        // (the compiler zeroes what an unticked box holds)
        if (F.Extinction <= 0) Set(E, "fogcolor", Srgb(F.Color)), Set(E, "fogopacity", F.Opacity), Set(E, "fogintensity", F.Intensity);
        Set(E, "probebakeworldfogdensityscaler", F.ProbeScale);
        if (F.SunOpacity <= 0) return E;
        Set(E, "sunfogcolor", Srgb(F.Sun)), Set(E, "sunfogopacity", F.SunOpacity), Set(E, "sunfogintensity", F.SunIntensity);
        Set(E, "sunfoginner", F.Inner), Set(E, "sunfogouter", F.Outer), Set(E, "sunpitchoffset", F.Pitch), Set(E, "sunyawoffset", F.Yaw);
        return E;
    }
    // A lit fog volume's bank (0x4c, LitFogs above)
    Fields LitFogFields(ByteView Img, int64_t K)
    {
        const auto F = Get<std::array<float, 19>>(Img, K);
        Fields E = DefaultFog();
        Set(E, "litfog", "1"), Set(E, "extcolor", Srgb(&F[0]));
        const bool Own = At<uint32_t>(Img, K + 0x18) != 0;
        Set(E, "suncoloroverridenenabled", Own ? "1" : "0");
        if (Own) Set(E, "suncoloroverride", Srgb(&F[3]));
        Set(E, "basedist", F[7]), Set(E, "halfdist", F[8]), Set(E, "baseheight", F[9]), Set(E, "halfheight", F[10]);
        Set(E, "probebakelitfogdensityscaler", F[11]), Set(E, "distribution", F[12]), Set(E, "albedo", F[13]), Set(E, "densityscaler", F[14]);
        Set(E, "probecontributionscaler", F[15]), Set(E, "sunintensityscale", Stops(F[16]));
        Set(E, "maxlitsunfogdistance", F[17]), Set(E, "maxlitomnispotfogdistance", F[18]);
        return E;
    }
    // A sun volume's lighting state (0xf4, Lights above)
    Fields SunFields(ByteView Img, int64_t S)
    {
        const auto F = [&](int64_t At0) { return ExportNaming::Num(At<float>(Img, S + At0), 6); };
        const float Bright = At<float>(Img, S + 0x60);
        const auto Color = Get<std::array<float, 3>>(Img, S + 0x54);
        return { { "bounceCount", std::to_string(At<uint32_t>(Img, S + 0xbc)) }, { "colorSRGB", Srgb(Color.data()) }, { "dynamicShadow", "1" },
                 { "enablesun", Bright > 0 ? "1" : "0" }, { "ev", F(0xb0) }, { "evcmp", F(0xb0) }, { "evmax", F(0xb8) }, { "evmin", F(0xb4) },
                 { "lensFlare", "" }, { "lensFlarePitchOffset", "0" }, { "lensFlareYawOffset", "0" }, { "penumbra_inches", F(0x68) },
                 { "pitch", F(0x4c) }, { "skyboxmodel", Maps::InlineName(Img, S + 0x6c, 64) }, { "spec_comp", Stops(At<float>(Img, S + 0x64)) },
                 { "stops", Stops(Bright) }, { "sunCookieAngle", "0" }, { "sunCookieIntensity", F(0xc0) },
                 { "sunCookieLightDefName", Maps::InlineName(Img, S + 0xc4, 64) }, { "sunCookieOffsetX", "0" }, { "sunCookieOffsetY", "0" },
                 { "sunCookieRotation", "0" }, { "sunCookieScale", F(0x104) }, { "sunCookieScrollX", F(0x118) }, { "sunCookieScrollY", F(0x11c) },
                 { "sunVolumetricCookie", "0" }, { "type", "ssi" }, { "yaw", F(0x50) } };
    }
}

std::vector<Maps::MapSource::Asset> Bo3MapLook::GdtEntries(ByteView Img, const std::function<int64_t(int64_t Field)>& Follow, int64_t World,
                                                           const std::vector<std::map<std::string, std::string>>& Ents)
{
    std::vector<Maps::MapSource::Asset> Out;
    const Source Src{ Img, Follow, nullptr };
    const auto Add = [&](const std::string& Name, const char* Gdf, Fields F) {
        if (Name.empty() || std::any_of(Out.begin(), Out.end(), [&](const auto& A) { return A.Name == Name && A.Gdf == Gdf; })) return;
        Out.push_back({ Name, Gdf, std::move(F) });
    };
    // the volumes' records at List (Size each), their planes at PlaneList, each with its entity
    const auto Each = [&](int64_t List, int64_t PlaneList, int64_t Size, const char* Class, const std::function<void(int64_t, const Maps::Entity&)>& Take) {
        const uint32_t Count = (std::min)(At<uint32_t>(Img, World + List), MaxVolumes);
        const int64_t Records = Follow(World + List + 8), Sides = Follow(World + PlaneList);
        for (uint32_t V = 0; Records >= 0 && V < Count; V++)
        {
            const int64_t R = Records + (int64_t)V * Size;
            if (R + Size > (int64_t)Img.size()) break;
            if (const Maps::Entity* E = EntityOf(Ents, Class, PlanesOf(Src, Sides, R, List == WorldLitFog))) Take(R, *E);
        }
    };
    const auto Fsi = [](const Maps::Entity& E, int Bank) { return Value(E, ("fsi_" + std::to_string(Bank + 1)).c_str()); };
    Each(WorldFog, WorldFogPlanes, FogSize, "volume_worldfog", [&](int64_t R, const Maps::Entity& E) {
        for (int B = 0; B < 4; B++)
            if (At<uint32_t>(Img, R + 0x2c) >> B & 1) Add(Fsi(E, B), "fog.gdf", FogFields(Get<Fog>(Img, R + FogBanks + B * BankSize)));
    });
    Each(WorldLitFog, WorldLitFogPlanes, LitFogSize, "volume_litfog", [&](int64_t R, const Maps::Entity& E) {
        for (int B = 0; B < 4; B++)
            if (At<uint32_t>(Img, R + 0x2c) >> B & 1) Add(Fsi(E, B), "fog.gdf", LitFogFields(Img, R + LitFogBanks + B * LitBankSize));
    });
    // a state's sun is the one put in at run time when the volume names one
    Each(WorldLightVolumes, WorldLightVolumes + 0x18, LightVolumeSize, "volume_sun", [&](int64_t R, const Maps::Entity& E) {
        for (int S = 0; S < 4; S++)
        {
            const std::string Key = "ssi" + std::to_string(S + 1), Run = Value(E, (Key + "_runtime_override").c_str());
            Add(Run.empty() ? Value(E, Key.c_str()) : Run, "ssi.gdf", SunFields(Img, R + S * SsiStride));
        }
    });
    return Out;
}

void Bo3MapLook::Read(const Source& Src, int64_t World, int State, Maps::MapScene& Scene, bool Images)
{
    std::vector<Maps::Entity> Ents;
    if (!Scene.MapEnts.empty()) Maps::ParseEntities(Scene.MapEnts, Ents);
    float Pitch = 0, Yaw = 0;
    Lights(Src, World, State, Ents, Scene, Pitch, Yaw);
    Fogs(Src, World, State, Ents, Pitch, Yaw, Scene);
    LitFogs(Src, World, Ents, Scene);
    if (Images) Table(Src, World, Scene);
    for (const Maps::Entity& E : Ents)
    {
        const std::string Class = Value(E, "classname");
        if (Class == "volume_weathergrime")
        {
            Section S;
            S.Kind = "weather grime", S.From = "entities, volume_weathergrime", S.Values = Keys(E);
            Scene.Look.Weather.push_back(std::move(S));
        }
        else if (Class == "worldspawn" || Class == "volume_sun")
            Scene.Look.Raw.push_back({ "entities, " + Class, "", Keys(E) });
    }
}
