#include "stdafx.h"

#include "Bo4Meshes.h"

#include "CoDAssets.h"
#include "DBGameAssets.h"
#include "ExportNaming.h"

#include <cstddef>
#include <cstring>

namespace
{
    using ExportNaming::At;

    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;

    // the mesh info an xmodelmesh points to (table f2e35770, 0x200 bytes): its vertex buffer at
    // 0x20 (u32 size 0x28) when bit 0 of its status is clear, its blend shapes' {name string,
    // index} pairs at 0x1f0 (u32 count 0x1e0)
    constexpr int64_t InfoSize = 0x200, InfoBuffer = 0x20, InfoBufferSize = 0x28, InfoShapeCount = 0x1e0, InfoShapes = 0x1f0;
    constexpr int64_t ShapeSize = 8;
}

bool Bo4Meshes::IsHeader(ByteView Zone, int64_t Pos)
{
    return At<uint8_t>(Zone, Pos + (int64_t)offsetof(BO4XModelLod, NumSurfs)) == 0 && At<uint64_t>(Zone, Pos + (int64_t)offsetof(BO4XModelLod, XModelMeshPtr)) == 0;
}

uint64_t Bo4Meshes::NameAt(ByteView Zone, int64_t Pos)
{
    return At<uint64_t>(Zone, Pos) & HashMask;
}

void Bo4Meshes::Take(ByteView Zone, const Bo4DiskExport::ZoneAssets& Assets, uint64_t Origin, std::set<uint64_t>& Wanted)
{
    if (Base == 0) Base = Origin;
    const std::unordered_map<int64_t, int64_t> Links(Assets.Links.begin(), Assets.Links.end());
    const auto Target = [&](int64_t Field) {
        const auto It = Links.find(Field);
        return It == Links.end() ? (int64_t)-1 : It->second;
    };
    // a copy of the zone's bytes, 16-byte aligned; its offset in Bytes, -1 when the zone has not got them
    const auto Copy = [&](int64_t Pos, uint64_t Size) {
        if (Pos < 0 || (uint64_t)Pos > Zone.size() || Size > Zone.size() - (uint64_t)Pos) return (int64_t)-1;
        Bytes.resize((Bytes.size() + 15) & ~(size_t)15);
        const int64_t To = (int64_t)Bytes.size();
        Bytes.insert(Bytes.end(), Zone.begin() + (ptrdiff_t)Pos, Zone.begin() + (ptrdiff_t)(Pos + (int64_t)Size));
        return To;
    };
    const auto Point = [&](int64_t Field, int64_t To) {
        const uint64_t Address = To < 0 ? 0 : Base + (uint64_t)To;
        std::memcpy(Bytes.data() + Field, &Address, sizeof(Address));
    };
    const std::vector<std::string>* Names = nullptr;   // the zone's string table, read for the first blend shape
    for (const auto& [Type, Pos] : Assets.Roots)
    {
        if (Type != "xmodelmesh" || IsHeader(Zone, Pos) || !Wanted.count(NameAt(Zone, Pos))) continue;
        const int64_t Info = Target(Pos + (int64_t)offsetof(BO4XModelLod, XModelMeshPtr));
        const uint32_t Surfaces = At<uint8_t>(Zone, Pos + (int64_t)offsetof(BO4XModelLod, NumSurfs));
        const int64_t SurfacesTo = Copy(Target(Pos + (int64_t)offsetof(BO4XModelLod, XSurfacePtr)), Surfaces * sizeof(BO4XModelSurface));
        const int64_t InfoTo = Copy(Info, (uint64_t)InfoSize);
        const int64_t LodTo = Copy(Pos, sizeof(BO4XModelLod));
        if (SurfacesTo < 0 || InfoTo < 0 || LodTo < 0) continue;
        Point(LodTo + (int64_t)offsetof(BO4XModelLod, XSurfacePtr), SurfacesTo);
        Point(LodTo + (int64_t)offsetof(BO4XModelLod, XModelMeshPtr), InfoTo);
        // the vertex buffer when the zone holds it; else it is read from the packages by the LOD's key
        Point(InfoTo + InfoBuffer, (At<uint8_t>(Zone, Info) & 1) != 0 ? -1 : Copy(Target(Info + InfoBuffer), At<uint32_t>(Zone, Info + InfoBufferSize)));
        const uint32_t Shapes = At<uint32_t>(Zone, Info + InfoShapeCount);
        const int64_t ShapesTo = Shapes == 0 ? -1 : Copy(Target(Info + InfoShapes), (uint64_t)Shapes * ShapeSize);
        Point(InfoTo + InfoShapes, ShapesTo);
        for (uint32_t K = 0; ShapesTo >= 0 && K < Shapes; K++)
        {
            if (Names == nullptr) Names = &Bo4DiskExport::ZoneStringTable(Zone);
            uint8_t* Shape = Bytes.data() + ShapesTo + K * ShapeSize;
            uint32_t Name = 0;
            std::memcpy(&Name, Shape, sizeof(Name));
            const uint32_t Here = Bo4DiskExport::BesideString | (uint32_t)Strings.size();
            Strings.push_back(Name < Names->size() ? (*Names)[Name] : std::string());
            std::memcpy(Shape, &Here, sizeof(Here));
        }
        Taken[NameAt(Zone, Pos)] = Base + (uint64_t)LodTo;
        Wanted.erase(NameAt(Zone, Pos));
    }
}

uint64_t Bo4Meshes::Find(uint64_t Name) const
{
    const auto It = Taken.find(Name);
    return It == Taken.end() ? 0 : It->second;
}

void Bo4Meshes::Serve() const
{
    if (Taken.empty()) return;
    CoDAssets::GameInstance->SetVirtual(Bytes.data(), Bytes.size(), Base);
    Bo4DiskExport::ServeBesideStrings(&Strings);
}
