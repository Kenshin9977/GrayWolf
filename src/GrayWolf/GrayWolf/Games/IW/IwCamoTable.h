#pragma once

// What Modern Warfare 2019 and Vanguard show of a weapon camo, the camo asset (global_mp's, its
// images: ZonekitZone::ExportsCamos) holding none of it: code_post_gfx's mp/camotable.csv {index 0,
// name 1, category 3, unlock 4, unlock text key 5, display name key 7, icon 8} (Modern Warfare 2019:
// 504 rows, its camo_01a.., Vanguard's s4_camo_.. and Cold War's ..t9.. camos, Warzone holding all
// three) and its categories' keys (mp/camocategorytable.csv {name 0, key 2}). The texts of those
// keys are the install index's (Asks: IDiskZone::Labels, looked up in the install's text language):
// the names and the categories in <lang>_<camo zone> (fra_global_mp's camos/camo_01a "Serpent du
// desert"), the unlock texts in <lang>_ui. code_post_gfx is walked with the game's profile and read
// beside (IwBeside::Set, not served), once a run and install.

#include "DiskGame.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace IwCamoTable
{
    struct Row
    {
        std::string Name, Category, Unlock;   // the localize keys of its display name, category, unlock text
        nlohmann::ordered_json Json;          // the row's facts (the keys among them)
    };
    struct Facts
    {
        std::map<std::string, Row> Rows;        // by lower-case camo name
        std::map<std::string, size_t> Counts;   // the zones loaded, the rows (camo_table_*)
    };

    struct Source
    {
        const char* Profile = "iw8";   // the zonekit profile walking the zones
        std::string Install;           // the install: the cache key
        // a fast file's path by its name (beside the camo zone, or pulled there from the install), "" when none
        std::function<std::string(const std::string& Name)> Pull;
        // a zone string's text (decrypted when the game encrypted it)
        std::function<std::string(const std::string& Raw)> Clear;
    };

    // The facts of the install's camos, read the first time
    const Facts& Read(const Source& S);

    // What the install index looks up for the camos of zone Zone (its file name without extension)
    // the table names: "name" its display name, "category" its category's, "challenge" its unlock text
    void Asks(const Facts& F, const std::vector<std::string>& Camos, const std::string& Zone, std::vector<DiskGame::IDiskZone::LabelAsk>& Out);
    // A camo's JSON completed: "item" its row, display_name, category_name, challenge as the index
    // kept them (Index, null for none)
    void Describe(const Facts& F, const DiskGame::ZoneIndex* Index, nlohmann::ordered_json& J);

    // The game a camo of a Warzone zone is of, by its name: Vanguard's s4_, Cold War's t9, else Own
    const char* GameOf(const std::string& Camo, const char* Own);
}
