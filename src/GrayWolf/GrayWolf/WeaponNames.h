#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The weapons' in-game names ("AK-27") for the assets their code names name ("sat_vm_ar_kite_idle"),
// resolved when an asset is searched or shown: nothing of it is in the install index.
// The table is data, weapon_names.json beside the exe's zonekit profiles, keyed by the games' ids
// (tools/weapon-names/weapon_names.py writes it, its sources and credits in its header); the rules here are
// one for every game:
// - a name is cut into its words (letters and digits, lower case); a code name is one or more words
//   in a row ("ar_kite"), never part of a word;
// - a "weak" code name, a common word by itself ("bar", "atlas"), counts only in a name with a
//   word of the weapon kind too (the table's "context": vm, wpn, weapon, reticle...);
// - an asset has one weapon: a code name before a weak one, then the one of most words, then the first.
namespace WeaponNames
{
    constexpr int None = -1;

    class Table
    {
    public:
        // the table's text (JSON) for a game id; empty when it has none
        Table() = default;
        Table(const std::string& Json, const std::string& GameId);

        bool Empty() const { return Weapons.empty(); }
        size_t Size() const { return Weapons.size(); }
        // the weapon an asset's name names, None for none
        int Find(std::string_view AssetName) const;
        // its in-game name, "" for None
        const std::string& Name(int Weapon) const;
        std::string NameOf(std::string_view AssetName) const { return Name(Find(AssetName)); }

        // A name filter ("a,b", ExportNaming::NameFilter) with the code names of each weapon a part
        // names whole ("AK-27", "ak27", "ak 27") after it, matched as whole words: what an export's
        // name filter keeps. Unchanged when no part is a weapon's name.
        std::string Expanded(const std::string& NameFilter) const;

    private:
        friend class Query;
        struct Weapon
        {
            std::string Name;
            std::vector<std::string> Starts;   // the name from each of its words on, letters and digits only: "ak27", "27"
            std::vector<std::string> Codes, Weak;
        };
        struct Code
        {
            std::vector<std::string> Words;
            int Weapon;
            bool Weak;
        };
        struct Hash
        {
            using is_transparent = void;
            size_t operator()(std::string_view S) const { return std::hash<std::string_view>()(S); }
        };
        std::vector<Weapon> Weapons;
        std::unordered_map<std::string, std::vector<Code>, Hash, std::equal_to<>> ByFirstWord;
        std::unordered_set<std::string, Hash, std::equal_to<>> Context;
    };

    // A game's table, read once ("bo1-oat" has bo1's); an empty one for a game the file does not name
    // or when the file is missing.
    const Table& Of(const std::string& GameId);

    // A search: what an asset's name must hold. An asset matches when its name holds the text as it
    // is typed (the search there always was), or when every word of it (those after a '!' none) is in
    // its name or names its weapon: words in a row are read as one too, punctuation aside ("AK-27",
    // "ak27", "ak 27"), from the start of a word of the in-game name on ("magnum" finds ".44 Magnum").
    class Query
    {
    public:
        Query(const Table& Names, const std::string& Text);
        bool Empty() const { return Whole.empty(); }
        // a word of it names a weapon of the table
        bool NamesWeapon() const { return std::any_of(Covers.begin(), Covers.end(), [](uint64_t C) { return C != 0; }); }
        // LowerName: what is searched, in lower case; Weapon: Table::Find's of the asset
        bool Matches(const std::string& LowerName, int Weapon) const;

    private:
        std::string Whole;
        std::vector<std::string> Wanted, Refused;
        std::vector<uint64_t> Covers;   // per weapon: which of Wanted its name answers
        std::vector<bool> Refuses;      // per weapon: one of Refused names it
    };

    // the rules on a table of its own, and the table shipped: failures, one per line
    std::string SelfTest();
}
