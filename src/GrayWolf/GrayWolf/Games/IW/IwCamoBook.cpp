#include "stdafx.h"

#include "Games/IW/IwCamoBook.h"
#include "AppLog.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "LiveExport.h"

#include <algorithm>
#include <execution>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace IwCamoBook
{
using DiskGame::Kind;
using IwCamoLook::Json;
using ExportNaming::Lower;

// Every camo of an install; and which show on a weapon's material, worked out the first time one saying the same
// (Maker::Takes) is listed: nothing else of a material plays a part
struct Book
{
    std::vector<std::shared_ptr<const Json>> Camos;
    enum : int8_t { Unknown = -1, Covers = 1, Moves = 2 };
    mutable std::mutex Lock;
    mutable std::unordered_map<std::string, std::vector<int8_t>> Shown;   // what Takes says -> of each camo
};

namespace
{
    constexpr int Reading = 1;   // what a camo's JSON holds: another number has the kept ones read again

    // the zones holding an install's camos, the file they are kept in and what it starts with
    struct Place
    {
        std::vector<std::string> Zones;
        std::string File, Key;
    };
    Place PlaceOf(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install, const DiskGame::CamoIndex& Index,
                  const std::string& ReaderKey)
    {
        std::error_code Ec;
        return { Index.Zones, DiskGame::KeptFile(Game, Options, Install, ".camos"),
                 std::format("{} {} {} {}", Reading, ReaderKey, DiskGame::ZoneFilesStamp(Install, Index.Zones),
                             std::filesystem::last_write_time(Index.File, Ec).time_since_epoch().count()) };
    }

    std::shared_ptr<Book> Load(const Place& At)
    {
        std::ifstream In(At.File, std::ios::binary);
        std::string Line;
        if (!In || !std::getline(In, Line) || Line != At.Key) return nullptr;
        std::vector<std::string> Lines;
        while (std::getline(In, Line)) Lines.push_back(std::move(Line));
        auto Out = std::make_shared<Book>();
        Out->Camos.resize(Lines.size());
        // (a line a camo, megabytes of them)
        std::for_each(std::execution::par, Lines.begin(), Lines.end(), [&](const std::string& L) {
            if (Json J = Json::parse(L, nullptr, false); J.is_object()) Out->Camos[(size_t)(&L - Lines.data())] = std::make_shared<const Json>(std::move(J));
        });
        return std::find(Out->Camos.begin(), Out->Camos.end(), nullptr) == Out->Camos.end() ? Out : nullptr;
    }

    // Read from their zones, whole and alone, and kept; null when none is found
    std::shared_ptr<Book> Read(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install, const Place& At,
                               const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel)
    {
        AppLog::Timer T("camos of " + std::to_string(At.Zones.size()) + " zones");
        auto Out = std::make_shared<Book>();
        std::set<std::string> Seen;
        const DiskGame::PartialScope Whole(nullptr);
        DiskGame::ExportOptions Alone = Options;
        Alone.ZoneAlone = true;
        for (size_t N = 0; N < At.Zones.size(); N++)
        {
            if (Cancel != nullptr && Cancel->load()) return nullptr;
            if (Step) Step(N, At.Zones.size());
            const std::string& Z = At.Zones[N];
            std::vector<std::string> Found;
            std::string Why;
            if (!Game.ResolveZones(Install, { Z }, Options, Found, Why) || Found.empty()) continue;
            const auto Zone = Game.Open(Found.front(), Alone, Why);
            if (!Zone)
            {
                AppLog::Log().warn("camos: {}: {}", Z, Why);
                continue;
            }
            DiskGame::Context C;
            C.OnTree = [&](const std::string& Name, Json& Tree) {
                Tree.erase("item");
                if (Seen.insert(Lower(Name)).second) Out->Camos.push_back(std::make_shared<const Json>(std::move(Tree)));
            };
            DiskGame::Totals Counts;
            Zone->Export(Kind::Camo, C, Counts);
        }
        if (Out->Camos.empty()) return nullptr;
        // (whole before it takes the file's name: another GrayWolf may read it)
        const std::string Part = std::format("{}.{}-{}", At.File, GetCurrentProcessId(), GetCurrentThreadId());
        std::error_code Ec;
        std::ofstream To(Part, std::ios::binary);
        To << At.Key << '\n';
        for (const auto& J : Out->Camos) To << J->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
        To.close();
        if (To) std::filesystem::rename(Part, At.File, Ec);
        if (!To || Ec) std::filesystem::remove(Part, Ec);
        return Out;
    }

    // Every camo of the install, null when none is found
    std::shared_ptr<const Book> For(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install,
                                    const DiskGame::CamoIndex& Index)
    {
        static std::mutex Lock;
        static std::map<std::string, std::pair<std::string, std::shared_ptr<const Book>>> Open;   // by file: its key
        if (Index.Zones.empty()) return nullptr;
        const std::lock_guard<std::mutex> Hold(Lock);
        const Place At = PlaceOf(Game, Options, Install, Index, Asking.IndexKey());
        auto& Known = Open[At.File];
        if (Known.second && Known.first == At.Key) return Known.second;
        auto Out = Load(At);
        if (!Out || Out->Camos.empty())
        {
            const bool Parked = Asking.Park();   // (set aside meanwhile)
            Out = Read(Game, Options, Install, At, nullptr, nullptr);
            if (Parked) Asking.Resume();
        }
        if (Out) Known = { At.Key, Out };
        return Out;
    }
}

namespace
{
    // the camos of Black Ops 7's engine: which of a material's layers has a slot for one
    Maker Layered(const IwCamoLook::Slots& S)
    {
        Maker M;
        M.Make = [S](std::shared_ptr<const Json> Camo, std::string Display) -> std::shared_ptr<const Materials::ICamo> {
            return std::make_shared<IwCamoLook::Wear>(std::move(Camo), std::move(Display), S);
        };
        M.Takes = [S](const Materials::Source& Base) {
            std::string Out;
            for (int K = 0; K < S.Layers; K++)
                if (Base.BySemantic(S.Cover + S.Step * (uint32_t)K) != nullptr) Out += (char)('0' + K);
            return Out;
        };
        return M;
    }
}

bool Kept(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options)
{
    const auto Index = Options.Install.empty() ? nullptr : DiskGame::CamoIndex::Of(Game, Options, Options.Install);
    if (!Index || Index->Zones.empty()) return true;
    const Place At = PlaceOf(Game, Options, Options.Install, *Index, Game.Unopened()->IndexKey());
    std::ifstream In(At.File, std::ios::binary);
    std::string Line;
    return In && std::getline(In, Line) && Line == At.Key;
}

void Keep(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel)
{
    if (Kept(Game, Options)) return;
    if (const auto Index = DiskGame::CamoIndex::Of(Game, Options, Options.Install))
        Read(Game, Options, Options.Install, PlaceOf(Game, Options, Options.Install, *Index, Game.Unopened()->IndexKey()), Step, Cancel);
}

Camos::Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install,
             const IwCamoLook::Slots& S)
    : Camos(Asking, Game, Options, Install, Layered(S))
{
}

