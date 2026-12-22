#pragma once

#include "DiskGame.h"
#include "Games/IW/IwCamoLook.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Every camo of an install of Black Ops 7's engine or a neighbour of it, for a weapon of any of its zones: the
// camos are in a few zones of their own (global_shared_mp), the weapons in others. Each camo is its JSON as the camo
// kind writes it (ZonekitZone::ExportsCamos). Read once, those zones opened in turn, and kept beside the install
// index until the game's files or the index change.
namespace IwCamoBook
{
    struct Book;

    // What a game's camos are worn as
    struct Maker
    {
        std::function<std::shared_ptr<const Materials::ICamo>(std::shared_ptr<const IwCamoLook::Json> Camo, std::string Display)> Make;
        // whether a model is offered a camo; none: every camo
        std::function<bool(const std::string& Model, const IwCamoLook::Json& Camo)> Suits;
        // what of a weapon's material tells which camos show on it and move there, "" when none does: two materials saying
        // the same are described once for a list (Book::Shown)
        std::function<std::string(const Materials::Source& Material)> Takes;
    };

    class Camos
    {
    public:
        // Read for the zone Asking (parked meanwhile when their zones are to be opened). None: no install index to say
        // where the camos are, or none of their zones read
        Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install,
              const IwCamoLook::Slots& S = {});
        Camos(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options, const std::string& Install, Maker M);

        // The camos a model of these materials can wear, by its name: its weapon's own (Own), then those of no weapon
        // in particular, each by display name; another weapon's left out
        std::vector<DiskGame::IDiskZone::CamoChoice> Of(const std::string& Model, const std::vector<Materials::Source>& On) const;
        // the camo of that name, its asset's or its display name; null for none
        std::shared_ptr<const Materials::ICamo> Named(const std::string& Name) const;

    private:
        std::string Display(const IwCamoLook::Json& Camo) const;
        std::shared_ptr<const Book> All;
        std::shared_ptr<const DiskGame::CamoIndex> Index;
        Maker As;
    };

    // Whether the install's camos are kept (or it has none its index knows of), and keeping them: IDiskGame::CamosKept, KeepCamos
    bool Kept(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options);
    void Keep(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel);

    // Whether a model is of the weapon a camo names ("sat_sm_gecko": sat_vm_sm_gecko_rec, prop_sat_sm_gecko_execution)
    bool OfWeapon(const std::string& Model, const std::string& Weapon);
    // whether a model's name is a weapon's or a part's of one
    bool WeaponModel(const std::string& Model);
}
