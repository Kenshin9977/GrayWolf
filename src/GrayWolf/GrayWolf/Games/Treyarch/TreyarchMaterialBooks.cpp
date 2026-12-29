#include "stdafx.h"

#include "Games/Treyarch/TreyarchMaterialBooks.h"

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "GameReaders.h"
#include "MemoryBudget.h"
#include "ZonekitZone.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>

namespace Treyarch
{
namespace
{
    namespace fs = std::filesystem;
    using ExportNaming::At;

    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // asset name hashes are 60-bit
    constexpr uint32_t MaxConstants = 0x4000;

    // a fast file's size and its update patch's
    std::pair<uint64_t, uint64_t> FileSizes(const std::string& Ff)
    {
        std::error_code Ec;
        const fs::path Fd = fs::path(Ff).replace_extension(".fd");
        return { fs::file_size(Ff, Ec), fs::exists(Fd, Ec) ? fs::file_size(Fd, Ec) : 0 };
    }

    // the zone's materials that hold images; the first one of a name gives them
    MaterialBook ReadBook(const CommonZone& Z, const MaterialLayout& L)
    {
        const ByteView Zone = Z.Bytes;
        const std::unordered_map<int64_t, int64_t> Link(Z.Links.begin(), Z.Links.end());
        MaterialBook Book;
        for (const int64_t Pos : Z.Held)
        {
            const auto Table = Link.find(Pos + L.Images);
            const uint8_t Count = At<uint8_t>(Zone, Pos + L.ImageCount);
            if (Table == Link.end() || Count == 0) continue;
            const auto [It, New] = Book.try_emplace(At<uint64_t>(Zone, Pos) & HashMask);
            if (New) It->second.NoDraw = GameReaders::NoDrawGameFlags(At<uint32_t>(Zone, Pos + L.GameFlags));
            if (New) It->second.LiesOnOthers = At<uint8_t>(Zone, Pos + L.DrawRegion) == DecalRegion;
            for (int64_t K = 0; New && K < Count; K++)
            {
                const int64_t Record = Table->second + L.ImageStride * K;
                const auto Image = Link.find(Record);
                const uint64_t Hash = Image == Link.end() ? 0 : At<uint64_t>(Zone, Image->second + L.ImageHash) & HashMask;
                if (Hash != 0) It->second.Images.emplace_back(Hash, At<uint32_t>(Zone, Record + L.ImageSemantic));
            }
        }
        std::erase_if(Book, [](const auto& M) { return M.second.Images.empty(); });
        for (const int64_t Pos : Z.Held)
        {
            const auto Entry = Book.find(At<uint64_t>(Zone, Pos) & HashMask);
            if (Entry == Book.end() || Entry->second.Techset != 0) continue;
            if (const auto Ts = Link.find(Pos + L.Techset); Ts != Link.end()) Entry->second.Techset = At<uint64_t>(Zone, Ts->second) & HashMask;
            const uint64_t Size = At<uint64_t>(Zone, Pos + L.ConstantsSize);
            const auto Data = Link.find(Pos + L.Constants);
            if (Data != Link.end() && Size > 0 && Size <= MaxConstants && Data->second + (int64_t)Size <= (int64_t)Zone.size())
                Entry->second.Constants.assign(Zone.begin() + Data->second, Zone.begin() + Data->second + (int64_t)Size);
            const auto Instance = L.Instance ? Link.find(Pos + L.Instance) : Link.end();
            const auto Held = Instance == Link.end() ? Link.end() : Link.find(Instance->second);
            if (Held == Link.end()) continue;
            const int64_t Bytes = 4 * (int64_t)At<uint32_t>(Zone, Instance->second + L.InstanceDwords);
            if (Bytes > 0 && Bytes <= MaxConstants && Held->second + Bytes <= (int64_t)Zone.size())
                Entry->second.Instance.assign(Zone.begin() + Held->second, Zone.begin() + Held->second + Bytes);
        }
        return Book;
    }

