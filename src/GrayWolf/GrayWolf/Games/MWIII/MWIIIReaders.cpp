#include "stdafx.h"

#include "MWIIIReaders.h"

#include "CoDXModelBonesHelper.h"
#include "FileSystems.h"
#include "HalfFloats.h"
#include "SABSupport.h"
#include "SettingsManager.h"
#include "Sound.h"

#include <cstring>
#include <filesystem>
#include <format>

namespace MWIIIFamily
{
    GameReaders::ImagesElsewhereFn& ImagesElsewhere()
    {
        static thread_local GameReaders::ImagesElsewhereFn Lookup;
        return Lookup;
    }
    FlagsElsewhereFn& FlagsElsewhere()
    {
        static thread_local FlagsElsewhereFn Lookup;
        return Lookup;
    }
    bool& ArraysAsSheets()
    {
        static thread_local bool Sheets = false;
        return Sheets;
    }
    Unpainted*& UnpaintedTally()
    {
        static thread_local Unpainted* Tally = nullptr;
        return Tally;
    }

    void DecodeMesh(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& Lod, const MeshDecode::Buffer& Mesh, MeshDecode::FaceCodec Faces,
                    const std::unique_ptr<WraithModel>& Result)
    {
        const bool Colors = SettingsManager::GetSetting("exportvtxcolor", "true") == "true";
        CoDXModelBonesHelper::ReadXModelBones(Model, Lod, Result);
        const MeshDecode::LodFormat Format{ { MeshDecode::PositionCodec::Packed21, MeshDecode::NormalCodec::QTangent, MeshDecode::UvCodec::Half2, Faces },
                                            { 12, 2 } };
        if (Mesh.Data == nullptr) return;
        MeshDecode::DecodeLod(Mesh.View(), Lod, Format, Colors, *Result);
        // a camo's UVs, when asked: the surface's second set, its first when it has none
        if (!Lod.SecondUVs) return;
        const auto View = Mesh.View();
        for (size_t M = 0; M < Lod.Submeshes.size() && M < Result->Submeshes.size(); M++)
        {
            const auto& Sub = Lod.Submeshes[M];
            const uint64_t At = Sub.VertexSecondUVsPtr != 0xFFFFFFFF ? Sub.VertexSecondUVsPtr : Sub.VertexUVsPtr;
            auto& Vertices = Result->Submeshes[M].Verticies;
            if (At + (uint64_t)Vertices.size() * 4 > View.Size) continue;
            for (size_t V = 0; V < Vertices.size(); V++)
            {
                uint16_t Uv[2];
                std::memcpy(Uv, View.Data + At + V * 4, 4);
                Vertices[V].AddUVLayer(HalfFloats::ToFloat(Uv[0]), HalfFloats::ToFloat(Uv[1]));
            }
        }
    }

    std::unique_ptr<XSound> ReadOpus(const CoDSound_t* Sound, uint8_t Opus, int32_t PreSkip)
    {
        const auto Data = CoDAssets::GameInstance->Read<SndAsset>(Sound->AssetPointer);
        // only Opus is read as Opus (another format came out as a .opus of its headers alone)
        if (Data.Format != Opus) return nullptr;

        // a streamed sound, else the loaded one in the packages (its 32-byte header before the seek table)
        const bool Streamed = Data.StreamKey != 0;
        const uint64_t Key = Streamed ? Data.StreamKey : Data.StreamKeyEx;
        const uint32_t Size = Streamed ? Data.Size : Data.LoadedSize;
        const size_t Before = (Streamed ? 0 : 32) + (size_t)Data.SeekTableSize;
        // the asset's size is literal, the package's data padded
        uint32_t Got = 0;
        const auto Buffer =
            CoDAssets::ReadPackages(Key, Got, (int32_t)(((uint64_t)Size + (size_t)Data.SeekTableSize + 4095) & 0xFFFFFFFFFFFFFFF0));
        if (Got == 0 || Buffer == nullptr || Got < Before) return nullptr;
        return SABSupport::OpusPackets(Buffer.get(), Got, Before, (size_t)Got - Before, Data.FrameRate, Data.ChannelCount, Data.FrameCount, PreSkip);
    }

    ImageUsageType LayerUsage(uint32_t Semantic)
    {
        return Semantic < 4 ? ImageUsageType::DiffuseMap : Semantic < 8 ? ImageUsageType::NormalMap : ImageUsageType::Unknown;
    }

    void AddHeaderImages(XMaterial_t& Result, uint64_t Hash, ImageUsageType (*UsageOf)(uint32_t Semantic))
    {
        const std::string Key = std::format("{:x}", Hash & 0x0FFFFFFFFFFFFFFFull);
        GameReaders::AddImagesElsewhere(Result, ImagesElsewhere(), Key, UsageOf);
        uint8_t Surface = 0;
        // (a low byte of all ones: the word of all ones, no flags)
        if (FlagsElsewhere() && FlagsElsewhere()(Key, Surface, Result.TakesCamo)) Result.NoDraw = Surface != 0xff && GameReaders::NoDrawFlags(Surface);
        if (!Campaign() && !Result.Images.empty() && UnpaintedTally() != nullptr) UnpaintedTally()->Headers.insert(Hash);
    }

    XMaterial_t RecordMaterial(uint64_t Hash, uint32_t Count, uint64_t Table, bool Header, ImageUsageType (*UsageOf)(uint32_t Semantic))
    {
        XMaterial_t Result(Count);
        Result.MaterialName = CoDAssets::GetHashedName("xmaterial", Hash);
        GameReaders::AddMaterialImages<XMaterialImage>(
            Result, Table, Count, [](uint64_t ImagePtr) { return CoDAssets::GetHashedName("ximage", CoDAssets::GameInstance->Read<uint64_t>(ImagePtr)); }, UsageOf);
        if (Header) AddHeaderImages(Result, Hash, UsageOf);
        return Result;
    }

    void LoadNames(std::initializer_list<const char*> Assets)
    {
        const auto Index = [](const char* Folder, const char* File) { return (std::filesystem::path(FileSystems::GetApplicationPath()) / Folder / File).string(); };
        for (const char* File : { "fnv1a_string.wni", "fnv1a_bones.wni" }) CoDAssets::StringCache.LoadIndex(Index("package_index", File));
        for (const char* File : Assets) CoDAssets::AssetNameCache.LoadIndex(Index("package_index", File));
        for (const char* File : { "fnv1a_xanims.wni", "fnv1a_ximages.wni", "fnv1a_xmaterials.wni", "fnv1a_xsounds.wni" })
            CoDAssets::AssetNameCache.LoadIndex(Index("pkg_test", File));
    }
}
