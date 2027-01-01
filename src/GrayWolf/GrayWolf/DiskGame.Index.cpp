#include "stdafx.h"

// DiskGame::ZoneIndex: where each asset of an install is defined, Wolff's install index
// (wolff/InstallIndex.h) of the zones this game's readers open. One file per game and install under
// <--cache>/index (or %TEMP%/greyhound_index), <game>_<install hash>.gwi, read in place. Built by
// Wolff's pool of workers (wolff::BuildZones), each zone opened by its reader here, resumable from a
// partial file beside it. The key hashes the format, the game, the install, the zone list and the
// reader's IndexKey (its tables): any change rebuilds the file. The text index of before (.idx) is
// read once and written as one. Its types are the kinds' names, a type's id the kind's value.

#include "DiskGame.h"
#include "StageClock.h"
#include "DiskGameSizes.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "Languages.h"
#include "Siren.h"
#include "Strings.h"

#include <Windows.h>
#include <winioctl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <unordered_map>
#include <string_view>
#include <thread>

namespace fs = std::filesystem;

namespace DiskGame
{
namespace
{
    // bumped when what a reader's Defines lists changes (its tables are in the key already); 3:
    // what each asset weighs (IDiskZone::Weighs)
    constexpr int Format = 3;
    // the format before weights: its index still tells an export where each asset is
    constexpr int Unweighed = 2;
    // the text index of before (InstallIndex::LoadText), read to be written as a kept file
    constexpr int TextFormat = 2;

    using ExportNaming::Fnv1a;
    using ExportNaming::Hex16;
    using ExportNaming::Lower;

    std::mutex& PackageLock()
    {
        return IndexPackageLock();
    }

    using Clock = std::chrono::steady_clock;
    double Since(Clock::time_point From, Clock::time_point To = Clock::now())
    {
        return std::chrono::duration<double>(To - From).count();
    }

    // What one zone's read took, stage by stage, in seconds (the build's report, BuildTimes): its
    // resolve (waiting for the package lock, then its work), its wait to be admitted (zone order,
    // the budget), its open (the reader's own steps: load, walk, links, session...), the string
    // cipher's take, the weights, a sound dry run, its parts, its close
    struct ZoneTimes
    {
        bool Read = false;
        unsigned Worker = 0;
        Clock::time_point Start{}, End{};
        double ResolveWait = 0, Resolve = 0, Admit = 0, Open = 0, Harvest = 0, Weigh = 0, SoundWait = 0, Sounds = 0, Parts = 0, Close = 0;
        bool SoundsRan = false, SoundsStopped = false;
        size_t SoundsHanded = 0;    // the sounds a dry run's WriteSound was handed, and their bytes
        uint64_t SoundBytes = 0;
        std::vector<std::pair<std::string, double>> Steps;
        uint64_t File = 0, Footprint = 0;
        size_t Assets = 0;
    };

    // A sound dry run's work, in bytes: its sounds' stored bytes, and DrySoundEach a sound (the
    // fixed cost of reading one object from the packages: 1.3 ms a sound against 10 ms a MB on
    // Cold War's CASC, 2026-11-11). A zone whose work is over DrySoundCap is not weighed: a count
    // of the zone's own data, so the same install gives the same index whatever the machine's load
    // (a time budget did not: a zone near it was weighed in one build and not in the next).
    // GRAYWOLF_INDEX_SOUND_CAP_MB overrides the cap (0: none), for measuring.
    constexpr uint64_t DrySoundEach = 128ull << 10;
    uint64_t DrySoundCap()
    {
        // (measured on Cold War, 2026-11-11, before its sounds came from their headers: 9 of its 540 zones over 384 MB,
        // fr_core_common 10.5 GB of work (73 651 sounds) and 107 s alone; the 531 others 86 s of dry runs)
        constexpr uint64_t Default = 384ull << 20;
        static const uint64_t Cap = [] {
            char Mb[32] = {};
            if (GetEnvironmentVariableA("GRAYWOLF_INDEX_SOUND_CAP_MB", Mb, sizeof(Mb)) == 0) return Default;
            const uint64_t V = std::strtoull(Mb, nullptr, 10);
            return V == 0 ? ~0ull : V << 20;
        }();
        return Cap;
    }

