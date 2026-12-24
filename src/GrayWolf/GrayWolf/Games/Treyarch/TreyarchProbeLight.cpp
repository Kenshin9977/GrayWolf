#include "stdafx.h"

#include "TreyarchProbeLight.h"

#include "CoDPackageCache.h"
#include "DirectXTex.h"
#include "ExportNaming.h"
#include "HalfFloats.h"
#include "Image.h"
#include "MapLive.h"
#include "MapSky.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <execution>
#include <filesystem>
#include <numeric>
#include <sstream>
#include <vector>

namespace
{
    namespace fs = std::filesystem;
    using Treyarch::ProbeLight::Layout;
    using Treyarch::ProbeLight::Source;
    using ExportNaming::At;

    // An attenuation box's record (604 bytes, the three games'): origin 0, axes 0xc, its reach to the low
    // sides 0x30 and to the high ones 0x3c, their fades 0x48 and 0x54; its own planes when it has some: count 0x60, (normal, distance) in its axes from 0x64, their fades from 0x1e4; 0x258 (u8)
    // it is taken away from the probe's
    constexpr int64_t BoxRecord = 604, BoxPlaneCount = 0x60, BoxPlanes = 0x64, BoxPlaneFades = 0x1e4, BoxTaken = 0x258;
    constexpr uint32_t MaxBoxPlanes = 24;
    // GfxImage. Black Ops III: its name pointer, the loaded size (width, height, depth), levels, format
    constexpr int64_t ImageName = 0xf8, ImageWidth = 0xc0, ImageHeight = 0xc2, ImageDepth = 0xc8, ImageLevels = 0xbf, ImageFormatAt = 0xf0;
    constexpr uint8_t Bc6Unsigned = 95;   // DXGI_FORMAT_BC6H_UF16

    // A reflection probe's record (ProbeLight::Layout): its exposure, its volume's place in the atlas (the
    // shader's coordinate = saturate(local / size + 0.5) * Scale + Offset), its attenuation volumes
    // (first u16, count u16), its box: its middle, axes (rows: local X, Y, Z in world space), its volume's
    // half size and how many texels it has (x, y, z).
    struct Probe
    {
        float Exposure = 1;
        float Scale[3] = {}, Offset[3] = {};
        float Levels[2][2][3] = {};         // Cold War: the half and quarter volumes' (scale, offset)
        bool First = false, Off = false;    // it goes before the others; it is disabled
        uint32_t FirstAttenuation = 0, Attenuations = 0;
        float Origin[3] = {}, Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Half[3] = { 1, 1, 1 };
        float Captured[3] = {};             // where its cube was taken
        uint32_t Texels[3] = {};
        std::vector<std::array<float, 4>> Cuts;   // the walls its reflections meet, in the world (n . p >= distance inside); none: its box's
    };
    // An attenuation volume (604 bytes): a box around its origin (the probe's capture point, seldom its middle: it reaches
    // Low on the axes' negative side, High on the other) whose weight falls from 1 at its sides to 0 over its fades (the
    // low sides' three, the high sides' three; the probe's volume is the box grown by them)
    struct Attenuation
    {
        float Origin[3] = {}, Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Low[3] = { 1, 1, 1 }, High[3] = { 1, 1, 1 }, Fade[6] = { 1, 1, 1, 1, 1, 1 };
        std::vector<std::array<float, 5>> Planes;   // its own (normal in its axes, distance, fade), inside where n . p >= distance
        bool Taken = false;
    };
    struct ImageRecord
    {
        std::string Name;
        uint64_t Key = 0;
        int64_t InZone = -1;   // its texels' position, when the zone holds them
        uint32_t Width = 0, Height = 0, Depth = 0, Levels = 0;
        uint8_t Format = 0;
    };

    // A volume's state: its SSI block (evcmp, evmin, evmax in a row: the camera exposure's compensation and limits, in
    // EV), its exposure grids (count u32, default f32 = the global probe's exposure, pointer at 8 to count records of
    // 0x50 B, each one probe's, its exposure at 0x24)
    constexpr int64_t GridRecord = 0x50, GridScale = 0x24;

    // One lighting state of the volume: its probes, their attenuation volumes, images and exposure
    // (dummy states: a 1 x 1 x 1 volume, Real false)
    struct StateData
    {
        bool Real = false;
        ImageRecord Volume, Cubes;
        std::vector<std::array<ImageRecord, 3>> ProbeVolumes;   // Cold War: each probe's, in three resolutions
        std::vector<std::array<uint8_t, 96>> CubeEnds;          // Black Ops 4: each probe's cube, its six 4 x 4 faces
        std::vector<Probe> Probes;
        std::vector<Attenuation> Attenuations;
        float EvCmp = 0, EvMin = 0, EvMax = 0;
        uint32_t Grids = 0;                 // exposure grids (one per probe on the maps seen)
        float GridDefault = 0;              // the exposure where no grid covers
        uint32_t GridScaleMismatches = 0;   // grids whose scale is not their probe's exposure
    };

    // A volume_exposure entity of the map's entity string: a box (its six planes, normal and
    // distance relative to its origin) over which the camera's EV values are overridden (each
    // value only when given), blended in over blend_mins / blend_maxs from its sides, the active
    // bank's (BANK_n), the highest priority last
    struct ExposureVolume
    {
        std::string Name;
        float Origin[3] = {};
        std::vector<std::array<float, 4>> Planes;
        bool Has[3] = {};          // evcmp, evmin, evmax given
        float Ev[3] = {};
        float Priority = 0;
        bool AutoPriority = false;
        std::vector<int> Banks;
        float BlendMins[3] = {}, BlendMaxs[3] = {};
    };

    // a JSON number (a non-finite float as null)
    std::string Num(float V)
    {
        if (!std::isfinite(V)) return "null";
        std::ostringstream Os;
        Os << V;
        return Os.str();
    }
    std::string Nums(const float* V, int N)
    {
        std::string S = "[";
        for (int K = 0; K < N; K++) S += (K ? "," : "") + Num(V[K]);
        return S + "]";
    }

    // the map's volume_exposure entities
    std::vector<ExposureVolume> ExposureVolumes(const std::string& MapEnts)
    {
        std::vector<ExposureVolume> Out;
        std::vector<Maps::Entity> Ents;
        if (MapEnts.empty() || !Maps::ParseEntities(MapEnts, Ents)) return Out;
        for (const Maps::Entity& E : Ents)
        {
            const auto Class = E.find("classname");
            if (Class == E.end() || Class->second != "volume_exposure") continue;
            ExposureVolume V;
            if (const auto N = E.find("targetname"); N != E.end()) V.Name = N->second;
            if (const auto N = E.find("name"); N != E.end()) V.Name = N->second;
            Maps::EntityFloats(E, "origin", V.Origin, 3);
            for (int K = 0; K < 32; K++)
            {
                std::array<float, 4> P{};
                if (!Maps::EntityFloats(E, ("plane" + std::to_string(K)).c_str(), P.data(), 4)) break;
                V.Planes.push_back(P);
            }
            const char* Keys[3] = { "evcmp", "evmin", "evmax" };
            for (int K = 0; K < 3; K++) V.Has[K] = Maps::EntityFloats(E, Keys[K], &V.Ev[K], 1);
            Maps::EntityFloats(E, "priority", &V.Priority, 1);
            float Auto = 0;
            V.AutoPriority = Maps::EntityFloats(E, "AUTO_PRIORITY", &Auto, 1) && Auto != 0;
            for (const auto& [Key, Value] : E)
                if (Key.rfind("BANK_", 0) == 0 && Value != "0")
                    try { V.Banks.push_back(std::stoi(Key.substr(5))); } catch (...) {}
            Maps::EntityFloats(E, "blend_mins", V.BlendMins, 3);
            Maps::EntityFloats(E, "blend_maxs", V.BlendMaxs, 3);
            if (!V.Planes.empty()) Out.push_back(std::move(V));
        }
        return Out;
    }

