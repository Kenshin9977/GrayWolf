#include "stdafx.h"

// Modern Warfare III (2023)'s live readers, on what Modern Warfare II's share (MWIIIReaders.h).

#include "GameModernWarfare6.h"
#include "GameModernWarfare6Structures.h"

#include "CoDAssets.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIReaders.h"
#include "ModernIwReaders.h"
#include "NameDbUpdater.h"
#include "PackedXAnim.h"
#include "SABSupport.h"

std::unique_ptr<XAnim_t> GameModernWarfare6::ReadXAnim(const CoDAnim_t* Animation)
{
    return PackedXAnim::Read<MW6XAnim, MWIIIFamily::XAnimDeltaParts, MWIIIFamily::XAnimNotetrack>(Animation, LoadXAnim);
}

// The multiplayer build's XModel (0xe8) as the campaign one's: its skeleton fields from the packed
// data at 0x70, the LODs and material slots where it keeps them
static MW6XModel ModelFromMP(uint64_t Address)
{
    const auto Mp = CoDAssets::GameInstance->Read<MW6XModelMP>(Address);
    MW6XModel M{};
    M.Hash = Mp.Hash;
    M.NamePtr = Mp.NamePtr;
    M.NumSurfaces = Mp.NumSurfaces;
    M.NumLods = Mp.NumLods;
    M.MaxLods = Mp.MaxLods;
    if (Mp.PackedDataPtr != 0)
    {
        const auto P = CoDAssets::GameInstance->Read<MW6XModelPackedData>(Mp.PackedDataPtr);
        M.NumBones = P.NumBones;
        M.NumRootBones = P.NumRootBones;
        M.UnkBoneCount = P.UnkBoneCount;
        M.BoneIDsPtr = P.BoneIDsPtr;
        M.ParentListPtr = P.ParentListPtr;
        M.RotationsPtr = P.RotationsPtr;
        M.TranslationsPtr = P.TranslationsPtr;
        M.PartClassificationPtr = P.PartClassificationPtr;
        M.BaseMatriciesPtr = P.BaseMatriciesPtr;
    }
    M.MaterialHandlesPtr = Mp.MaterialHandlesPtr;
    M.ModelLods = Mp.ModelLods;
    return M;
}

std::unique_ptr<XModel_t> GameModernWarfare6::ReadXModel(const CoDModel_t* Model)
{
    const auto Header = [](uint64_t Address) {
        return MWIIIFamily::Campaign() ? CoDAssets::GameInstance->Read<MW6XModel>(Address) : ModelFromMP(Address);
    };
    return MWIIIFamily::ReadModel<MW6XModelSurface>(Model, { .WeightsOffset = 11 }, Header, ReadXMaterial,
                                                    [](XModelSubmesh_t& Submesh, const MW6XModelSurface& Info)
                                                    {
                                                        Submesh.PackedIndexTableCount = Info.PackedIndexTableCount;
                                                        Submesh.PackedIndexTablePtr = Info.Offsets[4];
                                                        Submesh.PackedIndexBufferPtr = Info.Offsets[5];
                                                    });
}

std::unique_ptr<XImageDDS> GameModernWarfare6::ReadXImage(const CoDImage_t* Image)
{
    return LoadXImage(XImage_t(ImageUsageType::DiffuseMap, 0, Image->AssetPointer, Image->AssetName));
}

std::unique_ptr<XSound> GameModernWarfare6::ReadXSound(const CoDSound_t* Sound)
{
    return MWIIIFamily::ReadOpus(Sound, MW6SoundOpus, SABSupport::OpusPreSkipPacket);
}

