#include "stdafx.h"

// Modern Warfare II (2022)'s live readers: the reader removed in 56f36e6e (when Cordycep could no
// longer attach to the game), brought back over a zone served offline (Games/IW9/DiskGame.cpp) and
// written as Modern Warfare III's (GameModernWarfare6.cpp): the same family, older layouts.

#include "GameModernWarfare5.h"
#include "GameModernWarfare5Structures.h"

#include "CoDAssets.h"
#include "GameReaders.h"
#include "ModernIwReaders.h"
#include "PackedXAnim.h"
#include "CoDXModelBonesHelper.h"
#include "FileSystems.h"
#include "SettingsManager.h"
#include "Sound.h"

#include "SABSupport.h"

#include "Games/Common/MeshDecode.h"

#include <filesystem>
#include <format>

std::unique_ptr<XAnim_t> GameModernWarfare5::ReadXAnim(const CoDAnim_t* Animation)
{
    return PackedXAnim::Read<MW5XAnim, MW5XAnimDeltaParts, MW5XAnimNotetrack>(Animation, LoadXAnim);
}

namespace
{
    // the campaign build's XModel (0x170, sp22-cod.exe, the iw9_sp tables): the multiplayer's fields,
    // 8 bytes earlier from the bones on, read into the multiplayer's struct
    MW5XModel ModelOf(uint64_t Pointer)
    {
        if (CoDAssets::GameFlags != SupportedGameFlags::SP) return CoDAssets::GameInstance->Read<MW5XModel>(Pointer);
        const auto Sp = CoDAssets::GameInstance->Read<MW5XModelSP>(Pointer);
        MW5XModel M{};
        M.Hash = Sp.Hash, M.NamePtr = Sp.NamePtr, M.NumSurfaces = Sp.NumSurfaces, M.NumLods = Sp.NumLods, M.MaxLods = Sp.MaxLods;
        M.NumBones = Sp.NumBones, M.NumRootBones = Sp.NumRootBones, M.UnkBoneCount = Sp.UnkBoneCount;
        M.BoneIDsPtr = Sp.BoneIDsPtr, M.ParentListPtr = Sp.ParentListPtr, M.RotationsPtr = Sp.RotationsPtr, M.TranslationsPtr = Sp.TranslationsPtr;
        M.PartClassificationPtr = Sp.PartClassificationPtr, M.BaseMatriciesPtr = Sp.BaseMatriciesPtr;
        M.MaterialHandlesPtr = Sp.MaterialHandlesPtr, M.ModelLods = Sp.ModelLods;
        return M;
    }
}

std::unique_ptr<XModel_t> GameModernWarfare5::ReadXModel(const CoDModel_t* Model)
{
    if (!CoDAssets::GameInstance->IsRunning()) return nullptr;
    auto ModelData = ModelOf(Model->AssetPointer);
    auto ModelAsset = std::make_unique<XModel_t>(ModelData.NumLods);
    // the bones' ids are 32-bit script strings (the multiplayer build; the campaign's 8-byte slots
    // {u32 script string, u32 name hash}, read by the hash as Black Ops 6's), their parents u16
    GameReaders::CopyStreamedBones(*ModelAsset, Model->AssetName, ModelData, 2);
    if (CoDAssets::GameFlags == SupportedGameFlags::SP) ModelAsset->BoneIndexSize = 8;

    for (uint32_t i = 0; i < ModelData.NumLods; i++)
    {
        auto ModelLod = CoDAssets::GameInstance->Read<MW5XModelLod>(ModelData.ModelLods + i * sizeof(MW5XModelLod));
        // a LOD whose xmodelsurfs another zone defines (a name-only header, no surfaces) is left
        // out; its material slots are still skipped
        if (ModelLod.MeshPtr == 0 || ModelLod.SurfsPtr == 0 || CoDAssets::GameInstance->Read<MW5XModelMesh>(ModelLod.MeshPtr).SurfsPtr == 0)
        {
            ModelData.MaterialHandlesPtr += (uint64_t)ModelLod.NumSurfs * sizeof(uint64_t);
            continue;
        }
        ModelAsset->ModelLods.emplace_back(ModelLod.NumSurfs);
        auto& LodReference = ModelAsset->ModelLods.back();
        LodReference.LodDistance = i;
        LodReference.LODStreamInfoPtr = ModelLod.MeshPtr;

        GameReaders::ReadSurfaces<MW5XModelSurface, uint64_t>(LodReference, ModelLod.SurfsPtr, ModelLod.NumSurfs, ModelData.MaterialHandlesPtr, ReadXMaterial,
                                                              [](XModelSubmesh_t& Submesh, const MW5XModelSurface& Info)
                                                              {
                                                                  Submesh.RigidWeightsPtr = Info.RigidWeightsPtr;
                                                                  Submesh.VertListcount = Info.VertListCount;
                                                                  Submesh.VertexCount = Info.VertexCount;
                                                                  Submesh.FaceCount = Info.FacesCount;
                                                                  Submesh.VertexPtr = Info.Offsets[0];
                                                                  Submesh.VertexUVsPtr = Info.Offsets[1];
                                                                  Submesh.VertexNormalsPtr = Info.Offsets[2];
                                                                  Submesh.FacesPtr = Info.Offsets[3];
                                                                  Submesh.VertexColorPtr = Info.Offsets[6];
                                                                  Submesh.WeightsPtr = Info.Offsets[10];
                                                                  // a new scale: the positions unoffset
                                                                  const bool New = Info.NewScale != -1;
                                                                  Submesh.Scale = New ? Info.NewScale : fmaxf(fmaxf(Info.Min, Info.Scale), Info.Max);
                                                                  Submesh.XOffset = New ? 0 : Info.XOffset;
                                                                  Submesh.YOffset = New ? 0 : Info.YOffset;
                                                                  Submesh.ZOffset = New ? 0 : Info.ZOffset;
                                                                  for (int W = 0; W < 8; W++) Submesh.WeightCounts[W] = Info.WeightCounts[W];
                                                              });
    }
    return ModelAsset;
}

