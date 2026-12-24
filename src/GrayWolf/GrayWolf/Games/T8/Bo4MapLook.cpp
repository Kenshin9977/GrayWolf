#include "stdafx.h"

#include "Bo4MapLook.h"

#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "MapSky.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <string>
#include <tuple>

namespace
{
    using ExportNaming::At;
    using Section = Maps::Look::Section;

    // the lighting asset: its volumes, in each four lighting states
    constexpr int64_t VolumeCount = 0x10, Volumes = 0x18, VolumeSize = 0x14c0, StateSize = 0x394;
    // a state's settings (the game's "ssi" asset), from the volume + state x StateSize
    constexpr int64_t SunAngles = 0x50, SunColor = 0x58, SunIntensity = 0x64, SsiName = 0x70, AdaptTime = 0xb4, EvCmp = 0xb8, CookieName = 0xcc;
    constexpr int64_t Air = 0x2f8, Sea = 0x338, Fog = 0x38c, FogUnread = 0x3b4;
    // a state's probes, from the volume + state x ProbesSize: a cube image a probe, their records, the count less one
    constexpr int64_t Cubes = 0x10e0, CubeList = 0x10e8, Records = 0x10f0, LastProbe = 0x1130, ProbesSize = 0x58, RecordSize = 324;
    constexpr int64_t CoverCount = 0xf0, Covers = 0xf8, CoverSize = 0x80;
    constexpr int64_t ColorTables = 0x550;   // GfxWorld: an image a lighting state
    constexpr const char* Light = "light";   // the unit of the map's sun, lamps and probes

    std::string TextAt(const Bo4MapLook::Source& S, int64_t Pos, size_t Most)
    {
        std::string Out;
        for (size_t K = 0; K < Most && Pos + (int64_t)K < (int64_t)S.Img.size(); K++)
        {
            const char C = (char)At<uint8_t>(S.Img, Pos + (int64_t)K);
            if (C < 0x20 || C > 0x7e) break;
            Out += C;
        }
        return Out;
    }

    struct State
    {
        int64_t Volume, Ssi, Probes;
        std::string From;
    };

    void Row(const Bo4MapLook::Source& S, Section& To, const char* Name, int64_t Pos, size_t Count, const char* Unit = "", bool Guess = false)
    {
        std::vector<float> V(Count);
        for (size_t K = 0; K < Count; K++) V[K] = At<float>(S.Img, Pos + (int64_t)K * 4);
        if (Count == 1) To.Set(Name, V[0], Unit, Guess);
        else To.Set(Name, V.data(), Count, Unit, Guess);
    }

    // how many cubes a state has: a state never set up has one, a dummy
    uint32_t CubeCount(const Bo4MapLook::Source& S, const State& St)
    {
        const uint64_t Count = At<uint64_t>(S.Img, St.Probes + Cubes);
        return Count > 1 && Count <= 4096 && Count == (uint64_t)At<uint32_t>(S.Img, St.Probes + LastProbe) + 1 ? (uint32_t)Count : 0;
    }

    Section SunOf(const Bo4MapLook::Source& S, const State& St)
    {
        Section Out;
        Out.From = St.From;
        Out.Text("ssi", TextAt(S, St.Ssi + SsiName, 0x44));
        Row(S, Out, "angles", St.Ssi + SunAngles, 2, "degrees (pitch, yaw)");
        Row(S, Out, "color", St.Ssi + SunColor, 3, "linear");
        Row(S, Out, "intensity", St.Ssi + SunIntensity, 1, Light);
        if (const std::string Cookie = TextAt(S, St.Ssi + CookieName, 0x40); !Cookie.empty()) Out.Text("cookie", Cookie);
        return Out;
    }

