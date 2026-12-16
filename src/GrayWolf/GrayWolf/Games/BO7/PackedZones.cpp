#include "stdafx.h"

// The zones a title on Black Ops 7's engine keeps inside its packages (Spec::PackedPackages):
// Modern Warfare 4's cosmetic zones (mp_bd_ bodies, mp_hd_ heads, mp_vh_ arms, mp_av_/mp_aw_ weapon
// and attachment view and world models, mp_av_cos_ charms...) are whole fast files, objects of its
// *_tr.xpak (their bytes in <package>-00000.xsub), not .ff files. Listed as <package>\<name>.ff,
// opened from the package in memory (PackedZones.h), indexed as any zone. The names: the game's
// streaminginfo asset (global_stream_mp's for the multiplayer's, global_stream_cfwd_mp's for
// Warzone's) holds a 0x28-byte record per zone, {u64 object key, u64 (0 for most), u64 the name's asset hash
// (FNV-1a 64, IwctxReaders::AssetHash), u16[3], u16 the fast file's kind, u64}, the names themselves
// further on in the zone: a key is named by the string of its hash (5 475 of common26_tr's 5 475,
// 13 887 of wz26_tr's 13 918). graywolf-tools docs/games/MW4/packed-zones.md.

#include "DiskGame.h"
#include "ExportNaming.h"
#include "FastFile.h"
#include "PackedZones.h"
#include "Games/BO7/BO7Family.h"
#include "Games/IW/IwctxReaders.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;
using ExportNaming::Lower;

namespace
{
    // '*' any run, '?' one character, no case
    bool Fits(const char* P, const char* N)
    {
        for (; *P; P++, N++)
        {
            if (*P == '*')
            {
                for (const char* At = N;; At++)
                {
                    if (Fits(P + 1, At)) return true;
                    if (!*At) return false;
                }
            }
            if (!*N || (*P != '?' && std::tolower((unsigned char)*P) != std::tolower((unsigned char)*N))) return false;
        }
        return !*N;
    }

    std::string Slashes(std::string S)
    {
        std::replace(S.begin(), S.end(), '/', '\\');
        return Lower(S);
    }

    // a file's size and write time, "" when it is not there
    std::string Stat(const fs::path& P)
    {
        std::error_code Ec;
        const auto Size = fs::file_size(P, Ec);
        if (Ec) return std::string();
        const auto When = fs::last_write_time(P, Ec);
        return Ec ? std::string() : std::to_string(Size) + " " + std::to_string(When.time_since_epoch().count());
    }

    // the files of a folder matching Pattern, sorted
    std::vector<fs::path> FilesIn(const fs::path& Folder, const std::string& Pattern)
    {
        std::vector<fs::path> Out;
        std::error_code Ec;
        for (auto It = fs::directory_iterator(Folder, fs::directory_options::skip_permission_denied, Ec); !Ec && It != fs::directory_iterator();
             It.increment(Ec))
            if (Fits(Pattern.c_str(), It->path().filename().string().c_str()) && It->is_regular_file(Ec)) Out.push_back(It->path());
        std::sort(Out.begin(), Out.end());
        return Out;
    }

    constexpr int Format = 2;

    // Names the objects of Keys from a zone's streaminginfo records (above); Named: key -> name
    void NameFrom(std::span<const uint8_t> Z, const std::unordered_map<uint64_t, size_t>& Keys, std::unordered_map<uint64_t, std::string>& Named)
    {
        std::unordered_map<uint64_t, std::vector<uint64_t>> Wanted;   // name hash -> keys
        for (size_t Off = 0; Off + 0x20 <= Z.size(); Off++)
        {
            // (the second u64 is 0 for most, not all: 16 136 of wz26_tr_cdn's records hold a value
            // there; the kind's low byte, 9 to 19, sorts out the offsets first)
            if (Z[Off + 0x1e] < 9 || Z[Off + 0x1e] > 19) continue;
            uint64_t Key, Hash;
            std::memcpy(&Key, Z.data() + Off, 8);
            if (Key == 0 || !Keys.count(Key) || Named.count(Key)) continue;
            std::memcpy(&Hash, Z.data() + Off + 0x10, 8);
            if ((Hash &= 0x7FFFFFFFFFFFFFFFull) != 0) Wanted[Hash].push_back(Key);
        }
        if (Wanted.empty()) return;
        // every NUL-ended run of 3 to 255 printable characters, hashed
        size_t Start = 0;
        for (size_t I = 0; I < Z.size(); I++)
        {
            const uint8_t C = Z[I];
            if (C > 0x20 && C < 0x7f) continue;
            if (C == 0 && I - Start >= 3 && I - Start <= 255)
            {
                const std::string Name(reinterpret_cast<const char*>(Z.data() + Start), I - Start);
                if (const auto It = Wanted.find(IwctxReaders::AssetHash(Name)); It != Wanted.end())
                {
                    for (const uint64_t K : It->second) Named.emplace(K, Name);
                    Wanted.erase(It);
                    if (Wanted.empty()) return;
                }
            }
            Start = I + 1;
        }
    }
}

