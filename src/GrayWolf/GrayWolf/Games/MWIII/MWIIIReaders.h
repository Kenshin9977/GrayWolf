#pragma once

// What the live readers of Modern Warfare II (2022) and Modern Warfare III (2023) share, templated on
// each title's structs as GameReaders.h: a title's reader (Games/IW9/GameModernWarfare5.cpp,
// Games/MWIII/GameModernWarfare6.cpp) gives its header, its surface and what it reads otherwise.

#include "CoDAssets.h"
#include "CoDXModelTranslator.h"
#include "Games/Common/MeshDecode.h"
#include "Games/MWIII/MWIIIFamilyStructures.h"
#include "GameReaders.h"
#include "ICoDGame.h"

#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace MWIIIFamily
{
    // The images of a material another zone defines (a header: no images, no techset), by its name
    // hash in hex: (semantic, image name), when the caller knows them. Read by name only: they get the
    // ExportWriters::ImageElsewhere pointer. One per thread, set by the zone served (WithMaterialsElsewhere)
    GameReaders::ImagesElsewhereFn& ImagesElsewhere();
    // The same material's surface flags, their low byte, and how it takes a camo (what the material books keep of them)
    using FlagsElsewhereFn = std::function<bool(const std::string& Hash, uint8_t& Surface, uint8_t& TakesCamo)>;
    FlagsElsewhereFn& FlagsElsewhere();

    // The materials (name hashes) read with a layer left unpainted: one its shader paints in a way the
    // description does not hold (LayerPaint::Mode::Other), and a header, whose constants are not read.
    // Told to the tally the zone served gives, one per thread; null: not told
    Unpainted*& UnpaintedTally();

    // Whether an array image is read as a sheet of its slices (a camo's flipbook), not its first one; per thread
    bool& ArraysAsSheets();

    // Whether the zone served is the campaign build's
    inline bool Campaign() { return CoDAssets::GameFlags == SupportedGameFlags::SP; }

    // Where a title's XModelSurface keeps its skinned weights among its stream offsets, and whether a LOD
    // whose surface pointer is empty is left out too (Modern Warfare II; Modern Warfare III reads it)
    struct ModelTraits
    {
        int WeightsOffset = 0;
        int SecondUvsOffset = 8;   // of its second UV set (a weapon's camo is laid by it)
        bool SkipsUnlinkedLods = false;
    };

    // A streamed XModel: Header(address) its header in the title's struct (both builds'), its LODs and
    // their surfaces; Extra(Submesh, Surface) what one title's surface has more. The bones' ids are
    // 32-bit script strings, their parents u16
    template <typename TSurface, typename FHeader, typename FMaterial, typename FExtra = GameReaders::Detail::NoExtra>
    std::unique_ptr<XModel_t> ReadModel(const CoDModel_t* Model, const ModelTraits& Traits, FHeader Header, FMaterial ReadMaterial, FExtra Extra = {})
    {
        if (!CoDAssets::GameInstance->IsRunning()) return nullptr;
        const auto Data = Header(Model->AssetPointer);
        auto Asset = std::make_unique<XModel_t>(Data.NumLods);
        GameReaders::CopyStreamedBones(*Asset, Model->AssetName, Data, 2);

        uint64_t Handles = Data.MaterialHandlesPtr;
        for (uint32_t i = 0; i < Data.NumLods; i++)
        {
            const auto Lod = CoDAssets::GameInstance->Read<XModelLod>(Data.ModelLods + i * sizeof(XModelLod));
            // a LOD whose xmodelsurfs another zone defines (a name-only header, no surfaces) is left
            // out; its material slots are still skipped
            if (Lod.MeshPtr == 0 || (Traits.SkipsUnlinkedLods && Lod.SurfsPtr == 0) || CoDAssets::GameInstance->Read<XModelMesh>(Lod.MeshPtr).SurfsPtr == 0)
            {
                Handles += (uint64_t)Lod.NumSurfs * sizeof(uint64_t);
                continue;
            }
            Asset->ModelLods.emplace_back(Lod.NumSurfs);
            auto& Out = Asset->ModelLods.back();
            Out.LodDistance = i;   // the index: the floats there do not line up as distances
            Out.LODStreamInfoPtr = Lod.MeshPtr;

            GameReaders::ReadSurfaces<TSurface, uint64_t>(Out, Lod.SurfsPtr, Lod.NumSurfs, Handles, ReadMaterial,
                                                          [&](XModelSubmesh_t& Submesh, const TSurface& Info)
                                                          {
                                                              Submesh.RigidWeightsPtr = Info.RigidWeightsPtr;
                                                              Submesh.VertListcount = Info.VertListCount;
                                                              Submesh.VertexCount = Info.VertexCount;
                                                              Submesh.FaceCount = Info.FacesCount;
                                                              Submesh.VertexPtr = Info.Offsets[0];
                                                              Submesh.VertexUVsPtr = Info.Offsets[1];
                                                              Submesh.VertexSecondUVsPtr = Info.Offsets[Traits.SecondUvsOffset];
                                                              Submesh.VertexNormalsPtr = Info.Offsets[2];
                                                              Submesh.FacesPtr = Info.Offsets[3];
                                                              Submesh.VertexColorPtr = Info.Offsets[6];
                                                              Submesh.WeightsPtr = Info.Offsets[Traits.WeightsOffset];
                                                              // a new scale: the positions unoffset
                                                              const bool New = Info.NewScale != -1;
                                                              Submesh.Scale = New ? Info.NewScale : fmaxf(fmaxf(Info.Min, Info.Scale), Info.Max);
                                                              Submesh.XOffset = New ? 0 : Info.XOffset;
                                                              Submesh.YOffset = New ? 0 : Info.YOffset;
                                                              Submesh.ZOffset = New ? 0 : Info.ZOffset;
                                                              for (int W = 0; W < 8; W++) Submesh.WeightCounts[W] = Info.WeightCounts[W];
                                                              Extra(Submesh, Info);
                                                          });
        }
        return Asset;
    }

    // The LOD's buffer record: its surfaces' (every surface names the same one)
    template <typename TSurface>
    uint64_t SurfaceBuffer(const XModelMesh& Mesh)
    {
        return Mesh.SurfsPtr != 0 ? CoDAssets::GameInstance->Read<TSurface>(Mesh.SurfsPtr).MeshBufferPointer : Mesh.MeshBufferPointer;
    }
    // A LOD's mesh into Result: 21-bit positions, QTangents, half UVs, faces as Faces says, rigid runs of 12 bytes
    // {u16 bone, u16 vertex count, ...}, the skinned columns in the buffer. Buffer: the LOD's buffer
    // record (its pixels' place decided by the title: MeshDecode::FromZone or FromPackage)
    void DecodeMesh(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& Lod, const MeshDecode::Buffer& Mesh, MeshDecode::FaceCodec Faces,
                    const std::unique_ptr<WraithModel>& Result);

    // A sound's Opus packets from the packages, nullptr for a sound of another format than Opus
    std::unique_ptr<XSound> ReadOpus(const CoDSound_t* Sound, uint8_t Opus, int32_t PreSkip);

    // An image's usage by its slot's semantic, a layer each: 0-3 colour, 4-7 the "nog" (its normal)
    ImageUsageType LayerUsage(uint32_t Semantic);
    // A material holding its images as Count {u32 semantic, image *} records at Table; Header: one
    // another zone defines, its images from ImagesElsewhere
    XMaterial_t RecordMaterial(uint64_t Hash, uint32_t Count, uint64_t Table, bool Header, ImageUsageType (*UsageOf)(uint32_t Semantic));
    // Result's layers' paints from its constants, Rows a constant's semantic and its first u32. A layer k's
    // flags are semantic k: 0x10 a colour map, 0x200 a mask (image slot 30 + k, its red), and PaintBits, the
    // title's bit for each of the two other ways to mix the paint (a curve, tested first; an overlay); its
    // paint is 12 + k, three bytes r g b, squared by the shader: colour *= lerp(1, rgb^2, mask)
    struct PaintBits
    {
        uint32_t Curve = 0, Overlay = 0;
    };
    void AddPaints(XMaterial_t& Result, uint64_t Hash, const std::vector<std::pair<uint32_t, uint32_t>>& Rows, const PaintBits& Bits);
    // a header's images, as ImagesElsewhere knows them, and whether it is drawn, added to Result
    void AddHeaderImages(XMaterial_t& Result, uint64_t Hash, ImageUsageType (*UsageOf)(uint32_t Semantic));

    // The name indexes: the strings and bones', then Assets (package_index files, the last one wins for a
    // key several give), then pkg_test's, for hashes being tested
    void LoadNames(std::initializer_list<const char*> Assets);

    // The title's live readers (its static class R) as the common code reaches them (ICoDGame.h)
    template <typename R>
    class LiveGame final : public ICoDGame
    {
    public:
        LiveGame(const char* Engine, const char* Folder) : EngineName(Engine), Folder(Folder) {}
        const char* Engine() const override { return EngineName; }
        bool ReadsOwnBones() const override { return true; }
        const char* GetExportFolderName() const override { return Folder; }
        std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation) const override { return R::ReadXAnim(Animation); }
        std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model) const override { return R::ReadXModel(Model); }
        std::unique_ptr<XImageDDS> ReadXImage(const CoDImage_t* Image) const override { return R::ReadXImage(Image); }
        std::unique_ptr<XSound> ReadXSound(const CoDSound_t* Sound) const override { return R::ReadXSound(Sound); }
        void LoadStreamedXModel(const std::unique_ptr<XModel_t>& Model, const XModelLod_t& ModelLOD, const std::unique_ptr<WraithModel>& ResultModel) const override
        {
            R::LoadXModel(Model, ModelLOD, ResultModel);
        }
        DeltaBitness GetDeltaBitness() const override { return DeltaBitness::Bits64; }

    private:
        const char *EngineName, *Folder;
    };
}