    float Saturate(float X) { return X < 0 ? 0 : X > 1 ? 1 : X; }
    float Dot(const float* A, const float* B) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }
    uint32_t Blocks(uint32_t Size) { return (std::max)(1u, (Size + 3) / 4); }

    // D3D's cube face and (u, v) for a direction
    void CubeFace(const float D[3], int& Face, float& U, float& V)
    {
        const float Ax = std::fabs(D[0]), Ay = std::fabs(D[1]), Az = std::fabs(D[2]);
        float Sc, Tc, Ma;
        if (Ax >= Ay && Ax >= Az) { Face = D[0] >= 0 ? 0 : 1; Ma = Ax; Sc = D[0] >= 0 ? -D[2] : D[2]; Tc = -D[1]; }
        else if (Ay >= Az) { Face = D[1] >= 0 ? 2 : 3; Ma = Ay; Sc = D[0]; Tc = D[1] >= 0 ? D[2] : -D[2]; }
        else { Face = D[2] >= 0 ? 4 : 5; Ma = Az; Sc = D[2] >= 0 ? D[0] : -D[0]; Tc = -D[1]; }
        if (Ma <= 0) Ma = 1;
        U = (Sc / Ma + 1) * 0.5f;
        V = (Tc / Ma + 1) * 0.5f;
    }

    // 3D texels, three halves each
    struct Grid
    {
        uint32_t Width = 0, Height = 0, Depth = 0;
        std::vector<uint16_t> Rgb;
    };

    // One lighting volume of the level: its states, the selected one decoded
    class Room
    {
    public:
        std::vector<std::array<float, 4>> Planes;   // inside where n . p + d <= 0; none: everywhere
        const Layout* L = nullptr;
        const Source* Src = nullptr;
        // the selected state's (Select): its probes (0: the level's global probe, its volume
        // spanning the level), their attenuation volumes, the X image (the object holds X, Y and
        // Z), the cube array
        std::vector<Probe> Probes;
        std::vector<Attenuation> Attenuations;
        ImageRecord Volume, Cubes;
        int VolumeIndex = 0;
        StateData All[4];                       // the volume's four states
        std::map<std::string, size_t> Counters;

        bool Holds(const float P[3]) const
        {
            for (const auto& Pl : Planes)
                if (Dot(Pl.data(), P) + Pl[3] > 0) return false;
            return true;
        }

        bool Load(std::string& Why)
        {
            if (Loaded) return Ready;
            Loaded = true;
            Ready = Decode(Why);
            return Ready;
        }

        std::vector<int> States() const
        {
            std::vector<int> Out;
            for (int S = 0; S < 4; S++)
                if (All[S].Real) Out.push_back(S);
            return Out;
        }
        int State() const { return Selected; }
        bool Select(int S)
        {
            if (S < 0 || S > 3 || !All[S].Real) return false;
            if (S == Selected) return true;
            Show(S);
            Loaded = Ready = false;
            Grids = std::vector<Grid>();
            CubeTexels = std::vector<float>();
            return true;
        }

        void Show(int S)
        {
            Selected = S;
            Probes = All[S].Probes, Attenuations = All[S].Attenuations, Volume = All[S].Volume, Cubes = All[S].Cubes;
        }

        // Each probe's weight at P: those that go first whole, then the others for what the first leave
        template <typename Fn>
        void ForProbes(const float P[3], Fn&& F) const
        {
            float Taken = 0;
            if (AnyFirst)
                for (size_t I = 1; I < Probes.size(); I++)
                    if (Probes[I].First && !Probes[I].Off)
                        if (const float W = Weight(I, P); W > 0)
                        {
                            Taken += W;
                            F(I, W);
                        }
            if (Taken >= 1) return;
            for (size_t I = 1; I < Probes.size(); I++)
                if (!Probes[I].First && !Probes[I].Off)
                    if (const float W = Saturate(Weight(I, P) - Taken); W > 0) F(I, W);
        }

        // the probes' exposures at P weighted as the light (Irradiance) is: what the game's
        // exposure grids give at a camera there (their cells, about 1, and view direction left out)
        float Exposure(const float P[3]) const
        {
            float Sum = 0, Weights = 0;
            ForProbes(P, [&](size_t I, float W) {
                Sum += W * Probes[I].Exposure;
                Weights += W;
            });
            const StateData& S = All[Selected];
            const float Default = S.GridDefault > 0 ? S.GridDefault : Probes.empty() ? 0.0f : Probes[0].Exposure;
            return Sum / (std::max)(Weights, 1.0f) + (1.0f - Saturate(Weights)) * Default;
        }

        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const
        {
            float Sum[3] = { 0, 0, 0 }, Weights = 0;
            ForProbes(P, [&](size_t I, float W) {
                float E[3];
                Evaluate(I, P, N, E);
                for (int K = 0; K < 3; K++) Sum[K] += W * E[K];
                Weights += W;
            });
            const float Norm = 1.0f / (std::max)(Weights, 1.0f), Rest = 1.0f - Saturate(Weights);
            float G[3] = { 0, 0, 0 };
            if (Rest > 0 && !Probes.empty()) Evaluate(0, P, N, G);
            for (int K = 0; K < 3; K++) Rgb[K] = Sum[K] * Norm + Rest * G[K];
        }

        size_t WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out, const std::string& ExposureJson) const;
        void Reflections(std::vector<Maps::Look::ReflectionProbe>& Out, bool Images) const;

        // the states with data, as JSON ([0, 1])
        std::string StatesJson() const
        {
            std::string S = "[";
            for (const int K : States()) S += (S.size() > 1 ? "," : "") + std::to_string(K);
            return S + "]";
        }

    private:
        bool Loaded = false, Ready = false;
        int Selected = 0;
        bool AnyFirst = false;
        std::vector<Grid> Grids;              // the level's X, Y and Z, or a probe's own (the three side by side)
        std::vector<float> CubeTexels;        // level 6 (4 x 4 for 256) of every cube face, RGB
        uint32_t CubeSize = 0, CubeCount = 0; // its side; how many cubes (0: the light has no such factor)

        bool Extract(const ImageRecord& Image, uint64_t Bytes, std::unique_ptr<uint8_t[]>& Data, std::string& Why) const
        {
            if (Image.InZone >= 0)
            {
                if (Image.InZone + (int64_t)Bytes > (int64_t)Src->Img.size()) return false;
                Data = std::make_unique<uint8_t[]>((size_t)Bytes);
                for (uint64_t K = 0; K < Bytes; K++) Data[K] = Src->Img[(size_t)Image.InZone + K];
                return true;
            }
            Data = Src->Fetch(Image.Name, Image.Key, Bytes, Why);
            return Data != nullptr;
        }

        // the object's bytes: X, Y and Z volumes one after the other (one name, three times the image's size)
        uint64_t VolumeBytes() const { return (uint64_t)Blocks(Volume.Width) * Blocks(Volume.Height) * 16 * Volume.Depth; }
        // cube C of the level's cube array as a DDS of its own; Cube: the whole object (Extract)
        std::vector<uint8_t> CubeDds(const uint8_t* Cube, uint32_t C) const
        {
            uint32_t HeaderSize = 0;
            std::vector<int8_t> Header(Image::GetMaximumDDSHeaderSize());
            Image::WriteDDSHeaderToStream(Header.data(), Cubes.Width, Cubes.Height, CubeLevels(), ImageFormat::DDS_BC6_UF16, HeaderSize, true);
            std::vector<uint8_t> Out;
            for (uint32_t K = 0; K < HeaderSize; K++) Out.push_back((uint8_t)Header[K]);
            // the packages hold the array level by level; a DDS face by face (each face its levels)
            for (uint32_t F = C * 6; F < C * 6 + 6; F++)
            {
                uint64_t From = 0;
                for (uint32_t Lv = 0; Lv < CubeLevels(); From += LevelBytes(Lv++))
                {
                    const size_t One = (size_t)(LevelBytes(Lv) / (Cubes.Depth * 6));
                    Out.insert(Out.end(), Cube + From + F * One, Cube + From + (F + 1) * One);
                }
            }
            return Out;
        }
        // the cube array's, level by level (each part one level of every face)
        uint64_t LevelBytes(uint32_t Level) const
        {
            return (uint64_t)Blocks((std::max)(1u, Cubes.Width >> Level)) * Blocks((std::max)(1u, Cubes.Height >> Level)) * 16 * Cubes.Depth * 6;
        }
        uint32_t CubeLevels() const { return (std::min)(Cubes.Levels, 7u); }

        // BC6H slices (W x H each, one after the other from Raw) into a grid of halves; false when one is not decoded
        static bool Slices(const uint8_t* Raw, uint32_t W, uint32_t H, uint32_t D, Grid& G)
        {
            const size_t Slice = (size_t)Blocks(W) * Blocks(H) * 16;
            G.Width = W, G.Height = H, G.Depth = D;
            G.Rgb.assign((size_t)W * H * D * 3, 0);
            std::vector<uint32_t> All(D);
            std::iota(All.begin(), All.end(), 0u);
            std::atomic<size_t> Failed = 0;
            std::for_each(std::execution::par, All.begin(), All.end(), [&](uint32_t Z) {
                DirectX::Image In{};
                In.width = W, In.height = H, In.format = DXGI_FORMAT_BC6H_UF16;
                In.rowPitch = (size_t)Blocks(W) * 16, In.slicePitch = Slice;
                In.pixels = const_cast<uint8_t*>(Raw) + (size_t)Z * Slice;
                DirectX::ScratchImage Out;
                if (FAILED(DirectX::Decompress(In, DXGI_FORMAT_R16G16B16A16_FLOAT, Out)) || !Out.GetImage(0, 0, 0))
                {
                    Failed++;
                    return;
                }
                const DirectX::Image* O = Out.GetImage(0, 0, 0);
                for (uint32_t Y = 0; Y < H; Y++)
                {
                    const uint16_t* From = (const uint16_t*)(O->pixels + Y * O->rowPitch);
                    uint16_t* To = G.Rgb.data() + ((size_t)Z * H + Y) * W * 3;
                    for (uint32_t X = 0; X < W; X++, From += 4, To += 3) To[0] = From[0], To[1] = From[1], To[2] = From[2];
                }
            });
            return Failed == 0;
        }

        // Cold War: each probe's volume, in the finest of the three resolutions whose decoded volumes all fit in
        // MaxDecoded bytes (a big map's 250 probes hold up to 384 x 128 x 128 texels each)
        bool DecodePerProbe(std::string& Why)
        {
            constexpr uint64_t MaxDecoded = 1ull << 30;
            const StateData& S = All[Selected];
            size_t Level = 0;
            for (; Level < 2; Level++)
            {
                uint64_t Bytes = 0;
                for (const auto& V : S.ProbeVolumes) Bytes += (uint64_t)V[Level].Width * V[Level].Height * V[Level].Depth * 6;
                if (Bytes <= MaxDecoded) break;
            }
            Grids.assign(Probes.size(), Grid());
            size_t Texels = 0, Missing = 0;
            for (size_t I = 0; I < Probes.size() && I < S.ProbeVolumes.size(); I++)
            {
                const ImageRecord& V = S.ProbeVolumes[I][Level];
                std::unique_ptr<uint8_t[]> Raw;
                const uint64_t Bytes = (uint64_t)Blocks(V.Width) * Blocks(V.Height) * 16 * V.Depth;
                if (V.Format != Bc6Unsigned || V.Depth < 2 || !Extract(V, Bytes, Raw, Why) || !Slices(Raw.get(), V.Width, V.Height, V.Depth, Grids[I]))
                {
                    Grids[I] = Grid();
                    Missing++;
                    continue;
                }
                Texels += Grids[I].Rgb.size() / 3;
                if (Level > 0)
                    for (int K = 0; K < 3; K++)
                        Probes[I].Scale[K] = Probes[I].Levels[Level - 1][0][K], Probes[I].Offset[K] = Probes[I].Levels[Level - 1][1][K];
            }
            if (Grids.empty() || Grids[0].Rgb.empty())
            {
                if (Why.empty()) Why = "the level's own probe has no volume";
                return false;
            }
            for (size_t I = 1; I < Probes.size(); I++)
                if (Grids[I].Rgb.empty()) Probes[I].Off = true;   // the others and the level's own light its place
            Counters["map_light_volume_texels"] = Texels;
            Counters["map_light_volume_level"] = Level;
            if (Missing) Counters["map_light_probes_unread"] = Missing;
            return true;
        }

        bool Decode(std::string& Why)
        {
            AnyFirst = std::any_of(Probes.begin(), Probes.end(), [](const Probe& P) { return P.First; });
            if (L->Kind == Layout::Images::PerProbe)
            {
                if (!DecodePerProbe(Why)) return false;
                Tell();
                return true;
            }
            if (Volume.Format != Bc6Unsigned || Volume.Depth < 2 ||
                (L->Kind == Layout::Images::Named && (Cubes.Format != Bc6Unsigned || Cubes.Levels < 7 || Cubes.Width != Cubes.Height)))
            {
                Why = "probe images not as read (format " + std::to_string(Volume.Format) + "/" + std::to_string(Cubes.Format) + ")";
                return false;
            }
            std::unique_ptr<uint8_t[]> Raw;
            if (!Extract(Volume, VolumeBytes() * 3, Raw, Why)) return false;
            Grids.assign(3, Grid());
            for (size_t T = 0; T < 3; T++)
                if (!Slices(Raw.get() + T * VolumeBytes(), Volume.Width, Volume.Height, Volume.Depth, Grids[T]))
                {
                    Why = "volume slices not decoded";
                    return false;
                }
            Raw.reset();
            Counters["map_light_volume_texels"] = (size_t)Volume.Width * Volume.Height * Volume.Depth * 3;
            if (L->Kind == Layout::Images::Keyed)
            {
                const auto& Ends = All[Selected].CubeEnds;
                CubeSize = 4, CubeCount = (uint32_t)Ends.size();
                CubeTexels.assign(Ends.size() * 6 * 16 * 3, 0.0f);
                for (size_t C = 0; C < Ends.size(); C++)
                    for (uint32_t F = 0; F < 6; F++)
                        if (!Face(Ends[C].data() + F * 16, 16, C * 6 + F, Why)) return false;
                Tell();
                return true;
            }

            // the cube array, its level 6 (4 x 4): the shader's irradiance level
            uint64_t Bytes = 0;
            for (uint32_t Lv = 0; Lv < CubeLevels(); Lv++) Bytes += LevelBytes(Lv);
            std::unique_ptr<uint8_t[]> Cube;
            if (!Extract(Cubes, Bytes, Cube, Why)) return false;
            uint64_t At6 = 0;
            for (uint32_t Lv = 0; Lv < 6; Lv++) At6 += LevelBytes(Lv);
            CubeSize = (std::max)(1u, Cubes.Width >> 6);
            const uint32_t Faces = Cubes.Depth * 6;
            const size_t FaceBytes = (size_t)(LevelBytes(6) / Faces);
            CubeTexels.assign((size_t)Faces * CubeSize * CubeSize * 3, 0.0f);
            for (uint32_t F = 0; F < Faces; F++)
                if (!Face(Cube.get() + At6 + F * FaceBytes, FaceBytes, F, Why)) return false;
            CubeCount = Cubes.Depth;
            Tell();
            return true;
        }

        // a cube face's BC6H texels (CubeSize a side) into CubeTexels, the F-th of all
        bool Face(const uint8_t* Bytes, size_t FaceBytes, size_t F, std::string& Why)
        {
            DirectX::Image In{};
            In.width = In.height = CubeSize, In.format = DXGI_FORMAT_BC6H_UF16;
            In.rowPitch = (size_t)Blocks(CubeSize) * 16, In.slicePitch = FaceBytes;
            In.pixels = const_cast<uint8_t*>(Bytes);
            DirectX::ScratchImage Out;
            if (FAILED(DirectX::Decompress(In, DXGI_FORMAT_R32G32B32A32_FLOAT, Out)) || !Out.GetImage(0, 0, 0))
            {
                Why = "the reflection probes' level 6 not decoded";
                return false;
            }
            const DirectX::Image* O = Out.GetImage(0, 0, 0);
            for (uint32_t Y = 0; Y < CubeSize; Y++)
                for (uint32_t X = 0; X < CubeSize; X++)
                {
                    const float* Px = (const float*)(O->pixels + Y * O->rowPitch) + X * 4;
                    for (int K = 0; K < 3; K++) CubeTexels[((F * CubeSize + Y) * CubeSize + X) * 3 + K] = Px[K];
                }
            return true;
        }

        void Tell()
        {
            Counters["map_light_probes"] = Probes.size() - 1;
            if (CubeCount) Counters["map_light_cubes"] = CubeCount;
            Counters["map_light_states"] = States().size();
            Counters["map_light_exposure_grids"] = All[Selected].Grids;
            if (All[Selected].GridScaleMismatches) Counters["map_light_grid_scale_mismatches"] = All[Selected].GridScaleMismatches;
        }

        // the cube array's level 6 in direction D (cube C), bilinear within the face
        void Cube(uint32_t C, const float D[3], float Rgb[3]) const
        {
            int Face;
            float U, V;
            CubeFace(D, Face, U, V);
            const size_t Base = ((size_t)(std::min)(C, CubeCount - 1) * 6 + Face) * CubeSize * CubeSize;
            const float X = U * CubeSize - 0.5f, Y = V * CubeSize - 0.5f;
            const int X0 = (int)std::floor(X), Y0 = (int)std::floor(Y);
            const float Fx = X - X0, Fy = Y - Y0;
            const auto Px = [&](int Xi, int Yi, int K) {
                Xi = (std::clamp)(Xi, 0, (int)CubeSize - 1), Yi = (std::clamp)(Yi, 0, (int)CubeSize - 1);
                return CubeTexels[(Base + (size_t)Yi * CubeSize + Xi) * 3 + K];
            };
            for (int K = 0; K < 3; K++)
                Rgb[K] = (Px(X0, Y0, K) * (1 - Fx) + Px(X0 + 1, Y0, K) * Fx) * (1 - Fy) + (Px(X0, Y0 + 1, K) * (1 - Fx) + Px(X0 + 1, Y0 + 1, K) * Fx) * Fy;
        }

        // a texture at (u, v, w), trilinear, clamped
        static void Sample(const Grid& G, const float Uvw[3], float Rgb[3])
        {
            const int Size[3] = { (int)G.Width, (int)G.Height, (int)G.Depth };
            int I0[3];
            float F[3];
            for (int A = 0; A < 3; A++)
            {
                const float X = Uvw[A] * Size[A] - 0.5f;
                I0[A] = (int)std::floor(X);
                F[A] = X - I0[A];
            }
            Rgb[0] = Rgb[1] = Rgb[2] = 0;
            for (int C = 0; C < 8; C++)
            {
                int I[3];
                float W = 1;
                for (int A = 0; A < 3; A++)
                {
                    const int Hi = (C >> A) & 1;
                    I[A] = (std::clamp)(I0[A] + Hi, 0, Size[A] - 1);
                    W *= Hi ? F[A] : 1 - F[A];
                }
                if (W <= 0) continue;
                const uint16_t* Px = G.Rgb.data() + (((size_t)I[2] * Size[1] + I[1]) * Size[0] + I[0]) * 3;
                for (int K = 0; K < 3; K++) Rgb[K] += W * HalfFloats::ToFloat(Px[K]);
            }
        }

        // probe I's light at P for normal N: its ambient cube (the volume's three textures, a face's
        // half chosen by the normal's sign, weighted by the normal's squares) times its cube's level 6
        // in the normal's direction (Cold War has no such factor), times its exposure
        void Evaluate(size_t I, const float P[3], const float N[3], float Rgb[3]) const
        {
            const Probe& Pr = Probes[I];
            const float Dp[3] = { P[0] - Pr.Origin[0], P[1] - Pr.Origin[1], P[2] - Pr.Origin[2] };
            float Uvw[3], Nl[3];
            for (int A = 0; A < 3; A++)
            {
                Uvw[A] = Saturate(Dot(Pr.Axis + A * 3, Dp) / (2 * Pr.Half[A]) + 0.5f) * Pr.Scale[A] + Pr.Offset[A];
                Nl[A] = Dot(Pr.Axis + A * 3, N);
            }
            float Ambient[3] = { 0, 0, 0 };
            for (int A = 0; A < 3; A++)
            {
                const float W = Nl[A] * Nl[A];
                if (W <= 0) continue;
                const bool Own = L->Kind == Layout::Images::PerProbe;   // X, Y, Z: the thirds of its width
                const float At[3] = { Uvw[0] + (Own ? A / 3.0f : 0.0f), Uvw[1], Uvw[2] + (Nl[A] > 0 ? 0.0f : 0.5f) };
                float S[3];
                Sample(Grids[Own ? I : (size_t)A], At, S);
                for (int K = 0; K < 3; K++) Ambient[K] += W * S[K];
            }
            float C[3] = { 1, 1, 1 };
            if (CubeCount) Cube((uint32_t)I, Nl, C);
            for (int K = 0; K < 3; K++) Rgb[K] = Ambient[K] * C[K] * Pr.Exposure;
        }

        // how much probe I covers P: its attenuation volumes' (the largest), each the product of its
        // six fades; its own box when it has none
        float Weight(size_t I, const float P[3]) const
        {
            const Probe& Pr = Probes[I];
            const auto Box = [&](const float* O, const float* Axis, const float* Low, const float* High, const float* Fade) {
                const float D[3] = { P[0] - O[0], P[1] - O[1], P[2] - O[2] };
                float W = 1;
                for (int A = 0; A < 3 && W > 0; A++)
                {
                    const float L = Dot(Axis + A * 3, D);
                    if (!Fade)
                    {
                        W *= L >= -Low[A] && L <= High[A] ? 1.0f : 0.0f;
                        continue;
                    }
                    const float Fl = (std::max)(Fade[A], 0.01f), Fh = (std::max)(Fade[A + 3], 0.01f);
                    W *= Saturate((High[A] + Fh - L) / Fh) * Saturate((Low[A] + Fl + L) / Fl);
                }
                return W;
            };
            if (Pr.Attenuations == 0) return Box(Pr.Origin, Pr.Axis, Pr.Half, Pr.Half, nullptr);
            const auto Shape = [&](const Attenuation& A) {
                if (A.Planes.empty()) return Box(A.Origin, A.Axis, A.Low, A.High, A.Fade);
                const float D[3] = { P[0] - A.Origin[0], P[1] - A.Origin[1], P[2] - A.Origin[2] };
                const float Local[3] = { Dot(A.Axis, D), Dot(A.Axis + 3, D), Dot(A.Axis + 6, D) };
                float W = 1;
                for (size_t K = 0; K < A.Planes.size() && W > 0; K++)
                {
                    const auto& Pl = A.Planes[K];
                    W *= Saturate((Dot(Pl.data(), Local) + (A.Taken ? 0.0f : Pl[4]) - Pl[3]) / (std::max)(Pl[4], 0.1f));
                }
                return W;
            };
            float W = 0;
            for (uint32_t K = 0; K < Pr.Attenuations; K++)
                if (const size_t A = (size_t)Pr.FirstAttenuation + K; A < Attenuations.size() && (K == 0 || !Attenuations[A].Taken))
                    W = (std::max)(W, Shape(Attenuations[A]));
            for (uint32_t K = 1; K < Pr.Attenuations && W > 0; K++)
                if (const size_t A = (size_t)Pr.FirstAttenuation + K; A < Attenuations.size() && Attenuations[A].Taken)
                    W *= 1.0f - Shape(Attenuations[A]);
            return W;
        }
    };

    // A level's light: its lighting volumes, the first the level's own (what the .glb describes), a place lit by the
    // first volume that holds it
    class Lighting final : public Maps::BakedLight
    {
    public:
        Lighting(const Layout& Where, Source From) : L(Where), Src(std::move(From)) {}
        const Layout L;
        const Source Src;
        std::vector<std::unique_ptr<Room>> Rooms;
        std::vector<ExposureVolume> Exposures;  // the map's volume_exposure entities

        const Room& First() const { return *Rooms.front(); }
        const Room& RoomAt(const float P[3]) const
        {
            if (Rooms.size() > 1)
                for (const auto& R : Rooms)
                    if (R->Holds(P)) return *R;
            return First();
        }

        // the first volume must be read; another that is not leaves its place to the first
        bool Load(std::string& Why) override
        {
            for (size_t I = 0; I < Rooms.size();)
            {
                if (Rooms[I]->Load(Why)) I++;
                else if (I == 0) return false;
                else
                {
                    Rooms.erase(Rooms.begin() + I);
                    Counters["map_light_volumes_unread"]++;
                }
            }
            for (const auto& [Key, N] : First().Counters) Counters[Key] = N;
            if (Rooms.size() > 1)
            {
                Counters["map_light_volumes"] = Rooms.size();
                Counters["map_light_probes"] = Probed();
            }
            Counters["map_light_exposure_volumes"] = Exposures.size();
            return true;
        }
        size_t Probed() const
        {
            size_t N = 0;
            for (const auto& R : Rooms) N += R->Probes.empty() ? 0 : R->Probes.size() - 1;
            return N;
        }
        std::vector<int> States() const override { return First().States(); }
        int State() const override { return First().State(); }
        bool Select(int S) override
        {
            if (!Rooms.front()->Select(S)) return false;
            for (size_t I = 1; I < Rooms.size(); I++) Rooms[I]->Select(S);   // one without it keeps its own
            return true;
        }
        float Exposure(const float P[3]) const override { return RoomAt(P).Exposure(P); }
        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override { RoomAt(P).Irradiance(P, N, Rgb); }

        std::string Describe() const override
        {
            std::ostringstream Os;
            Os << "{\"source\":\"" << L.Source << "\","
               << "\"volume\":" << First().VolumeIndex << ",\"state\":" << First().State() << ",\"states\":" << First().StatesJson()
               << ",\"probes\":" << Probed()
               << ",\"atlas\":[" << First().Volume.Width << "," << First().Volume.Height << "," << First().Volume.Depth << "]"
               << ",\"vertex_attribute\":\"_BAKED_LIGHT\",\"instance_extra\":\"baked_light_cube\",\"linear\":true"
               << ",\"exposure\":" << ExposureJson() << "}";
            return Os.str();
        }

        size_t WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out) const override { return First().WriteRaw(Dir, Out, ExposureJson()); }
        void Reflections(std::vector<Maps::Look::ReflectionProbe>& Out, bool Images) const override
        {
            for (const auto& R : Rooms) R->Reflections(Out, Images);
        }

        // the selected state's exposure data and the map's exposure volumes, as JSON: what the
        // game's camera exposure starts from (graywolf-tools docs/games/T7/baked-lighting.md)
        std::string ExposureJson() const
        {
            const StateData& S = First().All[First().State()];
            const std::vector<Probe>& Probes = First().Probes;
            std::ostringstream Os;
            Os << "{\"key\":\"clamp(L * 2^evcmp, 0.18 * 2^(evmin - 3), 0.18 * 2^(evmax - 3))\",\"display\":\"0.18 * light / key\""
               << ",\"evcmp\":" << Num(S.EvCmp) << ",\"evmin\":" << Num(S.EvMin) << ",\"evmax\":" << Num(S.EvMax)
               << ",\"default\":" << Num(S.GridDefault) << ",\"grids\":" << S.Grids
               << ",\"vertex_attribute\":\"_PROBE_EXPOSURE\",\"instance_extra\":\"baked_light_exposure\""
               << ",\"probe_exposure\":[";
            for (size_t I = 0; I < Probes.size(); I++) Os << (I ? "," : "") << Num(Probes[I].Exposure);
            Os << "],\"volumes\":[";
            // the other lighting volumes' own EV values, over their planes: beneath every volume_exposure
            const float None[3] = { 0, 0, 0 };
            size_t Told = 0;
            for (size_t I = 1; I < Rooms.size(); I++)
            {
                const Room& R = *Rooms[I];
                const StateData& E = R.All[R.State()];
                Os << (Told++ ? "," : "") << "{\"name\":\"lighting volume " << R.VolumeIndex << "\",\"origin\":" << Nums(None, 3) << ",\"planes\":[";
                for (size_t K = 0; K < R.Planes.size(); K++)
                {
                    const float Pl[4] = { R.Planes[K][0], R.Planes[K][1], R.Planes[K][2], -R.Planes[K][3] };
                    Os << (K ? "," : "") << Nums(Pl, 4);
                }
                Os << "],\"evcmp\":" << Num(E.EvCmp) << ",\"evmin\":" << Num(E.EvMin) << ",\"evmax\":" << Num(E.EvMax)
                   << ",\"priority\":-1e6,\"auto_priority\":false,\"banks\":[0,1,2,3,4,5,6,7,8],\"blend_mins\":" << Nums(None, 3) << ",\"blend_maxs\":" << Nums(None, 3) << "}";
            }
            for (size_t I = 0; I < Exposures.size(); I++)
            {
                const ExposureVolume& V = Exposures[I];
                Os << (Told++ ? "," : "") << "{\"name\":" << nlohmann::json(V.Name).dump() << ",\"origin\":" << Nums(V.Origin, 3) << ",\"planes\":[";
                for (size_t K = 0; K < V.Planes.size(); K++) Os << (K ? "," : "") << Nums(V.Planes[K].data(), 4);
                Os << "]";
                const char* Keys[3] = { "evcmp", "evmin", "evmax" };
                for (int K = 0; K < 3; K++)
                    if (V.Has[K]) Os << ",\"" << Keys[K] << "\":" << Num(V.Ev[K]);
                Os << ",\"priority\":" << Num(V.Priority) << ",\"auto_priority\":" << (V.AutoPriority ? "true" : "false") << ",\"banks\":[";
                for (size_t K = 0; K < V.Banks.size(); K++) Os << (K ? "," : "") << V.Banks[K];
                Os << "],\"blend_mins\":" << Nums(V.BlendMins, 3) << ",\"blend_maxs\":" << Nums(V.BlendMaxs, 3) << "}";
            }
            Os << "]}";
            return Os.str();
        }
    };

    bool WriteFile(const fs::path& Path, const void* Header, size_t HeaderSize, const uint8_t* Data, size_t Size)
    {
        FILE* F = nullptr;
        if (fopen_s(&F, Path.string().c_str(), "wb") != 0 || !F) return false;
        bool Ok = std::fwrite(Header, 1, HeaderSize, F) == HeaderSize;
        Ok = Ok && std::fwrite(Data, 1, Size, F) == Size;
        std::fclose(F);
        return Ok;
    }

    // Writes the volumes (3D DDS, BC6H) and the cube array (DDS, BC6H, a cube per probe) as the game
    // has them, and <map>_probes.json: each probe's box, axes, atlas place and exposure.
    size_t Room::WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out, const std::string& ExposureJson) const
    {
        std::error_code Ec;
        fs::create_directories(Dir, Ec);
        size_t Written = 0;
        std::string Why;
        std::unique_ptr<uint8_t[]> Raw;
        if (L->Kind != Layout::Images::PerProbe && Extract(Volume, VolumeBytes() * 3, Raw, Why))
        {
            uint32_t HeaderSize = 0;
            std::vector<int8_t> Header(Image::GetMaximumDDSHeaderSize());
            Image::WriteDDSHeaderToStream(Header.data(), Volume.Width, Volume.Height, 1, ImageFormat::DDS_BC6_UF16, HeaderSize, false, Volume.Depth);
            const char* Axis[3] = { "x", "y", "z" };
            for (int T = 0; T < 3; T++)
                Written += WriteFile(fs::path(Dir) / (std::string("probe_volume_") + Axis[T] + ".dds"), Header.data(), HeaderSize,
                                     Raw.get() + T * VolumeBytes(), (size_t)VolumeBytes());
        }
        // Cold War: each probe's volume (X, Y and Z side by side), at its full resolution
        for (size_t I = 0; L->Kind == Layout::Images::PerProbe && I < All[Selected].ProbeVolumes.size(); I++)
        {
            const ImageRecord& V = All[Selected].ProbeVolumes[I][0];
            const uint64_t Size = (uint64_t)Blocks(V.Width) * Blocks(V.Height) * 16 * V.Depth;
            std::unique_ptr<uint8_t[]> One;
            if (Size == 0 || !Extract(V, Size, One, Why)) continue;
            uint32_t HeaderSize = 0;
            std::vector<int8_t> Header(Image::GetMaximumDDSHeaderSize());
            Image::WriteDDSHeaderToStream(Header.data(), V.Width, V.Height, 1, ImageFormat::DDS_BC6_UF16, HeaderSize, false, V.Depth);
            Written += WriteFile(fs::path(Dir) / ("probe_volume_" + std::to_string(I) + ".dds"), Header.data(), HeaderSize, One.get(), (size_t)Size);
        }
        uint64_t Bytes = 0;
        for (uint32_t Lv = 0; Lv < CubeLevels(); Lv++) Bytes += LevelBytes(Lv);
        std::unique_ptr<uint8_t[]> Cube;
        if (L->Kind == Layout::Images::Named && Extract(Cubes, Bytes, Cube, Why))
        {
            // the packages hold it level by level; a DDS face by face (each face its levels)
            std::vector<uint8_t> Faces((size_t)Bytes);
            const uint32_t Count = Cubes.Depth * 6;
            size_t To = 0;
            for (uint32_t F = 0; F < Count; F++)
            {
                uint64_t From = 0;
                for (uint32_t Lv = 0; Lv < CubeLevels(); Lv++)
                {
                    const size_t One = (size_t)(LevelBytes(Lv) / Count);
                    std::memcpy(Faces.data() + To, Cube.get() + From + (size_t)F * One, One);
                    To += One;
                    From += LevelBytes(Lv);
                }
            }
            uint32_t HeaderSize = 0;
            std::vector<int8_t> Header(Image::GetMaximumDDSHeaderSize());
            Image::WriteDDSHeaderToStream(Header.data(), Cubes.Width, Cubes.Height, CubeLevels(), ImageFormat::DDS_BC6_UF16, HeaderSize, true);
            // a cube array: the DX10 header's array size (at 4 + 124 + 12) is the cube count
            const uint32_t ArraySize = Cubes.Depth;
            std::memcpy(Header.data() + 4 + 124 + 12, &ArraySize, 4);
            Written += WriteFile(fs::path(Dir) / "reflection_probes.dds", Header.data(), HeaderSize, Faces.data(), Faces.size());
        }
        std::ostringstream Js;
        Js << "{\n  \"format\": \"" << L->Format << "\",\n  \"version\": 3,\n  \"volume\": " << VolumeIndex << ",\n  \"state\": " << Selected
           << ",\n  \"states\": " << StatesJson() << ",\n  \"exposure\": " << ExposureJson << ",\n"
           << "  \"atlas\": [" << Volume.Width << ", " << Volume.Height << ", " << Volume.Depth << "],\n  \"probes\": [\n";
        const auto Arr = [&](const float* V, int N) {
            std::ostringstream A;
            A << "[";
            for (int K = 0; K < N; K++) A << (K ? ", " : "") << V[K];
            return A.str() + "]";
        };
        for (size_t I = 0; I < Probes.size(); I++)
        {
            const Probe& P = Probes[I];
            Js << "    {\"index\": " << I << ", \"global\": " << (I == 0 ? "true" : "false") << ", \"first\": " << (P.First ? "true" : "false") << ", \"exposure\": " << P.Exposure
               << ", \"origin\": " << Arr(P.Origin, 3) << ", \"axis\": " << Arr(P.Axis, 9) << ", \"half_size\": " << Arr(P.Half, 3)
               << ", \"texels\": [" << P.Texels[0] << ", " << P.Texels[1] << ", " << P.Texels[2] << "]"
               << ", \"atlas_scale\": " << Arr(P.Scale, 3) << ", \"atlas_offset\": " << Arr(P.Offset, 3)
               << ", \"attenuation\": [";
            for (uint32_t K = 0; K < P.Attenuations; K++)
                if (const size_t A = (size_t)P.FirstAttenuation + K; A < Attenuations.size())
                {
                    const Attenuation& At = Attenuations[A];
                    Js << (K ? ", " : "") << "{\"origin\": " << Arr(At.Origin, 3) << ", \"axis\": " << Arr(At.Axis, 9)
                       << ", \"low\": " << Arr(At.Low, 3) << ", \"high\": " << Arr(At.High, 3) << ", \"fade\": " << Arr(At.Fade, 6);
                    // its own planes (normal, distance, fade; in its axes) in place of its sides; taken away from the others
                    if (!At.Planes.empty()) Js << ", \"planes\": [";
                    for (size_t N = 0; N < At.Planes.size(); N++) Js << (N ? ", " : "") << Arr(At.Planes[N].data(), 5);
                    if (!At.Planes.empty()) Js << "]";
                    Js << (At.Taken ? ", \"taken\": true}" : "}");
                }
            Js << "]}" << (I + 1 < Probes.size() ? "," : "") << "\n";
        }
        Js << "  ]\n}\n";
        const std::string Text = Js.str();
        if (WriteFile(fs::path(Dir) / "probes.json", Text.data(), Text.size(), nullptr, 0)) Written++;
        Out["map_light_raw_files"] += Written;
        return Written;
    }

    // Each probe's record for the map's look, its cube as a panorama when Images (Black Ops III: the level's cube array)
    void Room::Reflections(std::vector<Maps::Look::ReflectionProbe>& Out, bool Images) const
    {
        constexpr uint32_t Width = 256;   // of a panorama: the level whose faces are a quarter of it
        std::unique_ptr<uint8_t[]> Cube;
        std::string Why;
        if (Images && L->Kind == Layout::Images::Named && Cubes.Format == Bc6Unsigned && Cubes.Width == Cubes.Height)
        {
            uint64_t Bytes = 0;
            for (uint32_t Lv = 0; Lv < CubeLevels(); Lv++) Bytes += LevelBytes(Lv);
            if (!Extract(Cubes, Bytes, Cube, Why)) Cube.reset();
        }
        uint32_t Level = 0;
        while (Level + 1 < CubeLevels() && (Cubes.Width >> Level) > Width / 4) Level++;
        const size_t From = Out.size();
        Out.resize(From + Probes.size());
        std::vector<uint32_t> Each(Probes.size());
        std::iota(Each.begin(), Each.end(), 0u);
        std::for_each(std::execution::par, Each.begin(), Each.end(), [&](uint32_t I) {
            const Probe& P = Probes[I];
            Maps::Look::ReflectionProbe& To = Out[From + I];
            To.Name = std::to_string(I);
            if (VolumeIndex) To.Name = "volume " + std::to_string(VolumeIndex) + ", " + To.Name;
            To.HasBox = true;
            std::copy_n(P.Captured, 3, To.Origin);
            std::copy_n(P.Origin, 3, To.Center);
            std::copy_n(P.Half, 3, To.Half);
            std::copy_n(P.Axis, 9, To.Axis);
            Maps::Look::Section& S = To.About;
            S.Set("exposure", P.Exposure, "the image's texels are over it: their light is texel x exposure");
            S.Flag("global", I == 0).Flag("override", P.First);
            if (P.Off) S.Flag("disabled", true);
            const auto Row = [](const float* V, size_t N) {
                Maps::Look::Section One;
                One.Set("v", V, N);
                return One.Values["v"];
            };
            Maps::Look::Json Boxes = Maps::Look::Json::array();
            for (size_t A = P.FirstAttenuation; A < (size_t)P.FirstAttenuation + P.Attenuations && A < Attenuations.size(); A++)
            {
                const Attenuation& At0 = Attenuations[A];
                Maps::Look::Json One = { { "origin", Row(At0.Origin, 3) }, { "axis", Row(At0.Axis, 9) }, { "low", Row(At0.Low, 3) },
                                         { "high", Row(At0.High, 3) }, { "fade", Row(At0.Fade, 6) } };
                for (const auto& Pl : At0.Planes) One["planes"].push_back(Row(Pl.data(), 5));
                if (At0.Taken) One["taken"] = true;
                Boxes.push_back(std::move(One));
            }
            for (const auto& Cut : P.Cuts) S.Values["walls"].push_back(Row(Cut.data(), 4));
            if (!P.Cuts.empty()) S.Units["walls"] = "normal, distance (game units): what the reflections meet, inside where n . p >= distance; none: the box";
            if (!Boxes.empty()) S.Values["attenuation"] = std::move(Boxes), S.Units["attenuation"] = "game units; fade: past low (3), past high (3)";
            if (!Cube || I >= Cubes.Depth) return;
            const std::vector<uint8_t> Dds = CubeDds(Cube.get(), I);
            if (Maps::CubePanorama(Dds.data(), Dds.size(), Maps::SkyTexels::Stored, Level, Width, To.Rgb)) To.Width = Width;
        });
    }

    void Floats(ByteView Img, int64_t At0, float* Out, int N)
    {
        for (int K = 0; K < N; K++) Out[K] = At<float>(Img, At0 + K * 4);
    }
}