    bool LoadBook(const std::string& Path, MaterialBook& Book)
    {
        std::ifstream In(Path, std::ios::binary);
        uint64_t Count = 0;
        if (!In.read(reinterpret_cast<char*>(&Count), 8)) return false;
        for (uint64_t K = 0; K < Count; K++)
        {
            uint64_t Hash = 0;
            uint32_t N = 0;
            if (!In.read(reinterpret_cast<char*>(&Hash), 8) || !In.read(reinterpret_cast<char*>(&N), 4)) return false;
            auto& M = Book[Hash];
            M.Images.resize(N);
            for (auto& [Image, Semantic] : M.Images)
                if (!In.read(reinterpret_cast<char*>(&Image), 8) || !In.read(reinterpret_cast<char*>(&Semantic), 4)) return false;
            uint8_t Flags = 0;   // 1 never drawn, 2 lies on others
            if (!In.read(reinterpret_cast<char*>(&M.Techset), 8) || !In.read(reinterpret_cast<char*>(&Flags), 1)) return false;
            M.NoDraw = (Flags & 1) != 0, M.LiesOnOthers = (Flags & 2) != 0;
            for (auto* Block : { &M.Constants, &M.Instance })
            {
                uint32_t Bytes = 0;
                if (!In.read(reinterpret_cast<char*>(&Bytes), 4) || Bytes > MaxConstants) return false;
                Block->resize(Bytes);
                if (Bytes && !In.read(reinterpret_cast<char*>(Block->data()), Bytes)) return false;
            }
        }
        return true;
    }

