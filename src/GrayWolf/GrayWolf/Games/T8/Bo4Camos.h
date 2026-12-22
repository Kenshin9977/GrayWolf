#pragma once

// Black Ops 4's weapon camos (the camo kind).
// weapon_camo (0x20) is one weapon family's camos by index {XHash 0, sets 0x10, u32 count 0x18};
// set k {CamoMaterial[] 0, u32 count 8}; CamoMaterial (0x20) {base materials 0, masks 8, channels
// 0x10, u16 count 0x18}; channel (0x40) {material 0, translation 8, scale 0x10, rotation 0x18,
// normal 0x1c, gloss 0x20, tint 0x24, detail map 0x28, height 0x30, scale 0x34} (acts' unlinker).
// Camo k is row k + 1 of the zone's camo index table, named by the attachment table (core_common:
// 58 weapon_camo of 398 indexes; camo_darkmatter is index 44, mtl_wpn_t8_camo_requiem_*); its
// display name a localized string of <lang>_core_bootstrap.

#include "ByteView.h"
#include "Games/Treyarch/TreyarchEffects.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace Bo4Camos
{
    // a camo channel: the camo material over one base material of the weapon
    struct Channel
    {
        std::string Base, Mask, Material, Detail;   // "" when the slot holds none
        float Translation[2]{}, Scale[2]{}, Rotation = 0, NormalBlend = 0, GlossBlend = 0, DetailHeight = 0, DetailScale[2]{};
        uint32_t Tint = 0;
        uint64_t MaterialAddress = 0;   // the camo material, for the material reader (0: none)
        uint64_t MaskAddress = 0;       // the mask's image
    };
    // one weapon_camo asset: its name, the weapons using it (WeaponDef 0xa28), and per camo index
    // its CamoMaterials, each a list of channels
    struct WeaponCamo
    {
        std::string Name;
        std::vector<std::string> Weapons;
        std::vector<std::vector<std::vector<Channel>>> Camos;
    };

    // What the reader reads the zone through
    struct ZoneView
    {
        const ByteView* Image = nullptr;
        std::function<int64_t(uint64_t Address)> Off;           // zone offset, -1 outside
        std::function<uint64_t(int64_t Pos)> Pointer;           // the relocated pointer at a zone offset
        std::function<std::string(int64_t Pos)> ImageName;      // the image at a zone offset, "" none
        std::function<std::string(int64_t Pos)> MaterialName;   // the material at a zone offset
    };
    // A record of a weapon_camo as the zone holds it: the places of its base material, mask, channel, camo
    // material and detail map (-1 none)
    struct Raw
    {
        int64_t Base = -1, Mask = -1, Channel = -1, Material = -1, Detail = -1;
        uint64_t MaskAddress = 0, MaterialAddress = 0;
    };
    // The records of the weapon_camo at Pos, by camo index and CamoMaterial (Holds: each index's count of them,
    // before its records); false when its sets are not in the zone
    bool Each(const ZoneView& Z, int64_t Pos, const std::function<void(uint32_t Camo, uint32_t Set, const Raw& R)>& F,
              const std::function<void(uint32_t Camo, uint32_t Sets)>& Holds = {});
    // the numbers of the channel at Ch, into C
    void Lay(const ByteView& Image, int64_t Ch, Channel& C);
    // The weapon_camo at Pos (its name and weapons left to the caller); false when its sets are not
    // in the zone
    bool Read(const ZoneView& Z, int64_t Pos, WeaponCamo& Out);
    // The indexes the weapon_camo at Pos fills (Filled grown to its count, set where a set holds a
    // material), without reading them
    void Filled(const ZoneView& Z, int64_t Pos, std::vector<bool>& Filled);

    // a string table of the zone, its cells as the data kind writes them (#name, #<hex>, &#...)
    struct Table
    {
        std::string Name;
        uint32_t Columns = 0, Rows = 0;
        std::vector<std::string> Cells;
    };
    // A camo as the tables name it: its index, name (camo_index_<k> when no table says), name hash
    // (hex, "" unknown), its display name's localized key as the localize kind names it
    // (localize_<hex>, or the name the index knows; "" none), what else they say (Item) and the
    // challenges unlocking it
    struct Named
    {
        size_t Index = 0;
        std::string Name, Hash, DisplayKey;
        nlohmann::ordered_json Item, Unlocks;
    };
    // the camos of the indexes Filled marks, named by Tables
    std::vector<Named> Names(const std::vector<Table>& Tables, const std::vector<bool>& Filled);

    // an image as the camo's JSON tells it
    struct ImageFacts
    {
        uint64_t Hash = 0;
        uint32_t Width = 0, Height = 0, Format = 0;
        bool Here = false;   // its pixels in this zone or its packages (false: a header, another zone's)
    };
    struct Source
    {
        std::string Zone;
        std::vector<WeaponCamo> Weapons;
        std::vector<Named> Camos;   // Names'
        // a material's techset and images by its address (Treyarch::MaterialReader)
        std::function<bool(uint64_t Address, Treyarch::EffectZone::MaterialInfo& Out)> Material;
        std::function<bool(const std::string& Image, ImageFacts& Out)> ImageNamed;
        // a camo's display name as the install index keeps it ("" not known)
        std::function<std::string(const std::string& Camo)> Display;
    };
    struct Camo
    {
        std::string Name;
        nlohmann::ordered_json Json;
        std::set<std::string> Images;   // its camo materials' images, masks and detail maps
    };
    // The camos of S.Camos Wants accepts, read whole
    std::vector<Camo> Camos(const Source& S, const std::function<bool(const std::string& Name)>& Wants);
}