    // The frame's metering (its compute shader, Black Ops III's to the constant): y = base + slope (log2(mean / 0.18) + evcmp
    // + 3 - base), kept in [evmin, evmax] and within 1 of base; the frame is multiplied by 2^(3 - y). mean: the geometric
    // mean of the frame's luminance; base: the same limits on the probe's exposure where the camera is
    Section ExposureOf(const Bo4MapLook::Source& S, const State& St)
    {
        Section Out;
        Out.From = St.From;
        Row(S, Out, "evcmp", St.Ssi + EvCmp, 1, "EV");
        Row(S, Out, "evmin", St.Ssi + EvCmp + 4, 1, "EV");
        Row(S, Out, "evmax", St.Ssi + EvCmp + 8, 1, "EV");
        Row(S, Out, "adaptation_time_scale", St.Ssi + AdaptTime, 1, "", true);
        if (const int64_t R = S.Follow(St.Probes + Records); R >= 0) Row(S, Out, "default_probe", R, 1, Light);
        Out.Text("metering", "treyarch_log_average");
        Out.Set("metering_range", 1.0f, "EV");
        return Out;
    }

    void FogsOf(const Bo4MapLook::Source& S, const State& St, Maps::Look& L)
    {
        const auto V = [&](int64_t Field) { return At<float>(S.Img, St.Ssi + Field); };
        const auto Any = [&](int64_t Field) { return V(Field) > 0 || V(Field + 4) > 0 || V(Field + 8) > 0; };
        // (a state without fog holds the dummy's: a base a million inches under the map, or nothing hidden)
        const bool Based = V(Fog + 4) > -1e6f && V(Fog + 8) > 0;
        const auto Height = [&](const char* Kind, int64_t Half, int64_t Least) {
            if (!Based || V(Half) <= 0 || V(Least) >= 1) return;
            Section F;
            F.From = St.From, F.Kind = Kind;
            F.Set("start", V(Fog), "inches").Set("base_height", V(Fog + 4), "inches").Set("half_distance", V(Fog + 8), "inches");
            F.Set("half_height", V(Half), "inches").Set("min_transmittance", V(Least));
            Row(S, F, "color", St.Ssi + Fog + 0x1c, 3, Light);
            L.Fog.push_back(std::move(F));
        };
        Height("height", Fog + 0xc, Fog + 0x10);
        Height("height_sky", Fog + 0x14, Fog + 0x18);
        if (Any(Sea + 0x10))
        {
            Section W;
            W.From = St.From, W.Kind = "water";
            Row(S, W, "scatter", St.Ssi + Sea, 3, "per inch");
            Row(S, W, "level", St.Ssi + Sea + 0xc, 1, "inches");
            Row(S, W, "absorb", St.Ssi + Sea + 0x10, 3, "per inch");
            Row(S, W, "ambient", St.Ssi + 0x358, 3, Light, true);
            Row(S, W, "fog_half_distance", St.Ssi + 0x368, 1, "inches", true);
            Row(S, W, "fog_color", St.Ssi + 0x36c, 3, Light, true);
            L.Fog.push_back(std::move(W));
        }
        if (V(Air + 8) > 0 && (Any(0x308) || Any(0x318)))
        {
            Section A;
            A.From = St.From, A.Kind = "froxels";
            Row(S, A, "base_height", St.Ssi + Air, 1, "inches");
            Row(S, A, "height_falloff", St.Ssi + Air + 4, 1, "per inch");
            Row(S, A, "distance", St.Ssi + Air + 8, 1, "inches");
            Row(S, A, "scatter", St.Ssi + 0x308, 3, "per inch", true);
            Row(S, A, "absorb", St.Ssi + 0x318, 3, "per inch", true);
            Row(S, A, "phase_g", St.Ssi + 0x314, 1);
            Row(S, A, "sun_scale", St.Ssi + 0x324, 1);
            Row(S, A, "ambient", St.Ssi + 0x328, 3, Light, true);
            Row(S, A, "ambient_probe_blend", St.Ssi + 0x334, 1, "", true);
            L.Volumetrics.push_back(std::move(A));
        }
    }