namespace Treyarch::ProbeLight
{
const Layout BlackOps3 = [] {
    // the GfxWorld (t7 table gfx_map): the lighting volumes (0x11b8 each, table f13fe860), in each four reflection
    // blocks (0x28, f13fdb30: their cube array image at 8) and four probe volumes (0x20, f13fda20: X, Y and Z images)
    Layout L;
    L.Source = "Black Ops III probe volumes (ambient cube x reflection probe mip 6 x exposure)", L.Format = "graywolf-bo3-probes";
    L.Count = 0xe8, L.Volumes = 0xf0, L.Size = 0x11b8;
    L.SsiStride = 0xf4, L.EvCmp = 0xb0, L.SunPitch = 0x4c, L.SunYaw = 0x50, L.SunColor = 0x54, L.SunIntensity = 0x60;
    L.Probes = 0x6b0, L.ProbesStride = 0x28, L.Records = 0x10, L.Boxes = 0x18, L.ProbeCount = 0x20, L.BoxCount = 0x24;
    L.Grids = 0x830, L.GridsStride = 0x10;
    L.ProbeSize = 328, L.Scale = 0x10, L.Offset = 0x1c, L.ProbeBoxes = 0x28, L.Origin = 0x2c, L.Texels = 0x8c;
    L.Override = 0x122, L.Shapes = true, L.Cuts = 0xb8;
    L.Kind = Layout::Images::Named, L.VolumeImages = 0x750, L.VolumeImagesStride = 0x20;
    return L;
}();
const Layout BlackOps4 = [] {
    // the lighting asset (0x1f8): its volumes (0x14c0 each, table f2e1c560), in each four probe blocks (0x58: a cube
    // image a probe at 8) and four probe volumes (0x30, f2e1b8d0: X, Y and Z images, their one object's record at 0x18)
    Layout L;
    L.Source = "Black Ops 4 probe volumes (ambient cube x reflection probe mip 6 x exposure)", L.Format = "graywolf-bo4-probes";
    L.Count = 0x10, L.Volumes = 0x18, L.Size = 0x14c0, L.Planes = 0x28;
    L.SsiStride = 0x394, L.EvCmp = 0xb8, L.SunPitch = 0x50, L.SunYaw = 0x54, L.SunColor = 0x58, L.SunIntensity = 0x64;
    L.Probes = 0x10e0, L.ProbesStride = 0x58, L.Records = 0x10, L.Boxes = 0x18, L.ProbeCount = 0x50, L.BoxCount = 0x54;
    L.Grids = 0x13a8, L.GridsStride = 0x40;
    L.ProbeSize = 324, L.Scale = 0x10, L.Offset = 0x1c, L.ProbeBoxes = 0x28, L.Origin = 0x2c, L.Texels = 0x8c;
    L.Override = 0x11f, L.Disabled = 0x13c, L.Shapes = true;
    L.Kind = Layout::Images::Keyed, L.VolumeImages = 0x1240, L.VolumeImagesStride = 0x30;
    return L;
}();
const Layout ColdWar = [] {
    // the lighting asset (0x1d8): its volumes (0x26a0 each, table f1bccd10), in each four probe blocks (0x58) and four
    // lists of the probes' own volumes (0x10: count, pointer to 0x20 a probe, f1bcafe0_e1: three images)
    Layout L;
    L.Source = "Black Ops Cold War probe volumes (ambient cube x exposure)", L.Format = "graywolf-coldwar-probes";
    L.Count = 0x38, L.Volumes = 0x40, L.Size = 0x26a0, L.Planes = 0x50;
    L.SsiStride = 0x824, L.EvCmp = 0xc4, L.SunPitch = 0x50, L.SunYaw = 0x4c, L.SunColor = 0x5c, L.SunIntensity = 0x68;
    L.Probes = 0x2340, L.ProbesStride = 0x58, L.Records = 0x10, L.Boxes = 0x18, L.ProbeCount = 0x50, L.BoxCount = 0x54;
    L.Grids = 0x2580, L.GridsStride = 0x40;
    L.ProbeSize = 376, L.Scale = 0x10, L.Offset = 0x34, L.ProbeBoxes = 0x58, L.Origin = 0x5c, L.Texels = 0xb8;
    L.Override = 0x150, L.Disabled = 0x170, L.Shapes = true;
    L.Kind = Layout::Images::PerProbe, L.VolumeImages = 0x24a0, L.VolumeImagesStride = 0x10;
    return L;
}();

namespace
{
    // GfxImage. Black Ops 4 (0x88): format u32 0x64, width, height, depth u16 0x68; its smallest levels' descriptor at
    // 0 (the texels' pointer, bytes u16 8, width u16 0xa, format u32 0x10). Cold War (0xd0): format u32 0x9c, width,
    // height, depth u16 0xa0, its level's record at 0x30 (the package key first), or its texels in the zone
    bool Bo4Image(const Source& Src, int64_t I, ImageRecord& R)
    {
        if (I < 0 || I + 0x88 > (int64_t)Src.Img.size()) return false;
        R.Width = At<uint16_t>(Src.Img, I + 0x68), R.Height = At<uint16_t>(Src.Img, I + 0x6a), R.Depth = At<uint16_t>(Src.Img, I + 0x6c);
        R.Format = (uint8_t)At<uint32_t>(Src.Img, I + 0x64);
        return true;
    }
    bool ColdWarImage(const Source& Src, int64_t I, ImageRecord& R)
    {
        if (I < 0 || I + 0xd0 > (int64_t)Src.Img.size()) return false;
        R.Width = At<uint16_t>(Src.Img, I + 0xa0), R.Height = At<uint16_t>(Src.Img, I + 0xa2), R.Depth = At<uint16_t>(Src.Img, I + 0xa4);
        R.Format = (uint8_t)At<uint32_t>(Src.Img, I + 0x9c);
        // a small one is in the zone (flags u32 0x90, bit 0x10 clear: its texels at the pointer at 0x28)
        if ((At<uint32_t>(Src.Img, I + 0x90) & 0x10) == 0) return (R.InZone = Src.Follow(I + 0x28)) >= 0;
        const int64_t Level = Src.Follow(I + 0x30);
        if (Level < 0) return false;
        R.Key = At<uint64_t>(Src.Img, Level);
        return R.Key != 0;
    }