Camos::Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install, Maker M)
    : As(std::move(M))
{
    if (Game == nullptr || Install.empty()) return;
    Index = DiskGame::CamoIndex::Of(*Game, Options, Install);
    if (Index) All = For(Asking, *Game, Options, Install, *Index);
}

std::string Camos::Display(const Json& J) const
{
    const std::string D = Index->Label(J.value("name", std::string()));
    // (a name still to be written is the game's own stand-in, "#PH:...": none)
    return D.rfind("#PH:", 0) == 0 ? std::string() : !D.empty() ? D : J.value("display_name", std::string());
}

bool OfWeapon(const std::string& Model, const std::string& Weapon)
{
    if (Weapon.empty()) return false;
    // the view and world models' "vm" and "wm" are in no weapon's name
    std::string M = "_" + Lower(Model) + "_";
    for (const char* Part : { "_vm_", "_wm_" })
        if (const size_t At = M.find(Part); At != std::string::npos) M.erase(At, 3);
    return M.find("_" + Lower(Weapon) + "_") != std::string::npos;
}

bool WeaponModel(const std::string& Model)
{
    const std::string M = Lower(Model);
    return M.find("_vm_") != std::string::npos || M.find("_wm_") != std::string::npos || M.rfind("wpn_", 0) == 0 || M.rfind("prop_", 0) == 0;
}

