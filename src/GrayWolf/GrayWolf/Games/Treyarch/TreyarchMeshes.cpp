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
#include <fstream>
#include <optional>

namespace Treyarch
{
namespace
{
    namespace fs = std::filesystem;
    using ExportNaming::At;

    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // asset name hashes are 60-bit
    constexpr int64_t ShapeSize = 8;
    constexpr uint64_t BookMagic = 0x314B4F4F4253454Dull;   // "MESBOOK1"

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
            std::string Error;
            if (!TakeFrom(Ff, U, Wanted, Error)) U.Fail(fs::path(Ff).stem().string(), Error);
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

bool MeshesElsewhere::Read(ByteView Zone, int64_t Pos, const std::unordered_map<int64_t, int64_t>& Links, const User& U, Strings& Names, Mesh& Out) const
{
    if (IsHeader(Zone, Pos)) return false;
    const auto Target = [&](int64_t Field) {
        const auto It = Links.find(Field);
        return It == Links.end() ? (int64_t)-1 : It->second;
    };
    // a copy of the zone's bytes; its offset in Out.Bytes, -1 when the zone has not got them
    const auto Copy = [&](int64_t From, uint64_t Size) {
        if (From < 0 || (uint64_t)From > Zone.size() || Size > Zone.size() - (uint64_t)From) return (int64_t)-1;
        Out.Bytes.resize((Out.Bytes.size() + 15) & ~(size_t)15);
        const int64_t To = (int64_t)Out.Bytes.size();
        Out.Bytes.insert(Out.Bytes.end(), Zone.begin() + (ptrdiff_t)From, Zone.begin() + (ptrdiff_t)(From + (int64_t)Size));
        return To;
    };
    Out = Mesh{};
    Out.Name = NameAt(Zone, Pos);
    const int64_t Info = Target(Pos + L.Info);
    Out.Surfaces = Copy(Target(Pos + L.Surfaces), At<uint8_t>(Zone, Pos + L.SurfaceCount) * (uint64_t)L.SurfaceSize);
    Out.Info = Copy(Info, (uint64_t)L.InfoSize);
    Out.Lod = Copy(Pos, (uint64_t)L.LodSize);
    if (Out.Surfaces < 0 || Out.Info < 0 || Out.Lod < 0) return false;
    // the vertex buffer when the zone holds it; else it is read from the packages by the LOD's key
    if ((At<uint8_t>(Zone, Info) & 1) == 0) Out.Buffer = Copy(Target(Info + L.Buffer), At<uint32_t>(Zone, Info + L.BufferSize));
    const uint64_t Shapes = (uint64_t)At<uint32_t>(Zone, Info + L.ShapeCount) + (L.ShapeCount2 < 0 ? 0 : At<uint32_t>(Zone, Info + L.ShapeCount2));
    if (Shapes == 0) return true;
    Out.Shapes = Copy(Target(Info + L.Shapes), Shapes * ShapeSize);
    if (L.ShapeData >= 0) Out.ShapeData = Copy(Target(Info + L.ShapeData), Shapes * ShapeSize);
    for (uint64_t K = 0; Out.Shapes >= 0 && K < Shapes; K++)
    {
        if (!Names) Names = U.StringTable(Zone);
        uint32_t Name = 0;
        std::memcpy(&Name, Out.Bytes.data() + Out.Shapes + (int64_t)K * ShapeSize, sizeof(Name));
        Out.ShapeNames.push_back(Name < Names->size() ? (*Names)[Name] : std::string());
    }
    return true;
}

void MeshesElsewhere::Keep(const Mesh& M, const User& U)
{
    Bytes.resize((Bytes.size() + 15) & ~(size_t)15);
    const int64_t From = (int64_t)Bytes.size();
    Bytes.insert(Bytes.end(), M.Bytes.begin(), M.Bytes.end());
    const auto Point = [&](int64_t Field, int64_t To) {
        const uint64_t Address = To < 0 ? 0 : Base + (uint64_t)(From + To);
        std::memcpy(Bytes.data() + From + Field, &Address, sizeof(Address));
    };
    Point(M.Lod + L.Surfaces, M.Surfaces);
    Point(M.Lod + L.Info, M.Info);
    Point(M.Info + L.Buffer, M.Buffer);
    Point(M.Info + L.Shapes, M.Shapes);
    if (L.ShapeData >= 0) Point(M.Info + L.ShapeData, M.ShapeData);
    if (L.ShapeNames >= 0) Point(M.Info + L.ShapeNames, -1);
    for (size_t K = 0; K < M.ShapeNames.size(); K++)
    {
        const uint32_t Here = U.Intern(M.ShapeNames[K]);
        std::memcpy(Bytes.data() + From + M.Shapes + (int64_t)K * ShapeSize, &Here, sizeof(Here));
    }
    Taken[M.Name] = Base + (uint64_t)(From + M.Lod);
}

// A book: each mesh (its name hash, where its pieces are, its bytes, its shapes' names), then the
// {name hash, offset} of each in the zone's order, then where that list starts, its count and BookMagic
bool MeshesElsewhere::TakeFromBook(const std::string& Book, const User& U, std::set<uint64_t>& Wanted)
{
    std::ifstream In(Book, std::ios::binary | std::ios::ate);
    if (!In) return false;
    const uint64_t Size = (uint64_t)In.tellg();
    const auto Get = [&](void* To, uint64_t N) { return N <= Size && (N == 0 || (bool)In.read(static_cast<char*>(To), (std::streamsize)N)); };
    uint64_t Tail[3] = {};
    if (Size < sizeof(Tail)) return false;
    In.seekg((std::streamoff)(Size - sizeof(Tail)));
    if (!Get(Tail, sizeof(Tail)) || Tail[2] != BookMagic || Tail[0] > Size || Tail[1] > (Size - Tail[0]) / 16) return false;
    std::vector<uint64_t> List((size_t)Tail[1] * 2);
    In.seekg((std::streamoff)Tail[0]);
    if (!Get(List.data(), Tail[1] * 16)) return false;
    std::vector<Mesh> Found;
    for (size_t I = 0; I < List.size(); I += 2)
    {
        if (!Wanted.count(List[I])) continue;
        Mesh M;
        int64_t Places[6] = {};
        uint64_t Held = 0, Shapes = 0;
        In.seekg((std::streamoff)List[I + 1]);
        if (!Get(&M.Name, 8) || M.Name != List[I] || !Get(Places, sizeof(Places)) || !Get(&Held, 8) || Held > Size) return false;
        M.Surfaces = Places[0], M.Info = Places[1], M.Lod = Places[2], M.Buffer = Places[3], M.Shapes = Places[4], M.ShapeData = Places[5];
        M.Bytes.resize((size_t)Held);
        if (!Get(M.Bytes.data(), Held) || !Get(&Shapes, 8) || Shapes > Size / 8) return false;
        for (uint64_t K = 0; K < Shapes; K++)
        {
            uint64_t Length = 0;
            if (!Get(&Length, 8) || Length > Size) return false;
            M.ShapeNames.emplace_back((size_t)Length, ' ');
            if (!Get(M.ShapeNames.back().data(), Length)) return false;
        }
        Found.push_back(std::move(M));
    }
    for (const Mesh& M : Found)
    {
        Keep(M, U);
        Wanted.erase(M.Name);
    }
    return true;
}

bool MeshesElsewhere::TakeFrom(const std::string& Ff, const User& U, std::set<uint64_t>& Wanted, std::string& Error)
{
    const std::string Book = BookFile(Ff, U.Profile, U.BookDir, ".v1.meshes", Error);
    if (Book.empty()) return false;
    if (TakeFromBook(Book, U, Wanted)) return true;
    CommonZone Common;
    if (!ReadCommonZone(Ff, U.Profile, { "xmodelmesh" }, U.DerefAssetPointers, true, Common, Error)) return false;
    const ByteView Zone = Common.Bytes;
    const std::unordered_map<int64_t, int64_t> Links(Common.Links.begin(), Common.Links.end());
    // written under a name of this process's own: exports side by side may write the same one
    const std::string Temp = Book + "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
    const auto Put = [&Out](const void* From, uint64_t N) { Out.write(static_cast<const char*>(From), (std::streamsize)N); };
    std::vector<uint64_t> List;
    std::set<uint64_t> Seen;
    Strings Names;
    for (const int64_t Pos : Common.Assets)
    {
        Mesh M;
        if (Seen.count(NameAt(Zone, Pos)) || !Read(Zone, Pos, Links, U, Names, M)) continue;   // the first one of a name gives it
        Seen.insert(M.Name);
        List.push_back(M.Name);
        List.push_back((uint64_t)Out.tellp());
        const int64_t Places[6] = { M.Surfaces, M.Info, M.Lod, M.Buffer, M.Shapes, M.ShapeData };
        const uint64_t Held = M.Bytes.size(), Shapes = M.ShapeNames.size();
        Put(&M.Name, 8), Put(Places, sizeof(Places)), Put(&Held, 8), Put(M.Bytes.data(), Held), Put(&Shapes, 8);
        for (const std::string& Text : M.ShapeNames)
        {
            const uint64_t Length = Text.size();
            Put(&Length, 8), Put(Text.data(), Length);
        }
        if (!Wanted.count(M.Name)) continue;
        Keep(M, U);
        Wanted.erase(M.Name);
    }
    const uint64_t Tail[3] = { (uint64_t)Out.tellp(), List.size() / 2, BookMagic };
    Put(List.data(), List.size() * 8), Put(Tail, sizeof(Tail));
    Out.close();
    // not kept without the zone's strings (no cipher table yet): its shapes' names would stay empty
    std::error_code Ec;
    if (!Out || (Names && Names->empty())) fs::remove(Temp, Ec);
    else if (fs::rename(Temp, Book, Ec); Ec) fs::remove(Temp, Ec);
    return true;
}

void MeshesElsewhere::Serve() const
{
    if (!Taken.empty()) CoDAssets::GameInstance->SetVirtual(Bytes.data(), Bytes.size(), Base);
}
}
