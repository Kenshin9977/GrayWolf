#include "stdafx.h"

#include "Bo3BakedLight.h"

#include "DirectXTex.h"
#include "ExportNaming.h"
#include "HalfFloats.h"
#include "Image.h"
#include "MapLive.h"
#include "XPAKCache.h"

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
    using ExportNaming::At;

    // GfxWorld (t7 table gfx_map): the lighting volumes (0x11b8 each, t7 table f13fe860), four
    // states each. In a volume, state S's reflection probes (0x28, t7 f13fdb30: their cube array
    // image at 8, the probe records at 0x10, 328 bytes each, their count - 1 at 0x20, the
    // attenuation volumes at 0x18, 604 bytes each, their count at 0x24) and its probe volume
    // (0x20, t7 f13fda20: the X, Y and Z images).
    constexpr int64_t WorldVolumeCount = 0xe8, WorldVolumes = 0xf0, VolumeSize = 0x11b8;
    constexpr int64_t ReflectionAt = 0x6b0, ReflectionSize = 0x28, ProbeVolumeAt = 0x750, ProbeVolumeSize = 0x20;
    constexpr int64_t ProbeRecord = 328, AttenuationRecord = 604;
    // GfxImage: its name pointer, the loaded size (width, height, depth), levels, format
    constexpr int64_t ImageName = 0xf8, ImageWidth = 0xc0, ImageHeight = 0xc2, ImageDepth = 0xc8, ImageLevels = 0xbf, ImageFormatAt = 0xf0;
    constexpr uint8_t Bc6Unsigned = 95;   // DXGI_FORMAT_BC6H_UF16

    // A reflection probe's record (328 bytes): its exposure, its volume's place in the atlas (the
    // shader's coordinate = saturate(local / size + 0.5) * Scale + Offset), its attenuation volumes
    // (first u16, count u16), its origin, axes (rows: local X, Y, Z in world space), its volume's
    // half size and how many texels it has (x, y, z).
    struct Probe
    {
        float Exposure = 1;
        float Scale[3] = {}, Offset[3] = {};
        uint32_t FirstAttenuation = 0, Attenuations = 0;
        float Origin[3] = {}, Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Half[3] = { 1, 1, 1 };
        uint32_t Texels[3] = {};
    };
    // An attenuation volume (604 bytes): a box (origin, axes, half size) whose weight falls from 1 at
    // its sides to 0 over its six fade distances (+X, +Y, +Z, -X, -Y, -Z: the probe's volume is the
    // box grown by the first three)
    struct Attenuation
    {
        float Origin[3] = {}, Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, Half[3] = { 1, 1, 1 }, Fade[6] = { 1, 1, 1, 1, 1, 1 };
    };
    struct ImageRecord
    {
        std::string Name;
        uint32_t Width = 0, Height = 0, Depth = 0, Levels = 0;
        uint8_t Format = 0;
    };

    // A volume's state S: its SSI block at S * 0xf4 (evcmp, evmin, evmax at 0xb0, 0xb4, 0xb8 of it:
    // the camera exposure's compensation and limits, in EV), its exposure grids at 0x830 + S * 0x10
    // (count u32, default f32 = the global probe's exposure, pointer to count records of 0x50 B,
    // each one probe's, its exposure at 0x24)
    constexpr int64_t SsiStride = 0xf4, SsiEvCmp = 0xb0, GridsAt = 0x830, GridsStride = 0x10, GridRecord = 0x50, GridScale = 0x24;

    // One lighting state of the volume: its probes, their attenuation volumes, images and exposure
    // (dummy states: a 1 x 1 x 1 volume, Real false)
    struct StateData
    {
        bool Real = false;
        ImageRecord Volume, Cubes;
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

    class Lighting final : public Maps::BakedLight
    {
    public:
        // the selected state's (Select): its probes (0: the level's global probe, its volume
        // spanning the level), their attenuation volumes, the X image (the object holds X, Y and
        // Z), the cube array
        std::vector<Probe> Probes;
        std::vector<Attenuation> Attenuations;
        ImageRecord Volume, Cubes;
        std::shared_ptr<XPAKCache> Packages;
        std::string Stem;
        int VolumeIndex = 0;
        StateData All[4];                       // the volume's four states
        std::vector<ExposureVolume> Exposures;  // the map's volume_exposure entities

        bool Load(std::string& Why) override
        {
            if (Loaded) return Ready;
            Loaded = true;
            Ready = Decode(Why);
            return Ready;
        }

        std::vector<int> States() const override
        {
            std::vector<int> Out;
            for (int S = 0; S < 4; S++)
                if (All[S].Real) Out.push_back(S);
            return Out;
        }
        int State() const override { return Selected; }
        bool Select(int S) override
        {
            if (S < 0 || S > 3 || !All[S].Real) return false;
            if (S == Selected) return true;
            Show(S);
            Loaded = Ready = false;
            for (auto& T : Texels) T = std::vector<uint16_t>();
            CubeTexels = std::vector<float>();
            return true;
        }

        void Show(int S)
        {
            Selected = S;
            Probes = All[S].Probes, Attenuations = All[S].Attenuations, Volume = All[S].Volume, Cubes = All[S].Cubes;
        }

        // the probes' exposures at P weighted as the light (Irradiance) is: what the game's
        // exposure grids give at a camera there (their cells, about 1, and view direction left out)
        float Exposure(const float P[3]) const override
        {
            float Sum = 0, Weights = 0;
            for (size_t I = 1; I < Probes.size(); I++)
                if (const float W = Weight(I, P); W > 0)
                {
                    Sum += W * Probes[I].Exposure;
                    Weights += W;
                }
            const StateData& S = All[Selected];
            const float Default = S.GridDefault > 0 ? S.GridDefault : Probes.empty() ? 0.0f : Probes[0].Exposure;
            return Sum / (std::max)(Weights, 1.0f) + (1.0f - Saturate(Weights)) * Default;
        }

        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override
        {
            float Sum[3] = { 0, 0, 0 }, Weights = 0;
            for (size_t I = 1; I < Probes.size(); I++)
            {
                const float W = Weight(I, P);
                if (W <= 0) continue;
                float E[3];
                Evaluate(I, P, N, E);
                for (int K = 0; K < 3; K++) Sum[K] += W * E[K];
                Weights += W;
            }
            const float Norm = 1.0f / (std::max)(Weights, 1.0f), Rest = 1.0f - Saturate(Weights);
            float G[3] = { 0, 0, 0 };
            if (Rest > 0 && !Probes.empty()) Evaluate(0, P, N, G);
            for (int K = 0; K < 3; K++) Rgb[K] = Sum[K] * Norm + Rest * G[K];
        }

        std::string Describe() const override
        {
            std::ostringstream Os;
            Os << "{\"source\":\"Black Ops III probe volumes (ambient cube x reflection probe mip 6 x exposure)\","
               << "\"volume\":" << VolumeIndex << ",\"state\":" << Selected << ",\"states\":" << StatesJson()
               << ",\"probes\":" << (Probes.empty() ? 0 : Probes.size() - 1)
               << ",\"atlas\":[" << Volume.Width << "," << Volume.Height << "," << Volume.Depth << "]"
               << ",\"vertex_attribute\":\"_BAKED_LIGHT\",\"instance_extra\":\"baked_light_cube\",\"linear\":true"
               << ",\"exposure\":" << ExposureJson() << "}";
            return Os.str();
        }

        size_t WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out) const override;

        // the states with data, as JSON ([0, 1])
        std::string StatesJson() const
        {
            std::string S = "[";
            for (const int K : States()) S += (S.size() > 1 ? "," : "") + std::to_string(K);
            return S + "]";
        }

        // the selected state's exposure data and the map's exposure volumes, as JSON: what the
        // game's camera exposure starts from (graywolf-tools docs/games/T7/baked-lighting.md)
        std::string ExposureJson() const
        {
            const StateData& S = All[Selected];
            std::ostringstream Os;
            Os << "{\"key\":\"clamp(L * 2^evcmp, 0.18 * 2^(evmin - 3), 0.18 * 2^(evmax - 3))\",\"display\":\"0.18 * light / key\""
               << ",\"evcmp\":" << Num(S.EvCmp) << ",\"evmin\":" << Num(S.EvMin) << ",\"evmax\":" << Num(S.EvMax)
               << ",\"default\":" << Num(S.GridDefault) << ",\"grids\":" << S.Grids
               << ",\"vertex_attribute\":\"_PROBE_EXPOSURE\",\"instance_extra\":\"baked_light_exposure\""
               << ",\"probe_exposure\":[";
            for (size_t I = 0; I < Probes.size(); I++) Os << (I ? "," : "") << Num(Probes[I].Exposure);
            Os << "],\"volumes\":[";
            for (size_t I = 0; I < Exposures.size(); I++)
            {
                const ExposureVolume& V = Exposures[I];
                Os << (I ? "," : "") << "{\"name\":" << nlohmann::json(V.Name).dump() << ",\"origin\":" << Nums(V.Origin, 3) << ",\"planes\":[";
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

    private:
        bool Loaded = false, Ready = false;
        int Selected = 0;
        std::vector<uint16_t> Texels[3];      // X, Y, Z: RGBA halves, Width x Height x Depth
        std::vector<float> CubeTexels;        // level 6 (4 x 4 for 256) of every cube face, RGB
        uint32_t CubeSize = 0;                // its side

        bool Extract(const ImageRecord& Image, uint64_t Bytes, std::unique_ptr<uint8_t[]>& Data, std::string& Why) const
        {
            XPAKCache::NamedObject Named;
            if (!Packages || !Packages->FindNamed(Image.Name, Stem, Named))
            {
                Why = "no package names " + Image.Name;
                return false;
            }
            uint32_t Got = 0;
            Data = Packages->ExtractPackageObject(Named.Key, (int32_t)Bytes, Got);
            if (!Data || Got != Bytes)
            {
                Why = Image.Name + ": " + std::to_string(Got) + " bytes read of " + std::to_string(Bytes);
                return false;
            }
            return true;
        }

        // the object's bytes: X, Y and Z volumes one after the other (one name, three times the image's size)
        uint64_t VolumeBytes() const { return (uint64_t)Blocks(Volume.Width) * Blocks(Volume.Height) * 16 * Volume.Depth; }
        // the cube array's, level by level (each part one level of every face)
        uint64_t LevelBytes(uint32_t Level) const
        {
            return (uint64_t)Blocks((std::max)(1u, Cubes.Width >> Level)) * Blocks((std::max)(1u, Cubes.Height >> Level)) * 16 * Cubes.Depth * 6;
        }
        uint32_t CubeLevels() const { return (std::min)(Cubes.Levels, 7u); }

        bool Decode(std::string& Why)
        {
            if (Volume.Format != Bc6Unsigned || Cubes.Format != Bc6Unsigned || Volume.Depth < 2 || Cubes.Levels < 7 || Cubes.Width != Cubes.Height)
            {
                Why = "probe images not as read (format " + std::to_string(Volume.Format) + "/" + std::to_string(Cubes.Format) + ")";
                return false;
            }
            std::unique_ptr<uint8_t[]> Raw;
            if (!Extract(Volume, VolumeBytes() * 3, Raw, Why)) return false;
            const uint32_t W = Volume.Width, H = Volume.Height, D = Volume.Depth;
            const size_t Slice = (size_t)Blocks(W) * Blocks(H) * 16;
            for (auto& T : Texels) T.assign((size_t)W * H * D * 4, 0);
            std::vector<uint32_t> Slices(D * 3);
            std::iota(Slices.begin(), Slices.end(), 0u);
            std::atomic<size_t> Failed = 0;
            std::for_each(std::execution::par, Slices.begin(), Slices.end(), [&](uint32_t S) {
                const uint32_t T = S / D, Z = S % D;
                DirectX::Image In{};
                In.width = W, In.height = H, In.format = DXGI_FORMAT_BC6H_UF16;
                In.rowPitch = (size_t)Blocks(W) * 16, In.slicePitch = Slice;
                In.pixels = Raw.get() + (size_t)T * VolumeBytes() + (size_t)Z * Slice;
                DirectX::ScratchImage Out;
                if (FAILED(DirectX::Decompress(In, DXGI_FORMAT_R16G16B16A16_FLOAT, Out)) || !Out.GetImage(0, 0, 0))
                {
                    Failed++;
                    return;
                }
                const DirectX::Image* O = Out.GetImage(0, 0, 0);
                for (uint32_t Y = 0; Y < H; Y++)
                    std::memcpy(Texels[T].data() + ((size_t)Z * H + Y) * W * 4, O->pixels + Y * O->rowPitch, (size_t)W * 8);
            });
            if (Failed)
            {
                Why = std::to_string(Failed.load()) + " volume slices not decoded";
                return false;
            }
            Counters["map_light_volume_texels"] = (size_t)W * H * D * 3;

            // the cube array, its level 6 (4 x 4): the shader's irradiance level
            uint64_t Bytes = 0;
            for (uint32_t L = 0; L < CubeLevels(); L++) Bytes += LevelBytes(L);
            std::unique_ptr<uint8_t[]> Cube;
            if (!Extract(Cubes, Bytes, Cube, Why)) return false;
            uint64_t At6 = 0;
            for (uint32_t L = 0; L < 6; L++) At6 += LevelBytes(L);
            CubeSize = (std::max)(1u, Cubes.Width >> 6);
            const uint32_t Faces = Cubes.Depth * 6;
            const size_t FaceBytes = (size_t)(LevelBytes(6) / Faces);
            CubeTexels.assign((size_t)Faces * CubeSize * CubeSize * 3, 0.0f);
            for (uint32_t F = 0; F < Faces; F++)
            {
                DirectX::Image In{};
                In.width = In.height = CubeSize, In.format = DXGI_FORMAT_BC6H_UF16;
                In.rowPitch = (size_t)Blocks(CubeSize) * 16, In.slicePitch = FaceBytes;
                In.pixels = Cube.get() + At6 + F * FaceBytes;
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
                        for (int K = 0; K < 3; K++) CubeTexels[(((size_t)F * CubeSize + Y) * CubeSize + X) * 3 + K] = Px[K];
                    }
            }
            Counters["map_light_probes"] = Probes.size() - 1;
            Counters["map_light_cubes"] = Cubes.Depth;
            Counters["map_light_states"] = States().size();
            Counters["map_light_exposure_grids"] = All[Selected].Grids;
            Counters["map_light_exposure_volumes"] = Exposures.size();
            if (All[Selected].GridScaleMismatches) Counters["map_light_grid_scale_mismatches"] = All[Selected].GridScaleMismatches;
            return true;
        }

        // the cube array's level 6 in direction D (cube C), bilinear within the face
        void Cube(uint32_t C, const float D[3], float Rgb[3]) const
        {
            int Face;
            float U, V;
            CubeFace(D, Face, U, V);
            const size_t Base = ((size_t)(std::min)(C, Cubes.Depth - 1) * 6 + Face) * CubeSize * CubeSize;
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

        // texture T at (u, v, w), trilinear, clamped
        void Sample(int T, const float Uvw[3], float Rgb[3]) const
        {
            const int Size[3] = { (int)Volume.Width, (int)Volume.Height, (int)Volume.Depth };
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
                const uint16_t* Px = Texels[T].data() + (((size_t)I[2] * Size[1] + I[1]) * Size[0] + I[0]) * 4;
                for (int K = 0; K < 3; K++) Rgb[K] += W * HalfFloats::ToFloat(Px[K]);
            }
        }

        // probe I's light at P for normal N: its ambient cube (the volume's three textures, a face's
        // half chosen by the normal's sign, weighted by the normal's squares) times its cube's level 6
        // in the normal's direction, times its exposure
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
                const float At[3] = { Uvw[0], Uvw[1], Uvw[2] + (Nl[A] > 0 ? 0.0f : 0.5f) };
                float S[3];
                Sample(A, At, S);
                for (int K = 0; K < 3; K++) Ambient[K] += W * S[K];
            }
            float C[3];
            Cube((uint32_t)I, Nl, C);
            for (int K = 0; K < 3; K++) Rgb[K] = Ambient[K] * C[K] * Pr.Exposure;
        }

        // how much probe I covers P: its attenuation volumes' (the largest), each the product of its
        // six fades; its own box when it has none
        float Weight(size_t I, const float P[3]) const
        {
            const Probe& Pr = Probes[I];
            const auto Box = [&](const float* O, const float* Axis, const float* Half, const float* Fade) {
                const float D[3] = { P[0] - O[0], P[1] - O[1], P[2] - O[2] };
                float W = 1;
                for (int A = 0; A < 3 && W > 0; A++)
                {
                    const float L = Dot(Axis + A * 3, D);
                    if (!Fade)
                    {
                        W *= std::fabs(L) <= Half[A] ? 1.0f : 0.0f;
                        continue;
                    }
                    const float Fp = (std::max)(Fade[A], 0.01f), Fm = (std::max)(Fade[A + 3], 0.01f);
                    W *= Saturate((Half[A] + Fp - L) / Fp) * Saturate((Half[A] + Fm + L) / Fm);
                }
                return W;
            };
            if (Pr.Attenuations == 0) return Box(Pr.Origin, Pr.Axis, Pr.Half, nullptr);
            float W = 0;
            for (uint32_t K = 0; K < Pr.Attenuations; K++)
                if (const size_t A = (size_t)Pr.FirstAttenuation + K; A < Attenuations.size())
                    W = (std::max)(W, Box(Attenuations[A].Origin, Attenuations[A].Axis, Attenuations[A].Half, Attenuations[A].Fade));
            return W;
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
    size_t Lighting::WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out) const
    {
        std::error_code Ec;
        fs::create_directories(Dir, Ec);
        size_t Written = 0;
        std::string Why;
        std::unique_ptr<uint8_t[]> Raw;
        if (Extract(Volume, VolumeBytes() * 3, Raw, Why))
        {
            uint32_t HeaderSize = 0;
            std::vector<int8_t> Header(Image::GetMaximumDDSHeaderSize());
            Image::WriteDDSHeaderToStream(Header.data(), Volume.Width, Volume.Height, 1, ImageFormat::DDS_BC6_UF16, HeaderSize, false, Volume.Depth);
            const char* Axis[3] = { "x", "y", "z" };
            for (int T = 0; T < 3; T++)
                Written += WriteFile(fs::path(Dir) / (std::string("probe_volume_") + Axis[T] + ".dds"), Header.data(), HeaderSize,
                                     Raw.get() + T * VolumeBytes(), (size_t)VolumeBytes());
        }
        uint64_t Bytes = 0;
        for (uint32_t L = 0; L < CubeLevels(); L++) Bytes += LevelBytes(L);
        std::unique_ptr<uint8_t[]> Cube;
        if (Extract(Cubes, Bytes, Cube, Why))
        {
            // the packages hold it level by level; a DDS face by face (each face its levels)
            std::vector<uint8_t> Faces((size_t)Bytes);
            const uint32_t Count = Cubes.Depth * 6;
            size_t To = 0;
            for (uint32_t F = 0; F < Count; F++)
            {
                uint64_t From = 0;
                for (uint32_t L = 0; L < CubeLevels(); L++)
                {
                    const size_t One = (size_t)(LevelBytes(L) / Count);
                    std::memcpy(Faces.data() + To, Cube.get() + From + (size_t)F * One, One);
                    To += One;
                    From += LevelBytes(L);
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
        Js << "{\n  \"format\": \"graywolf-bo3-probes\",\n  \"version\": 2,\n  \"volume\": " << VolumeIndex << ",\n  \"state\": " << Selected
           << ",\n  \"states\": " << StatesJson() << ",\n  \"exposure\": " << ExposureJson() << ",\n"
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
            Js << "    {\"index\": " << I << ", \"global\": " << (I == 0 ? "true" : "false") << ", \"exposure\": " << P.Exposure
               << ", \"origin\": " << Arr(P.Origin, 3) << ", \"axis\": " << Arr(P.Axis, 9) << ", \"half_size\": " << Arr(P.Half, 3)
               << ", \"texels\": [" << P.Texels[0] << ", " << P.Texels[1] << ", " << P.Texels[2] << "]"
               << ", \"atlas_scale\": " << Arr(P.Scale, 3) << ", \"atlas_offset\": " << Arr(P.Offset, 3)
               << ", \"attenuation\": [";
            for (uint32_t K = 0; K < P.Attenuations; K++)
                if (const size_t A = (size_t)P.FirstAttenuation + K; A < Attenuations.size())
                {
                    const Attenuation& At = Attenuations[A];
                    Js << (K ? ", " : "") << "{\"origin\": " << Arr(At.Origin, 3) << ", \"axis\": " << Arr(At.Axis, 9)
                       << ", \"half_size\": " << Arr(At.Half, 3) << ", \"fade\": " << Arr(At.Fade, 6) << "}";
                }
            Js << "]}" << (I + 1 < Probes.size() ? "," : "") << "\n";
        }
        Js << "  ]\n}\n";
        const std::string Text = Js.str();
        if (WriteFile(fs::path(Dir) / "probes.json", Text.data(), Text.size(), nullptr, 0)) Written++;
        Out["map_light_raw_files"] += Written;
        return Written;
    }

    void Floats(ByteView Img, int64_t At0, float* Out, int N)
    {
        for (int K = 0; K < N; K++) Out[K] = At<float>(Img, At0 + K * 4);
    }
}

namespace Bo3BakedLight
{
std::shared_ptr<Maps::BakedLight> Read(ByteView Img, int64_t World, const std::function<int64_t(uint64_t)>& Off,
                                       std::shared_ptr<XPAKCache> Packages, const std::string& ZoneStem,
                                       const std::string& MapEnts)
{
    const auto ImageAt = [&](uint64_t Address, ImageRecord& R) {
        const int64_t I = Off(Address);
        if (I < 0) return false;
        const int64_t Name = Off(At<uint64_t>(Img, I + ImageName));
        if (Name < 0) return false;
        R.Name.clear();
        for (int64_t C = Name; C < (int64_t)Img.size() && Img[C] != 0 && R.Name.size() < 256; C++) R.Name.push_back((char)Img[C]);
        R.Width = At<uint16_t>(Img, I + ImageWidth), R.Height = At<uint16_t>(Img, I + ImageHeight);
        R.Depth = At<uint16_t>(Img, I + ImageDepth), R.Levels = At<uint8_t>(Img, I + ImageLevels), R.Format = At<uint8_t>(Img, I + ImageFormatAt);
        return !R.Name.empty();
    };
    const int64_t Volumes = Off(At<uint64_t>(Img, World + WorldVolumes));
    const uint32_t Count = At<uint32_t>(Img, World + WorldVolumeCount);
    // a volume's state S (its probes, images and exposure data); false when it is a dummy
    const auto ReadState = [&](int64_t Vol, int S, StateData& St) {
        const int64_t Refl = Vol + ReflectionAt + S * ReflectionSize, Grid = Vol + ProbeVolumeAt + S * ProbeVolumeSize;
        if (Vol + VolumeSize > (int64_t)Img.size()) return false;
        const int64_t Ssi = Vol + S * SsiStride + SsiEvCmp;
        St.EvCmp = At<float>(Img, Ssi), St.EvMin = At<float>(Img, Ssi + 4), St.EvMax = At<float>(Img, Ssi + 8);
        const int64_t G = Vol + GridsAt + S * GridsStride;
        St.Grids = At<uint32_t>(Img, G), St.GridDefault = At<float>(Img, G + 4);
        if (!ImageAt(At<uint64_t>(Img, Grid), St.Volume) || !ImageAt(At<uint64_t>(Img, Refl + 8), St.Cubes)) return false;
        if (St.Volume.Depth < 2 || St.Cubes.Depth < 1) return false;   // a dummy (1 x 1 x 1)
        const int64_t Records = Off(At<uint64_t>(Img, Refl + 0x10)), Atts = Off(At<uint64_t>(Img, Refl + 0x18));
        const uint32_t ProbeCount = At<uint32_t>(Img, Refl + 0x20) + 1, AttCount = At<uint32_t>(Img, Refl + 0x24);
        if (Records < 0 || ProbeCount > 4096) return false;
        for (uint32_t P = 0; P < ProbeCount; P++)
        {
            const int64_t R = Records + (int64_t)P * ProbeRecord;
            if (R + ProbeRecord > (int64_t)Img.size()) break;
            Probe Pr;
            Pr.Exposure = At<float>(Img, R);
            Floats(Img, R + 0x10, Pr.Scale, 3);
            Floats(Img, R + 0x1c, Pr.Offset, 3);
            const uint32_t A = At<uint32_t>(Img, R + 0x28);
            Pr.FirstAttenuation = A & 0xffff, Pr.Attenuations = A >> 16;
            Floats(Img, R + 0x2c, Pr.Origin, 3);
            Floats(Img, R + 0x38, Pr.Axis, 9);
            Floats(Img, R + 0x5c, Pr.Half, 3);
            for (int K = 0; K < 3; K++) Pr.Texels[K] = At<uint32_t>(Img, R + 0x8c + K * 4);
            St.Probes.push_back(Pr);
        }
        for (uint32_t K = 0; Atts >= 0 && K < AttCount && K < 65536; K++)
        {
            const int64_t R = Atts + (int64_t)K * AttenuationRecord;
            if (R + AttenuationRecord > (int64_t)Img.size()) break;
            Attenuation At0;
            Floats(Img, R, At0.Origin, 3);
            Floats(Img, R + 0xc, At0.Axis, 9);
            Floats(Img, R + 0x30, At0.Half, 3);
            Floats(Img, R + 0x48, At0.Fade, 6);
            St.Attenuations.push_back(At0);
        }
        if (St.Probes.empty()) return false;
        // the grids' scales: each its probe's exposure (a check of the reading, counted)
        const int64_t Grids = Off(At<uint64_t>(Img, Vol + GridsAt + S * GridsStride + 8));
        for (uint32_t K = 0; Grids >= 0 && K < St.Grids && K + 1 < St.Probes.size(); K++)
            if (Grids + (int64_t)(K + 1) * GridRecord <= (int64_t)Img.size())
                if (const float Scale = At<float>(Img, Grids + (int64_t)K * GridRecord + GridScale);
                    std::fabs(Scale - St.Probes[K + 1].Exposure) > 1e-4f * (std::max)(1.0f, std::fabs(Scale)))
                    St.GridScaleMismatches++;
        St.Real = true;
        return true;
    };
    for (uint32_t V = 0; Volumes >= 0 && V < Count && V < 16; V++)
    {
        // the first volume with a real state, shown in the first of them: state 0, the level's lighting as it
        // loads (zm_factory has a state 1 too), but cp_mi_cairo_ramses, whose states 0 to 2 are dummies
        const int64_t Vol = Volumes + (int64_t)V * VolumeSize;
        auto L = std::make_shared<Lighting>();
        for (int S = 0; S < 4; S++) ReadState(Vol, S, L->All[S]);
        if (L->States().empty()) continue;
        L->Show(L->States().front());
        L->Exposures = ExposureVolumes(MapEnts);
        L->Packages = std::move(Packages);
        L->Stem = ZoneStem;
        L->VolumeIndex = (int)V;
        return L;
    }
    return nullptr;
}

bool Sun(ByteView Img, int64_t World, const std::function<int64_t(uint64_t)>& Off, int State, Maps::Sky& Sky)
{
    // the first lighting volume's sun at 0x4c of the state's SSI block: pitch and yaw (degrees, f32), its colour (linear
    // RGB, 0x54) and intensity (2^stops, 0x60): the SSI the map runs (the Mod Tools' ssi.gdt:
    // mp_freerun_01_override 140/300, sRGB 0.996 0.853 0.469 -> 0.991 0.698 0.186, stops 12.5 ->
    // 5792.6; mp_freerun_04_override 125/150, stops 11.5), at 0x4c of volume 0 on the three maps seen
    constexpr int64_t SunAngles = 0x4c, SunColor = 0x54, SunIntensity = 0x60;
    const int64_t Volumes = Off(At<uint64_t>(Img, World + WorldVolumes));
    if (Volumes < 0 || At<uint32_t>(Img, World + WorldVolumeCount) == 0 || Volumes + VolumeSize > (int64_t)Img.size()) return false;
    const int64_t Ssi = Volumes + State * SsiStride;
    float Color[3];
    Floats(Img, Ssi + SunColor, Color, 3);
    const float Pitch = At<float>(Img, Ssi + SunAngles), Yaw = At<float>(Img, Ssi + SunAngles + 4);
    const float Intensity = At<float>(Img, Ssi + SunIntensity);
    const float Bright = std::max(Color[0], std::max(Color[1], Color[2]));
    if (!std::isfinite(Pitch) || !std::isfinite(Yaw)) return false;
    // the light travels along the angles' forward vector (as Black Ops 4's sun); the sky wants its opposite
    const float P = Pitch * 0.01745329f, Y = Yaw * 0.01745329f;
    const float Forward[3] = { std::cos(P) * std::cos(Y), std::cos(P) * std::sin(Y), -std::sin(P) };
    Sky.Look.Turn = std::atan2(-Forward[1], -Forward[0]) * 180 / 3.14159265f;
    if (!(Intensity > 0) || !(Bright > 1e-4f))
    {
        // a night without a sun (zm_castle, zm_island): its lamps are weighed against the darkest scene it is exposed for
        const float EvMin = At<float>(Img, Ssi + SsiEvCmp + 4);
        if (EvMin > -8.0f && EvMin < 24.0f) Sky.SunBrightness = std::exp2(EvMin);
        return false;
    }
    for (int J = 0; J < 3; J++) Sky.Sun[J] = -Forward[J], Sky.SunColor[J] = Color[J] / Bright;
    Sky.SunBrightness = Intensity * Bright;
    return true;
}
}
