#include "stdafx.h"

#include "GameBlackOps2.h"
#include "Games/T5/GameBlackOps.h"
#include "Games/Treyarch/CompositeLayers.h"
#include "Games/Treyarch/LitSets.h"

#include "CoDAssets.h"
#include "GameReaders.h"
#include "CoDIWITranslator.h"

#include "FileSystems.h"
#include "SettingsManager.h"

// These read the zone the disk path serves as game memory (Games/T6/DiskGame.cpp)
std::unique_ptr<XAnim_t> GameBlackOps2::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<BO2XAnim, BO2XAnimDeltaParts>(Animation, 2, { "viewmodel_" });
}

std::unique_ptr<XModel_t> GameBlackOps2::ReadXModel(const CoDModel_t* Model)
{
    if (!CoDAssets::GameInstance->IsRunning()) return nullptr;

    const auto ModelData = CoDAssets::GameInstance->Read<BO2XModel>(Model->AssetPointer);
    auto ModelAsset = std::make_unique<XModel_t>(ModelData.NumLods);
    GameReaders::CopyModelBones(*ModelAsset, Model->AssetName, ModelData, 2, 1);
    ModelAsset->BoneRotationData = BoneDataTypes::DivideBySize;

    for (uint32_t i = 0; i < ModelData.NumLods; i++)
    {
        const auto& Lod = ModelData.ModelLods[i];
        ModelAsset->ModelLods.emplace_back(Lod.NumSurfs);
        ModelAsset->ModelLods[i].LodDistance = Lod.LodDistance;

        // a LOD's surfaces and material handles start at its SurfacesIndex in the model's arrays
        uint64_t Handles = ModelData.MaterialHandlesPtr + (Lod.SurfacesIndex * sizeof(uint32_t));
        GameReaders::ReadSurfaces<BO2XModelSurface, uint32_t>(ModelAsset->ModelLods[i], ModelData.SurfacesPtr + (Lod.SurfacesIndex * sizeof(BO2XModelSurface)),
                                                             Lod.NumSurfs, Handles, ReadXMaterial,
                                                             [](XModelSubmesh_t& Submesh, const BO2XModelSurface& Info)
                                                             {
                                                                 GameReaders::CopySurface(Submesh, Info);
                                                                 // vertListCount is unsigned (an fxanim surface has more than 127 rigid bone lists)
                                                                 Submesh.VertListcount = (uint8_t)Info.VertListCount;
                                                             });
    }
    return ModelAsset;
}