    // Its sounds with their weights, from a dry run of its sound kind that writes nothing: the
    // headers its reader tells (Context::OnSoundHeader), else the sounds it hands WriteSound (their
    // samples read to know them) while their work, counted as they come, is within DrySoundCap,
    // else none. A sound Out lists already gets the weight heard for it; the others are added.
    void WeighSounds(const IDiskZone& Zone, std::vector<std::pair<AssetId, Weight>>& Out, ZoneTimes* Times = nullptr)
    {
        const uint64_t Cap = DrySoundCap();
        if (!Zone.Supported().count(Kind::Sound)) return;
        if (Times) Times->SoundsRan = true;
        std::atomic<bool> Stop{ false };
        Context C;
        std::error_code Ec;
        C.OutRoot = (fs::temp_directory_path(Ec) / "greyhound_index" / ("weigh_" + std::to_string(GetCurrentProcessId()) + "_" +
                                                                         std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id())))).string();
        C.Kinds = { Kind::Sound };
        C.PullDependencies = false;
        C.Cancel = &Stop;
        std::vector<std::pair<AssetId, Weight>> Heard;
        C.OnSoundHeader = [&](const SoundHeader& H) { Heard.push_back({ { Kind::Sound, H.Name }, Sizes::SoundWeight(H) }); };
        const fs::path SoundDir = fs::path(C.OutRoot) / KindFolder(Kind::Sound);
        Totals T;
        size_t Handed = 0;
        uint64_t Bytes = 0;
        {
            const ExportWriters::DrySounds Dry([&](const ExportWriters::SoundSource& S, const fs::path& Path) {
                if (Stop.load()) return;
                Handed++;
                Bytes += S.Size;
                if (Bytes + Handed * DrySoundEach > Cap)
                {
                    Stop.store(true);
                    return;
                }
                const std::string Name = Path.lexically_relative(SoundDir).replace_extension().string();
                Heard.push_back({ { Kind::Sound, Name }, Sizes::SoundWeight(Sizes::HeaderOf(S, Name)) });
            });
            const auto Asked = Clock::now();
            const std::lock_guard<std::mutex> G(PackageLock());
            if (Times) Times->SoundWait = Since(Asked);
            Zone.Export(Kind::Sound, C, T);
        }
        fs::remove_all(C.OutRoot, Ec);
        if (Times)
        {
            Times->SoundsStopped = Stop.load();
            Times->SoundsHanded = Handed;
            Times->SoundBytes = Bytes;
        }
        if (Stop.load()) return;
        // (a name listed more than once, each)
        std::unordered_multimap<std::string, size_t> Listed;
        for (size_t I = 0; I < Out.size(); I++)
            if (Out[I].first.K == Kind::Sound) Listed.emplace(SoundNameKey(Out[I].first.Name), I);
        for (auto& [A, W] : Heard)
        {
            const auto [From, To] = Listed.equal_range(SoundNameKey(A.Name));
            for (auto It = From; It != To; ++It) Out[It->second].second = W;
            if (From == To) Out.push_back({ std::move(A), W });
        }
    }

    // Whether File is on a drive that seeks (a hard disk): zones loaded side by side from one make it
    // seek between them, slower than one at a time (Infinite Warfare on a hard disk, 2026-11-11: its
    // loads 515 s summed on 1 worker, 4 978 s on 8 workers; the build 953 s against 1 123 s)
    bool OnSpinningDisk(const std::string& File)
    {
        wchar_t Volume[MAX_PATH] = {};
        if (!GetVolumePathNameW(fs::absolute(File).wstring().c_str(), Volume, MAX_PATH)) return false;
        std::wstring Device = Volume;
        if (Device.size() < 2 || Device[1] != L':') return false;
        Device = L"\\\\.\\" + Device.substr(0, 2);
        const HANDLE H = CreateFileW(Device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (H == INVALID_HANDLE_VALUE) return false;
        STORAGE_PROPERTY_QUERY Query{};
        Query.PropertyId = StorageDeviceSeekPenaltyProperty;
        Query.QueryType = PropertyStandardQuery;
        DEVICE_SEEK_PENALTY_DESCRIPTOR Seek{};
        DWORD Got = 0;
        const bool Asked = DeviceIoControl(H, IOCTL_STORAGE_QUERY_PROPERTY, &Query, sizeof(Query), &Seek, sizeof(Seek), &Got, nullptr) && Got >= sizeof(Seek);
        CloseHandle(H);
        return Asked && Seek.IncursSeekPenalty;
    }

    // The part a zone's entry carries while it waits to be read again (IDiskZone::IndexAgain)
    constexpr const char* AgainPart = "#index_again";
    bool WaitsAgain(const wolff::IndexedZone& E)
    {
        return std::any_of(E.Parts.begin(), E.Parts.end(), [](const auto& P) { return P.first == AgainPart; });
    }

    // A zone's label asks (IDiskZone::Labels), kept as parts while the build runs (so a resumed
    // build's partial file keeps them), resolved once every zone is read and taken out of the
    // index: "#label" US kind US name US role US keys US zones US args US english ("1" or ""),
    // each list RS-separated
    constexpr char LabelPart[] = "#label";
    constexpr char Us = '\x1f', Rs = '\x1e';
    std::string Joined(const std::vector<std::string>& L)
    {
        std::string S;
        for (size_t I = 0; I < L.size(); I++) S += (I ? std::string(1, Rs) : std::string()) + L[I];
        return S;
    }
    std::vector<std::string> Split(const std::string& S, char By)
    {
        std::vector<std::string> Out;
        size_t From = 0;
        for (size_t At; (At = S.find(By, From)) != std::string::npos; From = At + 1) Out.push_back(S.substr(From, At - From));
        Out.push_back(S.substr(From));
        return Out;
    }
    std::string LabelPartOf(const IDiskZone::LabelAsk& A)
    {
        return std::string(LabelPart) + Us + std::to_string((int)A.Asset.K) + Us + A.Asset.Name + Us + A.Role + Us + Joined(A.Keys) + Us +
               Joined(A.Zones) + Us + Joined(A.Args) + Us + (A.English ? "1" : "");
    }
    bool IsLabelPart(const std::pair<std::string, uint64_t>& P) { return P.first.rfind(LabelPart, 0) == 0; }

    using LabelMap = std::map<std::pair<Kind, std::string>, std::map<std::string, std::string>>;

    // The label asks of the zones read, resolved: the language zones they name opened once each (the
    // install's text language, else English, else any), their strings looked up; the asks taken out
    // of the zones' parts
    LabelMap ResolveLabels(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const std::vector<std::string>& Names,
                           std::vector<wolff::IndexedZone>& Read, const std::function<void(const std::string&)>& Log)
    {
        LabelMap Out;
        struct Ask
        {
            size_t Zone;
            Kind K;
            std::string Name, Role;
            std::vector<std::string> Keys, Zones, Args;
            bool English = false;
        };
        std::vector<Ask> Asks;
        for (size_t Z = 0; Z < Read.size(); Z++)
        {
            for (const auto& P : Read[Z].Parts)
            {
                if (!IsLabelPart(P)) continue;
                const auto F = Split(P.first, Us);
                if (F.size() != 8) continue;
                const auto List = [](const std::string& S) { return S.empty() ? std::vector<std::string>() : Split(S, Rs); };
                Asks.push_back({ Z, (Kind)std::atoi(F[1].c_str()), F[2], F[3], List(F[4]), List(F[5]), List(F[6]), F[7] == "1" });
            }
            std::erase_if(Read[Z].Parts, IsLabelPart);
        }
        if (Asks.empty()) return Out;
        const auto Start = Clock::now();
        // the zones by folder and file name without extension, and the language each is of
        // (those a game leaves out of its index too, Modern Warfare III's: after the index's in All)
        std::map<std::pair<std::string, std::string>, size_t> ByStem;
        std::vector<std::string> All = Names, Listed;
        if (std::string Why; Game.ListZones(Install, Options, Listed, Why)) All.insert(All.end(), Listed.begin(), Listed.end());
        for (size_t I = 0; I < All.size(); I++)
        {
            const fs::path P(All[I]);
            const std::pair Stem(Lower(P.parent_path().string()), Lower(P.stem().string()));
            if (I < Names.size()) ByStem[Stem] = I;
            else ByStem.emplace(Stem, I);
        }
        const std::string Text = Languages::OfInstall(Install).Text;
        // the language zone of a zone stem beside zone Z, as the install speaks, else English, else any
        // (English alone: the English one); none beside it: those of the folders there (french\fra_global_mp.ff
        // for an install's own global_mp.ff)
        const auto LanguageZone = [&](size_t Z, const std::string& Stem, bool EnglishAlone = false) -> std::optional<size_t> {
            const std::string Dir = Lower(fs::path(Names[Z]).parent_path().string()), Wanted = Lower(Stem);
            for (const bool Below : { false, true })
            {
                std::optional<size_t> English, Any;
                for (auto It = Below ? ByStem.begin() : ByStem.lower_bound({ Dir, std::string() });
                     It != ByStem.end() && (Below || It->first.first == Dir); ++It)
                {
                    if (Below && (It->first.first.empty() || It->first.first == Dir || Lower(fs::path(It->first.first).parent_path().string()) != Dir)) continue;
                    const std::string& S = It->first.second;
                    const size_t U = S.find('_');
                    if (U == std::string::npos || S.compare(U + 1, std::string::npos, Wanted) != 0) continue;
                    const std::string Code = Languages::CodeOf(S.substr(0, U));
                    if (Code.empty()) continue;
                    if (!EnglishAlone && !Text.empty() && Code == Text) return It->second;
                    if (Code == "en" && !English) English = It->second;
                    if (!Any) Any = It->second;
                }
                if (Any) return English || EnglishAlone ? English : Any;
            }
            return std::nullopt;
        };
        // each language zone asked for, its strings (key in upper case -> text)
        std::map<size_t, std::map<std::string, std::string>> Strings;
        size_t Opened = 0;
        for (auto& A : Asks)
            for (const auto& Stem : A.Zones)
                for (const bool En : { false, true })
            {
                if (En && !A.English) continue;
                const auto L = LanguageZone(A.Zone, Stem, En);
                if (!L || Strings.count(*L)) continue;
                auto& Into = Strings[*L];
                std::vector<std::string> Paths;
                std::string Why;
                {
                    const std::lock_guard<std::mutex> G(PackageLock());
                    if (!Game.ResolveZones(Install, { All[*L] }, Options, Paths, Why) || Paths.empty()) continue;
                }
                const auto Zone = Game.Open(Paths.front(), Options, Why);
                if (!Zone) continue;
                Opened++;
                std::vector<std::pair<std::string, std::string>> Rows;
                Zone->Strings(Rows);
                for (auto& [K, T] : Rows)
                {
                    std::string V = ::Strings::Trim(ExportWriters::Utf8(T, 0));
                    if (!K.empty() && !V.empty()) Into[::Strings::ToUpper(K)] = std::move(V);
                }
            }
        size_t Found = 0;
        // an ask's text in its language zones (English alone: the English ones), its &&n replaced
        const auto TextOf = [&](const Ask& A, bool En) {
            std::string Got;
            for (const auto& Key : A.Keys)
            {
                for (const auto& Stem : A.Zones)
                    if (const auto L = LanguageZone(A.Zone, Stem, En); L && Strings.count(*L))
                        if (const auto It = Strings[*L].find(::Strings::ToUpper(Key)); It != Strings[*L].end())
                        {
                            Got = It->second;
                            break;
                        }
                if (!Got.empty()) break;
            }
            for (size_t I = 0; I < A.Args.size(); I++)
                for (const std::string Mark = "&&" + std::to_string(I + 1); Got.find(Mark) != std::string::npos;)
                    Got.replace(Got.find(Mark), Mark.size(), A.Args[I]);
            return Got;
        };
        for (const auto& A : Asks)
        {
            std::string Got = TextOf(A, false);
            if (Got.empty()) continue;
            if (A.English)
                if (const std::string En = TextOf(A, true); !En.empty() && En != Got) Got += " / " + En;
            for (auto& C : Got)
                if (C == '\t' || C == '\n' || C == '\r') C = ' ';
            Out[{ A.K, Lower(A.Name) }][A.Role] = std::move(Got);
            Found++;
        }
        if (Log)
            Log("install index labels: " + std::to_string(Found) + " of " + std::to_string(Asks.size()) + " asked, from " + std::to_string(Opened) +
                " language zones, " + std::format("{:.1f}", Since(Start)) + " s");
        return Out;
    }

    // The kinds kept beside the index (<File>.side) rather than in it, each with its version
    // (IDiskGame::SideVersion): an index
    // made before one (or before its version) gets it by reading again the zones that may hold it
    // (IDiskGame::IndexRereads: a camo is in a game's few global zones), not by being made again
    // whole. While a build runs, a zone's assets of these kinds are parts ("#side" US kind US name),
    // so a resumed build's partial file keeps them; taken out at its end.
    // (each with its version, IDiskGame::SideVersion: camo:2, or 3 for MWII/MWIII; video:2, a film's size and place)
    // (sounds only for a game that keeps them there, IDiskGame::SoundsBesideIndex: the others' are in the index)
    // In three files, each made and caught up on its own: <File>.side the camos and films, with the listed
    // models and the labels, a few zones to read again; <File>.side.fx the effects, in nearly every zone,
    // which a run waits for only when it needs them (ExportOptions::EffectsIndexed); <File>.side.snd the
    // sounds, alike (ExportOptions::SoundsIndexed)
    constexpr Kind SideKinds[] = { Kind::Camo, Kind::Video, Kind::Fx, Kind::Sound };
    // Whether a side kind concerns Game: the camos always (every side file names them), a later kind
    // only where a reader of it exists, so that the other games' side files stay fresh
    bool SideKindOf(const IDiskGame& Game, Kind K)
    {
        return K == Kind::Camo || (Game.Kinds().count(K) != 0 && (K != Kind::Sound || Game.SoundsBesideIndex()));
    }
}
struct SideShelf
{
    const char* Suffix;            // after the index file's name
    std::vector<Kind> Kinds;       // its side kinds
    bool Rest;                     // also the listed models and the labels
    bool Has(Kind K) const { return std::find(Kinds.begin(), Kinds.end(), K) != Kinds.end(); }
    // whether an asset of the zones' side parts goes in it (a listed model is of no side kind)
    bool Takes(Kind K) const { return Has(K) || (Rest && K != Kind::Fx && K != Kind::Sound); }
};
namespace
{
    const SideShelf MainShelf{ ".side", { Kind::Camo, Kind::Video }, true };
    const SideShelf EffectShelf{ ".side.fx", { Kind::Fx }, false };
    const SideShelf SoundShelf{ ".side.snd", { Kind::Sound }, false };
    constexpr char SidePart[] = "#side";
    constexpr const char* SideHeader = "greyhound-index-side 1";
    bool IsSideKind(Kind K)
    {
        return std::find(std::begin(SideKinds), std::end(SideKinds), K) != std::end(SideKinds);
    }
    // the same for this game's index: its sounds may be in the index itself
    bool IsSideKind(const IDiskGame* Game, Kind K)
    {
        return IsSideKind(K) && (K != Kind::Sound || (Game != nullptr && Game->SoundsBesideIndex()));
    }
    // A side asset as a part of its zone's entry: "#side" US kind US name [US A [US B US C]], its Bytes the
    // part's number: a film's size and place, a sound's shape (another kind's, no weight)
    std::pair<std::string, uint64_t> SidePartOf(const AssetId& A, const Weight& W = Weight())
    {
        std::string S = std::string(SidePart) + Us + std::to_string((int)A.K) + Us + A.Name;
        const bool Sound = A.K == Kind::Sound;
        if (!Sound && A.K != Kind::Video) return { std::move(S), 0 };
        if (W.A || Sound) S += Us + std::to_string(W.A);
        if (Sound) S += Us + std::to_string(W.B) + Us + std::to_string(W.C);
        return { std::move(S), W.Bytes };
    }
    // "camo:1": what a side file was made for ("" for one the game has nothing for)
    std::string SideVersions(const IDiskGame& Game, const SideShelf& Shelf)
    {
        std::string S;
        for (const Kind K : Shelf.Kinds)
            if (SideKindOf(Game, K)) S += (S.empty() ? "" : " ") + std::string(KindName(K)) + ":" + std::to_string(Game.SideVersion(K));
        if (Shelf.Rest && Game.ListedVersion() > 0) S += " listed:" + std::to_string(Game.ListedVersion());
        return S;
    }
    bool IsSidePart(const std::pair<std::string, uint64_t>& P) { return P.first.rfind(SidePart, 0) == 0; }
    // the index file as the side file names it: its size and write time
    std::string IndexStamp(const std::string& File)
    {
        std::error_code Ec, Ec2;
        const auto Size = fs::file_size(File, Ec);
        const auto Time = fs::last_write_time(File, Ec2);
        return Ec || Ec2 ? std::string() : std::to_string(Size) + " " + std::to_string(Time.time_since_epoch().count());
    }

    // each zone's side assets with what each weighs (the part's number its Bytes, a fourth field its
    // A: a film's size and place, video:2), taken out of the zones' parts
    using SideList = std::vector<std::vector<std::pair<AssetId, Weight>>>;
    SideList TakeSide(std::vector<wolff::IndexedZone>& Read)
    {
        SideList Out(Read.size());
        for (size_t Z = 0; Z < Read.size(); Z++)
        {
            for (const auto& P : Read[Z].Parts)
            {
                if (!IsSidePart(P)) continue;
                const auto F = Split(P.first, Us);
                if (F.size() < 3) continue;
                Weight W;
                W.Bytes = P.second;
                if (F.size() > 3) W.A = (uint32_t)std::strtoul(F[3].c_str(), nullptr, 10);
                if (F.size() > 5) W.B = (uint32_t)std::strtoul(F[4].c_str(), nullptr, 10), W.C = (uint32_t)std::strtoul(F[5].c_str(), nullptr, 10);
                Out[Z].push_back({ { (Kind)std::atoi(F[1].c_str()), F[2] }, W });
            }
            std::erase_if(Read[Z].Parts, IsSidePart);
        }
        return Out;
    }

    // an asset line's weight: none (4 fields), Bytes and A (6), B and C too (8: a sound's)
    bool SideWeightOf(const std::vector<std::string>& F, Weight& W)
    {
        if (F.size() != 4 && F.size() != 6 && F.size() != 8) return false;
        const auto Number = [&](size_t I) { return (uint32_t)std::strtoul(F[I].c_str(), nullptr, 10); };
        if (F.size() >= 6) W.Bytes = std::strtoull(F[4].c_str(), nullptr, 10), W.A = Number(5);
        if (F.size() == 8) W.B = Number(6), W.C = Number(7);
        return true;
    }