std::string BO7Family::PackedZone::Listed() const
{
    return (fs::path(Package) / (Name + ".ff")).string();
}

std::shared_ptr<const BO7Family::PackedZoneList> BO7Family::Game::PackedZones(const std::string& Install, const DiskGame::ExportOptions& Options) const
{
    if (S.PackedPackages.empty() || Install.empty()) return nullptr;
    // (asked once per zone while the index resolves them: kept five minutes as the files' stamp is)
    static std::mutex Lock;
    static std::map<std::string, std::pair<std::chrono::steady_clock::time_point, std::shared_ptr<const PackedZoneList>>> Recent;
    const std::string File = DiskGame::KeptFile(*this, Options, Install, ".packed");
    const auto Now = std::chrono::steady_clock::now();
    const std::lock_guard<std::mutex> G(Lock);
    if (const auto It = Recent.find(File); It != Recent.end() && Now - It->second.first < std::chrono::minutes(5)) return It->second.second;

    // the title's folder (cod26) in the HQ root, or the install itself when it is that folder
    std::error_code Ec;
    const fs::path Root = HqRoot(Install, S.Folder);
    const bool Hq = fs::is_directory(Root / S.Folder, Ec);
    const fs::path Title = Hq ? Root / S.Folder : fs::path(Install);
    std::vector<fs::path> Packages;
    for (const auto& P : S.PackedPackages)
    {
        fs::path In = fs::path(P).parent_path();
        if (!Hq && !In.empty() && Lower(In.string()) != Lower(S.Folder)) continue;
        In = Hq ? Root / In : Title;
        for (const auto& F : FilesIn(In, fs::path(P).filename().string()))
        {
            // its .xsub beside it, or a package only the CDN holds (its index alone: PackedZones.h)
            const std::string Name = Lower(F.filename().string());
            const bool Cdn = Name.ends_with("_cdn.xpak") || Name.ends_with("_cdn_stub.xpak");
            if (std::find(Packages.begin(), Packages.end(), F) == Packages.end() &&
                (Cdn || fs::is_regular_file(F.parent_path() / (F.stem().string() + "-00000.xsub"), Ec)))
                Packages.push_back(F);
        }
    }
    std::vector<fs::path> Namers;
    for (const auto& N : S.PackedNamers)
        for (const auto& F : FilesIn(Title, N + ".ff"))
            if (std::find(Namers.begin(), Namers.end(), F) == Namers.end()) Namers.push_back(F);

    // what the names were read from: the packages' object tables, the naming zones and their patches
    std::string KeyText = "greyhound-packed-zones " + std::to_string(Format) + "\n" + Lower(fs::absolute(Install).string()) + "\n";
    for (const auto& P : Packages)
        KeyText += "package " + Lower(P.lexically_relative(Install).string()) + " " + Stat(P) + " " + Stat(P.parent_path() / (P.stem().string() + "-00000.xsub")) + "\n";
    for (const auto& N : Namers) KeyText += "names " + Lower(N.filename().string()) + " " + Stat(N) + " " + Stat(fs::path(N).replace_extension(".fp")) + "\n";
    const std::string Key = ExportNaming::Hex16(ExportNaming::Fnv1a(KeyText));

    auto Out = std::make_shared<PackedZoneList>();
    bool Read = false;
    {
        std::ifstream In(File, std::ios::binary);
        std::string Line;
        if (In && std::getline(In, Line) && Line == "greyhound-packed-zones " + std::to_string(Format) && std::getline(In, Line) && Line == "key " + Key)
        {
            Read = true;
            while (std::getline(In, Line))
            {
                const size_t A = Line.find('\t'), B = A == std::string::npos ? A : Line.find('\t', A + 1);
                if (B == std::string::npos) continue;
                Out->Zones.push_back({ Line.substr(0, A), std::stoull(Line.substr(A + 1, B - A - 1), nullptr, 16), Line.substr(B + 1) });
            }
        }
    }
    if (!Read && !Packages.empty())
    {
        // every package's objects, then the names the zones give them
        std::unordered_map<uint64_t, size_t> Keys;
        std::vector<std::pair<size_t, uint64_t>> Objects;   // (package, key)
        for (size_t P = 0; P < Packages.size(); P++)
        {
            std::vector<::PackedZones::Object> Of;
            std::string Why;
            if (!::PackedZones::Objects(Packages[P].string(), Of, Why)) continue;
            for (const auto& O : Of)
                if (Keys.emplace(O.Key, Objects.size()).second) Objects.push_back({ P, O.Key });
        }
        std::unordered_map<uint64_t, std::string> Named;
        for (const auto& N : Namers)
        {
            ZoneBytes Z;
            std::string Why;
            if (FastFile::Decompress(N.string(), Z, Why)) NameFrom(std::span<const uint8_t>(Z.data(), Z.size()), Keys, Named);
        }
        for (const auto& [P, K] : Objects)
        {
            const auto It = Named.find(K);
            Out->Zones.push_back({ Packages[P].lexically_relative(Install).string(), K, It != Named.end() ? It->second : std::format("zone_{:016x}", K) });
        }
        // by package, then name
        std::stable_sort(Out->Zones.begin(), Out->Zones.end(), [&](const PackedZone& A, const PackedZone& B) {
            if (A.Package != B.Package)
            {
                const auto Rank = [&](const std::string& Rel) {
                    for (size_t P = 0; P < Packages.size(); P++)
                        if (Packages[P].lexically_relative(Install).string() == Rel) return P;
                    return Packages.size();
                };
                return Rank(A.Package) < Rank(B.Package);
            }
            return A.Name < B.Name;
        });
        std::ofstream O(File + ".tmp", std::ios::binary | std::ios::trunc);
        O << "greyhound-packed-zones " << Format << "\nkey " << Key << "\n";
        for (const auto& Z : Out->Zones) O << Z.Package << "\t" << std::format("{:016x}", Z.Key) << "\t" << Z.Name << "\n";
        O.close();
        if (O) fs::rename(File + ".tmp", File, Ec);
    }
    // a name twice in a package (none seen): the later one with its key
    for (size_t Z = 0; Z < Out->Zones.size(); Z++)
    {
        auto& P = Out->Zones[Z];
        if (!Out->ByListed.emplace(Slashes(P.Listed()), Z).second)
        {
            P.Name += std::format("_{:016x}", P.Key);
            Out->ByListed.emplace(Slashes(P.Listed()), Z);
        }
        Out->ByName.emplace(Lower(P.Name), Z);
    }
    Recent[File] = { Now, Out };
    return Out;
}

