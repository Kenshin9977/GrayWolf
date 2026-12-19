#include "stdafx.h"
#include "WeaponNames.h"
#include "ExportNaming.h"

#include <Windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace WeaponNames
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

    // its letters and digits alone, in lower case
    std::string Squashed(const std::string& Text)
    {
        std::string Out = ExportNaming::Lower(Text);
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

    // the table's text: beside the exe (the build copies it to zonekit\profiles), else in a checkout
    // above it (src\GrayWolf\Resources)
    const std::string& FileText()
    {
        static const std::string Text = [] {
            wchar_t Buf[MAX_PATH * 4] = {};
            GetModuleFileNameW(nullptr, Buf, (DWORD)std::size(Buf));
            const fs::path Dir = fs::path(Buf).parent_path();
            const auto Read = [](const fs::path& P) {
                std::ifstream In(P, std::ios::binary);
                std::stringstream S;
                if (In) S << In.rdbuf();
                return S.str();
            };
            std::string Found = Read(Dir / "zonekit" / "profiles" / "weapon_names.json");
            for (fs::path P = Dir; Found.empty() && !P.empty() && P != P.parent_path(); P = P.parent_path())
                Found = Read(P / "src" / "GrayWolf" / "Resources" / "weapon_names.json");
            return Found;
        }();
        return Text;
    }
}

Table::Table(const std::string& Json, const std::string& GameId)
{
    const nlohmann::json J = nlohmann::json::parse(Json, nullptr, false);
    if (!J.is_object() || !J.contains("games") || !J["games"].is_object()) return;
    // a game of another's weapons (a campaign's: "same"), one read by another reader ("bo1-oat")
    std::string Id = GameId;
    if (Id.ends_with("-oat")) Id.resize(Id.size() - 4);
    if (const auto Same = J.find("same"); Same != J.end() && Same->is_object()) Id = Same->value(Id, Id);
    const auto Game = J["games"].find(Id);
    if (Game == J["games"].end() || !Game->is_array()) return;
    std::vector<std::string_view> Cut;
    for (const auto& W : *Game)
    {
        if (!W.is_object()) continue;
        Weapon New{ W.value("name", std::string()), {}, Strings(W, "codes"), Strings(W, "weak") };
        const std::string Lower = ExportNaming::Lower(New.Name);
        Words(Lower, Cut);
        if (Cut.empty()) continue;
        for (const auto& At : Cut) New.Starts.push_back(Squashed(Lower.substr((size_t)(At.data() - Lower.data()))));
        for (const bool Weak : { false, true })
            for (const auto& C : Weak ? New.Weak : New.Codes)
            {
                const std::string Low = ExportNaming::Lower(C);
                Words(Low, Cut);
                if (!Cut.empty()) ByFirstWord[std::string(Cut.front())].push_back({ { Cut.begin(), Cut.end() }, (int)Weapons.size(), Weak });
            }
        Weapons.push_back(std::move(New));
    }
    for (auto& W : Strings(J, "context")) Context.insert(ExportNaming::Lower(W));
}

const std::string& Table::Name(int Weapon) const
{
    static const std::string Nothing;
    return Weapon < 0 || (size_t)Weapon >= Weapons.size() ? Nothing : Weapons[(size_t)Weapon].Name;
}

int Table::Find(std::string_view AssetName) const
{
    if (Weapons.empty()) return None;
    // reused from one name to the next: an index holds a million
    thread_local std::string Lower;
    thread_local std::vector<std::string_view> Cut;
    Lower.assign(AssetName);
    for (char& C : Lower)
        if (C >= 'A' && C <= 'Z') C += 'a' - 'A';
    Words(Lower, Cut);
    const Code* Best = nullptr;
    int InContext = -1;   // not looked at yet
    for (size_t I = 0; I < Cut.size(); I++)
    {
        const auto It = ByFirstWord.find(Cut[I]);
        if (It == ByFirstWord.end()) continue;
        for (const Code& C : It->second)
        {
            if (Best && !(C.Weak != Best->Weak ? Best->Weak : C.Words.size() > Best->Words.size())) continue;
            if (C.Words.size() > Cut.size() - I || !std::equal(C.Words.begin(), C.Words.end(), Cut.begin() + (ptrdiff_t)I)) continue;
            if (C.Weak)
            {
                if (InContext < 0) InContext = std::any_of(Cut.begin(), Cut.end(), [&](std::string_view W) { return Context.contains(W); });
                if (!InContext) continue;
            }
            Best = &C;
        }
    }
    return Best ? Best->Weapon : None;
}