std::vector<DiskGame::IDiskZone::CamoChoice> Camos::Of(const std::string& Model, const std::vector<Materials::Source>& On) const
{
    std::vector<DiskGame::IDiskZone::CamoChoice> Out;
    if (!All) return Out;
    const std::lock_guard<std::mutex> Hold(All->Lock);
    // the model's materials that take a camo, one of those saying the same
    std::map<std::string, std::pair<const Materials::Source*, std::vector<int8_t>*>> Bases;
    for (const auto& M : On)
        if (const std::string Says = As.Takes(M); !Says.empty())
        {
            auto& Shown = All->Shown[Says];
            Shown.resize(All->Camos.size(), Book::Unknown);
            Bases.try_emplace(Says, &M, &Shown);
        }
    if (Bases.empty()) return Out;
    // a camo on one material, as it is worn: what it shows there
    const auto Shows = [&](const std::shared_ptr<const Json>& J, const Materials::Source& M) -> int8_t {
        const auto Camo = As.Make(J, std::string());
        std::vector<Materials::Source> Worn;
        for (const auto& W : Camo->MaterialsFor({ M.Name })) Worn.push_back(LiveExport::SourceOf(W));
        const auto Set = Camo->Describe({ M }, Worn);
        return !Set ? 0 : Set->Moves() ? Book::Covers | Book::Moves : Book::Covers;
    };
    struct Offer { size_t N; bool Own; };
    std::vector<Offer> Offered;
    for (size_t N = 0; N < All->Camos.size(); N++)
    {
        const std::string Weapon = All->Camos[N]->value("weapon", std::string());
        const bool Own = OfWeapon(Model, Weapon);
        if ((Weapon.empty() || Own) && (!As.Suits || As.Suits(Model, *All->Camos[N]))) Offered.push_back({ N, Own });
    }
    const auto Is = [&](const Offer& O) {
        int8_t What = 0;
        for (const auto& [Says, Base] : Bases)
        {
            int8_t& Known = (*Base.second)[O.N];
            if (Known == Book::Unknown) Known = Shows(All->Camos[O.N], *Base.first);
            What |= Known;
        }
        return What;
    };
    // (a second of descriptions the first time, for Black Ops 6 and 7: the first one to make alone, which opens what the
    // zone looks a weapon's material up in, the others side by side; one that throws does so again below)
    const auto New = std::find_if(Offered.begin(), Offered.end(), [&](const Offer& O) {
        return std::any_of(Bases.begin(), Bases.end(), [&](const auto& B) { return (*B.second.second)[O.N] == Book::Unknown; });
    });
    if (New != Offered.end()) Is(*New);
    std::for_each(std::execution::par, Offered.begin(), Offered.end(), [&](const Offer& O) {
        try { Is(O); }
        catch (const std::exception&) { return; }
    });
    for (const Offer& O : Offered)
        if (const int8_t What = Is(O); What & Book::Covers)
        {
            const Json& J = *All->Camos[O.N];
            Out.push_back({ J.value("name", std::string()), Display(J), (What & Book::Moves) != 0, O.Own });
        }
    std::sort(Out.begin(), Out.end(), DiskGame::IDiskZone::CamoChoice::Before);
    return Out;
}

std::shared_ptr<const Materials::ICamo> Camos::Named(const std::string& Name) const
{
    if (!All) return nullptr;
    const std::string Want = Lower(Name);
    for (const auto& J : All->Camos)
        if (Lower(J->value("name", std::string())) == Want) return As.Make(J, Display(*J));
    for (const auto& J : All->Camos)
        if (const std::string D = Display(*J); Lower(D) == Want) return As.Make(J, D);
    return nullptr;
}
}