const XMaterial_t GameBlackOps2::ReadXMaterial(uint64_t MaterialPointer)
{
    auto MaterialData = CoDAssets::GameInstance->Read<BO2XMaterial>(MaterialPointer);

    XMaterial_t Result(MaterialData.ImageCount);
    Result.MaterialName = FileSystems::GetFileNameWithoutExtension(CoDAssets::GameInstance->ReadNullTerminatedString(MaterialData.NamePtr));
    // gameFlags bit 0: the surface flags' nodraw, as Black Ops' (shadow casters, gobos, clips)
    Result.NoDraw = GameReaders::NoDrawGameFlags(CoDAssets::GameInstance->Read<uint32_t>(MaterialPointer + 4));
    // MaterialTechniqueSet: its name first ("mc_lit_sm_r0c0n0s0_<hash>"; ",<name>" in a header)
    if (MaterialData.TechniqueSetPtr)
    {
        Result.TechsetName = CoDAssets::GameInstance->ReadNullTerminatedString(CoDAssets::GameInstance->Read<uint32_t>(MaterialData.TechniqueSetPtr));
        if (!Result.TechsetName.empty() && Result.TechsetName[0] == ',') Result.TechsetName.erase(0, 1);
    }

    const auto UsageOf = [](uint32_t Semantic)
    {
        switch (Semantic)
        {
        case 0xF039EC2D: return ImageUsageType::DiffuseMap;
        case 0x942CBFF0: return ImageUsageType::NormalMap;
        case 0x9434AE8E:   // normalMapA, normalMapB and Macro_NormalMap (Games/T6/Blends.cpp)
        case 0x9434AE8D:
        case 0x13A78442:
        case 0x8B49FEDA: return ImageUsageType::NormalMap;   // WaterNormalMap
        case 0x8C297E80: return ImageUsageType::SpecularMap;
        default: return GameReaders::SemanticUsage(Semantic);
        }
    };
    // GfxImage's name is 8 bytes before its end
    GameReaders::AddMaterialImages<BO2XMaterialImage>(Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
                                                      [](uint64_t Image) { return GameReaders::ImageNameAt<uint32_t>(Image, sizeof(BO2GfxImage) - 8); }, UsageOf);

    GameBlackOps::AddBlendMode(Result, MaterialData.StateBitsTablePtr, MaterialData.StateBitsCount);
    bool Mixes = false;   // with what lies behind it: a destination factor over ZERO 1 and ONE 2
    if (MaterialData.StateBitsTablePtr && MaterialData.StateBitsCount)
    {
        // the colour pass' state, the table's first: D3DBLEND source and destination (ONE 2, SRCALPHA
        // 5, INVSRCALPHA 6), the alpha test on at 0x1000 (0x800: off)
        const uint32_t Bits = CoDAssets::GameInstance->Read<uint32_t>(MaterialData.StateBitsTablePtr);
        Result.AddsTarget = (Bits & 0xff) == 0x22, Result.BlendsTarget = (Bits & 0xff) == 0x65;
        Result.AlphaTested = (Bits & 0x1800) == 0x1000, Mixes = ((Bits >> 4) & 0xf) > 2;
    }
    // MaterialInfo::sortKey: 4 opaque, 9 to 13 decals (9 the alpha-tested too), 14 foliage and hair, 15 decals and
    // hair, 16 waters, 24 bullet marks, 29 mixed, 30 and 31 puddles, graffiti and fillets, but on models overlays and
    // smoke, 38 to 40 glass (a quarter of all zones). A decal mixes with what it lies on (the key itself is not kept,
    // as in Games/IW4/Iw4Readers.cpp)
    const int Key = CoDAssets::GameInstance->Read<uint8_t>(MaterialPointer + 9);
    const bool World = Result.TechsetName.rfind("wpc_", 0) == 0 || Result.TechsetName.rfind("wc_", 0) == 0;
    Result.LiesOnOthers = (Mixes || Result.MultipliesTarget) && ((Key >= 9 && Key <= 13) || (World && (Key == 15 || Key == 30 || Key == 31)));
    // a sky box's constants (skyBoxRotation, skyColorParm: how its cube is turned and decoded, for a
    // map's sky panorama, MapSky.h), a water's (its colours and waves, Games/T6/Water.h), a
    // composite's reveals (Games/Treyarch/CompositeLayers.h) and an unlit one's (its brightness, its
    // layers: Games/T6/Unlit.cpp), a blend's (Games/T6/Blends.cpp); the other materials' are not read
    if (Result.TechsetName.find("skycubemap") != std::string::npos || Result.TechsetName.find("cod7water") != std::string::npos ||
        Result.TechsetName.find("unlit") != std::string::npos || Result.TechsetName.find("neon_sign") != std::string::npos ||
        Result.TechsetName.find("tile_blend") != std::string::npos || Result.TechsetName.find("wetblend") != std::string::npos ||
        Result.TechsetName.find("burning_embers") != std::string::npos || Result.TechsetName.find("vehicle_paint") != std::string::npos ||
        Result.TechsetName.find("water_wall") != std::string::npos || Result.TechsetName.find("water_on_surface") != std::string::npos ||
        Result.TechsetName.find("scrolling_zfeather") != std::string::npos ||
        Result.TechsetName.find("smoke_pillar") != std::string::npos || Result.TechsetName.find("phong_emissive") != std::string::npos ||
        Result.TechsetName.find("bar_lights") != std::string::npos || Result.TechsetName.find("cod7debrisflow") != std::string::npos || Result.TechsetName.find("cod7emissiveflow") != std::string::npos ||
        Result.TechsetName.find("phong_rawnormal") != std::string::npos || Result.TechsetName.find("tile_with_ao2") != std::string::npos || Result.TechsetName.find("advertisement") != std::string::npos || Composites::Reveals(Result.TechsetName) ||
        Result.TechsetName.find("tile_simple_ao") != std::string::npos || LitSets::NeedsConstants(Result.TechsetName))
        GameReaders::AddIwMaterialConstants(Result, MaterialData.ConstantTablePtr, MaterialData.ConstantCount);
    return Result;
}

std::unique_ptr<XImageDDS> GameBlackOps2::LoadXImage(const XImage_t& Image)
{
    auto ImageInfo = CoDAssets::GameInstance->Read<BO2GfxImage>(Image.ImagePtr);
    if (ImageInfo.Streamed <= 0 || !CoDAssets::GamePackageCache) return nullptr;

    // the .ipak entry's key: the two halves of the image's 64-bit hash
    uint32_t ResultSize = 0;
    auto ImageData = CoDAssets::GamePackageCache->ExtractPackageObject((((uint64_t)ImageInfo.KeyUpper) << 32 | ImageInfo.KeyLower), ResultSize);
    if (ImageData == nullptr) return nullptr;

    auto Result = CoDIWITranslator::TranslateIWI(ImageData, ResultSize);
    if (Result != nullptr && Image.ImageUsage == ImageUsageType::NormalMap && (SettingsManager::GetSetting("patchnormals", "true") == "true"))
    {
        Result->ImagePatchType = ImagePatch::Normal_Slope_Bo2;
    }
    return Result;
}