std::string Table::Expanded(const std::string& NameFilter) const
{
    std::string Out = NameFilter;
    std::stringstream Parts(NameFilter);
    for (std::string Part; !Weapons.empty() && std::getline(Parts, Part, ',');)
    {
        const std::string Wanted = Squashed(Part);
        if (Wanted.empty() || Part.find('=') != std::string::npos) continue;
        for (const Weapon& W : Weapons)
            if (W.Starts.front() == Wanted)
                for (const auto& C : W.Codes.empty() ? W.Weak : W.Codes) Out += std::string(",") + ExportNaming::NameFilter::WholeWords + C;
    }
    return Out;
}

const Table& Of(const std::string& GameId)
{
    static std::mutex Lock;
    static std::map<std::string, std::unique_ptr<Table>> Read;
    const std::lock_guard<std::mutex> G(Lock);
    auto& T = Read[GameId];
    if (!T) T = std::make_unique<Table>(FileText(), GameId);
    return *T;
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
    Covers.assign(Names.Weapons.size(), 0);
    Refuses.assign(Names.Weapons.size(), false);
    // Run (two letters or digits and more) begins W's name at one of its words
    const auto Names_ = [](const Table::Weapon& W, const std::string& Run) {
        return Run.size() >= 2 && std::any_of(W.Starts.begin(), W.Starts.end(), [&](const auto& S) { return S.starts_with(Run); });
    };
    for (size_t From = 0; From < Wanted.size(); From++)
    {
        std::string Run;
        uint64_t Bits = 0;
        for (size_t To = From; To < Wanted.size(); To++)
        {
            Run += Squashed(Wanted[To]);
            Bits |= 1ull << To;
            for (size_t W = 0; W < Covers.size(); W++)
                if (Names_(Names.Weapons[W], Run)) Covers[W] |= Bits;
        }
    }
    for (const auto& Term : Refused)
        for (size_t W = 0; W < Refuses.size(); W++)
            if (Names_(Names.Weapons[W], Squashed(Term))) Refuses[W] = true;
}

bool Query::Matches(const std::string& LowerName, int Weapon) const
{
    if (LowerName.find(Whole) != std::string::npos) return true;
    if (Wanted.empty()) return false;
    const bool Known = Weapon >= 0 && (size_t)Weapon < Covers.size();
    const uint64_t Covered = Known ? Covers[(size_t)Weapon] : 0;
    // one word, its name without it: the weapon alone can answer
    if (Wanted.size() == 1 && Refused.empty()) return Covered != 0;
    if (Known && Refuses[(size_t)Weapon]) return false;
    for (size_t I = 0; I < Wanted.size(); I++)
        if (!(Covered >> I & 1) && LowerName.find(Wanted[I]) == std::string::npos) return false;
    return std::none_of(Refused.begin(), Refused.end(), [&](const auto& T) { return LowerName.find(T) != std::string::npos; });
}

std::string SelfTest()
{
    std::string Failures;
    const auto Check = [&](bool Ok, const std::string& What, const std::string& Got = std::string()) {
        if (!Ok) Failures += "FAIL WeaponNames " + What + " (got '" + Got + "')\n";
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
    // the table shipped: read, and its names found by their code names
    const Table& Bo7 = Of("bo7");
    Check(Bo7.NameOf("sat_vm_ar_kite_idle") == "AK-27", "weapon_names.json", std::to_string(Bo7.Size()) + " weapons");
    return Failures;
}
}