std::unique_ptr<XImageDDS> GameModernWarfare5::ReadXImage(const CoDImage_t* Image)
{
    return LoadXImage(XImage_t(ImageUsageType::DiffuseMap, 0, Image->AssetPointer, Image->AssetName));
}

std::unique_ptr<XSound> GameModernWarfare5::ReadXSound(const CoDSound_t* Sound)
{
    const auto SoundData = CoDAssets::GameInstance->Read<MW5SndAsset>(Sound->AssetPointer);
    if (SoundData.Format != MW5SoundOpus) return nullptr;

    // a streamed sound, else the loaded one in the packages (its 32-byte header before the seek table)
    const bool Streamed = SoundData.StreamKey != 0;
    const uint64_t Key = Streamed ? SoundData.StreamKey : SoundData.StreamKeyEx;
    const uint32_t Size = Streamed ? SoundData.Size : SoundData.LoadedSize;
    const size_t Header = Streamed ? 0 : 32;
    // the asset's size is literal, the package's data padded
    uint32_t Got = 0;
    const auto Buffer = CoDAssets::GamePackageCache->ExtractPackageObject(Key, (int32_t)(((uint64_t)Size + (size_t)SoundData.SeekTableSize + 4095) & 0xFFFFFFFFFFFFFFF0), Got);
    if (Got == 0 || Buffer == nullptr || Got < Header + SoundData.SeekTableSize) return nullptr;
    return SABSupport::OpusPackets(Buffer.get(), Got, Header + (size_t)SoundData.SeekTableSize, (size_t)Got - Header - SoundData.SeekTableSize, SoundData.FrameRate,
                                   SoundData.ChannelCount, SoundData.FrameCount, SABSupport::OpusPreSkipUnmeasured);
}

thread_local GameReaders::ImagesElsewhereFn GameModernWarfare5::ImagesElsewhere;

// Material (0x60): image count u8 0x18, techset 0x28, images 0x30 as {u32 semantic, image *} records
const XMaterial_t GameModernWarfare5::ReadXMaterial(uint64_t MaterialPointer)
{
    // the campaign build's (0x78): its name at 8, the multiplayer's fields 8 bytes later
    MW5XMaterial MaterialData{};
    if (CoDAssets::GameFlags == SupportedGameFlags::SP)
    {
        const auto Sp = CoDAssets::GameInstance->Read<MW5XMaterialSP>(MaterialPointer);
        MaterialData.Hash = Sp.Hash, MaterialData.ImageCount = Sp.ImageCount, MaterialData.TechsetPtr = Sp.TechsetPtr;
        MaterialData.ImageTablePtr = Sp.ImageTablePtr;
    }
    else
        MaterialData = CoDAssets::GameInstance->Read<MW5XMaterial>(MaterialPointer);
    XMaterial_t Result(MaterialData.ImageCount);
    Result.MaterialName = CoDAssets::GetHashedName("xmaterial", MaterialData.Hash & 0x0FFFFFFFFFFFFFFFull);
    // semantics numbered as Modern Warfare III's (MaterialAdapter.cpp): 0-3 colour, 4-7 the "nog" (its normal)
    const auto UsageOf = [](uint32_t Semantic) {
        return Semantic < 4 ? ImageUsageType::DiffuseMap : Semantic < 8 ? ImageUsageType::NormalMap : ImageUsageType::Unknown;
    };
    GameReaders::AddMaterialImages<MW5XMaterialImage>(
        Result, MaterialData.ImageTablePtr, MaterialData.ImageCount,
        [](uint64_t ImagePtr) { return CoDAssets::GetHashedName("ximage", CoDAssets::GameInstance->Read<uint64_t>(ImagePtr) & 0x0FFFFFFFFFFFFFFFull); }, UsageOf);
    // a header (a transient zone's handle to a material another zone defines): that zone's images
    if (MaterialData.ImageCount == 0 && MaterialData.TechsetPtr == 0)
        GameReaders::AddImagesElsewhere(Result, ImagesElsewhere, std::format("{:x}", MaterialData.Hash & 0x0FFFFFFFFFFFFFFFull), UsageOf);
    return Result;
}

