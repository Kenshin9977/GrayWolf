#include "stdafx.h"

#include "GameBlackOps.h"

#include "GameReaders.h"
#include "Games/Treyarch/LitSets.h"

void GameBlackOps::AddBlendMode(XMaterial_t& Material, uint64_t StateBits, uint32_t Count)
{
    if (Count == 0 || StateBits == 0) return;
    const auto Bits = CoDAssets::GameInstance->Read<BOXStateBits>(StateBits);
    uint32_t BlendBits[2] = { Bits.LoadBits0 & 0xF, (Bits.LoadBits0 >> 4) & 0xF };
    // D3DBLEND source x destination colour (hdrportal_lighten: src DESTCOLOR 9, dst SRCCOLOR 3, twice
    // the product): ZERO 1, SRCCOLOR 3, DESTCOLOR 9
    Material.MultipliesTarget = (BlendBits[0] == 9 && (BlendBits[1] == 1 || BlendBits[1] == 3)) || (BlendBits[0] == 1 && BlendBits[1] == 3);
    Material.Settings.emplace_back("blendMode", "uint", BlendBits, 2);
}

// These read the zone the disk path serves as game memory (Games/T5/DiskGame.cpp)
std::unique_ptr<XAnim_t> GameBlackOps::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<BOXAnim, BOXAnimDeltaParts>(Animation, 2, { "viewmodel_", "t5_viewmodel_" });
}

std::unique_ptr<XModel_t> GameBlackOps::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<BOXModel, BOXModelSurface, uint32_t>(Model, 2, ReadXMaterial,
                                                                      [](XModel_t& Asset, const BOXModel& Data) { Asset.BoneInfoPtr = Data.BoneInfoPtr; });
}

const XMaterial_t GameBlackOps::ReadXMaterial(uint64_t MaterialPointer)
{
    auto MaterialData = CoDAssets::GameInstance->Read<BOXMaterial>(MaterialPointer);

    XMaterial_t Result(MaterialData.ImageCount);
    Result.MaterialName = FileSystems::GetFileNameWithoutExtension(CoDAssets::GameInstance->ReadNullTerminatedString(MaterialData.NamePtr));
    // MaterialInfo::sortKey (name 4 bytes, gameFlags 4, pad 1: T5_Assets.h; mp_firingrange: 4 opaque, 5 sky,
    // 12 decals, 14 cut-out foliage, 15 to 17 nets and puddles, 29 vehicle decals, 30 and 43 blends and glass)
    Result.SortKey = CoDAssets::GameInstance->Read<uint8_t>(MaterialPointer + 9);
    Result.LiesOnOthers = Result.SortKey >= 9 && Result.SortKey <= 29;
    // gameFlags bit 0: the surface flags' nodraw (T6_Assets.h: "set when surfaceFlags has 0x80");
    // the exe leaves such a model surface out of every camera draw list (FUN_00728e50 @0x728f5d). Held by
    // wc/shadowcaster and the foliage's shadow cards (*_gobo, t5_foliage_null)
    Result.NoDraw = GameReaders::NoDrawGameFlags(CoDAssets::GameInstance->Read<uint32_t>(MaterialPointer + 4));
    // MaterialTechniqueSet: its name first (a zone's name-only header starts with ',')
    if (MaterialData.TechniqueSetPtr)
    {
        Result.TechsetName = CoDAssets::GameInstance->ReadNullTerminatedString(CoDAssets::GameInstance->Read<uint32_t>(MaterialData.TechniqueSetPtr));
        if (!Result.TechsetName.empty() && Result.TechsetName[0] == ',') Result.TechsetName.erase(0, 1);
    }

    const auto UsageOf = [](uint32_t Semantic)
    {
        switch (Semantic)
        {
        case 0x25D709F9: // Detail Materials
        case 0x48FF11AE: // Face Materials
            return ImageUsageType::DiffuseMap;
        case 0x942CBFF0:
            return ImageUsageType::NormalMap;
        default:
            return GameReaders::SemanticUsage(Semantic);
        }
    };
    // Image name pointer: end of image - 8
    GameReaders::AddMaterialImages<BOXMaterialImage>(Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
                                                     [](uint64_t Image) { return GameReaders::ImageNameAt<uint32_t>(Image, sizeof(BOGfxImage) - 8); }, UsageOf);

    // The blend mode (src/dst RGB blend factors) as a material setting, exported to
    // "<name>_settings.txt"
    AddBlendMode(Result, MaterialData.StateBitsTablePtr, MaterialData.StateBitsCount);
    // a sky box's constants (skyBoxRotation: how its cube is turned, for a map's sky panorama,
    // MapSky.h) and a water's (its colours, reflection and scale), a fountain's, the caustics', an
    // auto_blend's (how its snow lies: Games/T5/MaterialAdapter.cpp), a canopy's and a tiled detail's;
    // the other materials' are not read
    if (Result.TechsetName.find("sky_cubemap") != std::string::npos || Result.TechsetName.find("water") != std::string::npos ||
        Result.TechsetName.find("rainfall_ledge") != std::string::npos || Result.TechsetName.find("caustics") != std::string::npos ||
        Result.TechsetName.find("auto_blend") != std::string::npos || LitSets::NeedsConstants(Result.TechsetName) ||
        Composites::Samples(LitSets::Base(Result.TechsetName), 's'))
        GameReaders::AddIwMaterialConstants(Result, MaterialData.ConstantTablePtr, MaterialData.ConstantCount);
    return Result;
}

std::unique_ptr<XImageDDS> GameBlackOps::LoadXImage(const XImage_t& Image)
{
    return GameReaders::LoadIwdImage(Image);
}