bool BO7Family::Game::ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const DiskGame::ExportOptions& Options,
                                   std::vector<std::string>& Out, std::string& Error) const
{
    const auto Packed = PackedZones(Install, Options);
    if (!Packed || Packed->Zones.empty()) return IDiskGame::ResolveZones(Install, Names, Options, Out, Error);
    // each name's packed zone, else IDiskGame's path for it
    std::vector<std::string> Others;
    std::vector<const PackedZone*> Of(Names.size(), nullptr);
    for (size_t N = 0; N < Names.size(); N++)
    {
        const std::string L = Slashes(Names[N]);
        if (const auto It = Packed->ByListed.find(L); It != Packed->ByListed.end())
            Of[N] = &Packed->Zones[It->second];
        else if (L.find('\\') == std::string::npos)
            if (const auto At = Packed->ByName.find(L.ends_with(".ff") ? L.substr(0, L.size() - 3) : L); At != Packed->ByName.end())
                Of[N] = &Packed->Zones[At->second];
        if (Of[N] == nullptr) Others.push_back(Names[N]);
    }
    std::vector<std::string> Paths;
    if (!Others.empty() && !IDiskGame::ResolveZones(Install, Others, Options, Paths, Error)) return false;
    size_t Next = 0;
    for (size_t N = 0; N < Names.size(); N++)
        if (Of[N] != nullptr) Out.push_back(::PackedZones::Path((fs::path(Install) / Of[N]->Package).string(), Of[N]->Key, Of[N]->Name));
        else if (Next < Paths.size()) Out.push_back(Paths[Next++]);
    if (Out.empty()) Error = "no zone picked";
    return !Out.empty();
}

bool BO7Family::Game::IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                                   std::string& Error) const
{
    if (!IDiskGame::IndexedZones(Install, Options, Names, Error)) return false;
    // (indexing them would download them all: Warzone's 46 066, about 2 GB)
    std::erase_if(Names, [&](const std::string& N) { return ::PackedZones::ListedOnCdn(Install, N); });
    return true;
}

namespace
{
    // The packed zones named after the model they hold, mp_<kind>_<model>_tr: weapon and attachment
    // view (av) and world (aw) models, bodies (bd), heads (hd), arms (vh, vl), ww, wv. Not mp_em_
    // (emotes) nor mp_ex_ (executions): animations. Checked on wz26_tr's and common26_tr's 19 364
    // zones the index reads: every model name the rule gives (or its first characters, cut) is one
    // its zone defines, but 4 mp_em_.
    constexpr const char* ModelZones[] = { "mp_av_", "mp_aw_", "mp_bd_", "mp_hd_", "mp_vh_", "mp_vl_", "mp_ww_", "mp_wv_" };
    // a zone's name keeps 48 characters of the model's (57 with mp_av_ and _tr), and _01, _02...
    // after them when two cut names were the same
    constexpr size_t NameKept = 48;