    // GfxWorld's colour tables: R10G10B10A2, their texels in the zone
    void GradingOf(const Bo4MapLook::Source& S, int64_t World, int State, Maps::Look::ColorTable& To)
    {
        const int64_t Image = S.Follow(World + ColorTables + State * 8);
        if (Image < 0) return;
        const uint32_t Side = At<uint16_t>(S.Img, Image + 0x68);
        const int64_t Texels = S.Follow(Image + 0x18);
        if (At<uint32_t>(S.Img, Image + 0x64) != 24 || Side < 2 || Side > 64 || At<uint16_t>(S.Img, Image + 0x6a) != Side || At<uint16_t>(S.Img, Image + 0x6c) != Side ||
            Texels < 0 || Texels + (int64_t)Side * Side * Side * 4 > (int64_t)S.Img.size())
            return;
        To.Name = Bo4DiskExport::LiveName(At<uint64_t>(S.Img, Image + 0x20) & 0xFFFFFFFFFFFFFFFull, "ximage");
        To.Size = Side;
        To.Rgb.reserve((size_t)Side * Side * Side * 3);
        for (int64_t K = 0; K < (int64_t)Side * Side * Side; K++)
        {
            const uint32_t T = At<uint32_t>(S.Img, Texels + K * 4);
            for (int C = 0; C < 3; C++) To.Rgb.push_back((float)(T >> C * 10 & 0x3ff) / 1023.0f);
        }
        To.Input = "bt709", To.Output = "display";
        // the game's one film curve, the same constants in its four final passes (core_bootstrap): on the exposed scene in
        // linear Rec. 2020, x = sat(log2(c + log[0]) log[1] + log[2]), y = sat(poly(x)), the highest power first: a BT.709
        // signal of a Rec. 2020 colour, made linear, turned to Rec. 709 and back into a signal, which the table reads
        constexpr float Log[3] = { 0.00873f, 0.072703f, 0.598206f }, Poly[6] = { 7.712947f, -19.311527f, 14.275167f, -2.490045f, 0.878083f, -0.06691f };
        To.About.From = std::format("gfx_map color table (state {}); the film curve: the game's final shader", State);
        To.About.Set("film_log", Log, 3).Set("film_poly", Poly, 6).Text("film_primaries", "rec2020");
    }

    void ProbesOf(const Bo4MapLook::Source& S, const State& St, const std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*>& Images, Maps::Look& L)
    {
        const uint32_t Count = CubeCount(S, St);
        const int64_t List = S.Follow(St.Probes + CubeList), Rows = S.Follow(St.Probes + Records);
        if (List < 0 || Rows < 0) return;
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t R = Rows + (int64_t)K * RecordSize;
            Maps::Look::ReflectionProbe P;
            P.Name = "probe_" + std::to_string(L.Probes.size());
            P.About.From = St.From;
            Row(S, P.About, "exposure", R, 1, Light);
            if (K == 0) P.About.Flag("global", true);   // what no other probe covers
            float Reach[2][3];
            for (int J = 0; J < 9; J++) P.Axis[J] = At<float>(S.Img, R + 0x38 + J * 4);
            for (int J = 0; J < 3; J++)
            {
                P.Origin[J] = At<float>(S.Img, R + 0x2c + J * 4), P.Center[J] = At<float>(S.Img, R + 0x74 + J * 4);
                for (int Side = 0; Side < 2; Side++) Reach[Side][J] = At<float>(S.Img, R + 0x5c + Side * 0xc + J * 4);
                P.Half[J] = (Reach[0][J] + Reach[1][J]) / 2;
            }
            P.HasBox = K != 0 && P.Half[0] > 0 && P.Half[1] > 0 && P.Half[2] > 0;
            if (const int64_t Image = S.Follow(List + K * 8); Image >= 0)
                if (const auto It = Images.find(Image); It != Images.end())
                {
                    constexpr uint32_t Face = 64;   // a face of 64 is a panorama of 256: the .hdr stays of a size to load
                    P.About.Text("cube", It->second->Name).Whole("cube_size", It->second->Width);
                    if (const auto Dds = Bo4DiskExport::StreamedMip(S.Img, *It->second, Face, S.Packages))
                        if (Maps::CubePanorama(Dds->DataBuffer, Dds->DataSize, Maps::SkyTexels::Auto, 0, Face * 4, P.Rgb)) P.Width = Face * 4;
                }
            L.Probes.push_back(std::move(P));
        }
    }

    // What the level is covered with (moss, snow, dust): Black Ops III's volume_weathergrime, its box's planes at
    // +0x100 of the asset (first and count at 0 and 4)
    void CoversOf(const Bo4MapLook::Source& S, int64_t Lighting, Maps::MapScene& Scene)
    {
        const uint32_t Count = At<uint32_t>(S.Img, Lighting + CoverCount);
        const int64_t List = S.Follow(Lighting + Covers);
        if (List < 0 || Count > 256) return;
        for (uint32_t K = 0; K < Count; K++)
        {
            const int64_t R = List + (int64_t)K * CoverSize;
            Section C;
            C.From = std::format("lighting cover {}", K), C.Kind = "cover";
            Row(S, C, "angles", R + 0x24, 2, "degrees (pitch, yaw)", true);
            Row(S, C, "tint", R + 0x38, 3, "linear", true);
            Row(S, C, "values_0x10_0x44", R + 0x10, 13, "", true);
            for (const auto& [Name, Field] : { std::pair("mask", 0x50), { "color_map", 0x58 }, { "normal_map", 0x60 } })
                if (const int64_t Image = S.Follow(R + Field); Image >= 0)
                {
                    const std::string Texture = Bo4DiskExport::LiveName(At<uint64_t>(S.Img, Image + 0x20) & 0xFFFFFFFFFFFFFFFull, "ximage");
                    C.Text(Name, Texture, true);
                    if (At<uint16_t>(S.Img, Image + 0x68) > 0) Scene.Images[Texture];
                }
            Scene.Look.Weather.push_back(std::move(C));
        }
    }
}

