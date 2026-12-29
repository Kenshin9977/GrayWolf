#include "stdafx.h"

#include "Games/IW/IwCamoItems.h"

#include <memory>

namespace IwCamoItems
{
    namespace
    {
        uint64_t Fnv(const char* S)
        {
            uint64_t H = 0xCBF29CE484222325ull;
            for (; *S; S++) H = (H ^ (uint8_t)*S) * 0x100000001B3ull;
            return H;
        }
    }

    uint64_t RefKey()
    {
        return Fnv("ref");
    }

    std::map<uint64_t, Item> Find(const std::vector<ZonekitZone::BundleItem>& Bundles, const std::set<uint64_t>& Camos,
                                  const std::function<uint64_t(const std::string&)>& Hash)
    {
        // the weapon: its weaponref, else the field Black Ops 7's prestige camos name it by (its key's
        // name not known: sat_camo_prestige_183's is sat_sm_gecko, the REV-46)
        static const uint64_t Ref = Fnv("ref"), Name = Fnv("name"), Weapons[] = { Fnv("weaponref"), 0xdf01f9bc55026d73ull };
        std::map<uint64_t, Item> Out;
        for (const auto& B : Bundles)
        {
            const auto R = B.Strings.find(Ref);
            if (R == B.Strings.end() || R->second.empty()) continue;
            const uint64_t Id = Hash(R->second);
            if (!Camos.count(Id)) continue;
            Item I;
            I.Bundle = B.Bundle;
            I.Pos = B.Pos;
            I.Ref = R->second;
            for (const uint64_t Weapon : Weapons)
                if (const auto W = B.Strings.find(Weapon); I.Weapon.empty() && W != B.Strings.end() && !W->second.empty() && W->second != "NONE")
                    I.Weapon = W->second;
            if (const auto N = B.Hashes.find(Name); N != B.Hashes.end()) I.Name = N->second;
            I.Unlock = B.Labels;
            Out.emplace(Id, std::move(I));
        }
        return Out;
    }

    void Asks(const DiskGame::AssetId& Camo, const Item& I, const std::string& Zone, const std::function<std::string(uint64_t)>& Localized,
              const std::function<std::vector<std::string>(const std::string& Weapon)>& WeaponKeys, std::vector<DiskGame::IDiskZone::LabelAsk>& Out)
    {
        if (I.Name != 0) Out.push_back({ Camo, "name", { Localized(I.Name) }, { Zone } });
        if (!I.Weapon.empty() && WeaponKeys) Out.push_back({ Camo, "weapon", WeaponKeys(I.Weapon), { "global", Zone } });
        // (its first unlock record)
        if (!I.Unlock.empty()) Out.push_back({ Camo, "challenge", { Localized(I.Unlock.front().Key) }, { Zone, "global" }, I.Unlock.front().Args });
    }

    std::vector<std::string> WeaponKeys(const std::string& Weapon, const std::function<uint64_t(const std::string&)>& Hash,
                                        const std::function<std::string(uint64_t)>& Localized)
    {
        std::vector<std::string> Out;
        if (const size_t U = Weapon.find('_'); U != std::string::npos) Out.push_back(Localized(Hash(Weapon.substr(0, U) + "_weapon/" + Weapon)));
        Out.push_back(Localized(Hash("weapon/" + Weapon)));
        return Out;
    }

    void Describe(const std::map<uint64_t, std::string>& Camos, const std::map<uint64_t, Item>& Items, uint64_t Mask,
                  const DiskGame::IDiskZone::Exporter* Bundles, const DiskGame::ZoneIndex* Index, std::map<uint64_t, Json>& Out)
    {
        std::map<uint64_t, Item> Here;
        for (const auto& [Id, Name] : Camos)
            if (const auto It = Items.find(Id & Mask); It != Items.end()) Here.emplace(Id, It->second);
        const auto Trees = Bundles != nullptr ? Read(*Bundles, Here) : std::map<uint64_t, Json>();
        for (const auto& [Id, I] : Here)
        {
            Json J = Json::object();
            const DiskGame::AssetId Camo{ DiskGame::Kind::Camo, Camos.at(Id) };
            const auto Label = [&](const char* Role) { return Index != nullptr ? Index->Label(Camo, Role) : std::string(); };
            if (const std::string N = Label("name"); !N.empty()) J["display_name"] = N;
            if (!I.Weapon.empty()) J["weapon"] = I.Weapon;
            if (const std::string W = Label("weapon"); !W.empty()) J["weapon_name"] = W;
            if (const std::string C = Label("challenge"); !C.empty()) J["challenge"] = C;
            if (!I.Unlock.empty() && !I.Unlock.front().Args.empty()) J["challenge_arguments"] = I.Unlock.front().Args;
            if (const auto T = Trees.find(Id); T != Trees.end()) J["item"] = T->second;
            Out[Id] = std::move(J);
        }
    }

    Json Values(const Json& Fields)
    {
        Json Out = Json::object();
        if (!Fields.is_array()) return Out;
        for (const auto& F : Fields)
        {
            if (!F.is_object() || !F.contains("key") || !F["key"].is_string()) continue;
            const Json& V = F.contains("value") ? F["value"] : Json();
            const std::string Type = F.value("type", std::string());
            Json& To = Out[F["key"].get<std::string>()];
            if (Type == "struct" && V.is_array()) To = Values(V);
            else if (Type == "array" && V.is_array())
            {
                To = Json::array();
                for (const auto& E : V) To.push_back(E.is_array() ? Values(E) : E);
            }
            else To = V;
        }
        return Out;
    }

    std::map<uint64_t, Json> Read(const DiskGame::IDiskZone::Exporter& Bundles, const std::map<uint64_t, Item>& Items)
    {
        std::map<uint64_t, Json> Out;
        if (Items.empty()) return Out;
        auto Only = std::make_shared<DiskGame::Selection>();
        std::map<std::string, uint64_t> ByBundle;
        for (const auto& [Id, I] : Items)
        {
            Only->insert({ DiskGame::Kind::ScriptBundles, I.Bundle });
            ByBundle.emplace(I.Bundle, Id);
        }
        DiskGame::Context C;
        C.Only = std::move(Only);
        C.OnTree = [&](const std::string& Stem, Json& Tree) {
            const std::string Name = Tree.value("name", std::string());
            auto It = ByBundle.find(Name.empty() ? Stem : Name);
            if (It == ByBundle.end()) It = ByBundle.find(Tree.value("id", std::string()));
            if (It == ByBundle.end() || !Tree.contains("fields")) return;
            Json Item = Values(Tree["fields"]);
            Item["bundle"] = It->first;
            Out[It->second] = std::move(Item);
        };
        DiskGame::Totals T;
        Bundles(C, T);
        return Out;
    }
}
