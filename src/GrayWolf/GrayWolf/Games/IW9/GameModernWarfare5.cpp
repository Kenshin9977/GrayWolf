#include "stdafx.h"

// Modern Warfare II (2022)'s live readers: the reader removed in 56f36e6e (when Cordycep could no
// longer attach to the game), brought back over a zone served offline (Games/IW9/DiskGame.cpp), on
// what it shares with Modern Warfare III's (Games/MWIII/MWIIIReaders.h): the same family, older layouts.

#include "GameModernWarfare5.h"
#include "GameModernWarfare5Structures.h"

#include "CoDAssets.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIReaders.h"
#include "Games/IW/IwLayerRow.h"
#include "ModernIwReaders.h"
#include "PackedXAnim.h"
#include "SABSupport.h"

std::unique_ptr<XAnim_t> GameModernWarfare5::ReadXAnim(const CoDAnim_t* Animation)
{
    return PackedXAnim::Read<MW5XAnim, MWIIIFamily::XAnimDeltaParts, MWIIIFamily::XAnimNotetrack>(Animation, LoadXAnim);
}

namespace
{
    // the campaign build's XModel (0x170, sp22-cod.exe, the iw9_sp tables): the multiplayer's fields,
    // 8 bytes earlier from the bones on, read into the multiplayer's struct
    MW5XModel ModelOf(uint64_t Pointer)
    {
        if (!MWIIIFamily::Campaign()) return CoDAssets::GameInstance->Read<MW5XModel>(Pointer);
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
    auto Asset = MWIIIFamily::ReadModel<MW5XModelSurface>(Model, { .WeightsOffset = 10, .SecondUvsOffset = 7, .SkipsUnlinkedLods = true }, ModelOf, ReadXMaterial);
    // the campaign build's bones' ids are 8-byte slots {u32 script string, u32 name hash}, read by the
    // hash as Black Ops 6's
    if (Asset != nullptr && MWIIIFamily::Campaign()) Asset->BoneIndexSize = 8;
    return Asset;
}

std::unique_ptr<XImageDDS> GameModernWarfare5::ReadXImage(const CoDImage_t* Image)
{
    return LoadXImage(XImage_t(ImageUsageType::DiffuseMap, 0, Image->AssetPointer, Image->AssetName));
}

std::unique_ptr<XSound> GameModernWarfare5::ReadXSound(const CoDSound_t* Sound)
{
    return MWIIIFamily::ReadOpus(Sound, MW5SoundOpus, SABSupport::OpusPreSkipUnmeasured);
}

// Material (0x60): image count u8 0x18, techset 0x28, images 0x30 as {u32 semantic, image *} records, the
// semantics numbered as Modern Warfare III's (MaterialAdapter.cpp); the campaign build's (0x78) has its
// name at 8, the multiplayer's fields 8 bytes later (its surface flags and constants: not checked, not read)
const XMaterial_t GameModernWarfare5::ReadXMaterial(uint64_t MaterialPointer)
{
    const auto Read = [](const auto& M) {
        // a header (a transient zone's handle to a material another zone defines) has neither images nor techset
        return MWIIIFamily::RecordMaterial(M.Hash, M.ImageCount, M.ImageTablePtr, M.ImageCount == 0 && M.TechsetPtr == 0, MWIIIFamily::LayerUsage);
    };
    if (MWIIIFamily::Campaign()) return Read(CoDAssets::GameInstance->Read<MW5XMaterialSP>(MaterialPointer));
    const auto M = CoDAssets::GameInstance->Read<MW5XMaterial>(MaterialPointer);
    XMaterial_t Result = Read(M);
    if (M.ImageCount == 0 && M.TechsetPtr == 0) return Result;   // (a header: its flags as its definition's)
    Result.NoDraw = GameReaders::NoDrawFlags(M.SurfaceFlags);
    Result.SortKey = M.SortKey;
    for (uint32_t K = 0; K < M.ConstantCount && M.ConstantsPtr != 0; K++)
    {
        const auto C = CoDAssets::GameInstance->Read<MW5XMaterialConstant>(M.ConstantsPtr + K * sizeof(MW5XMaterialConstant));
        if (Result.Constants.empty()) Result.Constants.emplace_back();
        Result.Constants[0].insert(Result.Constants[0].end(), (const uint8_t*)&C, (const uint8_t*)&C + sizeof(C));   // (the rows' form: GameReaders::ConstantRows)
        constexpr auto Camo = MWIIICamo::ModernWarfareII;
        if (C.Semantic == Camo.Semantic) Result.TakesCamo = Camo.Takes(C.Value[Camo.Component]);
    }
    IwLayerRow::Weigh(Result, IwLayerRow::ModernWarfare2);
    return Result;
}

std::unique_ptr<XImageDDS> GameModernWarfare5::LoadXImage(const XImage_t& Image)
{
    return ModernIwReaders::LoadMipImage<MW5GfxImage, MWIIIFamily::GfxMipArray<32>>(Image, MWIIIFamily::DxgiFormats, MWIIIFamily::ArraysAsSheets());
}

void GameModernWarfare5::LoadXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel)
{
    const auto MeshInfo = CoDAssets::GameInstance->Read<MWIIIFamily::XModelMesh>(ModelLOD.LODStreamInfoPtr);
    // the LOD's buffer record is its surfaces' 0x70, in both builds: xmodelsurfs' 0x20 is something else here
    const auto BufferInfo = CoDAssets::GameInstance->Read<MWIIIFamily::XModelMeshBufferInfo>(MWIIIFamily::SurfaceBuffer<MW5XModelSurface>(MeshInfo));

    // {buffer, u32 size, u8 flags}: bit 0 clear, the buffer in the zone; set, in the packages under
    // xmodelsurfs' key (the loader 0x7d78420)
    MWIIIFamily::DecodeMesh(Model, ModelLOD,
                            (BufferInfo.Streamed & 1) == 0 && BufferInfo.BufferPtr != 0 ? MeshDecode::FromZone(BufferInfo.BufferPtr, BufferInfo.BufferSize)
                                                                                        : MeshDecode::FromPackage(MeshInfo.LODStreamKey, BufferInfo.BufferSize),
                            MeshDecode::FaceCodec::U16, ResultModel);
}

void GameModernWarfare5::LoadXAnim(const std::unique_ptr<XAnim_t>& Anim, std::unique_ptr<WraithAnim>& ResultAnim)
{
    PackedXAnim::Load<MW5XAnim, MWIIIFamily::XAnimStreamInfo>(Anim, ResultAnim);
}

void GameModernWarfare5::PerformInitialSetup()
{
    // (hash-slinging-slasher's names, NameDbUpdater::HashSlingerIw, which Modern Warfare III loads, are not loaded here)
    MWIIIFamily::LoadNames({ "fnv1a_v2_xanims.wni", "fnv1a_v2_ximages.wni", "fnv1a_v2_xmaterials.wni", "fnv1a_xsounds_unverified.wni",
                             "fnv1a_xsounds_MW2022_Weapon.wni", "fnv1a_ximages_mw5.wni" });
}