void Bo4MapLook::Read(const Source& S, int64_t Lighting, int64_t World, Maps::MapScene& Scene)
{
    Maps::Look& L = Scene.Look;
    if (Lighting >= 0)
    {
        const int64_t First = S.Follow(Lighting + Volumes);
        const uint32_t Count = At<uint32_t>(S.Img, Lighting + VolumeCount);
        std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*> Images;
        for (const auto& I : S.Assets->Images) Images.emplace(I.Pos, &I);
        for (uint32_t V = 0; First >= 0 && Count <= 64 && V < Count; V++)
            for (int N = 0; N < 4; N++)
            {
                const int64_t Volume = First + (int64_t)V * VolumeSize;
                const State St{ Volume, Volume + N * StateSize, Volume + N * ProbesSize, std::format("lighting volume {} state {}", V, N) };
                const bool Main = V == 0 && N == 0;
                // (a state never set up: a dummy's two cubes, the exposure without limits)
                const bool Unset = At<float>(S.Img, St.Ssi + EvCmp + 4) <= -32 && At<float>(S.Img, St.Ssi + EvCmp + 8) >= 31;
                if (!Main && (Unset || CubeCount(S, St) == 0)) continue;
                if (Main) L.Sun = SunOf(S, St), L.Exposure = ExposureOf(S, St);
                else L.Raw.push_back({ St.From, "", { { "sun", SunOf(S, St).Values }, { "exposure", ExposureOf(S, St).Values } } });
                FogsOf(S, St, L);
                Section Left;   // read, and not known what for
                Row(S, Left, "0x68", St.Ssi + 0x68, 2);
                Row(S, Left, "0x3b4", St.Ssi + FogUnread, 3);
                L.Raw.push_back({ St.From + ", not identified", "", Left.Values });
                if (N == 0) ProbesOf(S, St, Images, L);
            }
        CoversOf(S, Lighting, Scene);
    }
    if (World >= 0) GradingOf(S, World, 0, L.Grading);
}

