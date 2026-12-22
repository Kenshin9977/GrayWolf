#pragma once

// Black Ops 7's asset readers, over its zones served by the disk template (Games/BO7/DiskGame.cpp):
// models, materials, images. Every offset is one the zonekit tables read (zonekit/profiles/bo7,
// the loaders of cod.exe 0x6aadce0e) or one the data proves; C2M's BlackOps7.cs and BlackOps6.cs
// gave the names. There is no running-game reader: Black Ops 7 is read from its files only.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "CoDXModelTranslator.h"
#include "Games/IW/IwLayerRow.h"

// A material's fields on this engine. Black Ops 7's (0x78, 0x386e2d0): name hash 0, flags 0x18,
// techset 0x20, the image index table 0x28 (u8 0x68 records of 2 bytes: semantic, image index), the
// images 0x30 (u8 0x6d asset pointers by hash), constants 0x40 (u8 0x6e), sort key u8 0x67, layers
// u8 0x6c. Modern Warfare 4 since its 2026-12-04 update (0x70): the name hash's copy at 8 gone, every
// field from 0x10 on 8 bytes earlier (Shifted(-8)).
struct BO7MaterialLayout
{
    int64_t Size = 0x78, Flags = 0x18, Techset = 0x20, Slots = 0x28, Images = 0x30, ConstantSlots = 0x38, Constants = 0x40, SortKey = 0x67,
            SlotCount = 0x68, ConstantSlotCount = 0x69, Layers = 0x6c, ImageCount = 0x6d, ConstantCount = 0x6e;
    // The surface flags, u32 (GameReaders::NoDrawFlags): 0x14 in the 0x78 material, 0xc in the 0x70 one
    // (mp_rex_m_library, mp_rex_rm_shipment: caulk_shadow 0xa0, shadowcaster 0xc0a0, nodraw 0x6c80a0 hold the bit there, no
    // drawn material does)
    int64_t SurfaceFlags = 0x14;
    const IwLayerRow::Places* Rows = &IwLayerRow::BlackOps7;   // where its constants keep its layers
    static constexpr BO7MaterialLayout Shifted(int64_t By)
    {
        BO7MaterialLayout L;
        for (int64_t* F : { &L.Size, &L.Flags, &L.Techset, &L.Slots, &L.Images, &L.ConstantSlots, &L.Constants, &L.SortKey, &L.SlotCount, &L.ConstantSlotCount, &L.Layers,
                            &L.ImageCount, &L.ConstantCount, &L.SurfaceFlags })
            *F += By;
        L.Rows = &IwLayerRow::ModernWarfare4;   // (the shifted material is Modern Warfare 4's)
        return L;
    }
};

class GameBlackOps7
{
public:
    // (a model's materials read with the material layout given: Black Ops 7's by default)
    static std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model, const BO7MaterialLayout& Material = {});
    static void LoadXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel);
    static const XMaterial_t ReadXMaterial(uint64_t MaterialPointer, const BO7MaterialLayout& L = {});
    static std::unique_ptr<XImageDDS> LoadXImage(const XImage_t& Image);
    // An image's format byte as DXGI's, 0 when unknown
    static uint32_t DxgiFormat(uint8_t Format);
    static std::unique_ptr<XImageDDS> ReadXImage(const CoDImage_t* Image);
    // sndasset (0x40, loader 0x38924d0): flags u8 0x30 (bits 4-5 not 0: its .xsub key at 8; else its
    // frames in the zone at 8, size u32 0x10), seek table size u32 0x20, frames' size u32 0x24, frame
    // count u32 0x28, rate u16 0x32 (Games/IW/IwctxReaders, shared with Black Ops 6)
    static std::unique_ptr<XSound> ReadXSound(const CoDSound_t* Sound);
    static constexpr int64_t SoundKey = 8, SoundSeek = 0x20, SoundLoaded = 0x24, SoundFrames = 0x28, SoundFlags = 0x30, SoundRate = 0x32;
    // The game's languages, the last part of a localized sound's hashed name (IwLanguageNames): its
    // language table, 24 rows {name, zone prefix, id, locale, fallback} of 40 bytes at RVA 0xdc542c0
    // of bo7_flat.exe (PE timestamp 0x6aadce0e); english_safe is the ens_ zones'
    static constexpr const char* Languages[] = { "english", "english_safe", "french", "german", "italian", "spanish",
                                                 "russian_full", "russian_partial", "polish_full", "polish_partial", "korean_full",
                                                 "korean_partial", "japanese_full", "japanese_partial", "simplified_chinese",
                                                 "traditional_chinese", "safe_chinese", "arabic", "czech", "spanishna", "portuguese",
                                                 "thai", "turkish", "simplified_chinese_partial" };

    // xanim (0x80, loader 0x38c21b0): Black Ops 6's packed keys in 1 to 4 .xsub parts
    // (Games/IW/IwctxReaders, XAnimLayout), read by the rules of the game's own sampler
    static std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation);
    static void LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& Result);
    // notetracks: named by the script strings of the zones opened (IwctxReaders::ScriptString)

    // An asset's name from its 63-bit hash (HashIWAsset: FNV-1a 64 from 0x47f5817a5ef961ba, lower
    // case), "<prefix>_<hex>" when no index knows it
    static std::string HashName(const char* Prefix, uint64_t Hash);
    // A material no zone served defines (its pointer the hash a reference keeps), by that hash in
    // hex: its images as (semantic, image name), when the caller knows them. Read by name only:
    // ReadXMaterial gives them the ExportWriters::ImageElsewhere pointer.
    static thread_local std::function<bool(const std::string& Hash, std::vector<std::pair<uint32_t, std::string>>& Images)> ImagesElsewhere;
    // The same material's techset name and sort key (what its alpha mode is read from)
    static thread_local std::function<bool(const std::string& Hash, std::string& Techset, int& SortKey)> DetailsElsewhere;
    static uint64_t HashIWAsset(const std::string& Name);

    // A model's bone names: FNV-1a 64 of the name; bone_<hex> when no index knows it
    static std::string BoneName(uint64_t Hash);
};