    // a state's images; false when they are a dummy's
    bool ReadImages(const Layout& L, const Source& Src, int64_t Vol, int S, size_t ProbeCount, StateData& St)
    {
        const ByteView& Img = Src.Img;
        const int64_t Block = Vol + L.Probes + S * L.ProbesStride, Images = Vol + L.VolumeImages + S * L.VolumeImagesStride;
        if (L.Kind == Layout::Images::Named)
        {
            const auto ImageAt = [&](int64_t Field, ImageRecord& R) {
                const int64_t I = Src.Follow(Field);
                if (I < 0) return false;
                const int64_t Name = Src.Follow(I + ImageName);
                if (Name < 0) return false;
                R.Name.clear();
                for (int64_t C = Name; C < (int64_t)Img.size() && Img[C] != 0 && R.Name.size() < 256; C++) R.Name.push_back((char)Img[C]);
                R.Width = At<uint16_t>(Img, I + ImageWidth), R.Height = At<uint16_t>(Img, I + ImageHeight);
                R.Depth = At<uint16_t>(Img, I + ImageDepth), R.Levels = At<uint8_t>(Img, I + ImageLevels), R.Format = At<uint8_t>(Img, I + ImageFormatAt);
                return !R.Name.empty();
            };
            return ImageAt(Images, St.Volume) && ImageAt(Block + 8, St.Cubes) && St.Volume.Depth >= 2 && St.Cubes.Depth >= 1;   // a dummy: 1 x 1 x 1
        }
        if (L.Kind == Layout::Images::Keyed)
        {
            const int64_t Object = Src.Follow(Images + 0x18);
            if (!Bo4Image(Src, Src.Follow(Images), St.Volume) || St.Volume.Format != Bc6Unsigned || St.Volume.Depth < 2) return false;
            if (Object < 0 || Object + 0x48 > (int64_t)Img.size()) return false;
            St.Volume.Key = At<uint64_t>(Img, Object + 0x18);
            const uint64_t Bytes = (uint64_t)Blocks(St.Volume.Width) * Blocks(St.Volume.Height) * 16 * St.Volume.Depth * 3;
            if (St.Volume.Key == 0 || At<uint32_t>(Img, Object + 0x3c) != Bytes) return false;
            const int64_t Cubes = Src.Follow(Block + 8);
            const uint64_t Count = At<uint64_t>(Img, Block);
            if (Cubes < 0 || Count < ProbeCount || Count > 4096) return false;
            for (size_t C = 0; C < ProbeCount; C++)
            {
                std::array<uint8_t, 96> End{};
                const int64_t I = Src.Follow(Cubes + (int64_t)C * 8);
                const int64_t D = I < 0 ? -1 : Src.Follow(I);
                const int64_t Texels = D < 0 ? -1 : Src.Follow(D);
                if (Texels < 0 || Texels + 96 > (int64_t)Img.size() || At<uint16_t>(Img, D + 8) != 96 || At<uint16_t>(Img, D + 0xa) != 4 ||
                    At<uint32_t>(Img, D + 0x10) != Bc6Unsigned)
                    return false;
                for (int64_t K = 0; K < 96; K++) End[K] = Img[Texels + K];
                St.CubeEnds.push_back(End);
            }
            return true;
        }
        const int64_t List = Src.Follow(Images + 8);
        if (List < 0 || At<uint64_t>(Img, Images) < ProbeCount) return false;
        for (size_t P = 0; P < ProbeCount; P++)
        {
            std::array<ImageRecord, 3> V;
            for (int K = 0; K < 3; K++)
                if (!ColdWarImage(Src, Src.Follow(List + (int64_t)P * 0x20 + K * 8), V[K])) V[K] = ImageRecord();
            St.ProbeVolumes.push_back(V);
        }
        St.Volume = St.ProbeVolumes[0][0];
        return St.Volume.Depth >= 2 && St.Volume.Format == Bc6Unsigned;
    }