size_t Bo4MapLook::SkyBands(const Bo4DiskExport::ZoneAssets& Assets, Maps::MapScene& Scene)
{
    const auto Model = Scene.Models.find(Scene.Sky.Model);
    if (Scene.Sky.Image.empty() || Model == Scene.Models.end()) return 0;
    for (const auto& Surface : Model->second.Surfaces)
    {
        const auto M = Scene.Materials.find(Surface.Material);
        // the set's shader (technique 6), its constants from 0x900 of the material's
        if (M == Scene.Materials.end() || M->second.Techset != "f3855d646244c6b" || M->second.Constants.empty() || M->second.Constants[0].size() < 0xb10) continue;
        const auto C = [&](int Row, int Column) {
            float V;
            std::memcpy(&V, M->second.Constants[0].data() + 0x900 + Row * 16 + Column * 4, 4);
            return V;
        };
        // a slot's image, "" when it is one of the engine's (its default: nothing painted)
        const auto Painted = [&](uint32_t Slot) {
            for (const auto& T : M->second.Textures)
                if (T.Semantic == Slot && !T.Image.empty() && T.Image[0] != '$') return T.Image;
            return std::string();
        };
        const auto Of = [&](uint32_t Slot) {
            for (const auto& T : M->second.Textures)
                if (T.Semantic == Slot) return T.Image;
            return std::string();
        };
        const float Scale = Scene.Sky.Look.Scale;
        size_t Left = 0;
        const auto Add = [&](uint32_t Color, uint32_t Alpha, Maps::SkyBand B, const float (&Tint)[3]) {
            B.Alpha = Painted(Alpha), B.Color = Of(Color);
            if (B.Alpha.empty() || B.Color.empty() || !(B.Scale > 0)) return;
            for (int K = 0; K < 3; K++) B.Tint[K] = Tint[K];
            B.Unit = Scale;
            B.Srgb = B.Color.find("_hdr") == std::string::npos;   // (one another zone defines: a colour of 8 bits)
            for (const auto& I : Assets.Images)
                if (I.Name == B.Color && I.Width > 0) B.Srgb = I.Format == 72 || I.Format == 75 || I.Format == 78 || I.Format == 99;
            Scene.Images[B.Color], Scene.Images[B.Alpha];
            Scene.Sky.Bands.push_back(std::move(B));
        };
        // the clouds on two planes over the camera (their places come from its vertex shader)
        for (const auto& [Alpha, Gate] : { std::pair(0xe566b555u, 10), { 0xe566b554u, 15 } })
            if (C(Gate, 2) > 0 && !Painted(Alpha).empty()) Left++;
        if (C(4, 0) > 0)
        {
            Maps::SkyBand B{ .Laid = true, .Offset = C(3, 2), .Scale = C(3, 0), .Repeat = C(2, 3), .Power = C(5, 3), .Opacity = C(2, 2) };
            float Tint[3] = { 1, 1, 1 };
            if (C(21, 2) > 0)
            {
                // the sun raised by C(22, 2) degrees, twice for the glow
                const float* Sun = Scene.Sky.Sun;
                const auto Raised = [&](int Times, float (&To)[3]) {
                    const float Flat = std::max(std::hypot(Sun[0], Sun[1]), 1e-3f), Up = std::atan2(Sun[2], Flat) + C(22, 2) * 0.017453f * (float)Times;
                    To[0] = Sun[0] / Flat * std::cos(Up), To[1] = Sun[1] / Flat * std::cos(Up), To[2] = std::sin(Up);
                };
                Raised(1, B.Sun), Raised(2, B.Glow);
                for (int K = 0; K < 3; K++) Tint[K] = C(4, 0) * C(5, K);
                B.SunLit = true, B.Lit = Of(0xb2156341), B.Lobe = C(3, 3), B.GlowLobe = C(3, 3) * C(22, 0);
                B.GlowGain = std::pow(C(21, 2), C(21, 3)), B.GlowCurve = std::exp2(C(21, 2) * 0.14427f);
                Scene.Images[B.Lit];
            }
            if (C(23, 2) == 0) Add(0xb980beb8, 0x404ef853, std::move(B), Tint);   // (else its colour is white, not looked at)
            else Left += !Painted(0x404ef853).empty();
        }
        for (const auto& [Color, Alpha, Row, Off, Shift, Tile, Tint] :
             { std::tuple(0x43a30dc2u, 0x3f63540bu, 24, 2, 25, 26, 27), { 0x58bf7b85u, 0x0d1626acu, 28, 3, 29, 30, 31 } })
        {
            // (offset, scale and repeat: 24.zyw, then 28.wz and 29.x)
            const bool First = Row == 24;
            const float Colors[3] = { C(Tint, 0), C(Tint, 1), C(Tint, 2) };
            Maps::SkyBand B{ .Once = C(Tile, 0) > 1, .Offset = C(Row, Off), .Scale = First ? C(24, 1) : C(28, 2), .Repeat = (First ? C(24, 3) : C(29, 0)) * C(Tile, 0), .Tile = C(Tile, 1) };
            B.Shift[0] = First ? C(25, 1) : C(29, 2), B.Shift[1] = First ? C(25, 2) : C(29, 3);
            Add(Color, Alpha, B, Colors);
        }
        return Left;
    }
    return 0;
}
