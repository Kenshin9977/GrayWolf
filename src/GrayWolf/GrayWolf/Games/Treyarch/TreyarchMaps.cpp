#include "stdafx.h"

#include "Games/Treyarch/TreyarchMaps.h"

#include "ExportNaming.h"
#include "MapLive.h"
#include "Games/Common/MeshDecode.h"
#include "Games/IW/IwctxReaders.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Treyarch
{
using ExportNaming::At;

Maps::WorldBuilder::Fetch WorldVertices(ByteView Img, int64_t Positions, int64_t Data, uint32_t Count)
{
    return [Img, Positions, Data, Count](uint32_t I, Maps::Vertex& V) {
        if (I >= Count || Positions < 0 || Data < 0) return false;
        for (int K = 0; K < 3; K++) V.Pos[K] = At<float>(Img, Positions + (int64_t)I * 12 + K * 4);
        const int64_t D = Data + (int64_t)I * 20;
        const uint32_t Color = At<uint32_t>(Img, D);
        std::memcpy(V.Color, &Color, 4);
        V.Uv[0] = At<float>(Img, D + 4);
        V.Uv[1] = At<float>(Img, D + 8);
        const Vector3 Normal = MeshDecode::UnpackSigned10((int32_t)At<uint32_t>(Img, D + 12));
        V.Normal[0] = Normal.X, V.Normal[1] = Normal.Y, V.Normal[2] = Normal.Z;
        return true;
    };
}

Maps::SplineBuffers SplineBuffers(ByteView Img, int64_t Models, int64_t Segments, const std::function<int64_t(uint64_t)>& Off, int64_t InstanceSize)
{
    Maps::SplineBuffers Out;
    Out.Image = Img, Out.InstanceSize = InstanceSize;
    const auto Record = [&](int64_t P, int64_t Size, int64_t& Bytes, uint32_t& Count) {
        if (P < 0 || At<uint32_t>(Img, P + 8) != (uint32_t)Size) return;
        Bytes = Off(At<uint64_t>(Img, P)), Count = At<uint32_t>(Img, P + 0xc);
    };
    Record(Models, InstanceSize, Out.Instances, Out.InstanceCount), Record(Segments, Out.SegmentSize, Out.Segments, Out.SegmentCount);
    return Out;
}

void AddStaticModel(Maps::MapScene& Scene, Maps::Instance In, ByteView Img, int64_t Place, const Maps::SplineBuffers& Splines, uint32_t Spline, uint32_t None)
{
    if (Spline == 0 || Spline == None)
    {
        Scene.StaticInstances.push_back(std::move(In));
        return;
    }
    if (auto Bend = Splines.Bend(Spline))
    {
        for (int K = 0; K < 3; K++)
        {
            const float Lo = At<float>(Img, Place + 32 + K * 4), Hi = At<float>(Img, Place + 44 + K * 4);
            Bend->Centre[K] = (Lo + Hi) / 2, Bend->Half[K] = (Hi - Lo) / 2;
        }
        In.Bend = std::move(Bend);
    }
    Scene.SplinedInstances.push_back(std::move(In));
}

void DynamicEntities(ByteView Img, int64_t List, uint32_t Count, int64_t Stride, const std::string& Prefix,
                     const std::function<std::string(uint64_t)>& ModelAt, Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
{
    for (uint32_t K = 0; List >= 0 && K < Count; K++)
    {
        const int64_t E = List + (int64_t)K * Stride;
        const uint64_t Model = At<uint64_t>(Img, E + 32);
        const std::string Name = ModelAt(Model);
        if (Name.empty()) continue;
        Maps::Instance In;
        In.Name = Prefix + std::to_string(K);
        In.Model = Name;
        float Q[4];
        for (int J = 0; J < 4; J++) Q[J] = At<float>(Img, E + J * 4);
        Maps::AxisFromQuat(Q, In.Axis);
        for (int J = 0; J < 3; J++) In.Origin[J] = At<float>(Img, E + 16 + J * 4);
        In.Destroyed = ModelAt(At<uint64_t>(Img, E + 40));
        Scene.DynamicInstances.push_back(In);
        Models.emplace(Name, Model);
    }
}

void Lights(ByteView Img, int64_t List, uint32_t Count, const LightFields& F, Maps::MapScene& Scene)
{
    Scene.LampUnit = F.Unit;
    for (uint32_t K = 0; List >= 0 && K < Count; K++)
    {
        const int64_t L = List + (int64_t)K * F.Size;
        const uint8_t Type = At<uint8_t>(Img, L + 64);
        if (Type != 1 && Type != 2 && Type != 4) continue;
        Maps::Light Out;
        Out.Kind = Type == 1 ? Maps::Light::Type::Sun : Type == 2 ? Maps::Light::Type::Spot : Maps::Light::Type::Point;
        for (int J = 0; J < 3; J++)
        {
            Out.Origin[J] = At<float>(Img, L + F.Origin + J * 4);
            Out.Dir[J] = At<float>(Img, L + F.Dir + J * 4) * (F.DirShines ? -1.0f : 1.0f);
            Out.Color[J] = At<float>(Img, L + F.Color + J * 4);
        }
        if (F.GivenAt >= 0)
            if (const float D = At<float>(Img, L + F.GivenAt); D > 0.0f) Out.GivenAt = D;
        Out.CosHalfFovOuter = At<float>(Img, L + F.CosHalfFov);
        Out.Radius = At<float>(Img, L + F.Radius);
        // the feather: the part of the cone (0..1) the light fades over, from an inner cone of
        // (1 - feather) times the outer one's angle (as Blender's spot blend)
        const float Feather = F.Feather >= 0 ? At<float>(Img, L + F.Feather) : -1.0f;
        if (Out.Kind == Maps::Light::Type::Spot && Feather >= 0.0f && Feather <= 1.0f)
            Out.CosHalfFovInner = std::cos(Out.OuterHalfAngle() * (1.0f - Feather));
        if (F.Falloff >= 0 && F.GivenAt >= 0 && Out.Kind != Maps::Light::Type::Sun)
        {
            const float CutOn = At<float>(Img, L + F.Falloff), Reach = Out.Radius - CutOn;
            if (Reach > 0.0f)
            {
                Out.HasFalloff = true;
                Out.Attenuation = Out.GivenAt * Out.GivenAt;
                Out.Falloff[0] = CutOn, Out.Falloff[1] = Out.Radius;
                for (int J = 2; J < 4; J++) Out.Falloff[J] = CutOn + (Reach * At<float>(Img, L + F.Falloff + ((int64_t)J * 4)));
            }
        }
        if (F.Superellipse >= 0 && Out.Kind == Maps::Light::Type::Spot)
        {
            // a circle's inner edge: the mean of the inner width and height
            const float Inner = (At<float>(Img, L + F.Superellipse) + At<float>(Img, L + F.Superellipse + 8)) / 2.0f;
            if (Inner >= 0.0f && Inner <= 1.0f)
                Out.CosHalfFovInner = std::cos(std::atan(Inner * std::tan(Out.OuterHalfAngle()))), Out.InnerFromShape = true;
        }
        const uint32_t Quality = F.ShadowQuality >= 0 ? At<uint32_t>(Img, L + F.ShadowQuality) : 0;
        if (Quality == 1) Out.Shadows = 0;
        else if (Quality == 3) Out.Shadows = 1;   // the only two values mp_sector's 254 lights hold
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[light] %u type %u radius %g cos %g feather %g shadow quality %u\n", K, Type, Out.Radius,
                         Out.CosHalfFovOuter, Feather, Quality);
        Scene.Lights.push_back(Out);
    }
}

void SunFromLights(Maps::MapScene& Scene)
{
    Maps::SunFromLights(Scene);
}

std::string EntityText(ByteView Img, int64_t Array, uint64_t Count, const std::function<int64_t(uint64_t)>& Off,
                       const std::function<std::string(uint64_t)>& String, const std::function<std::string(uint64_t)>& HashName,
                       EntityCounts& N, const std::function<std::string(uint64_t Entity, int32_t ModelIndex)>& Model)
{
    constexpr int64_t EntSize = 0x30, KvpSize = 0x20;
    std::string S;
    char Buf[96];
    for (uint64_t E = 0; Array >= 0 && E < Count; E++)
    {
        const int64_t En = Array + (int64_t)E * EntSize;
        const int64_t Pairs = Off(At<uint64_t>(Img, En + 8));
        const uint32_t Pc = At<uint32_t>(Img, En);
        S += "{\n";
        bool HasModel = false;
        for (uint32_t K = 0; Pairs >= 0 && K < Pc; K++)
        {
            const int64_t P = Pairs + (int64_t)K * KvpSize;
            const std::string Key = String(At<uint64_t>(Img, P));
            HasModel |= Key == "model";
            N.Keys++;
            N.KeysNamed += !Key.empty();
            std::string Value;
            switch (At<int16_t>(Img, P + 0x18))
            {
            case 2: Value = String(At<uint64_t>(Img, P + 8)); break;
            case 3:
                std::snprintf(Buf, sizeof(Buf), "%g %g %g", At<float>(Img, P + 8), At<float>(Img, P + 12), At<float>(Img, P + 16));
                Value = Buf;
                break;
            case 4:
            {
                N.Hashes++;
                const uint64_t Hash = At<uint64_t>(Img, P + 8) & 0x0FFFFFFFFFFFFFFFull;
                Value = HashName(Hash);
                if (!Value.empty()) N.HashesNamed++;
                else
                {
                    std::snprintf(Buf, sizeof(Buf), "#%llx", (unsigned long long)Hash);
                    Value = Buf;
                }
                break;
            }
            case 5: std::snprintf(Buf, sizeof(Buf), "%g", At<float>(Img, P + 8)); Value = Buf; break;
            case 6: Value = std::to_string(At<uint32_t>(Img, P + 8)); break;
            default: break;
            }
            S += "\"" + Key + "\" \"" + Value + "\"\n";
        }
        if (Model && !HasModel)
            if (const std::string M = Model(E, At<int32_t>(Img, En + 0x10)); !M.empty()) S += "\"model\" \"" + M + "\"\n";
        S += "}\n";
    }
    return S;
}
}

