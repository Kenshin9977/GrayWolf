#include "stdafx.h"

#include "PackedZones.h"

#include "CdnObjects.h"
#include "ExportNaming.h"
#include "Siren.h"
#include "XSUBCache.h"

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
    // An .xsub's object table (version 23: 20-byte entries {key, stored size << 1 | framed, offset >> 7,
    // size}, as XSUBCache reads it), or a CDN package's (a *_cdn.xpak of type 4, the same entries at
    // offset 0: only the CDN holds them), read once per process
    struct Entry
    {
        uint64_t Offset = 0;
        uint32_t Stored = 0, Size = 0;
        bool Framed = false;
    };
    struct Table
    {
        std::string File;
        uint16_t Version = 0;
        std::vector<uint64_t> Order;
        std::unordered_map<uint64_t, Entry> Objects;
    };

    std::shared_ptr<const Table> TableOf(const fs::path& Xsub, std::string& Error, bool Cdn = false)
    {
        static std::mutex Lock;
        static std::map<std::string, std::shared_ptr<const Table>> Read;
        const std::string Key = ExportNaming::Lower(Xsub.string());
        {
            const std::lock_guard<std::mutex> G(Lock);
            if (const auto It = Read.find(Key); It != Read.end()) return It->second;
        }
        std::ifstream In(Xsub, std::ios::binary);
        // the header: magic "KAPI" at 0, version u16 6, type u64 0x10 (3: the objects), the table's
        // count and offset at 0x7a0 and 0x7a8 (XSUBCache's BOCWXSubHeader)
        uint8_t Head[0x7c0] = {};
        if (!In || !In.read(reinterpret_cast<char*>(Head), sizeof(Head)))
        {
            Error = "cannot read " + Xsub.string();
            return nullptr;
        }
        uint32_t Magic;
        uint16_t Version;
        uint64_t Type;
        int64_t Count, At;
        std::memcpy(&Magic, Head, 4);
        std::memcpy(&Version, Head + 6, 2);
        std::memcpy(&Type, Head + 0x10, 8);
        std::memcpy(&Count, Head + 0x7a0, 8);
        std::memcpy(&At, Head + 0x7a8, 8);
        if (Magic != 0x4950414b || Version < 23 || Type != (Cdn ? 4u : 3u) || Count <= 0 || Count >= (1 << 24) || At <= 0)
        {
            Error = Xsub.string() + (Cdn ? ": not a version-23 index of CDN objects" : ": not a version-23 package of objects");
            return nullptr;
        }
        std::vector<uint8_t> Raw((size_t)Count * 20);
        In.seekg(At);
        if (!In.read(reinterpret_cast<char*>(Raw.data()), (std::streamsize)Raw.size()))
        {
            Error = Xsub.string() + ": its object table is cut short";
            return nullptr;
        }
        auto T = std::make_shared<Table>();
        T->File = Xsub.string();
        T->Version = Version;
        T->Order.reserve((size_t)Count);
        for (size_t I = 0; I < (size_t)Count; I++)
        {
            uint64_t K;
            uint32_t Packed, Offset, Size;
            std::memcpy(&K, Raw.data() + I * 20, 8);
            std::memcpy(&Packed, Raw.data() + I * 20 + 8, 4);
            std::memcpy(&Offset, Raw.data() + I * 20 + 12, 4);
            std::memcpy(&Size, Raw.data() + I * 20 + 16, 4);
            if (Size == 0 || (Packed >> 1) == 0 || (Cdn && Offset != 0) || !T->Objects.emplace(K, Entry{ (uint64_t)Offset << 7, Packed >> 1, Size, (Packed & 1) != 0 }).second)
                continue;
            T->Order.push_back(K);
        }
        const std::lock_guard<std::mutex> G(Lock);
        return Read.emplace(Key, std::move(T)).first->second;
    }

    // <dir>\<stem>-00000.xsub, -00001... beside the package
    std::vector<fs::path> XsubsOf(const fs::path& Package)
    {
        std::vector<fs::path> Out;
        std::error_code Ec;
        for (int N = 0; N < 1000; N++)
        {
            const fs::path X = Package.parent_path() / std::format("{}-{:05}.xsub", Package.stem().string(), N);
            if (!fs::is_regular_file(X, Ec)) break;
            Out.push_back(X);
        }
        return Out;
    }

    // A package only the game's CDN holds the objects of: <name>_cdn.xpak (Steam) or
    // <name>_cdn_stub.xpak (Xbox), no .xsub beside it
    bool CdnPackage(const fs::path& Package)
    {
        const std::string Name = ExportNaming::Lower(Package.filename().string());
        if (!Name.ends_with("_cdn.xpak") && !Name.ends_with("_cdn_stub.xpak")) return false;
        // (asked for each listed zone: once per package)
        static std::mutex Lock;
        static std::map<std::string, bool> Known;
        const std::string Key = ExportNaming::Lower(Package.string());
        {
            const std::lock_guard<std::mutex> G(Lock);
            if (const auto It = Known.find(Key); It != Known.end()) return It->second;
        }
        std::error_code Ec;
        const bool Cdn = fs::is_regular_file(Package, Ec) && XsubsOf(Package).empty();
        const std::lock_guard<std::mutex> G(Lock);
        return Known[Key] = Cdn;
    }

    std::mutex NotDownloadedLock;
    std::set<uint64_t> NotDownloadedKeys;

    // A packed object's stored bytes made the fast file and handed to its container
    bool Decode(const std::string& Path, const std::string& Package, uint64_t Key, std::vector<uint8_t> Stored, bool Framed, uint32_t Size,
                ZoneBytes& Zone, std::string& Error)
    {
        std::vector<uint8_t> File;
        if (!Framed)
            File = std::move(Stored);
        else if (!XSUBCache::DecodeObject(Stored, Key, Size, File))
        {
            Error = std::format("{}: object {:016x} does not decode", Package, Key);
            return false;
        }
        if (File.size() < 12)
        {
            Error = std::format("object {:016x} is no fast file", Key);
            return false;
        }
        // the object is the whole fast file: its container decodes it in memory, the game's
        // Oodle found from the package's folder
        Siren::AddSearchDir(fs::path(Package).parent_path().wstring());
        const std::string Magic(reinterpret_cast<const char*>(File.data()), 8);
        uint32_t Version;
        std::memcpy(&Version, File.data() + 8, 4);
        if (!wolff::HasFastFileContainer(Magic, Version))
        {
            Error = std::format("object {:016x} is no fast file a container reads", Key);
            return false;
        }
        return wolff::DecodeRegisteredFastFile(Magic, Version, Path, File, Zone, Error);
    }

    // A zone only the game's CDN holds: GrayWolf's kept copy, else downloaded when the CDN setting
    // allows it (CdnObjects), from <base>/<version>/tr/<the exe's folder>/<key>_<stored>_<framed>
    bool ReadFromCdn(const std::string& Path, const std::string& Package, uint64_t Key, ZoneBytes& Zone, std::string& Error)
    {
        const auto T = TableOf(Package, Error, true);
        if (!T) return false;
        const auto It = T->Objects.find(Key);
        if (It == T->Objects.end())
        {
            Error = std::format("no object {:016x} in {}", Key, Package);
            return false;
        }
        const Entry& E = It->second;
        const std::string Name = fs::path(Path).stem().string();
        const auto Refused = [&](const std::string& Why) {
            {
                const std::lock_guard<std::mutex> G(NotDownloadedLock);
                NotDownloadedKeys.insert(Key);
            }
            Error = Name + " is only on the game's CDN and needs a download: " + Why;
            return false;
        };
        if (CdnObjects::Offline()) return Refused("GRAYWOLF_OFFLINE_IMAGES=1 turns the CDN off");
        const fs::path Folder = fs::path(Package).parent_path();
        const std::string Base = CdnObjects::BaseOf(Folder);
        if (!CdnObjects::IsKept(Base, Key) && !CdnObjects::Allowed())
            return Refused("--cdn-images (or the setting cdn_images=on; the GUI asks once) downloads it");
        const std::string Dir = CdnObjects::TransientDirOf(Folder);
        if (Dir.empty())
        {
            Error = Name + " is only on the game's CDN, and the game's exe names no CDN folder for it";
            return false;
        }
        const auto Whole = [&](const std::vector<uint8_t>& Stored) {
            return Stored.size() == E.Stored && Stored.size() >= 8 && (E.Framed || std::memcmp(Stored.data(), "IWff", 4) == 0);
        };
        auto Stored = CdnObjects::Fetch(Base, std::format("/{}/tr/{}/{:016x}_{:08x}_{}", T->Version, Dir, Key, E.Stored, E.Framed ? 1 : 0), Key, Whole);
        if (!Stored)
        {
            Error = Name + " is only on the game's CDN and its download failed (" + Base + ")";
            return false;
        }
        return Decode(Path, Package, Key, std::move(*Stored), E.Framed, E.Size, Zone, Error);
    }
}

