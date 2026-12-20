#include "stdafx.h"

#include "Games/Treyarch/TreyarchMeshes.h"
#include "Games/Treyarch/TreyarchMaterialBooks.h"

#include "CoDAssets.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "ZonekitZone.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <optional>

namespace Treyarch
{
namespace
{
    namespace fs = std::filesystem;
    using ExportNaming::At;

    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // asset name hashes are 60-bit
    constexpr int64_t ShapeSize = 8;

    uint64_t NameAt(ByteView Zone, int64_t Pos) { return At<uint64_t>(Zone, Pos) & HashMask; }

}

bool MeshesElsewhere::IsHeader(ByteView Zone, int64_t Pos) const
{
    return At<uint8_t>(Zone, Pos + L.SurfaceCount) == 0 && At<uint64_t>(Zone, Pos + L.Info) == 0;
}

std::pair<size_t, size_t> MeshesElsewhere::Load(const User& U)
{
    std::vector<std::pair<int64_t, uint64_t>> Fields;   // a model's LOD pointer -> the mesh's name hash
    std::set<uint64_t> Wanted;
    for (const int64_t Model : U.Models)
    {
        const uint32_t Lods = std::min<uint32_t>(At<uint16_t>(U.Image, Model + L.ModelLodCount), 8);
        for (uint32_t I = 0; I < Lods; I++)
        {
            const int64_t Field = Model + L.ModelLods + 8 * (int64_t)I;
            const uint64_t Address = At<uint64_t>(U.Image, Field);
            if (Address < U.Origin || Address - U.Origin >= U.Image.size()) continue;
            const int64_t Lod = (int64_t)(Address - U.Origin);
            if (!IsHeader(U.Image, Lod)) continue;
            const uint64_t Mesh = NameAt(U.Image, Lod);
            Fields.emplace_back(Field, Mesh);
            if (!Taken.count(Mesh) && !Nowhere.count(Mesh)) Wanted.insert(Mesh);
        }
    }
    const size_t Asked = Wanted.size();
    if (!Wanted.empty())
    {
        // above the zone's image, 16 MB aligned
        if (Base == 0) Base = (U.Origin + U.Image.size() + 0x1ffffff) & ~0xffffffull;
        for (const std::string& Ff : U.CommonZones())
        {
            if (Wanted.empty()) break;
            CommonZone Common;
            std::string Error;
            if (ReadCommonZone(Ff, U.Profile, { "xmodelmesh" }, U.DerefAssetPointers, true, Common, Error)) Take(Common.Bytes, Common.Assets, Common.Links, U, Wanted);
            else U.Fail(fs::path(Ff).stem().string(), Error);
        }
        // the zone's strings again (a common zone's may have been read), and the meshes
        U.ServeAgain();
    }
    for (const auto& [Field, Mesh] : Fields)
        if (const auto It = Taken.find(Mesh); It != Taken.end()) U.Poke((uint64_t)Field, It->second);
    const size_t Missing = Wanted.size();
    Nowhere.merge(Wanted);
    return { Asked, Missing };
}

void MeshesElsewhere::Take(ByteView Zone, const std::vector<int64_t>& Meshes, const std::vector<std::pair<int64_t, int64_t>>& Links,
                           const User& U, std::set<uint64_t>& Wanted)
{
    const std::unordered_map<int64_t, int64_t> Targets(Links.begin(), Links.end());
    const auto Target = [&](int64_t Field) {
        const auto It = Targets.find(Field);
        return It == Targets.end() ? (int64_t)-1 : It->second;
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
    std::optional<std::vector<std::string>> Names;   // the zone's string table, read for the first blend shape
    for (const int64_t Pos : Meshes)
    {
        if (IsHeader(Zone, Pos) || !Wanted.count(NameAt(Zone, Pos))) continue;
        const int64_t Info = Target(Pos + L.Info);
        const uint32_t Surfaces = At<uint8_t>(Zone, Pos + L.SurfaceCount);
        const int64_t SurfacesTo = Copy(Target(Pos + L.Surfaces), Surfaces * (uint64_t)L.SurfaceSize);
        const int64_t InfoTo = Copy(Info, (uint64_t)L.InfoSize);
        const int64_t LodTo = Copy(Pos, (uint64_t)L.LodSize);
        if (SurfacesTo < 0 || InfoTo < 0 || LodTo < 0) continue;
        Point(LodTo + L.Surfaces, SurfacesTo);
        Point(LodTo + L.Info, InfoTo);
        // the vertex buffer when the zone holds it; else it is read from the packages by the LOD's key
        Point(InfoTo + L.Buffer, (At<uint8_t>(Zone, Info) & 1) != 0 ? -1 : Copy(Target(Info + L.Buffer), At<uint32_t>(Zone, Info + L.BufferSize)));
        const uint64_t Shapes = (uint64_t)At<uint32_t>(Zone, Info + L.ShapeCount) + (L.ShapeCount2 < 0 ? 0 : At<uint32_t>(Zone, Info + L.ShapeCount2));
        const int64_t ShapesTo = Shapes == 0 ? -1 : Copy(Target(Info + L.Shapes), Shapes * ShapeSize);
        Point(InfoTo + L.Shapes, ShapesTo);
        if (L.ShapeData >= 0) Point(InfoTo + L.ShapeData, Shapes == 0 ? -1 : Copy(Target(Info + L.ShapeData), Shapes * ShapeSize));
        if (L.ShapeNames >= 0) Point(InfoTo + L.ShapeNames, -1);
        for (uint64_t K = 0; ShapesTo >= 0 && K < Shapes; K++)
        {
            if (!Names) Names = U.StringTable(Zone);
            uint8_t* Shape = Bytes.data() + ShapesTo + K * ShapeSize;
            uint32_t Name = 0;
            std::memcpy(&Name, Shape, sizeof(Name));
            const uint32_t Here = U.Intern(Name < Names->size() ? (*Names)[Name] : std::string());
            std::memcpy(Shape, &Here, sizeof(Here));
        }
        Taken[NameAt(Zone, Pos)] = Base + (uint64_t)LodTo;
        Wanted.erase(NameAt(Zone, Pos));
    }
}

void MeshesElsewhere::Serve() const
{
    if (!Taken.empty()) CoDAssets::GameInstance->SetVirtual(Bytes.data(), Bytes.size(), Base);
}
}