std::unordered_set<uint32_t> Treyarch::UndrawnSurfaces(const Maps::WorldLayout& L, const std::function<bool(uint64_t)>& Drawn)
{
    std::unordered_set<uint32_t> Out;
    std::map<uint64_t, bool> Known;   // by the material's address
    for (uint32_t S = 0; L.Surfaces >= 0 && S < L.SurfaceCount; S++)
    {
        const auto [It, New] = Known.try_emplace(ExportNaming::At<uint64_t>(*L.Image, L.Surfaces + ((int64_t)S * L.SurfaceSize) + L.Material), true);
        if (New) It->second = Drawn(It->first);
        if (!It->second) Out.insert(S);
    }
    return Out;
}

void Treyarch::SetDecalLayer(Maps::WorldSurface& S, uint8_t Sort)
{
    static const char* const Layers[] = { "Debris (top)", "Damage - New", "Paper", "Water", "Snow", "Ice", "Foliage", "Grass", "Mud", "Sand", "Gravel",
                                          "Dirt", "Signage - New", "Carpet", "Grunge", "Damage - Old", "Signage - Old", "Plaster", "Concrete", "Brick",
                                          "Rock", "Asphalt (bottom)" };
    if (!Sort) return;
    const size_t Layer = (std::min)((size_t)Sort - 1, std::size(Layers) - 1);
    S.DecalLayer = Layers[Layer], S.LayersUnder = (uint8_t)(std::size(Layers) - 1 - Layer);
}

