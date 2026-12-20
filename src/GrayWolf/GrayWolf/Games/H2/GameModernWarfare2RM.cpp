#include "stdafx.h"

#include "GameModernWarfare2RM.h"

#include "CoDAssets.h"
#include "FileSystems.h"
#include "GameReaders.h"
#include "Strings.h"

namespace
{
#pragma pack(push, 1)
    // XModelLodInfo (0x48): dist 0, numsurfs 4, surfIndex 6, modelSurfs 8, partBits 0x10, surfs
    // 0x30, reactiveMotionParts 0x38 (their count a byte at 0x45)
    struct H2XModelLod
    {
        float LodDistance;
        uint16_t NumSurfs;
        uint16_t SurfacesIndex;
        uint8_t Padding[40];
        uint64_t SurfsPtr;
        uint8_t Padding2[16];
    };
    static_assert(sizeof(H2XModelLod) == 0x48 && offsetof(H2XModelLod, SurfsPtr) == 0x30, "H2 XModelLodInfo");

    // XModel (0x2b8): the bones' counts from 8, their arrays from 0x38, the material handles at
    // 0x70, the LODs from 0x78, numLods at 0x228
    struct H2XModel
    {
        uint64_t NamePtr;
        uint8_t NumBones;
        uint8_t NumRootBones;
        uint8_t NumSurfaces;
        uint8_t LodRampType;
        uint8_t Padding[0x2C];
        uint64_t BoneIDsPtr;
        uint64_t ParentListPtr;
        uint64_t RotationsPtr;
        uint64_t TranslationsPtr;
        uint64_t PartClassificationPtr;
        uint64_t BaseMatriciesPtr;
        uint64_t ReactiveMotionTweaksPtr;
        uint64_t MaterialHandlesPtr;
        H2XModelLod ModelLods[6];
        uint8_t NumLods;
        uint8_t CollLod;
        uint8_t Padding2[0x8E];
    };
    static_assert(sizeof(H2XModel) == 0x2b8 && offsetof(H2XModel, MaterialHandlesPtr) == 0x70 && offsetof(H2XModel, ModelLods) == 0x78 &&
                      offsetof(H2XModel, NumLods) == 0x228, "H2 XModel");

    // Material (0x270): sortKey 9, textureCount 0x12c, constantCount 0x12d, techniqueSet 0x138,
    // textureTable 0x140 (MWR's 0x10-byte records), constantTable 0x148 (0x20-byte MaterialConstantDef:
    // the exe's material reader f3f3c70, BYTES|0x148|(u8@0x12d * 32))
    struct H2XMaterial
    {
        uint64_t NamePtr;
        uint8_t GameFlags;
        uint8_t SortKey;
        uint8_t Padding[0x122];
        uint8_t ImageCount;
        uint8_t ConstantCount;
        uint8_t Padding2[10];
        uint64_t TechsetPtr;
        uint64_t ImageTablePtr;
        uint64_t ConstantTablePtr;
        uint8_t Padding3[0x120];
    };
    static_assert(sizeof(H2XMaterial) == 0x270 && offsetof(H2XMaterial, ImageCount) == 0x12c && offsetof(H2XMaterial, ImageTablePtr) == 0x140 &&
                      offsetof(H2XMaterial, SortKey) == 9 && offsetof(H2XMaterial, TechsetPtr) == 0x138 &&
                      offsetof(H2XMaterial, ConstantCount) == 0x12d && offsetof(H2XMaterial, ConstantTablePtr) == 0x148,
                  "H2 Material");
#pragma pack(pop)
}

thread_local GameReaders::ImagesElsewhereFn GameModernWarfare2RM::ImagesElsewhere;
thread_local std::function<bool(const std::string&, std::string&, int&, uint8_t&)> GameModernWarfare2RM::DetailsElsewhere;

std::unique_ptr<XAnim_t> GameModernWarfare2RM::ReadXAnim(const CoDAnim_t* Animation)
{
    // XAnimParts as MWR's (0xd8, the bone counts from 0x11)
    return GameReaders::ReadAnim<MWRXAnim, MWRXAnimDeltaParts>(Animation, 4, { "viewmodel_", "vm_", "h2_wpn", "h2_vm" });
}

std::unique_ptr<XModel_t> GameModernWarfare2RM::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<H2XModel, MWRXModelSurface, uint64_t>(Model, 4, ReadXMaterial);
}

XMaterial_t GameModernWarfare2RM::ReadXMaterial(uint64_t MaterialPointer)
{
    auto MaterialData = CoDAssets::GameInstance->Read<H2XMaterial>(MaterialPointer);

    XMaterial_t Result(MaterialData.ImageCount);
    const std::string RawName = CoDAssets::GameInstance->ReadNullTerminatedString(MaterialData.NamePtr);
    Result.MaterialName = FileSystems::GetFileNameWithoutExtension(RawName);
    Result.MaterialName = Strings::Replace(Result.MaterialName, "*", "");
    // its sort key and its techset's name (its name first): the adapter's specular layout
    Result.SortKey = MaterialData.SortKey;
    if (MaterialData.TechsetPtr)
    {
        Result.TechsetName = CoDAssets::GameInstance->ReadNullTerminatedString(CoDAssets::GameInstance->Read<uint64_t>(MaterialData.TechsetPtr));
        if (!Result.TechsetName.empty() && Result.TechsetName[0] == ',') Result.TechsetName.erase(0, 1);
    }

    // GfxImage as MWR's: its name the last pointer
    GameReaders::AddMaterialImages<MWRXMaterialImage>(Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
                                                      [](uint64_t Image) { return GameReaders::ImageNameAt<uint64_t>(Image, sizeof(MWRGfxImage) - 8); },
                                                      GameReaders::SemanticUsage);
    // its constants (detailScale: the detail layer's uv scale and offset), named
    GameReaders::AddIwMaterialConstants(Result, MaterialData.ConstantTablePtr, MaterialData.ConstantCount);

    if (MaterialData.ImageCount == 0)
    {
        GameReaders::AddImagesElsewhere(Result, ImagesElsewhere, RawName, GameReaders::SemanticUsage);
        // a header's own sort key and techset are not the material's
        Result.SortKey = -1;
        Result.TechsetName.clear();
        uint8_t State = 0;   // not read in this title
        if (DetailsElsewhere) DetailsElsewhere(!RawName.empty() && RawName[0] == ',' ? RawName.substr(1) : RawName, Result.TechsetName, Result.SortKey, State);
    }

    return Result;
}
