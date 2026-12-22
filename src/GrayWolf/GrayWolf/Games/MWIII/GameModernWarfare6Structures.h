#pragma once
#include <stdint.h>

#include "Games/MWIII/MWIIIFamilyStructures.h"

#pragma pack(push, 1)
struct MW6XModel
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint16_t NumSurfaces;
    uint8_t NumLods;
    uint8_t MaxLods;

    uint8_t Padding[13];

    uint8_t NumBones;
    uint16_t NumRootBones;
    uint16_t UnkBoneCount;

    uint8_t Padding3[0xA2];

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

    uint8_t Padding4[120];
};
#pragma pack(pop)

// The multiplayer build's XModel (cod23-cod.exe 2026-09, Load_XModel 0x3b23e00, 0xe8 bytes): the
// skeleton moved to a packed-data struct at 0x70, the LODs behind a pointer at 0x98 (0x48 each, the
// count u8 at 0x12), the material slots at 0x90 (u16 at 0x10 of them). Offsets from the zonekit
// tables; MW6XModel above is the campaign build's.
#pragma pack(push, 1)
struct MW6XModelMP
{
    uint64_t Hash;
    uint64_t NamePtr;
    uint16_t NumSurfaces;
    uint8_t NumLods;
    uint8_t MaxLods;
    uint8_t Padding[0x54];
    uint64_t UnknownPtr;            // 0x68: 32 bytes
    uint64_t PackedDataPtr;         // 0x70: MW6XModelPackedData
    uint64_t UnknownPtr2;           // 0x78: 0x38 bytes
    uint64_t ScriptablePtr;         // 0x80
    uint64_t UnknownPtr3;           // 0x88: 0x30 bytes
    uint64_t MaterialHandlesPtr;    // 0x90
    uint64_t ModelLods;             // 0x98
    uint8_t Padding2[0x48];
};
#pragma pack(pop)
static_assert(sizeof(MW6XModelMP) == 0xe8, "MW6XModelMP is 0xe8 bytes");

// Its skeleton (0x80, 0x3b24b40): the bone count u8 at 0, the root count u8 at 1, the other bones'
// count u16 at 6; the parents (u16 per non-root bone) at 0x48, their rotations (4 x i16) at 0x50,
// translations (3 floats) at 0x58, the base matrices (32 bytes per bone) at 0x68, the bone name
// ids (u32 per bone) at 0x70
#pragma pack(push, 1)
struct MW6XModelPackedData
{
    uint8_t NumBones;
    uint8_t NumRootBones;
    uint8_t Unk2;
    uint8_t Unk3;
    uint16_t Unk4;
    uint16_t UnkBoneCount;
    uint64_t Ptrs[8];               // 0x08..0x40
    uint64_t ParentListPtr;         // 0x48
    uint64_t RotationsPtr;          // 0x50
    uint64_t TranslationsPtr;       // 0x58
    uint64_t PartClassificationPtr; // 0x60
    uint64_t BaseMatriciesPtr;      // 0x68
    uint64_t BoneIDsPtr;            // 0x70
    uint64_t UnknownPtr;            // 0x78
};
#pragma pack(pop)
static_assert(sizeof(MW6XModelPackedData) == 0x80, "MW6XModelPackedData is 0x80 bytes");

// The multiplayer build's Material (0x78, 0x3af4f80): the texture slot count u8 at 0x18, the slots
// {u8 semantic, u8 index} at 0x28, the image pointers (u8 at 0x1b of them) at 0x30
#pragma pack(push, 1)
struct MW6XMaterialMP
{
    uint64_t Hash;
    uint8_t Padding[4];
    uint32_t SurfaceFlags;          // 0xc (GameReaders::NoDrawFlags)
    uint8_t Padding1[5];
    uint8_t SortKey;                // 0x15 (Games/IW/IwMaterialAlpha.h)
    uint8_t Padding4[2];
    uint8_t ImageCount;             // 0x18
    uint8_t ConstantSlotCount;
    uint8_t Unk1A;
    uint8_t ImageTableCount;
    uint8_t ConstantCount;
    uint8_t Padding2[3];
    uint64_t TechsetPtr;            // 0x20
    uint64_t ImageSlotsPtr;         // 0x28
    uint64_t ImageTablePtr;         // 0x30
    uint64_t ConstantSlotsPtr;      // 0x38: {u8 semantic, u8 row}
    uint64_t ConstantsPtr;          // 0x40: rows of 16 bytes
    uint8_t Padding3[0x30];
};
#pragma pack(pop)
static_assert(sizeof(MW6XMaterialMP) == 0x78, "MW6XMaterialMP is 0x78 bytes");

#pragma pack(push, 1)
struct MW6XModelSurface
{
    uint16_t StatusFlag;
    uint16_t FaceCountOld;
    uint16_t PackedIndexTableCount;
    uint8_t PaddingFuck[12];
    uint8_t VertListCount;
    uint8_t Unk123[5];
    uint32_t VertexCount;
    uint32_t FacesCount;
    uint32_t UnkValue;

    uint16_t WeightCounts[8];
    uint8_t Padding1[8];
    float NewScale;
    uint32_t Offsets[14];
    uint64_t MeshBufferPointer;
    uint64_t RigidWeightsPtr;
    uint8_t Padding4[40];
    float XOffset;
    float YOffset;
    float ZOffset;
    float Scale;
    float Min;
    float Max;
    uint8_t Padding9[24];
};
#pragma pack(pop)

struct MW6GfxImage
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
    uint64_t LoadedImagePtr;
};

#pragma pack(push, 1)
struct MW6XAnim
{
    uint64_t Hash;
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
struct MW6XMaterialSP
{
    uint64_t Hash;
    uint8_t Padding[16];
    uint8_t ImageCount;
    uint8_t Padding2[15];
    uint64_t TechsetPtr;
    uint64_t ImageTablePtr;
    uint8_t Padding3[56];
};
#pragma pack(pop)

// a sound's format: 5 Opus (seek table + packets). 4 (global's 65): reverb impulse responses kept as
// their partitioned convolution's spectra (ImpulseResponse.h); 2 (ingame's 2): "ADM3", a Crankcase
// REV engine model, IMA ADPCM recordings and their tables (Adm3.h)
constexpr uint8_t MW6SoundOpus = 5;

static_assert(sizeof(MW6XModelSurface) == 0xe0, "MW6XModelSurface is 0xe0 bytes");
static_assert(sizeof(MW6GfxImage) == 0x40, "MW6GfxImage is 0x40 bytes");