const XMaterial_t GameModernWarfare6::ReadXMaterial(uint64_t MaterialPointer)
{
    if (MWIIIFamily::Campaign())
    {
        // (its surface flags and constants: not checked, not read)
        const auto M = CoDAssets::GameInstance->Read<MW6XMaterialSP>(MaterialPointer);
        // type 0 the colour map; no usage for the others (the "nog" 4-7 included)
        const auto UsageOf = [](uint32_t Semantic) { return Semantic == 0 ? ImageUsageType::DiffuseMap : ImageUsageType::Unknown; };
        return MWIIIFamily::RecordMaterial(M.Hash, M.ImageCount, M.ImageTablePtr, M.ImageCount == 0 && M.TechsetPtr == 0, UsageOf);
    }
    // the multiplayer build (0x78): slots {u8 semantic, u8 index into the image pointers}
    // (C2M's semantics: 0-3 colorMap, 4-7 nogMap, 12-15 opacityMap, 16-19 revealMap)
    const auto MaterialData = CoDAssets::GameInstance->Read<MW6XMaterialMP>(MaterialPointer);
    XMaterial_t Result(MaterialData.ImageCount);
    Result.MaterialName = CoDAssets::GetHashedName("xmaterial", MaterialData.Hash);
    // a header (a transient zone's handle to a material another zone defines): that zone's images
    if (MaterialData.ImageCount == 0 && MaterialData.TechsetPtr == 0)
    {
        MWIIIFamily::AddHeaderImages(Result, MaterialData.Hash, MWIIIFamily::LayerUsage);
        return Result;
    }
    Result.NoDraw = GameReaders::NoDrawFlags(MaterialData.SurfaceFlags);
    std::vector<std::pair<uint32_t, uint32_t>> Rows;
    for (uint32_t K = 0; K < MaterialData.ConstantSlotCount && MaterialData.ConstantSlotsPtr != 0 && MaterialData.ConstantsPtr != 0; K++)
    {
        const auto Slot = CoDAssets::GameInstance->Read<uint16_t>(MaterialData.ConstantSlotsPtr + K * 2);
        const uint8_t Row = (uint8_t)(Slot >> 8);
        if (Row < MaterialData.ConstantCount) Rows.emplace_back((uint32_t)(Slot & 0xff), CoDAssets::GameInstance->Read<uint32_t>(MaterialData.ConstantsPtr + (uint64_t)Row * 16));
    }
    for (const auto& [Semantic, Word] : Rows)
        if (Semantic == MWIIICamo::ModernWarfareIII.Semantic) Result.TakesCamo = MWIIICamo::ModernWarfareIII.Takes(Word);
    MWIIIFamily::AddPaints(Result, MaterialData.Hash, Rows, { .Curve = 0x4000000, .Overlay = 0x10000000 });
    for (uint32_t m = 0; m < MaterialData.ImageCount; m++)
    {
        const auto Slot = CoDAssets::GameInstance->Read<uint16_t>(MaterialData.ImageSlotsPtr + m * 2);
        const uint8_t Semantic = (uint8_t)(Slot & 0xff), Index = (uint8_t)(Slot >> 8);
        if (Index >= MaterialData.ImageTableCount) continue;
        const uint64_t ImagePtr = CoDAssets::GameInstance->Read<uint64_t>(MaterialData.ImageTablePtr + (uint64_t)Index * 8);
        if (ImagePtr == 0) continue;
        const auto ImageName = CoDAssets::GetHashedName("ximage", CoDAssets::GameInstance->Read<uint64_t>(ImagePtr));
        Result.Images.emplace_back(MWIIIFamily::LayerUsage(Semantic), Semantic, ImagePtr, ImageName);
    }
    return Result;
}

std::unique_ptr<XImageDDS> GameModernWarfare6::LoadXImage(const XImage_t& Image)
{
    return ModernIwReaders::LoadMipImage<MW6GfxImage, MWIIIFamily::GfxMipArray<32>>(Image, MWIIIFamily::DxgiFormats, MWIIIFamily::ArraysAsSheets());
}

void GameModernWarfare6::LoadXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel)
{
    const auto MeshInfo = CoDAssets::GameInstance->Read<MWIIIFamily::XModelMesh>(ModelLOD.LODStreamInfoPtr);
    // the multiplayer build keeps the LOD's buffer record at its surfaces' 0x78, xmodelsurfs' 0x20 being
    // something else there; the campaign's is xmodelsurfs'
    const auto BufferInfo = CoDAssets::GameInstance->Read<MWIIIFamily::XModelMeshBufferInfo>(
        MWIIIFamily::Campaign() ? MeshInfo.MeshBufferPointer : MWIIIFamily::SurfaceBuffer<MW6XModelSurface>(MeshInfo));

    // Even a streamed mesh can be in memory if loaded
    MWIIIFamily::DecodeMesh(Model, ModelLOD,
                            BufferInfo.BufferPtr != 0 ? MeshDecode::FromZone(BufferInfo.BufferPtr, BufferInfo.BufferSize)
                                                      : MeshDecode::FromPackage(MeshInfo.LODStreamKey, BufferInfo.BufferSize),
                            MeshDecode::FaceCodec::PackedTable40, ResultModel);
}

void GameModernWarfare6::LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& ResultAnim)
{
    PackedXAnim::Load<MW6XAnim, MWIIIFamily::XAnimStreamInfo>(Anim, ResultAnim);
}

void GameModernWarfare6::PerformInitialSetup()
{
    // hash-slinging-slasher's names first: every file loaded after it wins for a key both give
    MWIIIFamily::LoadNames({ NameDbUpdater::HashSlingerIw, "fnv1a_v2_xanims.wni", "fnv1a_v2_ximages.wni", "fnv1a_v2_xmaterials.wni",
                             "fnv1a_v2_xanims_test.wni", "fnv1a_xsounds_MW2022_Weapon.wni", "fnv1a_ximages_mw5.wni" });
}