void Treyarch::SourceDecals(ByteView Img, const Maps::WorldLayout& L, std::vector<Maps::WorldSurface>& Out)
{
    if (L.Surfaces < 0) return;
    Out.resize(L.SurfaceCount);
    for (uint32_t S = 0; S < L.SurfaceCount; S++)
    {
        const int64_t At0 = L.Surfaces + ((int64_t)S * L.SurfaceSize);
        const uint8_t Flags = ExportNaming::At<uint8_t>(Img, At0 + 0x54), Sort = ExportNaming::At<uint8_t>(Img, At0 + 0x58);
        const bool Decal = Sort || ((Flags & 0x18) == 0x10 && ExportNaming::At<uint8_t>(Img, At0 + 0x55) == 2);
        using Kind = Maps::WorldSurface::Kind;
        Out[S].Was = Decal ? Kind::Decal : (Flags & 0x18) == 0x18 ? Kind::BrushFace : Kind::Patch;
        Out[S].Collides = !Decal;
        SetDecalLayer(Out[S], Sort);
    }
}

size_t Treyarch::PlaceBrushModels(Maps::MapScene& Scene)
{
    std::vector<Maps::Entity> Ents;
    if (Scene.MapEnts.empty() || !Maps::ParseEntities(Scene.MapEnts, Ents)) return 0;
    std::set<std::string> Volumes;
    for (const auto& E : Ents)
    {
        const auto Class = E.find("classname"), Model = E.find("model");
        if (Class != E.end() && Class->second == "volume_weathergrime" && Model != E.end() && Model->second.starts_with('*'))
            Volumes.insert("brushmodel_" + Model->second.substr(1));
    }
    std::erase_if(Scene.Objects, [&](const Maps::Mesh& Object) { return Volumes.contains(Object.Name); });
    return Maps::PlaceBrushModels(Scene, Ents).size();
}

void Treyarch::ExportMapEnts(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& Zone, const std::string& Text)
{
    std::vector<Maps::Entity> Parsed;
    if (Text.empty()) return;
    if (!Maps::ParseEntities(Text, Parsed))
    {
        T.Fail(Zone, DiskGame::Kind::MapEnts, Zone, "entity text not parsed");
        return;
    }
    std::vector<IwctxReaders::MapEntity> Entities;
    for (const auto& E : Parsed) Entities.emplace_back(E.begin(), E.end());
    IwctxReaders::ExportMapEnts(C, T, Zone, Entities);
}
