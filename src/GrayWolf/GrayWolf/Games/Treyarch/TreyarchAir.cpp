#include "stdafx.h"

#include "Games/Treyarch/TreyarchAir.h"

#include "ExportNaming.h"
#include "MapLive.h"
#include "MaterialDescription.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Treyarch
{
using ExportNaming::At;

void AirOf(ByteView Img, int64_t State, const AirFields& F, int SkyEntry, Maps::MapScene& Scene)
{
    if (SkyEntry >= 0)
        if (const float In = At<float>(Img, State + F.Skies + SkyEntry * 0x28 + 8), Sun = At<float>(Img, State + F.SunYaw); std::isfinite(In) && std::isfinite(Sun) && std::abs(In) <= 720 && std::abs(Sun) <= 720)
            Scene.Sky.Look.Turn = Sun - In;

    float V[11];
    for (int K = 0; K < 11; K++) V[K] = At<float>(Img, State + F.Fog + K * 4);
    const bool Real = std::all_of(V, V + 11, [](float X) { return std::isfinite(X); });
    // (a state without fog holds the dummy's: a base height of a million inches under the map)
    const float Most = F.FogLeast ? 1 - V[4] : V[10], SkyMost = F.FogLeast ? 1 - V[6] : V[4];
    if (Real && V[1] > -1e6f && V[2] > 0 && V[3] > 0 && Most > 0 && Most <= 1)
    {
        Maps::Fog& Fog = Scene.Fog;
        Fog.Set = Fog.Linear = Fog.LightUnit = true;
        Fog.Start = V[0], Fog.BaseHeight = V[1], Fog.HalfDistance = V[2], Fog.HalfHeight = V[3], Fog.Opacity = Most, Fog.OpacityCaps = F.FogLeast;
        for (int K = 0; K < 3; K++) Fog.LinearColor[K] = Fog.SunColor[K] = std::max(V[7 + K], 0.0f);
        Fog.SkyOpacity = std::clamp(SkyMost, 0.0f, 1.0f), Fog.SkyHalfHeight = V[5] > 0 ? V[5] : V[3];
        // the colour as a script would give it, for who reads no unit: against the sun's light
        for (int K = 0; K < 3; K++)
            Fog.Color[K] = std::sqrt(std::clamp(Fog.LinearColor[K] / std::max(Scene.Sky.SunBrightness, 1.0f), 0.0f, 1.0f));
    }

    if (F.Sea < 0) return;
    Maps::SeaWater& Sea = Scene.Sea;
    bool Absorbs = false;
    for (int K = 0; K < 3; K++)
    {
        Sea.Scatter[K] = At<float>(Img, State + F.Sea + K * 4), Sea.Absorb[K] = At<float>(Img, State + F.Sea + 0x10 + K * 4);
        Absorbs = Absorbs || Sea.Absorb[K] > 0;
    }
    Sea.Level = At<float>(Img, State + F.Sea + 0xc);
    Sea.Set = Absorbs && std::all_of(Sea.Absorb, Sea.Absorb + 3, [](float X) { return std::isfinite(X) && X >= 0 && X < 1; }) &&
              std::all_of(Sea.Scatter, Sea.Scatter + 3, [](float X) { return std::isfinite(X) && X >= 0 && X < 1; });
}

void SkyOfModel(Maps::MapScene& Scene, const std::function<const std::map<std::string, std::string>*(const std::string&)>& Row)
{
    const auto Model = Scene.Models.find(Scene.Sky.Model);
    if (Scene.Sky.Model.empty() || Model == Scene.Models.end()) return;
    for (const auto& Surface : Model->second.Surfaces)
    {
        const auto M = Scene.Materials.find(Surface.Material);
        if (M == Scene.Materials.end() || M->second.ColorMap.empty() || M->second.Constants.empty()) continue;
        const Materials::Recipe* R = Row(M->second.Techset);
        if (R == nullptr || R->count("sky_scale") == 0) continue;
        const float Scale = Materials::RecipeFloat(*R, "sky_scale", M->second.Constants[0], 0, 0.0f);
        if (Scale <= 0) continue;   // a black sky: nothing to show
        Maps::SkyLook& Look = Scene.Sky.Look;
        Look.Mapping = Maps::SkyMapping::LatLong;
        Look.Scale = Scale;
        if (const float Span = Materials::RecipeFloat(*R, "sky_span", M->second.Constants[0], 0, 1.0f); Span > 0) Look.Span = Span;
        Look.OfModel = true;
        Scene.Sky.Image = M->second.ColorMap;
        Scene.Sky.Atmosphere = false;
        return;
    }
}

std::string DecalMaterial(Maps::MapScene& Scene, XMaterial_t M)
{
    if (M.MaterialName.empty()) return M.MaterialName;
    if (M.AssetName.empty()) M.AssetName = M.MaterialName;   // (what another zone defines it by)
    M.MaterialName += "_vd";
    return Maps::AddMaterial(Scene, M);
}

void Decals(ByteView Img, int64_t World, const DecalFields& F, const std::function<uint64_t(int64_t)>& PointerAt,
            const std::function<int64_t(uint64_t)>& Off, const std::function<std::string(uint64_t)>& MaterialAt, Maps::MapScene& Scene)
{
    const uint32_t Count = At<uint32_t>(Img, World + F.Count);
    const int64_t List = Off(PointerAt(World + F.List));
    if (List < 0 || Count > 100000 || List + (int64_t)Count * F.Size > (int64_t)Img.size()) return;
    int64_t Paint = -1;
    uint32_t Wide = 0, High = 0;
    if (const int64_t Image = Off(PointerAt(World + F.Paint)); Image >= 0)
    {
        Wide = At<uint16_t>(Img, Image + F.PaintWidth), High = At<uint16_t>(Img, Image + F.PaintWidth + 2);
        Paint = Off(PointerAt(Image + F.PaintPixels));
        if (Wide == 0 || High == 0 || Paint < 0 || Paint + (int64_t)Wide * High > (int64_t)Img.size()) Paint = -1;
    }
    for (uint32_t N = 0; N < Count; N++)
    {
        const int64_t E = List + (int64_t)N * F.Size;
        Maps::DecalBox D;
        bool Real = true;
        const auto Read = [&](float* To, int64_t From, int K) {
            for (int I = 0; I < K; I++) To[I] = At<float>(Img, E + From + I * 4), Real = Real && std::isfinite(To[I]);
        };
        Read(D.Axis, F.Axis, 9), Read(D.Origin, F.Axis + 36, 3), Read(D.Half, F.Half, 3), Read(D.Feather, F.Feather, 3);
        if (F.Placed)
        {
            float P[4];
            Read(P, F.Uv, 4);
            for (int K = 0; K < 4; K++) D.U[K] = P[0] + (K >= 2 ? P[2] : 0), D.V[K] = P[1] + (K & 1 ? P[3] : 0);
        }
        else Read(D.U, F.Uv, 4), Read(D.V, F.Uv + 16, 4);
        if (F.Facing >= 0) Read(&D.Facing, F.Facing, 1);
        float Tile[4];
        Read(Tile, F.Reveal, 4);
        if (!Real || D.Half[1] <= 0 || D.Half[2] <= 0) continue;
        D.Material = MaterialAt(PointerAt(E + F.Material));
        if (D.Material.empty()) continue;
        if (Paint >= 0)
        {
            const auto Texel = [](float A, uint32_t Size) { return (uint32_t)std::clamp(std::lround(A * (float)Size), 0l, (long)Size); };
            const uint32_t X = Texel(Tile[0], Wide), Y = Texel(Tile[1], High), W = std::min(Texel(Tile[2], Wide), Wide - std::min(X, Wide)), H = std::min(Texel(Tile[3], High), High - std::min(Y, High));
            // (a tile as large as the atlas: none painted)
            if (W > 0 && H > 0 && (W < Wide || H < High))
            {
                D.PaintWidth = W, D.PaintHeight = H;
                for (uint32_t J = 0; J < H; J++)
                    D.Paint.insert(D.Paint.end(), Img.data() + Paint + ((int64_t)(Y + J) * Wide) + X, Img.data() + Paint + ((int64_t)(Y + J) * Wide) + X + W);
            }
        }
        Scene.Decals.push_back(std::move(D));
    }
}
}