std::unique_ptr<XImageDDS> GameModernWarfare5::LoadXImage(const XImage_t& Image)
{
    return ModernIwReaders::LoadMipImage<MW5GfxImage, MW5GfxMipArray<32>>(Image, MW5DXGIFormats);
}

void GameModernWarfare5::LoadXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel)
{
    const bool ExportColors = SettingsManager::GetSetting("exportvtxcolor", "true") == "true";
    const auto MeshInfo = CoDAssets::GameInstance->Read<MW5XModelMesh>(ModelLOD.LODStreamInfoPtr);
    // the LOD's buffer record is its surfaces' 0x70 (every surface names the same one, as Modern
    // Warfare III's multiplayer build): xmodelsurfs' 0x20 is something else here
    const uint64_t BufferInfoPtr =
        MeshInfo.SurfsPtr != 0 ? CoDAssets::GameInstance->Read<MW5XModelSurface>(MeshInfo.SurfsPtr).MeshBufferPointer : MeshInfo.MeshBufferPointer;
    const auto BufferInfo = CoDAssets::GameInstance->Read<MW5XModelMeshBufferInfo>(BufferInfoPtr);

    // {buffer, u32 size, u8 flags}: bit 0 clear, the buffer in the zone; set, in the packages under
    // xmodelsurfs' key (the loader 0x7d78420)
    const auto Mesh = (BufferInfo.Streamed & 1) == 0 && BufferInfo.BufferPtr != 0 ?MeshDecode::FromZone(BufferInfo.BufferPtr, BufferInfo.BufferSize)
                                                : MeshDecode::FromPackage(MeshInfo.LODStreamKey, BufferInfo.BufferSize);

    CoDXModelBonesHelper::ReadXModelBones(Model, ModelLOD, ResultModel);

    // 21-bit positions, QTangents, half UVs, u16 face triples; rigid runs of 12 bytes
    // {u16 bone, u16 vertex count, ...}, the skinned columns in the buffer
    constexpr MeshDecode::LodFormat Format{ { MeshDecode::PositionCodec::Packed21, MeshDecode::NormalCodec::QTangent, MeshDecode::UvCodec::Half2,
                                              MeshDecode::FaceCodec::U16 }, { 12, 2 } };
    if (Mesh.Data != nullptr)
        MeshDecode::DecodeLod(Mesh.View(), ModelLOD, Format, ExportColors, *ResultModel);
}

void GameModernWarfare5::LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& ResultAnim)
{
    PackedXAnim::Load<MW5XAnim, MW5XAnimStreamInfo>(Anim, ResultAnim);
}

void GameModernWarfare5::PerformInitialSetup()
{
    const auto Index = [](const char* Folder, const char* File) { return (std::filesystem::path(FileSystems::GetApplicationPath()) / Folder / File).string(); };
    CoDAssets::StringCache.LoadIndex(Index("package_index", "fnv1a_string.wni"));
    CoDAssets::StringCache.LoadIndex(Index("package_index", "fnv1a_bones.wni"));

    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_v2_xanims.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_v2_ximages.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_v2_xmaterials.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_xsounds_unverified.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_xsounds_MW2022_Weapon.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("package_index", "fnv1a_ximages_mw5.wni"));

    // for hashes testing
    CoDAssets::AssetNameCache.LoadIndex(Index("pkg_test", "fnv1a_xanims.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("pkg_test", "fnv1a_ximages.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("pkg_test", "fnv1a_xmaterials.wni"));
    CoDAssets::AssetNameCache.LoadIndex(Index("pkg_test", "fnv1a_xsounds.wni"));
}