    // The model a packed zone's name gives ("" for a zone of another kind), Cut when it is only
    // the model's first characters. A camo or variant model, <variant>_<base model>, is named
    // <variant>__<base model>: sat_vm_pi_atlas_bar_traitor__sat_vm_pi_atlas_bar_tr holds
    // sat_vm_pi_atlas_bar_traitor_sat_vm_pi_atlas_bar.
    std::string ModelOfZone(const std::string& Zone, bool& Cut, std::string* Variant = nullptr, std::string* Base = nullptr)
    {
        const std::string N = Lower(Zone);
        Cut = false;
        if (N.size() < 10 || !N.ends_with("_tr")) return std::string();
        if (std::none_of(std::begin(ModelZones), std::end(ModelZones), [&](const char* P) { return N.starts_with(P); })) return std::string();
        std::string Body = N.substr(6, N.size() - 9);
        if (Body.size() == NameKept + 3 && Body[NameKept] == '_' && std::isdigit((unsigned char)Body[NameKept + 1]) &&
            std::isdigit((unsigned char)Body[NameKept + 2]))
            Body.resize(NameKept);
        Cut = Body.size() >= NameKept;
        std::string Model = Body;
        if (const size_t Twice = Body.find("__"); Twice != std::string::npos && Twice > 0)
        {
            Model.erase(Twice, 1);
            if (Variant) *Variant = Body.substr(0, Twice);
            if (Base) *Base = Body.substr(Twice + 2);
        }
        return Model;
    }

    // The one name of Known starting with Prefix, "" for none or several
    std::string OnlyOneWith(const std::set<std::string>& Known, const std::string& Prefix)
    {
        if (Prefix.empty()) return std::string();
        auto It = Known.lower_bound(Prefix);
        if (It == Known.end() || !It->starts_with(Prefix)) return std::string();
        const std::string& One = *It;
        return ++It != Known.end() && It->starts_with(Prefix) ? std::string() : One;
    }
}

std::vector<DiskGame::CdnAsset> BO7Family::Game::AssetsOnCdn(const std::string& Install, const DiskGame::ExportOptions& Options,
                                                             const std::set<std::string>& Models) const
{
    std::vector<DiskGame::CdnAsset> Out;
    const auto Packed = PackedZones(Install, Options);
    if (!Packed) return Out;
    // the CDN packages' zones and each one's size (the package's index)
    std::map<std::string, std::unordered_map<uint64_t, uint32_t>> Sizes;
    std::vector<const PackedZone*> OnCdn;
    for (const auto& Z : Packed->Zones)
    {
        if (!::PackedZones::ListedOnCdn(Install, Z.Listed())) continue;
        OnCdn.push_back(&Z);
        if (Sizes.count(Z.Package)) continue;
        auto& Of = Sizes[Z.Package];
        std::vector<::PackedZones::Object> Objects;
        std::string Why;
        if (::PackedZones::Objects((fs::path(Install) / Z.Package).string(), Objects, Why))
            for (const auto& O : Objects) Of[O.Key] = O.Size;
    }
    // the whole names, the index's and those of the zones not cut, complete the cut ones when one alone fits
    std::set<std::string> Known = Models;
    for (const PackedZone* Z : OnCdn)
    {
        bool Cut;
        if (std::string M = ModelOfZone(Z->Name, Cut); !M.empty() && !Cut) Known.insert(std::move(M));
    }
    for (const PackedZone* Z : OnCdn)
    {
        bool Cut;
        std::string Variant, Base;
        std::string M = ModelOfZone(Z->Name, Cut, &Variant, &Base);
        if (M.empty()) continue;
        if (Cut)
        {
            std::string Whole = OnlyOneWith(Known, M);
            // a variant whose base model's name is cut: <variant>_<the one base model so named>
            if (Whole.empty() && !Variant.empty())
                if (const std::string B = OnlyOneWith(Known, Base); !B.empty()) Whole = Variant + "_" + B;
            if (!Whole.empty()) M = std::move(Whole), Cut = false;
        }
        const auto& Of = Sizes[Z->Package];
        const auto Size = Of.find(Z->Key);
        Out.push_back({ { DiskGame::Kind::Model, Cut ? M + "*" : M }, Z->Listed(), Size != Of.end() ? Size->second : 0u, Cut });
    }
    return Out;
}

std::string BO7Family::Game::InstallOfZone(const std::string& Zone) const
{
    std::string Package;
    uint64_t Key;
    if (::PackedZones::Of(Zone, Package, Key)) return fs::path(Package).parent_path().string();
    return IDiskGame::InstallOfZone(Zone);
}
