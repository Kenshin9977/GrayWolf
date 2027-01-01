#include "stdafx.h"
#include "InGameNames.h"
#include "ExportNaming.h"

#include <Windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <climits>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace InGameNames
{
namespace
{
    bool IsWordChar(char C) { return (C >= 'a' && C <= 'z') || (C >= '0' && C <= '9'); }

    // Text's words (Text in lower case), each a view into it
    void Words(std::string_view Text, std::vector<std::string_view>& Out)
    {
        Out.clear();
        for (size_t I = 0; I < Text.size();)
        {
            while (I < Text.size() && !IsWordChar(Text[I])) I++;
            const size_t From = I;
            while (I < Text.size() && IsWordChar(Text[I])) I++;
            if (I > From) Out.push_back(Text.substr(From, I - From));
        }
    }

    // a name as it is typed on any keyboard, in lower case: "Verr\xC3\xBCckt" is verruckt, "Kowakuj\xC5\x8D" kowakujo
    std::string Plain(const std::string& Text)
    {
        static const std::pair<std::string_view, char> Letters[] = {
            { "\xC3\xA0", 'a' }, { "\xC3\xA1", 'a' }, { "\xC3\xA2", 'a' }, { "\xC3\xA3", 'a' }, { "\xC3\xA4", 'a' }, { "\xC3\xA5", 'a' },
            { "\xC3\x80", 'a' }, { "\xC3\x84", 'a' }, { "\xC3\xA7", 'c' }, { "\xC3\x87", 'c' }, { "\xC3\xA8", 'e' }, { "\xC3\xA9", 'e' },
            { "\xC3\xAA", 'e' }, { "\xC3\xAB", 'e' }, { "\xC3\x89", 'e' }, { "\xC3\x88", 'e' }, { "\xC3\xAD", 'i' }, { "\xC3\xAE", 'i' },
            { "\xC3\xAF", 'i' }, { "\xC3\xB1", 'n' }, { "\xC3\xB3", 'o' }, { "\xC3\xB4", 'o' }, { "\xC3\xB6", 'o' }, { "\xC3\x96", 'o' },
            { "\xC3\xB8", 'o' }, { "\xC5\x8D", 'o' }, { "\xC5\x8C", 'o' }, { "\xC3\xBA", 'u' }, { "\xC3\xBB", 'u' }, { "\xC3\xBC", 'u' },
            { "\xC3\x9C", 'u' }, { "\xC5\xAB", 'u' } };
        std::string Out;
        for (size_t I = 0; I < Text.size(); I++)
        {
            const auto It = (Text[I] & 0x80) == 0 ? std::end(Letters)
                                                  : std::find_if(std::begin(Letters), std::end(Letters), [&](const auto& L) { return Text.compare(I, 2, L.first) == 0; });
            if (It != std::end(Letters)) Out += It->second, I++;
            else Out += Text[I];
        }
        return ExportNaming::Lower(Out);
    }

    // its letters and digits alone, in lower case
    std::string Squashed(const std::string& Text)
    {
        std::string Out = Plain(Text);
        std::erase_if(Out, [](char C) { return !IsWordChar(C); });
        return Out;
    }

    std::vector<std::string> Strings(const nlohmann::json& J, const char* Key)
    {
        std::vector<std::string> Out;
        if (const auto It = J.find(Key); It != J.end() && It->is_array())
            for (const auto& S : *It)
                if (S.is_string()) Out.push_back(S.get<std::string>());
        return Out;
    }

    // a file's text: beside the exe (the build copies it to zonekit\profiles), else in a checkout
    // above it (src\GrayWolf\Resources)
    std::string FileText(const char* Name)
    {
        wchar_t Buf[MAX_PATH * 4] = {};
        GetModuleFileNameW(nullptr, Buf, (DWORD)std::size(Buf));
        const fs::path Dir = fs::path(Buf).parent_path();
        const auto Read = [](const fs::path& P) {
            std::ifstream In(P, std::ios::binary);
            std::stringstream S;
            if (In) S << In.rdbuf();
            return S.str();
        };
        std::string Found = Read(Dir / "zonekit" / "profiles" / Name);
        for (fs::path P = Dir; Found.empty() && !P.empty() && P != P.parent_path(); P = P.parent_path())
            Found = Read(P / "src" / "GrayWolf" / "Resources" / Name);
        return Found;
    }

    // the words that say an asset is a level's: what a level named by one word ("hill") needs beside it
    const std::vector<std::string> LevelContext{ "maps", "map", "loadscreen", "loadingscreen", "compass", "minimap", "mapinfo", "overheadmap" };
}

void Table::Read(const std::string& Json, const std::string& GameId)
{
    const nlohmann::json J = nlohmann::json::parse(Json, nullptr, false);
    if (!J.is_object() || !J.contains("games") || !J["games"].is_object()) return;
    // a game of another's weapons (a campaign's: "same"), one read by another reader ("bo1-oat")
    std::string Id = GameId;
    if (Id.ends_with("-oat")) Id.resize(Id.size() - 4);
    if (const auto Same = J.find("same"); Same != J.end() && Same->is_object()) Id = Same->value(Id, Id);
    const auto Game = J["games"].find(Id);
    if (Game == J["games"].end()) return;
    // weapon_names.json: a list of { name, codes, weak }
    if (Game->is_array())
    {
        std::vector<Entry> Entries;
        for (const auto& W : *Game)
            if (W.is_object()) Entries.push_back({ W.value("name", std::string()), Strings(W, "codes"), Strings(W, "weak") });
        Add(Group::Weapon, Entries, Strings(J, "context"));
        return;
    }
    // display_names.json: { operators: [[name, "code code ~weak"]...], camos: [...], weapons: [...] }; a row's third
    // value, when it has one: the list of its other names (Entry::Also)
    if (!Game->is_object()) return;
    const nlohmann::json Contexts = J.value("context", nlohmann::json::object());
    for (const auto& [Of, Key] : { std::pair{ Group::Weapon, "weapons" }, { Group::Operator, "operators" }, { Group::Camo, "camos" } })
    {
        const auto Rows = Game->find(Key);
        if (Rows == Game->end() || !Rows->is_array()) continue;
        std::vector<Entry> Entries;
        for (const auto& R : *Rows)
        {
            if (!R.is_array() || R.size() < 2 || !R[0].is_string() || !R[1].is_string()) continue;
            Entry E{ R[0].get<std::string>(), {}, {} };
            if (R.size() > 2 && R[2].is_array())
                for (const auto& Other : R[2])
                    if (Other.is_string()) E.Also.push_back(Other.get<std::string>());
            std::istringstream In(R[1].get<std::string>());
            for (std::string C; In >> C;) C.front() == '~' ? E.Weak.push_back(C.substr(1)) : E.Codes.push_back(C);
            Entries.push_back(std::move(E));
        }
        Add(Of, Entries, Strings(Contexts, Key));
    }
}

void Table::Add(Group Of, const std::vector<Entry>& Entries, const std::vector<std::string>& ContextWords)
{
    std::vector<std::string_view> Cut;
    std::unordered_map<std::string, size_t, Hash, std::equal_to<>> Held;   // the codes each word is in
    for (const auto& E : Entries)
        for (const auto* List : { &E.Codes, &E.Weak })
            for (const auto& C : *List)
            {
                const std::string Low = ExportNaming::Lower(C);
                Words(Low, Cut);
                for (const auto W : Cut) Held[std::string(W)]++;
            }
    for (const auto& E : Entries)
    {
        if (Names.size() >= (size_t)INT16_MAX) break;   // (Found's)
        Named New{ E.Name, Of, {}, {}, E.Codes, E.Weak };
        const auto AnswersTo = [&](const std::string& Name) {
            // "Wirecutter (Mike Harper)" is Wirecutter's and Mike Harper's (a weapon's parenthesis is a part of it)
            const std::string Lower = Plain(Name);
            const size_t Second = Of == Group::Weapon ? std::string::npos : Lower.find('(');
            Words(Lower, Cut);
            if (Cut.empty()) return;
            const size_t First = New.Starts.size();
            for (size_t I = 0; I < Cut.size(); I++)
            {
                Start S;
                for (size_t K = I; K < Cut.size(); K++) S.Text += Cut[K], S.Ends.push_back((uint16_t)S.Text.size());
                const size_t At = (size_t)(Cut[I].data() - Lower.data());
                S.Title = I == 0 || (At > Second && (size_t)(Cut[I - 1].data() - Lower.data()) < Second);
                New.Starts.push_back(std::move(S));
            }
            New.Titles.push_back(New.Starts[First].Text);
            if (Second != std::string::npos)
                for (const auto& Part : { Lower.substr(0, Second), Lower.substr(Second) })
                    if (std::string T = Squashed(Part); !T.empty()) New.Titles.push_back(std::move(T));
        };
        AnswersTo(New.Name);
        for (const auto& Other : E.Also) AnswersTo(Other);
        if (New.Starts.empty()) continue;
        for (const bool Weak : { false, true })
            for (const auto& C : Weak ? New.Weak : New.Codes)
            {
                const std::string Low = ExportNaming::Lower(C);
                Words(Low, Cut);
                if (Cut.empty()) continue;
                // looked up by its word fewest codes hold, then the longest ("roji", not "mp", which begins half a
                // game's names)
                const auto Often = [&](size_t I) { return std::pair(Held.find(Cut[I])->second, -(ptrdiff_t)Cut[I].size()); };
                size_t At = 0;
                for (size_t I = 1; I < Cut.size(); I++)
                    if (Often(I) < Often(At)) At = I;
                ByWord[std::string(Cut[At])].push_back({ { Cut.begin(), Cut.end() }, (uint16_t)At, Of, Weak, (int)Names.size() });
            }
        Names.push_back(std::move(New));
    }
    for (const auto& W : ContextWords) Context[(size_t)Of].insert(ExportNaming::Lower(W));
}

size_t Table::Size(Group Of) const
{
    return (size_t)std::count_if(Names.begin(), Names.end(), [&](const Named& N) { return N.Of == Of; });
}

const std::string& Table::Name(int Index) const
{
    static const std::string Nothing;
    return Index < 0 || (size_t)Index >= Names.size() ? Nothing : Names[(size_t)Index].Name;
}

Found Table::Find(std::string_view AssetName) const
{
    Found Out;
    if (Names.empty()) return Out;
    // reused from one name to the next: an index holds a million
    thread_local std::string Lower;
    thread_local std::vector<std::string_view> Cut;
    Lower.assign(AssetName);
    for (char& C : Lower)
        if (C >= 'A' && C <= 'Z') C += 'a' - 'A';
    Words(Lower, Cut);
    struct Pick
    {
        const Code* Of = nullptr;
        size_t At = 0;   // its first word's place
    };
    std::array<Pick, Groups> Best;
    std::array<int, Groups> InContext;   // -1: not looked at yet
    InContext.fill(-1);
    for (size_t I = 0; I < Cut.size(); I++)
    {
        const auto It = ByWord.find(Cut[I]);
        if (It == ByWord.end()) continue;
        for (const Code& C : It->second)
        {
            Pick& B = Best[(size_t)C.Of];
            if (C.At > I) continue;
            const size_t At = I - C.At;
            // before the best so far: strong, then of more words, then first in the name
            if (B.Of && (C.Weak != B.Of->Weak ? C.Weak
                         : C.Words.size() != B.Of->Words.size() ? C.Words.size() < B.Of->Words.size() : At >= B.At)) continue;
            if (C.Words.size() > Cut.size() - At || !std::equal(C.Words.begin(), C.Words.end(), Cut.begin() + (ptrdiff_t)At)) continue;
            if (C.Weak && C.Words.size() != Cut.size())
            {
                int& In = InContext[(size_t)C.Of];
                const WordSet& Near = Context[(size_t)C.Of];
                if (In < 0) In = std::any_of(Cut.begin(), Cut.end(), [&](std::string_view W) { return Near.contains(W); });
                if (!In) continue;
            }
            B = { &C, At };
        }
    }
    for (size_t G = 0; G < Groups; G++)
        if (Best[G].Of) Out.Of[G] = (int16_t)Best[G].Of->Index;
    return Out;
}

std::string Table::Expanded(const std::string& NameFilter) const
{
    std::string Out = NameFilter;
    std::stringstream Parts(NameFilter);
    for (std::string Part; !Names.empty() && std::getline(Parts, Part, ',');)
    {
        const std::string Wanted = Squashed(Part);
        if (Wanted.empty() || Part.find('=') != std::string::npos) continue;
        for (const Named& N : Names)
            if (std::find(N.Titles.begin(), N.Titles.end(), Wanted) != N.Titles.end())
                for (const auto& C : N.Codes.empty() ? N.Weak : N.Codes) Out += std::string(",") + ExportNaming::NameFilter::WholeWords + C;
    }
    return Out;
}

// whether Run (its letters and digits alone) answers the name: see Query
bool Table::Answers(const Named& N, const std::string& Run)
{
    if (Run.size() < 2) return false;
    if (N.Of == Group::Weapon) return std::any_of(N.Starts.begin(), N.Starts.end(), [&](const Start& S) { return S.Text.starts_with(Run); });
    if (std::find(N.Titles.begin(), N.Titles.end(), Run) != N.Titles.end()) return true;
    return Run.size() >= 4 && std::any_of(N.Starts.begin(), N.Starts.end(), [&](const Start& S) {
               return S.Text.starts_with(Run) && (S.Title || std::find(S.Ends.begin(), S.Ends.end(), (uint16_t)Run.size()) != S.Ends.end());
           });
}

const Table& Of(const std::string& GameId)
{
    static const std::string Weapons = FileText("weapon_names.json"), Others = FileText("display_names.json");
    static std::mutex Lock;
    static std::map<std::string, std::unique_ptr<Table>> Read;
    const std::lock_guard<std::mutex> G(Lock);
    auto& T = Read[GameId];
    if (!T)
    {
        T = std::make_unique<Table>(Weapons, GameId);
        T->Read(Others, GameId);
    }
    return *T;
}

Table With(const std::string& GameId, const std::vector<std::pair<std::string, std::string>>& Levels)
{
    Table T = Of(GameId);
    // a level's zones, the shortest name first: one whose words hold another's of the same level is a part of it
    // ("mp_sat_roji_cg_00_tr", "fra_mp_sat_roji")
    std::map<std::string, std::vector<std::string>> Zones;
    for (const auto& [Zone, Level] : Levels)
        if (std::string Z = ExportNaming::Lower(fs::path(Zone).stem().string()); Squashed(Z) != Squashed(Level)) Zones[Level].push_back(std::move(Z));
    std::vector<Entry> Entries;
    for (auto& [Level, Of] : Zones)
    {
        std::sort(Of.begin(), Of.end(), [](const auto& L, const auto& R) { return L.size() != R.size() ? L.size() < R.size() : L < R; });
        Entry E{ Level, {}, {} };
        for (const auto& Z : Of)
        {
            const auto IsPart = [&](const std::string& Whole) { return ("_" + Z + "_").find("_" + Whole + "_") != std::string::npos; };
            if (std::any_of(E.Codes.begin(), E.Codes.end(), IsPart) || std::any_of(E.Weak.begin(), E.Weak.end(), IsPart)) continue;
            (Z.find('_') == std::string::npos ? E.Weak : E.Codes).push_back(Z);
        }
        Entries.push_back(std::move(E));
    }
    T.Add(Group::Level, Entries, LevelContext);
    return T;
}

Query::Query(const Table& Names, const std::string& Text)
    : Whole(ExportNaming::Lower(Text))
{
    std::istringstream In(Whole);
    for (std::string Term; In >> Term;)
    {
        const bool Not = Term.front() == '!';
        if (Not) Term.erase(Term.begin());
        if (!Term.empty()) (Not ? Refused : Wanted).push_back(Term);
    }
    if (Wanted.size() > 64) Wanted.clear();   // (a text, not a search: as it is typed alone)
    Covers.assign(Names.Names.size(), 0);
    Refuses.assign(Names.Names.size(), false);
    for (size_t From = 0; From < Wanted.size(); From++)
    {
        std::string Run;
        uint64_t Bits = 0;
        for (size_t To = From; To < Wanted.size(); To++)
        {
            Run += Squashed(Wanted[To]);
            Bits |= 1ull << To;
            for (size_t N = 0; N < Covers.size(); N++)
                if (Table::Answers(Names.Names[N], Run)) Covers[N] |= Bits, Named = true;
        }
    }
    for (const auto& Term : Refused)
        for (size_t N = 0; N < Refuses.size(); N++)
            if (Table::Answers(Names.Names[N], Squashed(Term))) Refuses[N] = true;
    if (!Named) return;
    for (const auto& [Word, Codes] : Names.ByWord)
        if (std::any_of(Codes.begin(), Codes.end(), [&](const auto& C) { return Covers[(size_t)C.Index] != 0; })) Near.push_back(Word);
}

bool Query::Matches(const std::string& LowerName, const Found& Names) const
{
    if (LowerName.find(Whole) != std::string::npos) return true;
    if (Wanted.empty()) return false;
    uint64_t Covered = 0;
    bool Refusing = false;
    for (const int16_t N : Names.Of)
        if (N >= 0 && (size_t)N < Covers.size()) Covered |= Covers[(size_t)N], Refusing = Refusing || Refuses[(size_t)N];
    // one word, its name without it: an in-game name alone can answer
    if (Wanted.size() == 1 && Refused.empty()) return Covered != 0;
    if (Refusing) return false;
    for (size_t I = 0; I < Wanted.size(); I++)
        if (!(Covered >> I & 1) && LowerName.find(Wanted[I]) == std::string::npos) return false;
    return std::none_of(Refused.begin(), Refused.end(), [&](const auto& T) { return LowerName.find(T) != std::string::npos; });
}

std::string SelfTest()
{
    std::string Failures;
    const auto Check = [&](bool Ok, const std::string& What, const std::string& Got = std::string()) {
        if (!Ok) Failures += "FAIL InGameNames " + What + " (got '" + Got + "')\n";
    };
    const std::string Json = R"({"context": ["vm", "wpn"], "same": {"xsp": "x"}, "games": {"x": [
        {"name": "AK-27", "codes": ["ar_kite"], "weak": ["kite"]}, {"name": "M4A1", "codes": ["ar_mike4"]},
        {"name": ".44 Magnum", "codes": ["anaconda"]}, {"name": "BAR", "weak": ["bar"]}, {"name": "Krig 6", "codes": ["krig6", "ar_kite_long"]}]}})";
    const Table T(Json, "x");
    for (const auto& [Asset, Name] : std::initializer_list<std::pair<const char*, const char*>>{
             { "sat_vm_ar_kite_idle", "AK-27" }, { "SAT_WM_AR_KITE", "AK-27" }, { "wpn/kite_01.wav", "AK-27" }, { "toy_kite_01", "" },
             { "sat_vm_ar_kites", "" }, { "car_kite_x", "" }, { "xar_kite", "" }, { "vm_bar_reload", "BAR" }, { "hud_progress_bar", "" },
             { "crowbar_vm", "" }, { "vm_bar_ar_mike4", "M4A1" }, { "vm_ar_kite_long_x", "Krig 6" }, { "", "" } })
        Check(T.NameOf(Asset) == Name, std::string("asset ") + Asset, T.NameOf(Asset));
    const auto Hits = [&](const char* Text, const char* Asset) { return Query(T, Text).Matches(ExportNaming::Lower(Asset), T.Find(Asset)); };
    for (const char* Text : { "AK-27", "ak27", "ak 27", "AK27 idle", "idle ak 27", "kite", "ar_kite", "ak-27 !reload", "", "27", "sat_vm ak" })
        Check(Hits(Text, "sat_vm_ar_kite_idle"), std::string("search ") + Text);
    for (const char* Text : { "ak-47", "a", "ak27 reload", "ak-27 !idle", "vm !ak27", "!reload", "k27", "7" })
        Check(Hits(Text, "sat_vm_ar_kite_idle") == (std::string(Text) == "a"), std::string("search not ") + Text);
    Check(Hits("magnum", "vm_anaconda") && Hits(".44", "vm_anaconda") && Hits("44 magnum", "vm_anaconda"), "search .44 Magnum");
    Check(Hits("!x", "say_!x") && Hits("a b", "a b c"), "search as it is typed");
    Check(Table(Json, "xsp").Size() == 5 && Table(Json, "x-oat").Size() == 5 && Table(Json, "y").Empty() && Table("{", "x").Empty(), "games");
    // an export's name filter: a weapon's whole name alone
    const auto Keeps = [&](const char* Filter, const char* Asset) { return ExportNaming::NameFilter(T.Expanded(Filter)).Matches(Asset); };
    Check(Keeps("AK-27", "sat_vm_ar_kite_idle") && Keeps("x, ak 27", "sat/wm_AR_KITE") && !Keeps("AK-27", "car_kites") && !Keeps("ak", "vm_ar_kite") &&
              Keeps("bar", "crowbar") && T.Expanded("ak,acog") == "ak,acog" && T.Expanded("").empty(),
          "name filter", T.Expanded("x, ak 27"));
    // operators, camos and levels: a name of each group beside the weapon's, common words asked for whole
    Table G(Json, "x");
    G.Read(R"j({"context": {"camos": ["camo"]}, "games": {"x": {
        "operators": [["Gold Rush (Mike Harper)", "pl_black_seal"], ["Mike Harper", "pl_black"], ["Gold Rush (Wei Lin)", "pl_gold_seal"]], "camos": [["Dark Matter", "camo_dm_01 ~matter"]]}}})j", "x");
    G.Add(Group::Level, { { "Kowakuj\xC5\x8D", { "zm_hornet" }, {} }, { "Den", { "mp_den" }, {} }, { "Hill 400", {}, { "hill" } } }, { "loadscreen" });
    for (const auto& [Asset, Name] : std::initializer_list<std::pair<const char*, const char*>>{
             { "body_c_pl_black_seal", "Gold Rush (Mike Harper)" }, { "head_pl_black_dad", "Mike Harper" }, { "xpl_black_seal", "" }, { "camo_dm_01", "Dark Matter" },
             { "ui_camo_matter", "Dark Matter" }, { "grey_matter", "" }, { "matter", "Dark Matter" }, { "loadscreen_hill", "Hill 400" }, { "hill_rock", "" },
             { "zm_hornet_ar_kite_vm", "AK-27" }, { "loadscreen_zm_hornet", "Kowakuj\xC5\x8D" } })
        Check(G.NameOf(Asset) == Name, std::string("name of ") + Asset, G.NameOf(Asset));
    const auto Finds = [&](const char* Text, const char* Asset) { return Query(G, Text).Matches(ExportNaming::Lower(Asset), G.Find(Asset)); };
    for (const char* Text : { "Harper", "mike harper", "gold rush", "gold", "goldr", "rush", "harper body", "wire !x body" })
        Check(Finds(Text, "body_c_pl_black_seal") == (std::string(Text) != "wire !x body"), std::string("search operator ") + Text);
    Check(Finds("gold rush", "head_pl_gold_seal") && Finds("wei lin", "head_pl_gold_seal") && !Finds("wei lin", "body_c_pl_black_seal"), "search a skin of two operators");
    Check(Query(G, "gold rush").MayName("head_pl_gold_seal") && Query(G, "gold rush").MayName("body_c_pl_black_seal") && !Query(G, "gold rush").MayName("rock"), "search, by code words");
    for (const char* Text : { "go", "gol", "harp ru", "arper", "rus", "harper !gold", "matter" })
        Check(!Finds(Text, "body_c_pl_black_seal"), std::string("search not operator ") + Text);
    Check(Finds("den", "ui_mp_den") && !Finds("de n x", "ui_mp_den") && Finds("kowakujo", "x_zm_hornet") && Finds("ak27 kowakujo", "zm_hornet_ar_kite_vm") &&
              Finds("ak27", "zm_hornet_ar_kite_vm") && !Finds("hill 400", "hill_rock"),
          "search levels");
    const auto Filtered = [&](const char* Filter, const char* Asset) { return ExportNaming::NameFilter(G.Expanded(Filter)).Matches(Asset); };
    Check(Filtered("kowakujo", "zm_hornet_x") && Filtered("Mike Harper", "body_pl_black_dad") && Filtered("Gold Rush", "body_pl_black_seal") && !Filtered("harp", "body_pl_black_seal"),
          "name filter, operators and levels", G.Expanded("Gold Rush"));
    // one asset of several skins: shown as one of them or as none, found by each
    Table S;
    S.Read(R"j({"games": {"x": {"operators": [["Boarding Party (Adler)", "pl_adler_vbss", ["Spotter (Adler)", "Navigator (Adler)"]],
        ["Spotter (Adler)", "pl_adler_vbss_variant_01"], ["", "pl_kit", ["Home (Park)", "Away (Beck)"]]]}}})j", "x");
    const auto Worn = [&](const char* Text, const char* Asset) { return Query(S, Text).Matches(Asset, S.Find(Asset)); };
    Check(S.NameOf("c_pl_adler_vbss_torso") == "Boarding Party (Adler)" && S.NameOf("ui_pl_adler_vbss_variant_01") == "Spotter (Adler)" && S.NameOf("c_pl_kit_head").empty(),
          "shown as one of its names", S.NameOf("c_pl_adler_vbss_torso"));
    for (const char* Text : { "boarding party", "spotter", "Navigator", "navi", "adler", "navigator torso", "boarding party navigator" })
        Check(Worn(Text, "c_pl_adler_vbss_torso"), std::string("search one of its names ") + Text);
    Check(Worn("home", "c_pl_kit_head") && Worn("beck", "c_pl_kit_head") && Query(S, "away").MayName("c_pl_kit_head") && !Worn("adler", "c_pl_kit_head") &&
              !Worn("navigator", "ui_pl_adler_vbss_variant_01") && !Worn("partyspotter", "c_pl_adler_vbss_torso"),
          "search names of their own");
    Check(ExportNaming::NameFilter(S.Expanded("Navigator")).Matches("c_pl_adler_vbss_torso") && !ExportNaming::NameFilter(S.Expanded("Navigator")).Matches("c_pl_kit_head"),
          "name filter, one of its names", S.Expanded("Navigator"));
    const Table L = With("no such game", { { "mp_sat_roji.ff", "Toshin" }, { "mp_sat_roji_cg_00_tr.ff", "Toshin" }, { "french\\fra_mp_sat_roji.ff", "Toshin" }, { "hunted.ff", "Hunted" }, { "icbm.ff", "Ultimatum" } });
    Check(L.Size() == 2 && L.NameOf("mp_sat_roji_x") == "Toshin" && L.NameOf("icbm_tree").empty() && L.NameOf("loadscreen_icbm") == "Ultimatum" &&
              L.Expanded("toshin") == std::string("toshin,") + ExportNaming::NameFilter::WholeWords + "mp_sat_roji",
          "levels of an install", L.Expanded("toshin"));
    // the tables shipped: read, and their names found by their code names
    const Table& Bo7 = Of("bo7");
    Check(Bo7.NameOf("sat_vm_ar_kite_idle") == "AK-27", "weapon_names.json", std::to_string(Bo7.Size(Group::Weapon)) + " weapons");
    return Failures;
}
}
