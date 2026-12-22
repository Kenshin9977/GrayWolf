#pragma once
#include <stdint.h>

#include "Games/MWIII/MWIIIFamilyStructures.h"

// Modern Warfare II (2022)'s layouts (cod22-cod.exe, the Steam build of 2026: the zonekit profile iw9's
// tables give the same offsets and sizes). Restored from the live reader removed in 56f36e6e.

#pragma pack(push, 1)
struct MW5XModel
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint16_t NumSurfaces;
    uint8_t NumLods;
    uint8_t MaxLods;

    uint8_t Padding[12];

    uint8_t NumBones;
    uint8_t NumRootBones;
    uint16_t UnkBoneCount;

    uint8_t Padding3[148];

    uint64_t BoneIDsPtr;
    uint64_t ParentListPtr;
    uint64_t RotationsPtr;
    uint64_t TranslationsPtr;
    uint64_t PartClassificationPtr;
    uint64_t BaseMatriciesPtr;
    uint64_t UnknownPtr;
    uint64_t UnknownPtr2;
    uint64_t MaterialHandlesPtr;
    uint64_t ModelLods;

    uint8_t Padding4[112];
};
#pragma pack(pop)

#pragma pack(push, 1)
struct MW5XModelSP
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint16_t NumSurfaces;
    uint8_t NumLods;
    uint8_t MaxLods;

    uint8_t Padding[12];

    uint8_t NumBones;
    uint8_t NumRootBones;
    uint16_t UnkBoneCount;

    uint8_t Padding3[0x8C];

    uint64_t BoneIDsPtr;
    uint64_t ParentListPtr;
    uint64_t RotationsPtr;
    uint64_t TranslationsPtr;
    uint64_t PartClassificationPtr;
    uint64_t BaseMatriciesPtr;
    uint64_t UnknownPtr;
    uint64_t UnknownPtr2;
    uint64_t MaterialHandlesPtr;
    uint64_t ModelLods;

    uint8_t Padding4[112];
};
#pragma pack(pop)

#pragma pack(push, 1)
struct MW5XModelSurface
{
    uint16_t StatusFlag;
    uint16_t VertexCount;
    uint16_t FacesCount;
    uint16_t Padding5;
    uint16_t Padding6;
    uint16_t Padding7;
    uint8_t VertListCount;
    uint8_t Padding0[19];
    uint16_t WeightCounts[8];
    uint8_t Padding1[8];
    float NewScale;
    uint32_t Offsets[13];
    uint64_t MeshBufferPointer;
    uint64_t RigidWeightsPtr;
    uint8_t Padding4[40];
    float XOffset;
    float YOffset;
    float ZOffset;
    float Scale;
    float Min;
    float Max;
    uint8_t Padding9[16];
};
#pragma pack(pop)

struct MW5GfxImage
{
    uint64_t Hash;
    uint8_t Unk00[16];
    uint32_t BufferSize;
    uint32_t Unk02;
    uint16_t Width;
    uint16_t Height;
    uint16_t Depth;
    uint16_t Levels;
    uint8_t UnkByte0;
    uint8_t UnkByte1;
    uint8_t ImageFormat;
    uint8_t UnkByte3;
    uint8_t UnkByte4;
    uint8_t UnkByte5;
    uint8_t MipCount;
    uint8_t UnkByte7;
    uint64_t MipMaps;
    uint64_t PrimedMipPtr;
    uint64_t LoadedImagePtr;
};

#pragma pack(push, 1)
struct MW5XAnim
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint64_t BoneIDsPtr;
    uint64_t IndicesPtr;
    uint64_t NotificationsPtr;
    uint64_t DeltaPartsPtr;
    uint8_t Padding[16];
    uint32_t RandomDataShortCount;
    uint32_t RandomDataByteCount;
    uint32_t IndexCount;

    float Framerate;
    float Frequency;

    uint32_t DataByteCount;
    uint16_t DataShortCount;
    uint16_t DataIntCount;
    uint16_t RandomDataIntCount;
    uint16_t FrameCount;

    uint8_t Padding2[6];

    uint16_t NoneRotatedBoneCount;
    uint16_t TwoDRotatedBoneCount;
    uint16_t NormalRotatedBoneCount;
    uint16_t TwoDStaticRotatedBoneCount;
    uint16_t NormalStaticRotatedBoneCount;
    uint16_t NormalTranslatedBoneCount;
    uint16_t PreciseTranslatedBoneCount;
    uint16_t StaticTranslatedBoneCount;
    uint16_t NoneTranslatedBoneCount;
    uint16_t TotalBoneCount;

    uint8_t NotetrackCount;
    uint8_t AssetType;

    uint8_t Padding3[20];

    MWIIIFamily::XAnimDataInfo DataInfo;
};
#pragma pack(pop)

#pragma pack(push, 1)
struct MW5XMaterial
{
    uint64_t Hash;
    uint8_t Padding[4];
    uint32_t SurfaceFlags;          // 0xc (GameReaders::NoDrawFlags)
    uint8_t Padding1[5];
    uint8_t SortKey;                // 0x15 (Games/IW/IwMaterialAlpha.h)
    uint8_t Padding4[2];
    uint8_t ImageCount;             // 0x18
    uint8_t ConstantCount;
    uint8_t Padding2[14];
    uint64_t TechsetPtr;            // 0x28
    uint64_t ImageTablePtr;
    uint64_t ConstantsPtr;          // 0x38: MW5XMaterialConstant records
    uint8_t Padding3[32];
};
struct MW5XMaterialConstant
{
    uint32_t Semantic;
    uint32_t Value[4];
};
#pragma pack(pop)

#pragma pack(push, 1)
struct MW5XMaterialSP
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint8_t Padding[16];
    uint8_t ImageCount;
    uint8_t Padding2[15];
    uint64_t TechsetPtr;
    uint64_t ImageTablePtr;
    uint8_t Padding3[32];
};
#pragma pack(pop)

// a sound's format: 15 Opus (a 32-byte header, the seek table, the packets; Modern Warfare III numbers it 5)
constexpr uint8_t MW5SoundOpus = 15;

static_assert(sizeof(MW5XModel) == 0x178, "MW5XModel reads 0x178 of the 0x180 bytes");
static_assert(sizeof(MW5XModelSurface) == 0xd0, "MW5XModelSurface is 0xd0 bytes");
static_assert(sizeof(MW5GfxImage) == 0x48, "MW5GfxImage is 0x48 bytes");
static_assert(sizeof(MW5XAnim) == 0xd8, "MW5XAnim is 0xd8 bytes");
static_assert(sizeof(MW5XMaterial) == 0x60, "MW5XMaterial is 0x60 bytes");
