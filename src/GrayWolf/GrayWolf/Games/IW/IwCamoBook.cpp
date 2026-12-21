#include "stdafx.h"

#include "Games/IW/IwCamoBook.h"
#include "AppLog.h"
#include "CoDAssetType.h"
#include "ExportNaming.h"
#include "LiveExport.h"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace IwCamoBook
{
namespace
{
    using DiskGame::Kind;
    using IwCamoLook::Json;
    using ExportNaming::Lower;

    constexpr int Reading = 1;   // what a camo's JSON holds: another number has the kept ones read again

    std::shared_ptr<Book> Kept(const std::string& File, const std::string& Key)
    {
        std::ifstream In(File, std::ios::binary);
        std::string Line;
        if (!In || !std::getline(In, Line) || Line != Key) return nullptr;
        auto Out = std::make_shared<Book>();
        while (std::getline(In, Line))
        {
            Json J = Json::parse(Line, nullptr, false);
            if (!J.is_object()) return nullptr;
            Out->push_back(std::make_shared<const Json>(std::move(J)));
        }
        return Out;
    }

// Every camo of the install, null when none is found
std::shared_ptr<const Book> For(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install,
                                const DiskGame::ZoneIndex& Index)
{
    static std::mutex Lock;
    static std::map<std::string, std::pair<std::string, std::shared_ptr<const Book>>> Open;   // by file: its key
    const std::lock_guard<std::mutex> Hold(Lock);

    std::vector<std::string> Zones;
    for (size_t Z = 0; Z < Index.Zones().size(); Z++)
        if (Game.IndexRereads(Kind::Camo, Index.Zones()[Z]))
            if (const auto& A = Index.Defined(Z); std::any_of(A.begin(), A.end(), [](const auto& I) { return I.K == Kind::Camo; }))
                Zones.push_back(Index.Zones()[Z]);
    if (Zones.empty()) return nullptr;
    std::error_code Ec;
    const std::string File = DiskGame::KeptFile(Game, Options, Install, ".camos");
    const std::string Key = std::format("{} {} {} {}", Reading, Asking.IndexKey(), DiskGame::ZoneFilesStamp(Install, Zones),
                                        std::filesystem::last_write_time(Index.File, Ec).time_since_epoch().count());
    auto& Known = Open[File];
    if (Known.second && Known.first == Key) return Known.second;
    if (const auto Read = Kept(File, Key); Read && !Read->empty())
    {
        Known = { Key, Read };
        return Read;
    }

    AppLog::Timer T("camos of " + std::to_string(Zones.size()) + " zones");
    auto Out = std::make_shared<Book>();
    std::set<std::string> Seen;
    // whole and alone, the asking zone set aside meanwhile
    const bool Parked = Asking.Park();
    const DiskGame::PartialScope Whole(nullptr);
    DiskGame::ExportOptions Alone = Options;
    Alone.ZoneAlone = true;
    for (const std::string& Z : Zones)
    {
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
            if (Seen.insert(Lower(Name)).second) Out->push_back(std::make_shared<const Json>(std::move(Tree)));
        };
        DiskGame::Totals Counts;
        Zone->Export(Kind::Camo, C, Counts);
    }
    if (Parked) Asking.Resume();
    if (Out->empty()) return nullptr;
    {
        // (whole before it takes the file's name: another GrayWolf may read it)
        const std::string Part = std::format("{}.{}", File, GetCurrentProcessId());
        std::ofstream To(Part, std::ios::binary);
        To << Key << '\n';
        for (const auto& J : *Out) To << J->dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
        To.close();
        if (To) std::filesystem::rename(Part, File, Ec);
        if (!To || Ec) std::filesystem::remove(Part, Ec);
    }
    Known = { Key, Out };
    return Out;
}
}

Camos::Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install,
             const IwCamoLook::Slots& S)
    : Camos(Asking, Game, Options, Install, Maker{ [S](std::shared_ptr<const Json> Camo, std::string Display) -> std::shared_ptr<const Materials::ICamo> {
          return std::make_shared<IwCamoLook::Wear>(std::move(Camo), std::move(Display), S);
      }, {} })
{
}

Camos::Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install, Maker M)
    : As(std::move(M))
{
    if (Game == nullptr || Install.empty()) return;
    Index = DiskGame::ZoneIndex::Kept(*Game, Options, Install);
    if (Index) All = For(Asking, *Game, Options, Install, *Index);
}

std::string Camos::Display(const Json& J) const
{
    const std::string D = Index->Label({ Kind::Camo, J.value("name", std::string()) });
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
    std::vector<std::string> Bases;
    for (const auto& M : On) Bases.push_back(M.Name);
    if (Bases.empty() || !All) return Out;
    for (const auto& J : *All)
    {
        const std::string Weapon = J->value("weapon", std::string());
        const bool Own = OfWeapon(Model, Weapon);
        if ((!Weapon.empty() && !Own) || (As.Suits && !As.Suits(Model, *J))) continue;
        const auto Camo = As.Make(J, Display(*J));
        std::vector<Materials::Source> Worn;
        for (const auto& M : Camo->MaterialsFor(Bases)) Worn.push_back(LiveExport::SourceOf(M));
        if (const auto Set = Camo->Describe(On, Worn)) Out.push_back({ Set->Name, Set->Display, Set->Moves(), Own });
    }
    std::sort(Out.begin(), Out.end(), DiskGame::IDiskZone::CamoChoice::Before);
    return Out;
}

std::shared_ptr<const Materials::ICamo> Camos::Named(const std::string& Name) const
{
    if (!All) return nullptr;
    const std::string Want = Lower(Name);
    for (const auto& J : *All)
        if (Lower(J->value("name", std::string())) == Want) return As.Make(J, Display(*J));
    for (const auto& J : *All)
        if (const std::string D = Display(*J); Lower(D) == Want) return As.Make(J, D);
    return nullptr;
}
}
