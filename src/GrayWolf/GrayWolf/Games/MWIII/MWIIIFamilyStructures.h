#pragma once

#include <cstddef>
#include <cstdint>
#include <set>

// The layouts Modern Warfare II (2022) and Modern Warfare III (2023) share, field for field, in the
// multiplayer build and the campaign's: what each moved is in its own file (Games/IW9/
// GameModernWarfare5Structures.h, Games/MWIII/GameModernWarfare6Structures.h).
namespace MWIIIFamily
{
    // The materials (name hashes) read with a layer left unpainted (MWIIIReaders.h, UnpaintedTally)
    struct Unpainted
    {
        std::set<uint64_t> Modes, Headers;
    };
#pragma pack(push, 1)
    struct XModelLod
    {
        uint64_t MeshPtr;
        uint64_t SurfsPtr;

        float LodDistance[3];

        uint16_t NumSurfs;
        uint16_t SurfacesIndex;

        uint8_t Padding[40];
    };

    // xmodelsurfs
    struct XModelMesh
    {
        uint64_t Hash;
        uint64_t SurfsPtr;
        uint64_t LODStreamKey;
        uint8_t Padding[0x8];

        uint64_t MeshBufferPointer;
        uint16_t NumSurfs;
        uint8_t Padding2[38];
    };

    struct XModelMeshBufferInfo
    {
        uint64_t BufferPtr; // 0 if the model is not loaded, otherwise a pointer, even if streamed
        uint32_t BufferSize;
        uint32_t Streamed;
    };

    struct GfxMip
    {
        uint64_t HashID;
        uint64_t Padding;
        uint64_t PackedInfo;
    };

    struct XAnimStreamInfo
    {
        uint64_t StreamKey;
        uint32_t Size;
        uint32_t Padding;
    };

    struct XAnimNotetrack
    {
        uint32_t Name;
        float Time;
        uint8_t Padding[24];
    };

    struct XAnimDataInfo
    {
        int32_t DataByteOffset;
        int32_t DataShortOffset;
        int32_t DataIntOffset;
        int32_t Padding4;
        uint64_t OffsetPtr;
        uint64_t OffsetPtr2;
        uint32_t StreamIndex;
        uint32_t OffsetCount;
        uint64_t PackedInfoPtr;
        uint32_t PackedInfoCount;
        uint32_t PackedInfoCount2;
        uint64_t Flags;
        uint64_t StreamInfoPtr;
    };

    struct XAnimDeltaParts
    {
        uint64_t DeltaTranslationsPtr;
        uint64_t Delta2DRotationsPtr;
        uint64_t Delta3DRotationsPtr;
    };

    // a material's image record (Modern Warfare II, Modern Warfare III's campaign)
    struct XMaterialImage
    {
        uint32_t Type;
        uint8_t Padding[4];
        uint64_t ImagePtr;
    };

    struct SndAsset
    {
        uint64_t Name;
        uint64_t Unk;
        uint64_t StreamKeyEx;
        uint64_t StreamKey;
        uint32_t Size;
        uint32_t Unk3;
        uint64_t Unk4;
        uint64_t Unk5;
        uint32_t SeekTableSize;
        uint32_t LoadedSize;
        uint32_t FrameCount;
        uint32_t FrameRate;
        uint32_t Unk9;
        uint8_t Unk10;
        uint8_t Format;         // Opus by the title's number (MW5SoundOpus, MW6SoundOpus)
        uint8_t Unk12;
        uint8_t ChannelCount;
        uint64_t Unk13;
    };
#pragma pack(pop)

    template <size_t Size>
    struct GfxMipArray
    {
        GfxMip MipMaps[Size];

        size_t GetImageSize(size_t i)
        {
            if (i == 0)
                return ((MipMaps[i].PackedInfo >> 30) & 0x1FFFFFFF);
            else
                return ((MipMaps[i].PackedInfo >> 30) & 0x1FFFFFFF) - ((MipMaps[i - 1].PackedInfo >> 30) & 0x1FFFFFFF);
        }

        size_t GetMipCount()
        {
            return Size;
        }
    };

    static_assert(sizeof(XModelLod) == 0x48, "XModelLod is 0x48 bytes");
    static_assert(sizeof(XModelMesh) == 0x50, "XModelMesh (xmodelsurfs) is 0x50 bytes");
    static_assert(sizeof(SndAsset) == 0x58, "SndAsset is 0x58 bytes");

    // a GfxImage's format, as DXGI's
    extern const uint32_t DxgiFormats[52];
}