    void SaveBook(const std::string& Path, const MaterialBook& Book)
    {
        const std::string Temp = Path + ".tmp";
        {
            std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
            const uint64_t Count = Book.size();
            Out.write(reinterpret_cast<const char*>(&Count), 8);
            for (const auto& [Hash, M] : Book)
            {
                const uint32_t N = static_cast<uint32_t>(M.Images.size());
                Out.write(reinterpret_cast<const char*>(&Hash), 8);
                Out.write(reinterpret_cast<const char*>(&N), 4);
                for (const auto& [Image, Semantic] : M.Images)
                {
                    Out.write(reinterpret_cast<const char*>(&Image), 8);
                    Out.write(reinterpret_cast<const char*>(&Semantic), 4);
                }
                const uint8_t Flags = (uint8_t)((M.NoDraw ? 1 : 0) | (M.LiesOnOthers ? 2 : 0));
                Out.write(reinterpret_cast<const char*>(&M.Techset), 8);
                Out.write(reinterpret_cast<const char*>(&Flags), 1);
                for (const auto* Block : { &M.Constants, &M.Instance })
                {
                    const uint32_t Bytes = static_cast<uint32_t>(Block->size());
                    Out.write(reinterpret_cast<const char*>(&Bytes), 4);
                    if (Bytes) Out.write(reinterpret_cast<const char*>(Block->data()), Bytes);
                }
            }
            if (!Out) return;
        }
        std::error_code Ec;
        fs::rename(Temp, Path, Ec);
    }
}

bool ReadCommonZone(const std::string& Ff, const char* Profile, const std::set<std::string>& Types, bool DerefAssetPointers, bool CheckMemory,
                    CommonZone& Out, std::string& Error)
{
    if (CheckMemory)
    {
        // its bytes and its walk: about 4 times its files (Black Ops 4's core_common: 307 MB with its
        // patch, 651 MB decompressed)
        const auto [Size, Patch] = FileSizes(Ff);
        Error = MemoryBudget::CheckFits(4 * (Size + Patch), fs::path(Ff).stem().string());
        if (!Error.empty()) return false;
    }
    if (!FastFile::DecompressLatest(Ff, Out.Bytes, Error)) return false;
    const auto* Loaded = ExportWriters::ZoneProfile(Profile, Error);
    if (Loaded == nullptr) return false;
    const ZoneTables::ZoneResult R = ZoneTables::WalkZone(Out.Bytes, Loaded->Tables, Loaded->Profile.TypeNames, Loaded->Profile.Rules, true);
    if (R.ParseFailed)
    {
        Error = R.Why;
        return false;
    }
    for (const auto& I : R.Instances)
    {
        if (!Types.count(R.OwnerNames[I.Owner])) continue;
        Out.Assets.push_back(I.Pos);
        if (I.EndRead > I.FirstRead) Out.Held.push_back(I.Pos);
    }
    Out.Links = ResolveLinks(R, Loaded->Profile.Rules, DerefAssetPointers, Out.Bytes).Links;
    return true;
}

std::string BookFile(const std::string& Ff, const char* Profile, const std::string& BookDir, const char* Kind, std::string& Error)
{
    const ExportWriters::LoadedProfile* Loaded = ExportWriters::ZoneProfile(Profile, Error);
    if (Loaded == nullptr) return {};
    std::error_code Ec;
    fs::create_directories(BookDir, Ec);
    const auto [Size, Patch] = FileSizes(Ff);
    return (fs::path(BookDir) / (fs::path(Ff).stem().string() + "_" + ProfileKey(*Loaded) + "_" + std::to_string(Size * 31 + Patch) + Kind)).string();
}

std::shared_ptr<const MaterialBook> BookOf(const MaterialLayout& L, const std::string& Ff, const std::string& BookDir,
                                           bool CheckMemory, std::string& Error)
{
    static std::mutex Lock;
    static std::map<std::string, std::shared_ptr<const MaterialBook>> Kept;   // by book file
    const std::string File = BookFile(Ff, L.Profile, BookDir, ".v5.book", Error);
    if (File.empty()) return nullptr;
    std::lock_guard<std::mutex> Guard(Lock);
    if (const auto It = Kept.find(File); It != Kept.end()) return It->second;
    auto Book = std::make_shared<MaterialBook>();
    if (!LoadBook(File, *Book))
    {
        CommonZone Zone;
        std::set<std::string> Types = { "material" };
        if (!L.InlineType.empty()) Types.insert(L.InlineType);
        if (!ReadCommonZone(Ff, L.Profile, Types, L.DerefAssetPointers, CheckMemory, Zone, Error)) return nullptr;
        *Book = ReadBook(Zone, L);
        SaveBook(File, *Book);
    }
    Kept[File] = Book;
    return Book;
}

bool MaterialsElsewhere::Find(uint64_t Material, MaterialElsewhere& Out)
{
    if (NotBooked.count(Material)) return false;
    for (size_t I = 0;; I++)
    {
        if (I == Books.size())
        {
            auto More = Next ? Next() : nullptr;
            if (More == nullptr) break;
            Books.push_back(std::move(More));
        }
        if (const auto It = Books[I]->find(Material); It != Books[I]->end())
        {
            Out = It->second;
            Booked.insert(Material);
            return true;
        }
    }
    NotBooked.insert(Material);
    return false;
}

void MaterialsElsewhere::Measure(DiskGame::Totals& T, const std::string& Zone, const std::function<std::string(uint64_t)>& Name) const
{
    if (!Booked.empty()) T.Counters["materials_from_common"] += Booked.size();
    if (NotBooked.empty()) return;
    T.Counters["materials_in_no_common_zone"] += NotBooked.size();
    if (Books.empty()) return;   // the zone read alone: they were looked for nowhere
    // a pointer the zone leaves null (the distance models merged from several, cltp/*) has no name to give
    const size_t Named = NotBooked.size() - NotBooked.count(0);
    if (Named != NotBooked.size()) T.Warnings.push_back(Zone + ": meshes the zone gives no material, written as xmaterial_0, without texture");
    if (Named == 0) return;
    constexpr size_t Shown = 10;
    std::string List;
    size_t N = 0;
    for (const uint64_t Hash : NotBooked)
    {
        if (Hash == 0) continue;
        if (N++ == Shown) break;
        const std::string Known = Name(Hash);
        List += (List.empty() ? "" : ", ") + (Known.empty() ? std::format("xmaterial_{:x}", Hash) : Known);
    }
    T.Warnings.push_back(std::format("{}: {} {} no image in the zone nor in the common ones, written without texture: {}{}", Zone, Named,
                                     Named == 1 ? "material has" : "materials have", List, Named > Shown ? "..." : ""));
}
}
