#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The in-game names ("AK-27", "Wirecutter (Mike Harper)", "Toshin") of what the assets' code names name
// ("sat_vm_ar_kite_idle", "body_c_sat_usa_pl_black_seal", "mp_sat_roji"), resolved when an asset is searched or shown:
// nothing of it is in the install index. Four groups of names, an asset having one of each at most:
// - weapons: weapon_names.json beside the exe's zonekit profiles (tools/weapon-names/weapon_names.py writes it, its
//   sources and credits in its header);
// - operators with their skins, and camos: display_names.json there (tools/display-names/display_names.py, from the
//   games' own files);
// - levels: the install's own, as its zones are named (DiskGame::LevelNames).
// The rules, one for every game:
// - a name is cut into its words (letters and digits, lower case); a code name is one or more words
//   in a row ("ar_kite"), never part of a word;
// - a "weak" code name, a common word by itself ("bar", "atlas", the level "hill"), counts only in a name with a word
//   of its group too (the table's "context": vm, wpn, weapon, reticle... for the weapons), or that is it alone;
// - of a group an asset has one: a code name before a weak one, then the one of most words, then the first.
namespace InGameNames
{
    enum class Group : uint8_t { Weapon, Operator, Camo, Level };
    constexpr size_t Groups = 4;

    constexpr int None = -1;
    // what an asset's name names, per group (Table::Name's), None for none
    struct Found
    {
        std::array<int16_t, Groups> Of{ None, None, None, None };
        bool Any() const { return Of != std::array<int16_t, Groups>{ None, None, None, None }; }
    };

    struct Entry
    {
        std::string Name;   // "Wirecutter (Mike Harper)": both are names of it
        std::vector<std::string> Codes, Weak;
        // other names that find it, never shown: an asset several skins wear is shown as one and found by each.
        // Name may be empty then: found by these, shown as none
        std::vector<std::string> Also = {};
    };

    class Table
    {
    public:
        Table() = default;
        // the names a file's text (JSON: weapon_names.json's shape) has for a game id
        Table(const std::string& Json, const std::string& GameId) { Read(Json, GameId); }
        void Read(const std::string& Json, const std::string& GameId);
        void Add(Group Of, const std::vector<Entry>& Entries, const std::vector<std::string>& Context = {});

        bool Empty() const { return Names.empty(); }
        size_t Size() const { return Names.size(); }
        size_t Size(Group Of) const;
        // what an asset's name names
        Found Find(std::string_view AssetName) const;
        // an in-game name, "" for None
        const std::string& Name(int Index) const;
        // the one shown: the weapon's before the operator's, the camo's, the level's
        std::string NameOf(std::string_view AssetName) const
        {
            for (const int16_t N : Find(AssetName).Of)
                if (!Name(N).empty()) return Name(N);
            return std::string();
        }

        // A name filter ("a,b", ExportNaming::NameFilter) with the code names of each thing a part
        // names whole ("AK-27", "ak27", "ak 27", "Toshin") after it, matched as whole words: what an export's
        // name filter keeps. Unchanged when no part is an in-game name.
        std::string Expanded(const std::string& NameFilter) const;

    private:
        friend class Query;
        struct Start
        {
            std::string Text;             // the name from one of its words on, letters and digits only: "ak27", "27"
            std::vector<uint16_t> Ends;   // where its words end in it
            bool Title = false;           // the name's first word, or an operator's after its skin's
        };
        struct Named
        {
            std::string Name;
            Group Of;
            std::vector<Start> Starts;
            std::vector<std::string> Titles;   // the names whole: "wirecutter", "mikeharper"
            std::vector<std::string> Codes, Weak;
        };
        struct Code
        {
            std::vector<std::string> Words;
            uint16_t At;   // the word it is looked up by, of Words
            Group Of;
            bool Weak;
            int Index;
        };
        struct Hash
        {
            using is_transparent = void;
            size_t operator()(std::string_view S) const { return std::hash<std::string_view>()(S); }
        };
        using WordSet = std::unordered_set<std::string, Hash, std::equal_to<>>;
        std::vector<Named> Names;
        std::unordered_map<std::string, std::vector<Code>, Hash, std::equal_to<>> ByWord;
        std::array<WordSet, Groups> Context;

        static bool Answers(const Named& N, const std::string& Run);
    };

    // A game's names in the files shipped, read once ("bo1-oat" has bo1's); an empty one for a game no file
    // names or when they are missing.
    const Table& Of(const std::string& GameId);
    // The same with an install's levels: (zone as the install lists it, its level's name), DiskGame::LevelNames'
    Table With(const std::string& GameId, const std::vector<std::pair<std::string, std::string>>& Levels);

    // A search: what an asset's name must hold. An asset matches when its name holds the text as it
    // is typed (the search there always was), or when every word of it (those after a '!' none) is in
    // its name or in an in-game name of it: words in a row are read as one too, punctuation aside ("AK-27",
    // "ak27", "ak 27"), from the start of a word of the in-game name on ("magnum" finds ".44 Magnum").
    // A weapon's name answers from two characters on ("ak"); an operator's, a camo's and a level's, which are common
    // words, only to words of it whole ("harper"), or to its first four letters ("wire").
    class Query
    {
    public:
        Query(const Table& Names, const std::string& Text);
        bool Empty() const { return Whole.empty(); }
        // a word of it names something of the table
        bool NamesAny() const { return Named; }
        // whether LowerName can be of a name the text names, without looking for its own (Table::Find, 20 times
        // slower): it holds a word of the code names of one
        bool MayName(const std::string& LowerName) const
        {
            return Named && (Near.size() > 32 || std::any_of(Near.begin(), Near.end(), [&](const auto& W) { return LowerName.find(W) != std::string::npos; }));
        }
        // LowerName: what is searched, in lower case; Names: Table::Find's of the asset
        bool Matches(const std::string& LowerName, const Found& Names) const;

    private:
        std::string Whole;
        std::vector<std::string> Wanted, Refused;
        std::vector<uint64_t> Covers;   // per name of the table: which of Wanted it answers
        std::vector<bool> Refuses;      // per name: one of Refused names it
        std::vector<std::string> Near;  // a word of each code name of what it names
        bool Named = false;
    };

    // the rules on a table of its own, and the files shipped: failures, one per line
    std::string SelfTest();
}