namespace PackedZones
{
    std::string Path(const std::string& Package, uint64_t Key, const std::string& Name)
    {
        return (fs::path(Package) / std::format("{:016x}", Key) / (Name + ".ff")).string();
    }

    bool Of(const std::string& Path, std::string& Package, uint64_t& Key)
    {
        const fs::path P(Path);
        const fs::path KeyDir = P.parent_path();
        const std::string K = KeyDir.filename().string();
        if (K.size() != 16 || K.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
        const fs::path Pkg = KeyDir.parent_path();
        if (ExportNaming::Lower(Pkg.extension().string()) != ".xpak") return false;
        std::error_code Ec;
        if (!fs::is_regular_file(Pkg, Ec)) return false;
        Package = Pkg.string();
        Key = std::stoull(K, nullptr, 16);
        return true;
    }

    bool Is(const std::string& Path)
    {
        std::string Package;
        uint64_t Key;
        return Of(Path, Package, Key);
    }

    bool Objects(const std::string& Package, std::vector<Object>& Out, std::string& Error)
    {
        const auto Xsubs = XsubsOf(Package);
        if (Xsubs.empty() && CdnPackage(Package))
        {
            const auto T = TableOf(Package, Error, true);
            if (!T) return false;
            for (const uint64_t K : T->Order) Out.push_back({ K, T->Objects.at(K).Size });
            return true;
        }
        if (Xsubs.empty())
        {
            Error = "no .xsub beside " + Package;
            return false;
        }
        for (const auto& X : Xsubs)
        {
            const auto T = TableOf(X, Error);
            if (!T) return false;
            for (const uint64_t K : T->Order) Out.push_back({ K, T->Objects.at(K).Size });
        }
        return true;
    }

    bool Read(const std::string& Path, ZoneBytes& Zone, std::string& Error)
    {
        std::string Package;
        uint64_t Key = 0;
        if (!Of(Path, Package, Key)) return FastFile::Decompress(Path, Zone, Error);
        Zone.clear();
        for (const auto& X : XsubsOf(Package))
        {
            const auto T = TableOf(X, Error);
            if (!T) return false;
            const auto It = T->Objects.find(Key);
            if (It == T->Objects.end()) continue;
            const Entry& E = It->second;
            std::vector<uint8_t> Stored(E.Stored);
            {
                std::ifstream In(X, std::ios::binary);
                In.seekg((std::streamoff)E.Offset);
                if (!In || !In.read(reinterpret_cast<char*>(Stored.data()), (std::streamsize)Stored.size()))
                {
                    Error = std::format("{}: object {:016x} is cut short", X.string(), Key);
                    return false;
                }
            }
            return Decode(Path, Package, Key, std::move(Stored), E.Framed, E.Size, Zone, Error);
        }
        if (CdnPackage(Package)) return ReadFromCdn(Path, Package, Key, Zone, Error);
        if (Error.empty()) Error = std::format("no object {:016x} in {}'s .xsub", Key, Package);
        return false;
    }

    bool OnCdn(const std::string& Path)
    {
        std::string Package;
        uint64_t Key;
        return Of(Path, Package, Key) && CdnPackage(Package);
    }

    bool ListedOnCdn(const std::string& Install, const std::string& Name)
    {
        const fs::path Folder = (fs::path(Install) / Name).parent_path();
        return Listed(Install, Name) && CdnPackage(Folder);
    }

    size_t NotDownloaded()
    {
        const std::lock_guard<std::mutex> G(NotDownloadedLock);
        return NotDownloadedKeys.size();
    }

    bool Listed(const std::string& Install, const std::string& Name)
    {
        static std::mutex Lock;
        static std::map<std::string, bool> Folders;
        const fs::path Folder = (fs::path(Install) / Name).parent_path();
        if (ExportNaming::Lower(Folder.extension().string()) != ".xpak") return false;
        const std::string Key = ExportNaming::Lower(Folder.string());
        {
            const std::lock_guard<std::mutex> G(Lock);
            if (const auto It = Folders.find(Key); It != Folders.end()) return It->second;
        }
        std::error_code Ec;
        const bool File = fs::is_regular_file(Folder, Ec);
        const std::lock_guard<std::mutex> G(Lock);
        Folders[Key] = File;
        return File;
    }
}
