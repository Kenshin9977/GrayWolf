#pragma once

// The camo items of Black Ops 6 and 7, Modern Warfare 4 and III: the script bundles of a zone whose
// "ref" is a camo's name (its hash the camo asset's at 0), holding what the game shows of the camo:
// its display name ("name", a localized string), icon image, weapon ("weaponref"), unlock (a record
// {label, arguments}: "Camouflage Maître Prestige d'arme niveau &&1" with "250"). The camo kind
// (ZonekitZone::ExportsCamos) names a camo no index names after its item's ref; the install index
// keeps its display name, its weapon's and its unlock text in the install's language (Labels).

#include "DiskGame.h"
#include "ZonekitZone.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace IwCamoItems
{
    using Json = nlohmann::ordered_json;

    // the key of a bundle's "ref" field: the FNV-1a 64 of "ref"
    uint64_t RefKey();

    struct Item
    {
        std::string Bundle;   // the bundle's name as the script bundles kind gives it
        int64_t Pos = -1;     // the bundle in the zone (ZonekitZone::CamoLayout::ItemAt)
        std::string Ref;      // the camo's name
        std::string Weapon;   // its weaponref, "" for none
        uint64_t Name = 0;    // its display name's localize hash
        std::vector<ZonekitZone::BundleItem::Label> Unlock;   // its {label, arguments} records
    };
    // the camos' items among the zone's bundles holding a ref (ZonekitZone::BundleItems(RefKey())):
    // those whose ref hashes (Hash: the game's asset name hash) to one of Camos, by camo hash
    std::map<uint64_t, Item> Find(const std::vector<ZonekitZone::BundleItem>& Bundles, const std::set<uint64_t>& Camos,
                                  const std::function<uint64_t(const std::string&)>& Hash);

    // a camo's item in the zone by the camo's hash, -1 for none
    inline int64_t PlaceOf(const std::map<uint64_t, Item>& Items, uint64_t Camo)
    {
        const auto It = Items.find(Camo);
        return It != Items.end() ? It->second.Pos : -1;
    }

    // What the install index looks up for a camo of zone Zone (its file name without extension):
    // "name" its display name, "weapon" its weapon's (WeaponKeys: the localize keys a weapon name
    // may have, in the "global" zone or its own), "challenge" its unlock text with its arguments.
    // Localized: a localize hash as the zones' Strings name it
    void Asks(const DiskGame::AssetId& Camo, const Item& I, const std::string& Zone, const std::function<std::string(uint64_t)>& Localized,
              const std::function<std::vector<std::string>(const std::string& Weapon)>& WeaponKeys, std::vector<DiskGame::IDiskZone::LabelAsk>& Out);
    // the localize keys a weapon's name may have: <its first word>_weapon/<weapon> (Black Ops 7's
    // sat_weapon/sat_sm_gecko, in fra_global), weapon/<weapon>; Hash and Localized the game's
    std::vector<std::string> WeaponKeys(const std::string& Weapon, const std::function<uint64_t(const std::string&)>& Hash,
                                        const std::function<std::string(uint64_t)>& Localized);
    // the camo kind's Describe (ZonekitZone::CamoLayout) for a zone's camos (Camos: id -> name, Mask
    // the bits its items are keyed by): display_name, weapon, weapon_name, challenge (those the index
    // kept for the install found: Index) and "item", the item's tree (the zone's script bundles
    // kind, Bundles: those bundles alone read)
    void Describe(const std::map<uint64_t, std::string>& Camos, const std::map<uint64_t, Item>& Items, uint64_t Mask,
                  const DiskGame::IDiskZone::Exporter* Bundles, const DiskGame::ZoneIndex* Index, std::map<uint64_t, Json>& Out);

    // a script bundle tree's fields (ZonekitZone::ExportsBundleTrees' JSON) as {key: value}, a
    // record's and an array's records likewise
    Json Values(const Json& Fields);

    // the items' trees as the zone's script bundles kind (Bundles) reads them in memory, those
    // bundles alone (nothing written), each as Values plus "bundle", by camo hash
    std::map<uint64_t, Json> Read(const DiskGame::IDiskZone::Exporter& Bundles, const std::map<uint64_t, Item>& Items);
}