    // what is kept beside the index (ZoneIndex::Took reads it): a header, the index file's stamp,
    // the side kinds' versions, then "asset\t<zone>\t<kind>\t<name>[\t<bytes>\t<a>[\t<b>\t<c>]]" (its weight, when known) and
    // "label\t<kind>\t<name>\t<role>\t<text>" lines, then "end\t<FNV-1a 64 of every byte before it>". Written
    // after the index file, to a file of its own then moved over the side file (a reader sees the old file
    // or the new one whole; a run killed while writing leaves the old one)
    void SaveSide(const IDiskGame& Game, const SideShelf& Shelf, const std::string& File, const SideList& Side, const LabelMap& Labels)
    {
        const std::string Versions = SideVersions(Game, Shelf);
        if (Versions.empty()) return;
        std::string Text = std::string(SideHeader) + "\nindex " + IndexStamp(File) + "\nkinds " + Versions + "\n";
        const auto Plain = [](const std::string& S) { return S.find_first_of("\t\n\r") == std::string::npos; };
        for (size_t Z = 0; Z < Side.size(); Z++)
            for (const auto& [A, W] : Side[Z])
                if (Shelf.Takes(A.K) && Plain(A.Name))
                    Text += "asset\t" + std::to_string(Z) + "\t" + KindName(A.K) + "\t" + A.Name +
                            (W.Bytes || W.A || W.B || W.C ? "\t" + std::to_string(W.Bytes) + "\t" + std::to_string(W.A) : std::string()) +
                            (W.B || W.C ? "\t" + std::to_string(W.B) + "\t" + std::to_string(W.C) : std::string()) + "\n";
        for (const auto& [A, Roles] : Labels)
            for (const auto& [Role, T] : Roles)
                if (Plain(A.second) && Plain(Role)) Text += std::string("label\t") + KindName(A.first) + "\t" + A.second + "\t" + Role + "\t" + T + "\n";
        Text += "end\t" + Hex16(Fnv1a(Text)) + "\n";
        // (the temporary file this process's own: a full build and an upgrade of another process may write at once)
        const std::string Temp = File + Shelf.Suffix + "." + std::to_string(GetCurrentProcessId()) + "." +
                                 std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id())) + ".tmp";
        {
            std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
            Out.write(Text.data(), (std::streamsize)Text.size());
            Out.flush();
            if (!Out)
            {
                Out.close();
                std::error_code Ec;
                fs::remove(Temp, Ec);
                return;
            }
        }
        // (a reader holding it open without delete sharing, an older GrayWolf's: tried again a while)
        const std::wstring From = fs::path(Temp).wstring(), To = fs::path(File + Shelf.Suffix).wstring();
        for (int Try = 0; Try < 100; Try++)
        {
            if (MoveFileExW(From.c_str(), To.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::error_code Ec;
        fs::remove(Temp, Ec);
    }
    // The side file's text without its end line, when it is whole (its last line "end\t<the FNV-1a 64 of
    // the bytes before it>"): a file cut short (killed while writing it in place, before SaveSide wrote it
    // through a file of its own) or one of before the end line is none, made again as a stale one. Opened
    // sharing deletion, so that a SaveSide moving its new file over it meanwhile does not wait.
    bool ReadSide(const SideShelf& Shelf, const std::string& File, std::string& Body)
    {
        Body.clear();
        const HANDLE H = CreateFileW(fs::path(File + Shelf.Suffix).wstring().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (H == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER Size{};
        bool Ok = GetFileSizeEx(H, &Size) && Size.QuadPart > 0 && Size.QuadPart < (1ll << 31);
        if (Ok)
        {
            Body.resize((size_t)Size.QuadPart);
            DWORD Got = 0;
            Ok = ReadFile(H, Body.data(), (DWORD)Body.size(), &Got, nullptr) && Got == Body.size();
        }
        CloseHandle(H);
        // the end line: the last one, "end\t" and 16 hex digits
        constexpr size_t EndSize = 4 + 16 + 1;
        if (!Ok || Body.size() < EndSize || Body.back() != '\n' || (Body.size() > EndSize && Body[Body.size() - EndSize - 1] != '\n') ||
            Body.compare(Body.size() - EndSize, 4, "end\t") != 0 ||
            Body.compare(Body.size() - EndSize + 4, 16, Hex16(Fnv1a(Body.substr(0, Body.size() - EndSize)))) != 0)
        {
            Body.clear();
            return false;
        }
        Body.resize(Body.size() - EndSize);
        return true;
    }
    // whether the side file beside File was made for it and for these side kinds (and is whole: ReadSide)
    bool SideFresh(const IDiskGame& Game, const SideShelf& Shelf, const std::string& File)
    {
        const std::string Want = SideVersions(Game, Shelf);
        if (Want.empty()) return true;
        std::string Body;
        if (!ReadSide(Shelf, File, Body)) return false;
        std::istringstream In(Body);
        std::string Head, Stamp, Versions;
        return std::getline(In, Head) && Head == SideHeader && std::getline(In, Stamp) && std::getline(In, Versions) &&
               Stamp == "index " + IndexStamp(File) && Versions == "kinds " + Want;
    }

    // The side file kept for this index file at other versions: which of its parts are still good (each
    // side kind's assets and labels, when that kind is at its version; the listed assets, when the listed
    // version is), so that an upgrade reads again only the zones of what changed
    struct OldSide
    {
        std::set<Kind> Kept;          // the side kinds at their version (and those not of the game)
        bool ListedKept = false;
        SideList Assets;              // each zone's, with their weights (of every kind: a kind not kept keeps those of the zones not read again)
        LabelMap Labels;              // of every kind
        bool Has(Kind K) const { return IsSideKind(K) ? Kept.count(K) != 0 : ListedKept; }
        bool AllKept(const SideShelf& Shelf) const
        {
            return std::all_of(Shelf.Kinds.begin(), Shelf.Kinds.end(), [&](Kind K) { return Kept.count(K) != 0; });
        }
    };
    OldSide ReadOldSide(const IDiskGame& Game, const SideShelf& Shelf, const std::string& File, size_t Zones)
    {
        OldSide Out;
        Out.Assets.assign(Zones, {});
        for (const Kind K : SideKinds)
            if (!SideKindOf(Game, K)) Out.Kept.insert(K);
        Out.ListedKept = !Shelf.Rest || Game.ListedVersion() == 0;
        std::string Body;
        const bool Whole = ReadSide(Shelf, File, Body);
        std::istringstream In(Body);
        std::string Head, Stamp, Versions;
        if (!Whole || !std::getline(In, Head) || Head != SideHeader || !std::getline(In, Stamp) || Stamp != "index " + IndexStamp(File) ||
            !std::getline(In, Versions) || !Versions.starts_with("kinds "))
            return Out;
        std::set<std::string> Had;
        for (const auto& V : Split(Versions.substr(6), ' ')) Had.insert(V);
        for (const Kind K : Shelf.Kinds)
            if (Had.count(std::string(KindName(K)) + ":" + std::to_string(Game.SideVersion(K)))) Out.Kept.insert(K);
        Out.ListedKept = Out.ListedKept || Had.count("listed:" + std::to_string(Game.ListedVersion())) != 0;
        std::map<std::string, Kind> ByName;
        for (const KindInfo& I : Kinds) ByName[I.Name] = I.Id;
        for (std::string Line; std::getline(In, Line);)
        {
            const auto F = Split(Line, '\t');
            Weight W;
            if (F[0] == "asset" && SideWeightOf(F, W) && ByName.count(F[2]))
            {
                const size_t Z = std::strtoull(F[1].c_str(), nullptr, 10);
                const Kind K = ByName[F[2]];
                if (Z < Zones) Out.Assets[Z].push_back({ { K, F[3] }, W });
            }
            else if (F.size() == 5 && F[0] == "label" && ByName.count(F[1]))
                Out.Labels[{ ByName[F[1]], F[2] }][F[3]] = F[4];
        }
        return Out;
    }

    // The zone opened alone: what it defines and holds (nothing when it does not open); its bytes
    // handed to the string cipher's rebuild (Harvest) while open, as the zone Name
    wolff::IndexedZone ReadZone(const IDiskGame& Game, const ExportOptions& Options, const std::string& Path, CipherHarvest* Harvest = nullptr,
                                const std::string& Name = std::string(), ZoneTimes* Times = nullptr, IDiskGame::IndexRide* Ride = nullptr)
    {
        wolff::IndexedZone E;
        E.Done = true;
        std::string Why;
        auto At = Clock::now();
        const auto Lap = [&](double ZoneTimes::*Field) {
            const auto Now = Clock::now();
            if (Times) Times->*Field += Since(At, Now);
            At = Now;
        };
        auto Zone = Game.Open(Path, Options, Why);
        Lap(&ZoneTimes::Open);
        if (!Zone) return E;
        if (Times) Zone->OpenTimes(Times->Steps);
        if (Harvest) Harvest->Add(Name, Zone->Decoded());
        if (Ride) Ride->Opened(*Zone);
        Lap(&ZoneTimes::Harvest);
        std::vector<std::pair<AssetId, Weight>> Weighed;
        // (WeighAll, timed)
        Zone->Weighs(Weighed);
        Lap(&ZoneTimes::Weigh);
        if (Game.IndexWeighsSounds() &&
            std::none_of(Weighed.begin(), Weighed.end(), [](const auto& A) { return A.first.K == Kind::Sound && A.second.A != 0; }))
            WeighSounds(*Zone, Weighed, Times);
        // the sounds a game keeps beside its index, from their headers
        if (Game.SoundsBesideIndex()) Zone->SoundHeaders(Weighed);
        Lap(&ZoneTimes::Sounds);
        for (auto& [A, W] : Weighed)
            if (!wolff::InstallIndex::TextName(A.Name))
            {
                const std::string Name = wolff::InstallIndex::FallbackName(KindName(A.K), A.Name);
                E.Renamed.push_back(fs::path(Path).filename().string() + ": " + KindName(A.K) + " " + wolff::InstallIndex::Escaped(A.Name) + " -> " + Name);
                A.Name = Name;
            }
        // once each, the heaviest of a name listed twice
        std::sort(Weighed.begin(), Weighed.end(), [](const auto& X, const auto& Y) {
            return X.first < Y.first || (!(Y.first < X.first) && X.second.Bytes > Y.second.Bytes);
        });
        for (auto& [A, W] : Weighed)
            if (IsSideKind(&Game, A.K)) E.Parts.push_back(SidePartOf(A, W));
            else if (wolff::IndexedAsset Id{ (uint32_t)A.K, std::move(A.Name) }; E.Defined.empty() || E.Defined.back() < Id)
            {
                E.Defined.push_back(std::move(Id));
                E.Weights.push_back(W);
            }
        // the models it lists (side parts as the side kinds' assets: kept beside the index)
        std::vector<AssetId> Listed;
        Zone->Listed(Listed);
        for (const auto& A : Listed) E.Parts.emplace_back(std::string(SidePart) + Us + std::to_string((int)A.K) + Us + A.Name, 0);
        E.Size = Zone->Footprint();
        Zone->Parts(E.Parts);
        std::vector<IDiskZone::LabelAsk> Asks;
        Zone->Labels(Asks);
        for (const auto& A : Asks) E.Parts.emplace_back(LabelPartOf(A), 0);
        // (marked in what the partial file keeps: a resumed build reads it again too)
        if (Zone->IndexAgain()) E.Parts.emplace_back(AgainPart, 0);
        std::sort(E.Parts.begin(), E.Parts.end());
        E.Parts.erase(std::unique(E.Parts.begin(), E.Parts.end()), E.Parts.end());
        Lap(&ZoneTimes::Parts);
        Zone.reset();
        Lap(&ZoneTimes::Close);
        if (Times)
        {
            if (Times->SoundsRan) Times->Sounds -= Times->SoundWait;
            Times->Footprint = E.Size;
            Times->Assets = E.Defined.size();
        }
        return E;
    }

    // The zone opened for a shelf's kinds alone: what it defines of them, nothing weighed
    wolff::IndexedZone ReadZoneSide(const IDiskGame& Game, const ExportOptions& Options, const std::string& Path, const SideShelf& Shelf)
    {
        wolff::IndexedZone E;
        E.Done = true;
        std::string Why;
        const auto Zone = Game.Open(Path, Options, Why);
        if (!Zone) return E;
        std::vector<std::pair<AssetId, Weight>> Held;
        if (Shelf.Has(Kind::Sound)) Zone->SoundHeaders(Held);
        else
        {
            std::vector<AssetId> Defined;
            Zone->Defines(Defined);
            for (AssetId& A : Defined)
                if (Shelf.Has(A.K)) Held.push_back({ std::move(A), Weight() });
        }
        for (auto& [A, W] : Held)
        {
            if (!wolff::InstallIndex::TextName(A.Name)) A.Name = wolff::InstallIndex::FallbackName(KindName(A.K), A.Name);
            E.Parts.push_back(SidePartOf(A, W));
        }
        std::sort(E.Parts.begin(), E.Parts.end());
        E.Parts.erase(std::unique(E.Parts.begin(), E.Parts.end()), E.Parts.end());
        E.Size = Zone->Footprint();
        return E;
    }

    // The build's report: each stage summed over the zones (and the reader's own open steps), the
    // workers' use of the build's wall time (busy, waiting for the package lock, for admission, for
    // the session lock), the slowest zones with their stages
    std::string TimesReport(const std::vector<std::string>& Names, const std::vector<ZoneTimes>& Times, unsigned Threads, double Wall,
                            const std::vector<std::pair<std::string, double>>& Around, const std::function<void(const std::string&)>& Log)
    {
        std::string Out;
        const auto Fixed = [](double V, int Digits = 1) {
            char B[64];
            snprintf(B, sizeof(B), "%.*f", Digits, V);
            return std::string(B);
        };
        const auto Line = [&](const std::string& Text) {
            Out += "log " + Text + "\n";
            if (Log) Log(Text);
        };
        std::vector<std::pair<std::string, double>> Stages = { { "resolve_wait", 0 }, { "resolve", 0 }, { "admit_wait", 0 }, { "open", 0 },
                                                               { "harvest", 0 }, { "weigh", 0 }, { "sound_wait", 0 }, { "sounds", 0 },
                                                               { "parts", 0 }, { "close", 0 } };
        std::vector<std::pair<std::string, double>> Steps;   // the readers' open steps, in their first order
        size_t Count = 0, SoundsRan = 0, SoundsStopped = 0;
        uint64_t Files = 0;
        double SessionWait = 0, DiskWait = 0;
        std::vector<double> Busy(Threads ? Threads : 1);
        for (const ZoneTimes& T : Times)
        {
            if (!T.Read) continue;
            Count++;
            Files += T.File;
            SoundsRan += T.SoundsRan;
            SoundsStopped += T.SoundsStopped;
            const double V[] = { T.ResolveWait, T.Resolve, T.Admit, T.Open, T.Harvest, T.Weigh, T.SoundWait, T.Sounds, T.Parts, T.Close };
            for (size_t I = 0; I < Stages.size(); I++) Stages[I].second += V[I];
            for (const auto& [S, D] : T.Steps)
            {
                const auto It = std::find_if(Steps.begin(), Steps.end(), [&](const auto& P) { return P.first == S; });
                if (It == Steps.end()) Steps.emplace_back(S, D);
                else It->second += D;
                if (S == "session_wait") SessionWait += D;
                if (S == "disk_wait") DiskWait += D;
            }
            if (T.Worker < Busy.size()) Busy[T.Worker] += Since(T.Start, T.End);
        }
        Out += "index_threads=" + std::to_string(Threads) + "\nindex_zones_read=" + std::to_string(Count) + "\nindex_file_mb=" + std::to_string(Files >> 20) +
               "\nindex_seconds_zones=" + Fixed(Wall, 3) + "\n";
        for (const auto& [S, D] : Around) Out += "index_seconds_" + S + "=" + Fixed(D, 3) + "\n";
        for (const auto& [S, D] : Stages) Out += "index_stage_" + S + "_s=" + Fixed(D, 3) + "\n";
        for (const auto& [S, D] : Steps) Out += "index_open_" + S + "_s=" + Fixed(D, 3) + "\n";
        Out += "index_sounds_dry_runs=" + std::to_string(SoundsRan) + "\nindex_sounds_dry_stopped=" + std::to_string(SoundsStopped) + "\n";
        // the workers: time inside a zone (resolve to close) against the zones' wall time
        double InZone = 0;
        for (double B : Busy) InZone += B;
        const double Capacity = Wall * (double)Busy.size();
        const double Waits = Stages[0].second + Stages[2].second + Stages[6].second + SessionWait + DiskWait;
        const auto Pct = [&](double V) { return Capacity > 0 ? Fixed(100.0 * V / Capacity) + " %" : std::string("-"); };
        Out += "index_workers_in_zone_pct=" + (Capacity > 0 ? Fixed(100.0 * InZone / Capacity) : std::string("0")) + "\n";
        Out += "index_workers_working_pct=" + (Capacity > 0 ? Fixed(100.0 * (InZone - Waits) / Capacity) : std::string("0")) + "\n";
        std::string Around2;
        for (const auto& [S, D] : Around) Around2 += ", " + S + " " + Fixed(D) + " s";
        Line("install index build: " + std::to_string(Count) + " zones (" + std::to_string(Files >> 20) + " MB of files) in " + Fixed(Wall) +
             " s on " + std::to_string(Busy.size()) + " workers" + Around2);
        std::string S1 = "install index stages (summed over the zones):";
        for (const auto& [S, D] : Stages) S1 += " " + S + " " + Fixed(D) + " s,";
        S1.pop_back();
        Line(S1);
        std::string S2 = "install index open steps (summed):";
        for (const auto& [S, D] : Steps) S2 += " " + S + " " + Fixed(D) + " s,";
        if (!Steps.empty()) S2.pop_back();
        Line(S2);
        Line("install index workers: in a zone " + Pct(InZone) + " of " + Fixed(Capacity) + " worker-seconds, working " + Pct(InZone - Waits) +
             " (waiting: package lock " + Pct(Stages[0].second + Stages[6].second) + ", admission " + Pct(Stages[2].second) + ", session lock " +
             Pct(SessionWait) + ", hard disk " + Pct(DiskWait) + "); sound dry runs " + std::to_string(SoundsRan) + " (" + std::to_string(SoundsStopped) + " stopped at their cap of " + std::to_string(DrySoundCap() >> 20) + " MB)");
        // the slowest
        std::vector<size_t> Order;
        for (size_t Z = 0; Z < Times.size(); Z++)
            if (Times[Z].Read) Order.push_back(Z);
        const auto Total = [&](size_t Z) { return Since(Times[Z].Start, Times[Z].End); };
        std::sort(Order.begin(), Order.end(), [&](size_t A, size_t B) { return Total(A) > Total(B); });
        if (Order.size() > 20) Order.resize(20);
        for (size_t Z : Order)
        {
            const ZoneTimes& T = Times[Z];
            std::string L = "install index slow zone " + Names[Z] + ": " + Fixed(Total(Z), 2) + " s, file " + Fixed((double)T.File / 1048576.0) +
                            " MB, footprint " + Fixed((double)T.Footprint / 1048576.0) + " MB, " + std::to_string(T.Assets) + " assets;";
            const double V[] = { T.ResolveWait, T.Resolve, T.Admit, T.Open, T.Harvest, T.Weigh, T.SoundWait, T.Sounds, T.Parts, T.Close };
            for (size_t I = 0; I < Stages.size(); I++)
                if (V[I] >= 0.0005) L += " " + Stages[I].first + " " + Fixed(V[I], 3);
            L += " | open:";
            for (const auto& [S, D] : T.Steps)
                if (D >= 0.0005) L += " " + S + " " + Fixed(D, 3);
            Line(L);
        }
        return Out;
    }
}

std::mutex& IndexPackageLock()
{
    static std::mutex Lock;
    return Lock;
}

namespace
{
    std::mutex DiskLock;
    std::atomic<int> HardDiskBuilds{ 0 };   // the builds reading from a hard disk now
}

std::mutex* IndexDiskLock()
{
    return HardDiskBuilds.load() > 0 ? &DiskLock : nullptr;
}

void WeighAll(const IDiskZone& Zone, std::vector<std::pair<AssetId, Weight>>& Out, bool Sounds)
{
    Zone.Weighs(Out);
    if (Sounds && Zone.SoundHeaders(Out)) return;
    // (a reader that lists its sounds with their shape needs no dry run)
    if (Sounds && std::none_of(Out.begin(), Out.end(), [](const auto& A) { return A.first.K == Kind::Sound && A.second.A != 0; })) WeighSounds(Zone, Out);
}

bool ListsSounds(const IDiskGame& Game)
{
    return !Game.Kinds().count(Kind::Sound) || Game.IndexWeighsSounds() || Game.SoundsBesideIndex();
}

std::string KeptFile(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const char* Extension)
{
    const fs::path Dir = Options.Cache.empty() ? fs::temp_directory_path() / "greyhound_index" : fs::path(Options.Cache) / "index";
    std::error_code Ec;
    fs::create_directories(Dir, Ec);
    return (Dir / (std::string(Game.Id()) + "_" + Hex16(Fnv1a(Lower(fs::absolute(Install).string()))) + Extension)).string();
}

std::vector<std::string> KeptInstalls(const IDiskGame& Game, const ExportOptions& Options)
{
    std::vector<std::string> Out;
    const fs::path Dir = fs::path(KeptFile(Game, Options, ".", ".install")).parent_path();
    const std::string Prefix = Lower(std::string(Game.Id()) + "_");
    std::error_code Ec;
    for (auto It = fs::directory_iterator(Dir, Ec); !Ec && It != fs::directory_iterator(); It.increment(Ec))
    {
        if (Lower(It->path().filename().string()).rfind(Prefix, 0) != 0 || It->path().extension() != ".install") continue;
        std::ifstream In(It->path(), std::ios::binary);
        std::string Install;
        std::getline(In, Install);
        if (!Install.empty() && Install.back() == '\r') Install.pop_back();
        // its own (the file's name holds the folder's hash), and still there
        std::error_code Ec2;
        if (!Install.empty() && Lower(KeptFile(Game, Options, Install, ".install")) == Lower(It->path().string()) && fs::is_directory(Install, Ec2))
            Out.push_back(Install);
    }
    return Out;
}

wolff::TypeList ZoneIndex::Types()
{
    wolff::TypeList Out;
    for (const KindInfo& I : Kinds) Out.emplace_back(I.Name);
    return Out;
}

void ZoneIndex::Took()
{
    Assets.assign(Ix.Zones().size(), {});
    AssetWeights.assign(Ix.Zones().size(), {});
    Entries = Ix.Entries();
    Weighed = Ix.Weighed();
    // what is kept beside it (SaveSide), when made for this file
    SideAssets.assign(Ix.Zones().size(), {});
    SideWeights.assign(Ix.Zones().size(), {});
    SideWhere.clear();
    Labels.clear();
    SideRead = TookShelf(MainShelf);
    EffectsRead = TookShelf(EffectShelf);
    SoundsRead = TookShelf(SoundShelf);
}

bool ZoneIndex::TookShelf(const SideShelf& Shelf)
{
    if (File.empty() || Owner == nullptr) return false;
    const std::string Want = SideVersions(*Owner, Shelf);
    if (Want.empty()) return true;
    // (read once: the file checked is the file taken, whatever SaveSide moves over it meanwhile)
    std::string Body;
    if (!ReadSide(Shelf, File, Body)) return false;
    std::istringstream In(Body);
    {
        std::string Head, Stamp, Versions;
        if (!std::getline(In, Head) || Head != SideHeader || !std::getline(In, Stamp) || Stamp != "index " + IndexStamp(File) ||
            !std::getline(In, Versions) || Versions != "kinds " + Want)
            return false;
    }
    std::map<std::string, Kind> ByName;
    for (const KindInfo& I : Kinds) ByName[I.Name] = I.Id;
    for (std::string Line; std::getline(In, Line);)
    {
        const auto F = Split(Line, '\t');
        Weight W;
        if (F[0] == "asset" && SideWeightOf(F, W) && ByName.count(F[2]))
        {
            const size_t Z = std::strtoull(F[1].c_str(), nullptr, 10);
            if (Z >= SideAssets.size()) continue;
            const AssetId A{ ByName[F[2]], F[3] };
            auto& Where = SideWhere[{ A.K, Lower(A.Name) }];
            if (!Where.empty() && Where.back() == Z) continue;
            Where.push_back(Z);
            SideAssets[Z].push_back(A);
            SideWeights[Z].push_back(W);
            Entries++;
        }
        else if (F.size() == 5 && F[0] == "label" && ByName.count(F[1]))
            Labels[{ ByName[F[1]], Lower(F[2]) }][F[3]] = F[4];
    }
    return true;
}

std::string ZoneIndex::Label(const AssetId& A, const std::string& Role) const
{
    const auto It = Labels.find({ A.K, Lower(A.Name) });
    if (It == Labels.end()) return std::string();
    const auto R = It->second.find(Role);
    return R == It->second.end() ? std::string() : R->second;
}

const InGameNames::Table& ZoneIndex::Names() const
{
    // (the levels' as they were last kept beside the index: LevelNames::For makes them)
    std::call_once(*NamesOnce, [&] {
        NamesRead = std::make_shared<const InGameNames::Table>(
            Owner != nullptr ? InGameNames::With(Owner->Id(), LevelNames::Kept(fs::path(File).replace_extension(".names").string())) : InGameNames::Table());
    });
    return *NamesRead;
}

std::string ZoneIndex::DisplayName(const AssetId& A) const
{
    std::string L = Labelled() ? Label(A) : std::string();
    return L.empty() ? Names().NameOf(A.Name) : L;
}

std::string ZoneIndex::Shown(const AssetId& A) const
{
    const std::string L = DisplayName(A);
    return L.empty() ? A.Name : A.Name + " (" + L + ")";
}

const std::vector<CdnAsset>& ZoneIndex::OnCdn(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install) const
{
    std::call_once(*CdnOnce, [&] {
        // the index's models complete the names cut short; an asset the index finds in a zone of
        // the install is taken from there, never downloaded
        std::set<std::string> Models;
        for (size_t Z = 0; Z < Zones().size(); Z++)
            for (const AssetId& A : Defined(Z))
                if (A.K == Kind::Model) Models.insert(ExportNaming::Lower(A.Name));
        Cdn = Game.AssetsOnCdn(Install, Options, Models);
        std::erase_if(Cdn, [&](const CdnAsset& C) { return !C.Cut && !DefinedIn(C.Id).empty(); });
    });
    return Cdn;
}

const std::vector<AssetId>& ZoneIndex::Defined(size_t Zone) const
{
    std::lock_guard<std::mutex> G(*Lock);
    std::vector<AssetId>& Out = Assets[Zone];
    if (!Out.empty() || Zone >= Ix.Zones().size()) return Out;
    std::vector<wolff::IndexedAsset> Read;
    std::vector<Weight> Ws;
    Ix.Read(Zone, Read, &Ws);
    std::vector<Weight>& Kept = AssetWeights[Zone];
    Kept.clear();
    for (size_t I = 0; I < Read.size(); I++)
    {
        // (a kind this build does not know; a side kind an index of before kept in the file, but Call of
        // Duty's and Call of Duty 2's effects until their own file is there)
        if (Read[I].Type >= std::size(Kinds) || (IsSideKind(Owner, (Kind)Read[I].Type) && ((Kind)Read[I].Type != Kind::Fx || EffectsRead))) continue;
        Out.push_back({ (Kind)Read[I].Type, std::move(Read[I].Name) });
        Kept.push_back(I < Ws.size() ? Ws[I] : Weight());
    }
    if (Zone < SideAssets.size())
        for (size_t I = 0; I < SideAssets[Zone].size(); I++)
        {
            Out.push_back(SideAssets[Zone][I]);
            Kept.push_back(I < SideWeights[Zone].size() ? SideWeights[Zone][I] : Weight());
        }
    return Out;
}

const std::vector<Weight>& ZoneIndex::Weights(size_t Zone) const
{
    Defined(Zone);   // read with the assets
    return AssetWeights[Zone];
}

std::vector<size_t> ZoneIndex::DefinedIn(const AssetId& A) const
{
    if (IsSideKind(Owner, A.K))
    {
        if (const auto It = SideWhere.find({ A.K, Lower(A.Name) }); It != SideWhere.end()) return It->second;
        if (Owner != nullptr)
            for (const std::string& Alias : Owner->IndexAliases(A.K, A.Name))
                if (const auto It = SideWhere.find({ A.K, Lower(Alias) }); It != SideWhere.end()) return It->second;
        if (A.K != Kind::Fx || EffectsRead) return {};
    }
    auto Zones = Ix.DefinedIn((uint32_t)A.K, A.Name);
    // a name the index was built without: under the reader's hash name
    if (Zones.empty() && Owner != nullptr)
        for (const std::string& Alias : Owner->IndexAliases(A.K, A.Name))
            if (Zones = Ix.DefinedIn((uint32_t)A.K, Alias); !Zones.empty()) break;
    return Zones;
}

std::vector<size_t> ZoneIndex::ListedIn(const AssetId& A) const
{
    if (IsSideKind(Owner, A.K)) return {};
    const auto It = SideWhere.find({ A.K, Lower(A.Name) });
    return It == SideWhere.end() ? std::vector<size_t>() : It->second;
}

std::vector<size_t> ZoneIndex::HeldIn(const AssetId& A) const
{
    auto In = DefinedIn(A);
    return In.empty() ? ListedIn(A) : In;
}

std::vector<size_t> ZoneIndex::PartIn(const std::string& Type, uint64_t Hash) const
{
    return Ix.PartIn(Type, Hash);
}

namespace
{
    std::shared_ptr<const ZoneIndex::Reporter> Reporting(const ExportOptions& Options);

    // An index kept before a side kind (or before its version: SideKinds) is not made again: the
    // zones that may hold one (IDiskGame::IndexRereads) read again, their assets of those kinds and
    // their labels kept beside it (SaveSide); what it did as report lines ("" when the side file is
    // this index's). Cancelled: asked again by the next run
    std::string ShelfUpgrade(const IDiskGame& Game, const SideShelf& Shelf, const ExportOptions& Options, const std::string& Install,
                             const std::vector<std::string>& Names, const std::string& File, const wolff::TypeList& Types, const std::string& Key,
                            const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel)
    {
        if (SideFresh(Game, Shelf, File)) return std::string();
        const std::string Versions = SideVersions(Game, Shelf);
        const std::string Beside = File + Shelf.Suffix;
        const auto Begin = Clock::now();
        const auto Told = Reporting(Options);
        const auto Log = Told && Told->Log ? Told->Log : std::function<void(const std::string&)>();
        // one process reads them at a time (its own lock, apart from the build's: For holds that
        // one while it calls this); one that waited finds the side file made
        wolff::IndexLock Lock;
        if (!Lock.Acquire(Beside + ".lock", Cancel || !Told ? Cancel : Told->Cancel, [&] {
                if (Log) Log("install index: another GrayWolf is adding " + Versions + " to it, waiting for it");
            }))
            return std::string();
        if (SideFresh(Game, Shelf, File)) return std::string();
        ExportOptions Indexing = Options;
        Indexing.Indexing = true;
        std::vector<wolff::IndexedZone> Read(Names.size());
        // what the side file there already holds at its version is kept, the zones of the rest read again
        const OldSide Old = ReadOldSide(Game, Shelf, File, Names.size());
        // each zone's kinds it is read again for (Kind::Model: its listed models)
        std::vector<std::vector<Kind>> ReadFor(Names.size());
        size_t Again = 0;
        for (size_t Z = 0; Z < Names.size(); Z++)
        {
            for (const Kind K : Shelf.Kinds)
                if (!Old.Kept.count(K) && Game.IndexRereads(K, Names[Z])) ReadFor[Z].push_back(K);
            if (!Old.ListedKept && Game.IndexLists(Names[Z])) ReadFor[Z].push_back(Kind::Model);
            Read[Z].Done = ReadFor[Z].empty();
            Again += Read[Z].Done ? 0 : 1;
        }
        if (Log)
            Log("install index kept before " + Versions + ": " + std::to_string(Again) + " of " + std::to_string(Names.size()) +
                " zones read again for them, the index kept");
        wolff::IndexBuild B;
        B.Zones = Names;
        B.Types = Types;
        B.Key = Key + " side " + Versions;
        B.Format = Format;
        B.PartialFile = Beside + ".partial";
        B.Resolve = [&](size_t Z, std::string& Path) {
            // (behind the GUI: each worker at background priority from its first zone; the workers end with the build)
            if (thread_local bool Low = false; Options.IndexInBackground && !Low)
                Low = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != 0;
            std::vector<std::string> Paths;
            std::string Why;
            const std::lock_guard<std::mutex> G(PackageLock());
            if (!Game.ResolveZones(Install, { Names[Z] }, Options, Paths, Why) || Paths.empty()) return false;
            Path = Paths.front();
            return true;
        };
        // a zone whose own asset list holds none of what it is read again for is not walked
        // (IDiskGame::HeadCounts): what its walk would give, nothing of those kinds and no label
        // (GRAYWOLF_INDEX_NO_HEAD=1: every zone walked, as before, to compare the side files)
        std::atomic<size_t> Skipped{ 0 }, Headless{ 0 };
        char NoHead[8] = {};
        const bool Heads = !GetEnvironmentVariableA("GRAYWOLF_INDEX_NO_HEAD", NoHead, sizeof(NoHead)) || NoHead[0] != '1';
        B.Read = [&](size_t Z, const std::string& Path) {
            if (std::map<Kind, size_t> Counts; Heads && Game.HeadCounts(Path, Counts))
            {
                if (std::all_of(ReadFor[Z].begin(), ReadFor[Z].end(), [&](Kind K) {
                        const auto It = Counts.find(K);
                        return It != Counts.end() && It->second == 0;
                    }))
                {
                    Skipped++;
                    wolff::IndexedZone E;
                    E.Done = true;
                    return E;
                }
            }
            else
                Headless++;
            return Shelf.Rest ? ReadZone(Game, Indexing, Path) : ReadZoneSide(Game, Indexing, Path, Shelf);
        };
        B.Step = Step || !Told ? Step : Told->Step;
        B.Cancel = Cancel || !Told ? Cancel : Told->Cancel;
        const unsigned Cores = ExportWriters::PhysicalCores();
        B.Threads = Game.IndexInParallel() ? (Options.Threads ? Options.Threads : std::clamp(Cores > 2 ? Cores - 2 : 2u, 2u, 8u)) : 1;
        const bool Read0 = wolff::BuildZones(B, Read);
        if (!Step && Told && Told->Finished) Told->Finished();   // (the run's phase, when it stepped it)
        if (!Read0) return std::string();
        for (auto& E : Read) std::erase_if(E.Parts, [](const auto& P) { return P.first == AgainPart; });
        auto Side = TakeSide(Read);
        LabelMap Labels;
        if (Shelf.Rest && !Old.AllKept(Shelf))
        {
            // the language zones' texts are encrypted with the string cipher (Black Ops 7's, Modern Warfare
            // 4's): its table first, as a run that reads strings loads it (the one kept beside the index, else
            // published or rebuilt); without it every text reads empty and the side is kept without labels
            if (Game.CipherStrings() != nullptr)
            {
                CipherProgress CP;
                CP.Log = Log;
                CP.Cancel = B.Cancel;
                std::map<std::string, size_t> Counters;
                if (std::string Why; !EnsureStringCipher(Game, Options, Install, CP, Counters, Why) && Log)
                    Log("install index labels: no string cipher (" + Why + "); encrypted texts are left out");
            }
            Labels = ResolveLabels(Game, Indexing, Install, Names, Read, Log);
            std::erase_if(Labels, [&](const auto& L) { return Old.Has(L.first.first); });
        }
        // the old labels: those of a kind kept, and of the others where the zones read again said none (the
        // assets kept below from zones not read again)
        for (const auto& [A, Roles] : Old.Labels)
            if (Old.Has(A.first)) Labels[{ A.first, Lower(A.second) }] = Roles;
            else Labels.emplace(std::pair(A.first, Lower(A.second)), Roles);
        for (size_t Z = 0; Z < Side.size(); Z++)
        {
            // a part kept is taken from the old file, not from a zone read again for another; of a kind not
            // kept, the old file's assets of a zone not read again for it stay (a camo the full build found
            // outside the zones IndexRereads names: Modern Warfare 4's 379, 346 in its global zones)
            std::erase_if(Side[Z], [&](const auto& E) { return Old.Has(E.first.K); });
            for (const auto& E : Old.Assets[Z])
                if (Old.Has(E.first.K) || !(IsSideKind(E.first.K) ? Game.IndexRereads(E.first.K, Names[Z]) : Game.IndexLists(Names[Z])))
                    Side[Z].push_back(E);
        }
        SaveSide(Game, Shelf, File, Side, Labels);
        std::error_code Ec;
        fs::remove(B.PartialFile, Ec);
        size_t Assets = 0;
        for (const auto& Z : Side) Assets += Z.size();
        if (Log)
            Log("install index: " + std::to_string(Assets) + " " + Versions + " assets, " + std::to_string(Labels.size()) + " labelled, " +
                std::to_string(Skipped.load()) + " zones skipped by their asset list, " + std::format("{:.1f}", Since(Begin)) + " s");
        const std::string Of = Shelf.Rest ? "index_side_" : Shelf.Has(Kind::Sound) ? "index_sounds_" : "index_effects_";
        return Of + "zones=" + std::to_string(Again) + "\n" + Of + "head_skipped=" + std::to_string(Skipped.load()) + "\n" + Of + "headless=" +
               std::to_string(Headless.load()) + "\n" + Of + "assets=" + std::to_string(Assets) + "\n" + Of + "labels=" +
               std::to_string(Labels.size()) + "\n" + Of + "seconds=" + std::format("{:.1f}", Since(Begin)) + "\n";
    }

    // The files, the effects' and the sounds' only for a run that needs them (ExportOptions::EffectsIndexed, SoundsIndexed)
    std::string SideUpgrade(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const std::vector<std::string>& Names,
                            const std::string& File, const wolff::TypeList& Types, const std::string& Key,
                            const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel)
    {
        std::string Out = ShelfUpgrade(Game, MainShelf, Options, Install, Names, File, Types, Key, Step, Cancel);
        if (Options.EffectsIndexed) Out += ShelfUpgrade(Game, EffectShelf, Options, Install, Names, File, Types, Key, Step, Cancel);
        if (Options.SoundsIndexed) Out += ShelfUpgrade(Game, SoundShelf, Options, Install, Names, File, Types, Key, Step, Cancel);
        return Out;
    }
}

std::unique_ptr<ZoneIndex> ZoneIndex::Kept(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, bool Upgrade,
                                             const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel)
{
    const auto Start = std::chrono::steady_clock::now();
    std::vector<std::string> Names;
    std::string Error;
    if (!Game.IndexedZones(Install, Options, Names, Error)) return nullptr;
    auto Out = std::unique_ptr<ZoneIndex>(new ZoneIndex());
    Out->Owner = &Game;
    Out->File = KeptFile(Game, Options, Install, ".gwi");
    if (!Out->Ix.LoadMapped(Out->File, std::string()) || Out->Ix.Zones() != Names)
    {
        Out->File = KeptFile(Game, Options, Install, ".idx");
        if (!Out->Ix.LoadText(Out->File, std::string(), TextFormat) || Out->Ix.Zones() != Names) return nullptr;
    }
    // (its side kinds added when it was kept before them, the file itself as it is: SideUpgrade)
    if (Upgrade && Out->Ix.Mapped()) Out->BuildTimes += SideUpgrade(Game, Options, Install, Names, Out->File, Types(), "stamp " + IndexStamp(Out->File), Step, Cancel);
    Out->Took();
    Out->Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
    return Out;
}

std::string CamoIndex::Label(const std::string& Camo) const
{
    const auto It = Labels.find(Lower(Camo));
    return It != Labels.end() ? It->second : std::string();
}

std::shared_ptr<const CamoIndex> CamoIndex::Of(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const ZoneIndex* Read)
{
    struct Held
    {
        std::chrono::steady_clock::time_point When;
        std::string Files;
        std::shared_ptr<const CamoIndex> Said;
    };
    static std::mutex Lock;
    static std::map<std::string, Held> Known;
    const std::string File = KeptFile(Game, Options, Install, ".gwi");
    std::string Files;
    for (const std::string& F : { File, KeptFile(Game, Options, Install, ".idx"), File + ".side" })
    {
        std::error_code Ec;
        const auto When = fs::last_write_time(F, Ec);
        Files += Ec ? " -" : " " + std::to_string(When.time_since_epoch().count());
    }
    const std::lock_guard<std::mutex> G(Lock);
    Held& H = Known[File];
    const auto Now = std::chrono::steady_clock::now();
    if (H.Said && H.Files == Files && Now - H.When < std::chrono::minutes(5)) return H.Said;
    H = {};
    const auto Own = Read != nullptr ? nullptr : ZoneIndex::Kept(Game, Options, Install);
    const ZoneIndex* Ix = Read != nullptr ? Read : Own.get();
    if (Ix == nullptr) return nullptr;
    auto Out = std::make_shared<CamoIndex>();
    Out->File = Ix->File;
    for (size_t Z = 0; Z < Ix->Zones().size(); Z++)
        if (Game.IndexRereads(Kind::Camo, Ix->Zones()[Z]))
            if (const auto& A = Ix->SideAssets[Z]; std::any_of(A.begin(), A.end(), [](const auto& I) { return I.K == Kind::Camo; })) Out->Zones.push_back(Ix->Zones()[Z]);
    for (const auto& [Of, Roles] : Ix->Labels)
        if (const auto Name = Roles.find("name"); Of.first == Kind::Camo && Name != Roles.end()) Out->Labels.emplace(Of.second, Name->second);
    H = { Now, Files, Out };
    return Out;
}

std::unique_ptr<ZoneIndex> ZoneIndex::Build(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                                            const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel,
                                            std::string& Error)
{
    const auto Start = Clock::now();
    std::vector<std::string> Names;
    if (!Game.IndexedZones(Install, Options, Names, Error)) return nullptr;
    const double Listed = Since(Start);
    // the game's own Oodle, when none is beside the exe
    Game.OodleFromInstall() ? Siren::AddSearchDir(fs::path(Install).wstring()) : Siren::NeverSearch(fs::path(Install).wstring());
    // the reader's key, as Export takes it: from the first zone that opens
    std::string ReaderKey;
    bool Opened = false;
    std::string FirstWhy;
    for (const auto& N : Names)
    {
        std::vector<std::string> Paths;
        std::string Why;
        if (!Game.ResolveZones(Install, { N }, Options, Paths, Why) || Paths.empty()) continue;
        if (const auto Zone = Game.Open(Paths.front(), Options, Why))
        {
            ReaderKey = Zone->IndexKey();
            Opened = true;
            break;
        }
        if (FirstWhy.empty()) FirstWhy = N + ": " + Why;
        if (Cancel != nullptr && Cancel->load()) break;
    }
    // no zone of the install opens (a missing Oodle DLL): said, not an index with nothing in it
    if (!Opened && !FirstWhy.empty() && !(Cancel != nullptr && Cancel->load()))
    {
        Error = "no zone opened (" + FirstWhy + ")";
        return nullptr;
    }
    const double Keyed = Since(Start) - Listed;
    // (asked for: with its effects, in an index kept before them too)
    ExportOptions Whole = Options;
    Whole.EffectsIndexed = Whole.SoundsIndexed = true;
    auto Out = For(Game, Whole, Install, ReaderKey, Step, Cancel, Error, false);
    if (Out && Out->Built)
        Out->BuildTimes = "index_seconds_list=" + std::to_string(Listed) + "\nindex_seconds_key=" + std::to_string(Keyed) + "\n" + Out->BuildTimes;
    return Out;
}

namespace
{
    std::mutex ReporterLock;
    std::shared_ptr<const ZoneIndex::Reporter> CurrentReporter;

    // The run's reporter; none behind the GUI (IndexInBackground): the run there is a preview's or an
    // export's going on beside it, which neither logs that work, steps for it nor cancels it
    std::shared_ptr<const ZoneIndex::Reporter> Reporting(const ExportOptions& Options)
    {
        if (Options.IndexInBackground) return nullptr;
        const std::lock_guard<std::mutex> G(ReporterLock);
        return CurrentReporter;
    }

    // The install's zone files as they are now: each listed zone's size and write time, with its
    // update patch's (.fp, .fd) beside, and a CASC install's build file. A game update that
    // rewrites a zone changes it, and so the index's key: the index is made again. Kept a few
    // minutes per install (the readers ask for the index more than once a run; 16 000 files).
    std::string FilesStamp(const std::string& Install, const std::vector<std::string>& Names)
    {
        static std::mutex Lock;
        static std::map<std::string, std::pair<std::chrono::steady_clock::time_point, std::string>> Kept;
        std::string Of = Lower(fs::absolute(Install).string()) + "|" + std::to_string(Names.size());
        if (!Names.empty()) Of += "|" + Names.front() + "|" + Names.back();
        const auto Now = std::chrono::steady_clock::now();
        {
            const std::lock_guard<std::mutex> G(Lock);
            if (const auto It = Kept.find(Of); It != Kept.end() && Now - It->second.first < std::chrono::minutes(5)) return It->second.second;
        }
        std::string Text;
        std::error_code Ec;
        const auto Add = [&](const fs::path& P) {
            const auto Size = fs::file_size(P, Ec);
            if (Ec) return false;
            const auto When = fs::last_write_time(P, Ec);
            if (Ec) return false;
            Text += P.filename().string() + " " + std::to_string(Size) + " " + std::to_string(When.time_since_epoch().count()) + "\n";
            return true;
        };
        const fs::path Root(Install);
        std::set<fs::path> Packages;   // (a zone held in a package: the package, once)
        for (const auto& N : Names)
        {
            bool Found = false;
            for (fs::path P : { Root / N, Root / (N + ".ff") })
                if (fs::is_regular_file(P, Ec) && Add(P))
                {
                    for (const char* Patch : { ".fp", ".fd" }) Add(fs::path(P).replace_extension(Patch));
                    Found = true;
                    break;
                }
            if (const fs::path Package = (Root / N).parent_path(); !Found && Packages.insert(Package).second && fs::is_regular_file(Package, Ec))
                Add(Package);
        }
        for (const char* Build : { ".build.info", ".product.db" }) Add(Root / Build);
        const std::string Stamp = Hex16(Fnv1a(Text));
        const std::lock_guard<std::mutex> G(Lock);
        Kept[Of] = { Now, Stamp };
        return Stamp;
    }

    // FilesStamp's text from the folders' listings (one FindFirstFileEx per folder, the sizes and
    // write times as the folder lists them) instead of three calls per file: Black Ops 6's 10 013
    // zones in 30 ms, not 3 s. A folder's listing may lag a file's own record (a file still being
    // written), so For tries this stamp first and FilesStamp's when its index does not match.
    std::string ListedFilesStamp(const std::string& Install, const std::vector<std::string>& Names)
    {
        struct Entry
        {
            uint64_t Size = 0;
            int64_t When = 0;
            bool File = false, Odd = false;   // Odd: a link, read as FilesStamp reads it
        };
        std::unordered_map<std::wstring, Entry> Listed;   // lower-case full path
        std::set<std::wstring> Folders;
        const auto LowerW = [](std::wstring S) {
            for (auto& C : S) C = (wchar_t)towlower(C);
            return S;
        };
        const auto List = [&](const fs::path& Folder) {
            const std::wstring Key = LowerW(Folder.wstring());
            if (!Folders.insert(Key).second) return;
            WIN32_FIND_DATAW D;
            const HANDLE H = FindFirstFileExW((Folder / L"*").c_str(), FindExInfoBasic, &D, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
            if (H == INVALID_HANDLE_VALUE) return;
            do
            {
                Entry E;
                E.Size = (uint64_t)D.nFileSizeHigh << 32 | D.nFileSizeLow;
                E.When = (int64_t)((uint64_t)D.ftLastWriteTime.dwHighDateTime << 32 | D.ftLastWriteTime.dwLowDateTime);
                E.File = (D.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
                E.Odd = (D.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                Listed[Key + L"\\" + LowerW(D.cFileName)] = E;
            } while (FindNextFileW(H, &D));
            FindClose(H);
        };
        std::string Text;
        std::error_code Ec;
        // (as FilesStamp: is_regular_file, file_size, last_write_time; a link read the same way)
        const auto Find = [&](const fs::path& P, Entry& E) {
            List(P.parent_path());
            const auto It = Listed.find(LowerW(P.parent_path().wstring()) + L"\\" + LowerW(P.filename().wstring()));
            if (It == Listed.end()) return false;
            E = It->second;
            if (!E.Odd) return true;
            E.File = fs::is_regular_file(P, Ec);
            E.Size = E.File ? fs::file_size(P, Ec) : 0;
            if (!Ec) E.When = (int64_t)fs::last_write_time(P, Ec).time_since_epoch().count();
            return !Ec;
        };
        const auto Add = [&](const fs::path& P) {
            Entry E;
            if (!Find(P, E) || !E.File) return false;
            Text += P.filename().string() + " " + std::to_string(E.Size) + " " + std::to_string(E.When) + "\n";
            return true;
        };
        const fs::path Root(Install);
        std::set<fs::path> Packages;   // (a zone held in a package: the package, once, as FilesStamp)
        for (const auto& N : Names)
        {
            bool Found = false;
            for (fs::path P : { Root / N, Root / (N + ".ff") })
            {
                Entry E;
                if (Find(P, E) && E.File && Add(P))
                {
                    for (const char* Patch : { ".fp", ".fd" }) Add(fs::path(P).replace_extension(Patch));
                    Found = true;
                    break;
                }
            }
            if (const fs::path Package = (Root / N).parent_path(); !Found && Packages.insert(Package).second)
                if (Entry E; Find(Package, E) && E.File) Add(Package);
        }
        for (const char* Build : { ".build.info", ".product.db" }) Add(Root / Build);
        return Hex16(Fnv1a(Text));
    }
}

std::string ZoneFilesStamp(const std::string& Install, const std::vector<std::string>& Names)
{
    return FilesStamp(Install, Names);
}

std::string InstallFilesStamp(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install)
{
    std::vector<std::string> Names;
    std::string Error;
    if (Install.empty() || !Game.IndexedZones(Install, Options, Names, Error) || Names.empty()) return std::string();
    return ListedFilesStamp(Install, Names);
}

struct ZoneIndex::ReporterScope::Gate
{
    std::shared_mutex Lock;   // shared by the calls going on, whole to end them
    bool Live = true;
};

ZoneIndex::ReporterScope::ReporterScope(Reporter R) : Told(std::make_shared<Gate>())
{
    const auto WhileLive = [this]<class... A>(std::function<void(A...)>& F) {
        if (!F) return;
        F = [G = Told, Call = std::move(F)](A... Given) {
            const std::shared_lock<std::shared_mutex> L(G->Lock);
            if (G->Live) Call(Given...);
        };
    };
    WhileLive(R.Log);
    WhileLive(R.Step);
    WhileLive(R.Finished);
    const std::lock_guard<std::mutex> G(ReporterLock);
    CurrentReporter = std::make_shared<const Reporter>(std::move(R));
}

ZoneIndex::ReporterScope::~ReporterScope()
{
    {
        const std::lock_guard<std::mutex> G(ReporterLock);
        CurrentReporter.reset();
    }
    const std::unique_lock<std::shared_mutex> L(Told->Lock);
    Told->Live = false;
}

std::unique_ptr<ZoneIndex> ZoneIndex::For(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                                          const std::string& ReaderKey, const std::function<void(size_t, size_t)>& Step,
                                          const std::atomic<bool>* Cancel, std::string& Error, bool AcceptUnweighed)
{
    const auto Start = std::chrono::steady_clock::now();
    const StageClock::Stage Timed("install index");
    auto Out = std::unique_ptr<ZoneIndex>(new ZoneIndex());
    Out->Owner = &Game;
    std::vector<std::string> Names;
    {
        const StageClock::Stage Listing("install index: zones listed");
        if (!Game.IndexedZones(Install, Options, Names, Error)) return nullptr;
    }
    Game.OodleFromInstall() ? Siren::AddSearchDir(fs::path(Install).wstring()) : Siren::NeverSearch(fs::path(Install).wstring());
    std::string Stamp;
    const auto KeyOf = [&](int Version) {
        std::string KeyText = "format " + std::to_string(Version) + "\n" + Game.Id() + "\n" + Lower(fs::absolute(Install).string()) +
                              "\n" + ReaderKey + "\nfiles " + Stamp + "\n";
        for (const auto& N : Names) KeyText += N + "\n";
        return Hex16(Fnv1a(KeyText));
    };
    const std::string File = KeptFile(Game, Options, Install, ".gwi");
    // the folders' listings first (ListedFilesStamp), each file's own record when they miss
    {
        const StageClock::Stage Stamping("install index: files' stamp");
        Stamp = ListedFilesStamp(Install, Names);
    }
    if (Out->Ix.LoadMapped(File, KeyOf(Format)) && Out->Ix.Zones().size() == Names.size())
    {
        const StageClock::Stage Side("install index: side file");
        Out->File = File;
        Out->BuildTimes += SideUpgrade(Game, Options, Install, Names, File, Types(), KeyOf(Format), Step, Cancel);
        Out->Took();
        Out->Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        return Out;
    }
    {
        const StageClock::Stage Stamping("install index: files' stamp, one by one");
        Stamp = FilesStamp(Install, Names);
    }
    const std::string Key = KeyOf(Format);
    const std::string TextFile = KeptFile(Game, Options, Install, ".idx");   // the text index of before
    Out->File = File;

    const auto Done = [&] {
        if (!Out->Built) Out->BuildTimes += SideUpgrade(Game, Options, Install, Names, File, Types(), Key, Step, Cancel);
        Out->Took();
        Out->Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        // the install's folder beside its index (KeptInstalls): an install no detection finds is found again
        const std::string Beside = KeptFile(Game, Options, Install, ".install");
        std::error_code Ec;
        if (!fs::exists(Beside, Ec)) std::ofstream(Beside, std::ios::binary) << fs::absolute(Install).string() << "\n";
        return std::move(Out);
    };
    wolff::InstallIndex& Ix = Out->Ix;

    // one GrayWolf process makes an install's index at a time (the GUI, a CLI run, an MCP server's
    // children: two writing its partial file at once left zones listing another zone's assets): the
    // lock beside it held from here to the partial file's removal; one that waited finds the index
    // made just below and reads it. A killed holder's lock goes with its process.
    wolff::IndexLock Building;
    {
        const auto Told = Reporting(Options);
        if (!Building.Acquire(File + ".lock", Cancel || !Told ? Cancel : Told->Cancel, [&] {
                if (Told && Told->Log) Told->Log("install index: another GrayWolf is making it, waiting for it");
            }))
        {
            Error = "cancelled";
            return nullptr;
        }
    }

    // the kept file, when its key is this one: read in place; one kept before weights: what an
    // export asks of it, until the install is indexed again (Build: the weights of the size estimate)
    if (Ix.LoadMapped(File, Key) && Ix.Zones().size() == Names.size()) return Done();
    if (AcceptUnweighed && Ix.LoadMapped(File, KeyOf(Unweighed)) && Ix.Zones().size() == Names.size()) return Done();
    // a text index of before, read and written as one (then read in place, as any later run reads it)
    if (Ix.LoadText(TextFile, Key, TextFormat) && Ix.Zones().size() == Names.size())
    {
        if (Ix.SaveMapped(File, Key)) Ix.LoadMapped(File, Key);
        return Done();
    }

    // built: every zone opened by a pool of workers (wolff::BuildZones), each result kept per zone
    // and added in zone order, so the file is the one a serial build writes. Said in the run's log
    // first: made once per install, again only when the game's files (or GrayWolf's readers) change
    Out->Built = true;
    std::error_code Had;
    const bool Stale = fs::exists(File, Had) || fs::exists(TextFile, Had);
    const auto Report = Reporting(Options);
    if (Report && Report->Log)
        Report->Log(Stale ? "install index out of date (the game's files changed since it was made, or GrayWolf's readers did): "
                            "made again, once, " + std::to_string(Names.size()) + " zones"
                          : "making the install index, once for this install: " + std::to_string(Names.size()) +
                            " zones; later exports read it, made again only when the game's files change");
    const auto& Stepping = Step || !Report ? Step : Report->Step;
    const std::atomic<bool>* Stopping = Cancel || !Report ? Cancel : Report->Cancel;
    // stepped through the run's reporter: told when the build ends, whatever way (its phase cleared)
    struct Ending
    {
        const Reporter* R;
        ~Ending()
        {
            if (R && R->Finished) R->Finished();
        }
    } End{ !Step && Report ? Report.get() : nullptr };
    ExportOptions Indexing = Options;
    Indexing.Indexing = true;
    wolff::IndexBuild B;
    B.Zones = Names;
    B.Types = Types();
    B.Key = Key;
    B.Format = Format;
    B.PartialFile = File + ".partial";
    // (ResolveZones by one worker at a time: it may extract the zone from a package)
    // each zone's stages (TimesReport), the workers numbered as they first take one
    std::vector<ZoneTimes> Times(Names.size());
    std::atomic<unsigned> Workers{ 0 };
    const auto WorkerId = [&] {
        thread_local const void* Of = nullptr;
        thread_local unsigned Id = 0;
        if (Of != &Workers)
        {
            Of = &Workers;
            Id = Workers++;
        }
        return Id;
    };
    B.Resolve = [&](size_t Z, std::string& Path) {
        ZoneTimes& T = Times[Z];
        T.Read = true;
        T.Worker = WorkerId();
        T.Start = Clock::now();
        std::vector<std::string> Paths;
        std::string Why;
        const std::lock_guard<std::mutex> G(PackageLock());
        const auto Locked = Clock::now();
        T.ResolveWait = Since(T.Start, Locked);
        const bool Ok = Game.ResolveZones(Install, { Names[Z] }, Options, Paths, Why) && !Paths.empty();
        T.End = Clock::now();
        T.Resolve = Since(Locked, T.End);
        if (!Ok) return false;
        Path = Paths.front();
        std::error_code Ec;
        T.File = fs::file_size(Path, Ec);
        return true;
    };
    // the string cipher's rebuild (DiskGame.Cipher.cpp) riding this build when the install has no
    // table kept: each zone's strings taken while the index has it open, the rest read after
    std::map<std::string, size_t> CipherCounters;
    auto Harvest = CipherHarvest::Begin(Game, Options, Install, &CipherCounters);
    // what the game gathers from the zones besides (IndexRides)
    auto Ride = Game.IndexRides(Install, Indexing);
    B.Read = [&](size_t Z, const std::string& Path) {
        ZoneTimes& T = Times[Z];
        T.Admit = Since(T.End);
        auto E = ReadZone(Game, Indexing, Path, Harvest.get(), Names[Z], &T, Ride.get());
        T.End = Clock::now();
        return E;
    };
    B.Step = Stepping;
    B.Cancel = Stopping;
    // the physical cores but two by default (the machine stays usable), 2 at least, 8 at most (MW4's
    // 6 708 zones on 12 cores: 128 s on 8 workers, 135 s on 10, 131 s on 20 and 1 GB more: the
    // served session, one zone at a time, is the limit), 1 for a game whose IndexInParallel is false;
    // a budget of GRAYWOLF_INDEX_BUDGET_MB (4096 by default). Zones read from a hard disk
    // (OnSpinningDisk) are loaded one at a time (IndexDiskLock), the rest of their reading side by side.
    const unsigned Cores = ExportWriters::PhysicalCores();
    B.Threads = Game.IndexInParallel() ? (Options.Threads ? Options.Threads : std::clamp(Cores > 2 ? Cores - 2 : 2u, 2u, 8u)) : 1;
    struct HardDisk
    {
        bool On = false;
        ~HardDisk()
        {
            if (On) HardDiskBuilds--;
        }
    } Spinning;
    if (B.Threads > 1 && !Names.empty())
    {
        std::vector<std::string> First;
        std::string Why;
        const std::lock_guard<std::mutex> G(PackageLock());
        if (Game.ResolveZones(Install, { Names.front() }, Options, First, Why) && !First.empty() && OnSpinningDisk(First.front()))
        {
            Spinning.On = true;
            HardDiskBuilds++;
        }
    }
    if (char Mb[32] = {}; GetEnvironmentVariableA("GRAYWOLF_INDEX_BUDGET_MB", Mb, sizeof(Mb)) && std::strtoull(Mb, nullptr, 10) > 0)
        B.BudgetBytes = std::strtoull(Mb, nullptr, 10) << 20;
    std::vector<wolff::IndexedZone> Read;
    const auto Zones = Clock::now();
    const double Before = Since(Start, Zones);
    if (!wolff::BuildZones(B, Read))
    {
        Error = "cancelled";
        return nullptr;
    }
    // what the ride gathered complete: the zones that waited on it read again, one at a time
    if (Ride) Ride->Finished();
    size_t ReadAgain = 0;
    for (size_t Z = 0; Z < Read.size(); Z++)
    {
        if (!WaitsAgain(Read[Z])) continue;
        if (Stopping != nullptr && Stopping->load())
        {
            Error = "cancelled";
            return nullptr;
        }
        std::string Path;
        if (B.Resolve(Z, Path))
        {
            const double Admitted = Times[Z].Admit;
            Read[Z] = B.Read(Z, Path);
            Times[Z].Admit = Admitted;
        }
        Read[Z].Done = true;
        std::erase_if(Read[Z].Parts, [](const auto& P) { return P.first == AgainPart; });
        ReadAgain++;
    }
    const auto Built = Clock::now();
    // (GRAYWOLF_INDEX_DUMP=<file>: what each zone gave, as text, to compare two builds)
    if (char Dump[MAX_PATH] = {}; GetEnvironmentVariableA("GRAYWOLF_INDEX_DUMP", Dump, sizeof(Dump)))
    {
        std::ofstream D(Dump, std::ios::binary | std::ios::trunc);
        for (size_t Z = 0; Z < Read.size(); Z++)
        {
            const auto& E = Read[Z];
            D << "zone\t" << Names[Z] << "\t" << E.Size << (Times[Z].SoundsStopped ? "\tsounds_stopped" : "") << "\n";
            // (the dry run's work, apart: the measure a cap is chosen by)
            if (Times[Z].SoundsRan)
                D << "\tsounds_dry\t" << Times[Z].SoundsHanded << "\t" << Times[Z].SoundBytes << "\t" << Times[Z].Sounds << "\n";
            for (size_t I = 0; I < E.Defined.size(); I++)
            {
                const wolff::AssetWeight W = I < E.Weights.size() ? E.Weights[I] : wolff::AssetWeight();
                D << "\t" << E.Defined[I].Type << "\t" << wolff::InstallIndex::Escaped(E.Defined[I].Name) << "\t" << W.Bytes << "\t" << W.A << "\t"
                  << W.B << "\t" << W.C << "\n";
            }
            for (const auto& [T, H] : E.Parts) D << "\tpart\t" << T << "\t" << H << "\n";
        }
    }
    // the labels the zones asked for, from their language zones (taken out of the parts); with the string
    // cipher rebuilt by this build (Harvest), encrypted texts read empty until its end: the asks kept, resolved again there
    std::vector<wolff::IndexedZone> Asked(Harvest ? Read.size() : 0);
    for (size_t Z = 0; Z < Asked.size(); Z++)
        std::copy_if(Read[Z].Parts.begin(), Read[Z].Parts.end(), std::back_inserter(Asked[Z].Parts), IsLabelPart);
    const auto Labelling = Clock::now();
    const LabelMap Labels = ResolveLabels(Game, Indexing, Install, Names, Read, Report && Report->Log ? Report->Log : std::function<void(const std::string&)>());
    const double LabelSeconds = Since(Labelling);
    const auto Side = TakeSide(Read);
    Ix.SetZones(Names);
    wolff::AddZones(Ix, Read, &Out->Renamed);
    Read.clear();
    const auto Added = Clock::now();
    // read back in place: what every later run reads, the build's memory let go
    if (Ix.SaveMapped(File, Key)) Ix.LoadMapped(File, Key);
    SaveSide(Game, MainShelf, File, Side, Labels);
    SaveSide(Game, EffectShelf, File, Side, {});
    SaveSide(Game, SoundShelf, File, Side, {});
    std::error_code Ec;
    fs::remove(File + ".partial", Ec);
    Building.Release();   // (the cipher's fit below writes nothing of the index)
    Out->BuildTimes = TimesReport(Names, Times, B.Threads, Since(Zones, Built),
                                  { { "before", Before }, { "add", Since(Built, Added) }, { "write", Since(Added) } },
                                  Report && Report->Log ? Report->Log : std::function<void(const std::string&)>());
    Out->BuildTimes += "index_zones_read_again=" + std::to_string(ReadAgain) + "\nindex_hard_disk=" + std::to_string(Spinning.On ? 1 : 0) + "\n";
    Out->BuildTimes += "index_labels=" + std::to_string(Labels.size()) + "\nindex_seconds_labels=" + std::format("{:.1f}", LabelSeconds) + "\n";
    const auto Fitting = Clock::now();
    if (Harvest)
    {
        // (its phase on the run's progress: the zones the index does not open, then the fit)
        CipherProgress CP;
        CP.Log = [&](const std::string& Line) {
            Out->CipherLog += Line + "\n";
            if (Report && Report->Log) Report->Log(Line);
        };
        CP.Step = Stepping;
        CP.Cancel = Stopping;
        std::string Why;
        if (!Harvest->Finish(Game, Options, CP, CipherCounters, Why))
            CP.Log("string cipher not rebuilt: " + Why + "; encrypted strings are left out");
        else if (std::any_of(Asked.begin(), Asked.end(), [](const auto& E) { return !E.Parts.empty(); }))
        {
            // the labels again, the texts now read; the side file rewritten when they say more
            const LabelMap Again = ResolveLabels(Game, Indexing, Install, Names, Asked, CP.Log);
            wolff::IndexLock Lock;
            if (Again.size() > Labels.size() && Lock.Acquire(File + ".side.lock", Stopping)) SaveSide(Game, MainShelf, File, Side, Again);
            Out->BuildTimes += "index_labels_after_cipher=" + std::to_string(Again.size()) + "\n";
        }
        Out->CipherCounters = std::move(CipherCounters);
    }
    Out->BuildTimes += "index_seconds_cipher=" + std::to_string(Since(Fitting)) + "\n";
    return Done();
}

namespace
{
    // One zone, a model in it; OnOpen called as it is opened
    struct TestZone : IDiskZone
    {
        const std::string Called = "one";
        const std::string& Name() const override { return Called; }
        bool WalkedToEnd() const override { return true; }
        void Defines(std::vector<AssetId>& Out) const override { Out.push_back({ Kind::Model, "a_model" }); }
    };
    struct TestGame : IDiskGame
    {
        std::function<void()> OnOpen;
        const char* Id() const override { return "index_selftest"; }
        const char* Title() const override { return "Index self-test"; }
        const char* Engine() const override { return "TEST"; }
        std::unique_ptr<IDiskZone> Unopened() const override { return std::make_unique<TestZone>(); }
        bool IndexWeighsSounds() const override { return false; }
        bool IndexedZones(const std::string&, const ExportOptions&, std::vector<std::string>& Names, std::string&) const override
        {
            Names = { "one.ff" };
            return true;
        }
        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const ExportOptions&, std::vector<std::string>& Out,
                          std::string&) const override
        {
            for (const auto& N : Names) Out.push_back((fs::path(Install) / N).string());
            return true;
        }
        std::unique_ptr<IDiskZone> Open(const std::string&, const ExportOptions&, std::string&) const override
        {
            if (OnOpen) OnOpen();
            return std::make_unique<TestZone>();
        }
    };
}

std::string ReporterSelfTest(const std::string& Dir)
{
    std::string Failures;
    // what a run is told of an index made (or its side file caught up) on another thread, the run ending
    // while that thread has a zone open (Outlives), or after it
    struct Heard
    {
        std::atomic<bool> Ended{ false };
        std::atomic<size_t> During{ 0 }, After{ 0 };
        void operator()() { (Ended.load() ? After : During)++; }
    };
    size_t Nth = 0;
    const auto Run = [&](bool Upgrade, bool Background, bool Outlives) {
        const std::string What = std::string(Upgrade ? "side file" : "index") + (Background ? ", in the background" : "") + (Outlives ? ", past its run" : "");
        TestGame Game;
        ExportOptions O;
        O.Cache = (fs::path(Dir) / std::to_string(Nth++)).string();
        O.IndexInBackground = Background;
        std::string Error;
        if (Upgrade)
        {
            if (!ZoneIndex::For(Game, O, Dir, "key", nullptr, nullptr, Error)) Failures += "FAIL ReporterSelfTest: no index (" + Error + ")\n";
            std::error_code Ec;
            fs::remove(KeptFile(Game, O, Dir, ".gwi.side"), Ec);
        }
        Heard Told;
        std::promise<void> Opened, Ended;
        std::once_flag Once;
        Game.OnOpen = [&] {
            std::call_once(Once, [&] {
                Opened.set_value();
                if (Outlives) Ended.get_future().wait();
            });
        };
        auto Scope = std::make_unique<ZoneIndex::ReporterScope>(ZoneIndex::Reporter{
            [&](const std::string&) { Told(); }, [&](size_t, size_t) { Told(); }, [&] { Told(); }, nullptr });
        bool Made = false;
        std::thread Other([&] {
            const auto Ix = Upgrade ? ZoneIndex::Kept(Game, O, Dir, true) : ZoneIndex::For(Game, O, Dir, "key", nullptr, nullptr, Error);
            Made = Ix && Ix->SideKept();
        });
        Opened.get_future().wait();
        if (!Outlives) Other.join();
        Scope.reset();
        Told.Ended = true;
        Ended.set_value();
        if (Outlives) Other.join();
        if (!Made) Failures += "FAIL ReporterSelfTest: " + What + ": not made\n";
        if (Told.After.load() != 0) Failures += "FAIL ReporterSelfTest: " + What + ": told a run that ended (" + std::to_string(Told.After.load()) + " times)\n";
        if ((Told.During.load() != 0) == Background)
            Failures += "FAIL ReporterSelfTest: " + What + ": " + (Background ? "told a run it is no part of\n" : "its run was told nothing\n");
    };
    for (const bool Upgrade : { false, true })
        for (const bool Background : { false, true })
            for (const bool Outlives : { false, true }) Run(Upgrade, Background, Outlives);
    return Failures;
}
}
