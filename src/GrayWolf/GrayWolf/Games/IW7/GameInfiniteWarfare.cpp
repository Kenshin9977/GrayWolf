#include "stdafx.h"

#include "GameInfiniteWarfare.h"

#include "GameReaders.h"
#include "Games/IW/IwMaterial64.h"

std::unique_ptr<XAnim_t> GameInfiniteWarfare::ReadXAnim(const CoDAnim_t* Animation)
{
    return GameReaders::ReadAnim<IWXAnim, IWXAnimDeltaParts>(Animation, 4, { "viewmodel_", "vm_" });
}

std::unique_ptr<XModel_t> GameInfiniteWarfare::ReadXModel(const CoDModel_t* Model)
{
    return GameReaders::ReadModel<IWXModel, IWXModelSurface, uint64_t>(Model, 4, ReadXMaterial);
}

thread_local GameReaders::ImagesElsewhereFn GameInfiniteWarfare::ImagesElsewhere;

const XMaterial_t GameInfiniteWarfare::ReadXMaterial(uint64_t MaterialPointer)
{
    auto MaterialData = CoDAssets::GameInstance->Read<IWXMaterial>(MaterialPointer);
    const auto RawName = CoDAssets::GameInstance->ReadNullTerminatedString(MaterialData.NamePtr);

    XMaterial_t Result(MaterialData.ImageCount);
    Result.MaterialName = FileSystems::GetFileNameWithoutExtension(RawName);
    const auto UsageOf = [](uint32_t Semantic) { return Semantic == 0xA0AB1041 ? ImageUsageType::DiffuseMap : ImageUsageType::Unknown; };
    // Image name pointer: end of image - 8
    GameReaders::AddMaterialImages<IWXMaterialImage>(Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
                                                     [](uint64_t Image) { return GameReaders::ImageNameAt<uint64_t>(Image, sizeof(IWGfxImage) - 8); }, UsageOf);

    // (a header's own sort key and techset are not the material's: 0 and none on mp_weapon_view_iw7_m1_tr's 62)
    const bool Header = MaterialData.ImageCount == 0 && !RawName.empty() && RawName[0] == ',';
    if (Header) GameReaders::AddImagesElsewhere(Result, ImagesElsewhere, RawName.substr(1), UsageOf);
    // its sort key and its techset's name (the material adapter's alpha mode), its state, its constants
    IwMaterial::Fill(Result, MaterialPointer, IwMaterial::InfiniteWarfare, RawName, Header);

    return Result;
}