    // a volume's state S (its probes, images and exposure data); false when it is a dummy
    bool ReadState(const Layout& L, const Source& Src, int64_t Vol, int S, StateData& St)
    {
        const ByteView& Img = Src.Img;
        const int64_t Block = Vol + L.Probes + S * L.ProbesStride;
        if (Vol + L.Size > (int64_t)Img.size()) return false;
        const int64_t Ssi = Vol + S * L.SsiStride + L.EvCmp;
        St.EvCmp = At<float>(Img, Ssi), St.EvMin = At<float>(Img, Ssi + 4), St.EvMax = At<float>(Img, Ssi + 8);
        const int64_t G = Vol + L.Grids + S * L.GridsStride;
        St.Grids = At<uint32_t>(Img, G), St.GridDefault = At<float>(Img, G + 4);
        const int64_t Records = Src.Follow(Block + L.Records), Atts = Src.Follow(Block + L.Boxes);
        const uint32_t ProbeCount = At<uint32_t>(Img, Block + L.ProbeCount) + 1, AttCount = At<uint32_t>(Img, Block + L.BoxCount);
        if (Records < 0 || ProbeCount > 4096 || ProbeCount == 0) return false;
        if (!ReadImages(L, Src, Vol, S, ProbeCount, St)) return false;
        for (uint32_t P = 0; P < ProbeCount; P++)
        {
            const int64_t R = Records + (int64_t)P * L.ProbeSize;
            if (R + L.ProbeSize > (int64_t)Img.size()) break;
            Probe Pr;
            Pr.Exposure = At<float>(Img, R);
            Floats(Img, R + L.Scale, Pr.Scale, 3);
            Floats(Img, R + L.Offset, Pr.Offset, 3);
            for (int K = 0; L.Kind == Layout::Images::PerProbe && K < 2; K++)
            {
                Floats(Img, R + L.Scale + (K + 1) * 12, Pr.Levels[K][0], 3);
                Floats(Img, R + L.Offset + (K + 1) * 12, Pr.Levels[K][1], 3);
            }
            const uint32_t A = At<uint32_t>(Img, R + L.ProbeBoxes);
            Pr.FirstAttenuation = A & 0xffff, Pr.Attenuations = A >> 16;
            // from the capture point: the axes, its reach to the low sides and to the high ones, the box's middle
            float Low[3], High[3];
            Floats(Img, R + L.Origin, Pr.Captured, 3);
            Floats(Img, R + L.Origin + 0xc, Pr.Axis, 9);
            Floats(Img, R + L.Origin + 0x30, Low, 3);
            Floats(Img, R + L.Origin + 0x3c, High, 3);
            Floats(Img, R + L.Origin + 0x48, Pr.Origin, 3);
            for (int K = 0; K < 3; K++) Pr.Half[K] = (Low[K] + High[K]) / 2;
            for (int K = 0; K < 3; K++) Pr.Texels[K] = At<uint32_t>(Img, R + L.Texels + K * 4);
            if (L.Override >= 0) Pr.First = At<uint8_t>(Img, R + L.Override) != 0;
            if (L.Disabled >= 0) Pr.Off = P > 0 && At<uint8_t>(Img, R + L.Disabled) != 0;
            for (uint32_t K = 0, N = L.Cuts >= 0 ? At<uint32_t>(Img, R + L.Cuts) : 0; N <= 6 && K < N; K++)
                Floats(Img, R + L.Cuts + 4 + K * 16, Pr.Cuts.emplace_back().data(), 4);
            St.Probes.push_back(Pr);
        }
        for (uint32_t K = 0; Atts >= 0 && K < AttCount && K < 65536; K++)
        {
            const int64_t R = Atts + (int64_t)K * BoxRecord;
            if (R + BoxRecord > (int64_t)Img.size()) break;
            Attenuation At0;
            Floats(Img, R, At0.Origin, 3);
            Floats(Img, R + 0xc, At0.Axis, 9);
            Floats(Img, R + 0x30, At0.Low, 3);
            Floats(Img, R + 0x3c, At0.High, 3);
            Floats(Img, R + 0x48, At0.Fade, 6);
            if (L.Shapes)
            {
                At0.Taken = At<uint8_t>(Img, R + BoxTaken) != 0;
                const uint32_t Planes = (std::min)(At<uint32_t>(Img, R + BoxPlaneCount), MaxBoxPlanes);
                for (uint32_t N = 0; N < Planes; N++)
                {
                    std::array<float, 5> Pl{};
                    Floats(Img, R + BoxPlanes + N * 16, Pl.data(), 4);
                    Pl[4] = At<float>(Img, R + BoxPlaneFades + N * 4);
                    At0.Planes.push_back(Pl);
                }
            }
            St.Attenuations.push_back(std::move(At0));
        }
        if (St.Probes.empty()) return false;
        // the grids' scales: each its probe's exposure (a check of the reading, counted)
        const int64_t Grids = Src.Follow(G + 8);
        for (uint32_t K = 0; Grids >= 0 && K < St.Grids && K + 1 < St.Probes.size(); K++)
            if (Grids + (int64_t)(K + 1) * GridRecord <= (int64_t)Img.size())
                if (const float Scale = At<float>(Img, Grids + (int64_t)K * GridRecord + GridScale);
                    std::fabs(Scale - St.Probes[K + 1].Exposure) > 1e-4f * (std::max)(1.0f, std::fabs(Scale)))
                    St.GridScaleMismatches++;
        St.Real = true;
        return true;
    }
}

std::unique_ptr<uint8_t[]> Packaged(CoDPackageCache* Packages, uint64_t Key, uint64_t Bytes, std::string& Why)
{
    uint32_t Got = 0;
    auto Data = Packages == nullptr || Bytes > INT32_MAX ? nullptr : Packages->ExtractPackageObject(Key, (int32_t)Bytes, Got);
    if (Data && Got >= Bytes) return Data;
    std::ostringstream Os;
    Os << "the packages' object " << std::hex << Key << std::dec << ": " << Got << " bytes read of " << Bytes;
    Why = Os.str();
    return nullptr;
}

std::shared_ptr<Maps::BakedLight> Read(const Layout& L, Source Src, int64_t Record, const std::string& MapEnts)
{
    auto Out = std::make_shared<Lighting>(L, std::move(Src));
    const Source& From = Out->Src;
    const int64_t Volumes = From.Follow(Record + L.Volumes), Planes = L.Planes >= 0 ? From.Follow(Record + L.Planes) : -1;
    const uint32_t Count = At<uint32_t>(From.Img, Record + L.Count);
    for (uint32_t V = 0; Volumes >= 0 && V < Count && V < 16; V++)
    {
        // a volume with a real state, shown in the first of them: state 0, the level's lighting as it loads (zm_factory
        // has a state 1 too), but cp_mi_cairo_ramses, whose states 0 to 2 are dummies. The first is the level's; the
        // others (the parts of zm_red) light what their planes hold, where the volumes' planes are read
        if (!Out->Rooms.empty() && Planes < 0) break;
        const int64_t Vol = Volumes + (int64_t)V * L.Size;
        auto R = std::make_unique<Room>();
        R->L = &Out->L, R->Src = &From;
        for (int S = 0; S < 4; S++)
        {
            StateData St;
            ReadState(L, From, Vol, S, St);
            R->All[S] = std::move(St);
        }
        if (R->States().empty()) continue;
        R->Show(R->States().front());
        R->VolumeIndex = (int)V;
        const uint32_t First = At<uint32_t>(From.Img, Vol), Sides = At<uint32_t>(From.Img, Vol + 4);
        for (uint32_t K = 0; Planes >= 0 && K < Sides && Sides <= 64; K++)
            if (Planes + ((int64_t)First + K + 1) * 16 <= (int64_t)From.Img.size())
            {
                std::array<float, 4> P{};
                Floats(From.Img, Planes + ((int64_t)First + K) * 16, P.data(), 4);
                R->Planes.push_back(P);
            }
        if (!Out->Rooms.empty() && R->Planes.empty()) continue;   // nowhere of its own
        Out->Rooms.push_back(std::move(R));
    }
    if (Out->Rooms.empty()) return nullptr;
    Out->Exposures = ExposureVolumes(MapEnts);
    return Out;
}

bool Sun(const Layout& L, const Source& Src, int64_t Record, int State, Maps::Sky& Sky)
{
    // the first lighting volume's sun in the state's SSI block: pitch and yaw (degrees, f32), its colour (linear RGB) and
    // intensity (2^stops). Black Ops III: the SSI the map runs (the Mod Tools' ssi.gdt: mp_freerun_01_override 140/300,
    // sRGB 0.996 0.853 0.469 -> 0.991 0.698 0.186, stops 12.5 -> 5792.6; mp_freerun_04_override 125/150, stops 11.5)
    const ByteView& Img = Src.Img;
    const int64_t Volumes = Src.Follow(Record + L.Volumes);
    if (Volumes < 0 || At<uint32_t>(Img, Record + L.Count) == 0 || Volumes + L.Size > (int64_t)Img.size()) return false;
    const int64_t Ssi = Volumes + State * L.SsiStride;
    float Color[3];
    Floats(Img, Ssi + L.SunColor, Color, 3);
    const float Pitch = At<float>(Img, Ssi + L.SunPitch), Yaw = At<float>(Img, Ssi + L.SunYaw);
    const float Intensity = At<float>(Img, Ssi + L.SunIntensity);
    const float Bright = std::max(Color[0], std::max(Color[1], Color[2]));
    if (!std::isfinite(Pitch) || !std::isfinite(Yaw)) return false;
    // the light travels along the angles' forward vector (as Black Ops 4's sun); the sky wants its opposite
    const float P = Pitch * 0.01745329f, Y = Yaw * 0.01745329f;
    const float Forward[3] = { std::cos(P) * std::cos(Y), std::cos(P) * std::sin(Y), -std::sin(P) };
    Sky.Look.Turn = std::atan2(-Forward[1], -Forward[0]) * 180 / 3.14159265f;
    if (!(Intensity > 0) || !(Bright > 1e-4f))
    {
        // a night without a sun (zm_castle, zm_island): its lamps are weighed against the darkest scene it is exposed for
        const float EvMin = At<float>(Img, Ssi + L.EvCmp + 4);
        if (EvMin > -8.0f && EvMin < 24.0f) Sky.SunBrightness = std::exp2(EvMin);
        return false;
    }
    for (int J = 0; J < 3; J++) Sky.Sun[J] = -Forward[J], Sky.SunColor[J] = Color[J] / Bright;
    Sky.SunBrightness = Intensity * Bright;
    return true;
}
}
