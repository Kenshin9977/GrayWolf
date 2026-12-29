#include "stdafx.h"

#include "Games/IW/StateBits.h"
#include "Games/IW4/Iw4Readers.h"

#include "CoDAssets.h"
#include "ExportWriters.h"
#include "FileSystems.h"
#include "GameReaders.h"

#include <algorithm>

namespace Iw4Family
{
    namespace
    {
        constexpr int64_t MaxLods = 4;
        constexpr int64_t LodDist = 0x0, LodSurfCount = 0x4, LodSurfIndex = 0x6, LodModelSurfs = 0x8;
        constexpr int64_t TextureHash = 0x0, TextureSemantic = 0x7, TextureImage = 0x8;
        constexpr uint8_t SemanticWater = 11;   // MaterialTextureDef: a water_t, not an image

        template <class T>
        T Get(uint64_t Address) { return CoDAssets::GameInstance->Read<T>(Address); }

        uint64_t Ptr(uint64_t Address, const Layout& L)
        {
            return L.PointerSize == 4 ? (uint64_t)Get<uint32_t>(Address) : Get<uint64_t>(Address);
        }
    }

    std::unique_ptr<XModel_t> ReadXModel(const CoDModel_t* Model, const Layout& L)
    {
        const uint64_t P = Model->AssetPointer;
        const uint8_t LodCount = (uint8_t)std::min<int64_t>(Get<uint8_t>(P + L.ModelLodCount), MaxLods);
        auto Out = std::make_unique<XModel_t>(LodCount);
        Out->ModelName = Model->AssetName;
        Out->BoneCount = Get<uint8_t>(P + L.ModelBones);
        Out->RootBoneCount = Get<uint8_t>(P + L.ModelRootBones);
        Out->BoneRotationData = BoneDataTypes::DivideBySize;
        Out->BoneIDsPtr = Ptr(P + L.ModelBoneNames, L);
        Out->BoneIndexSize = 2;
        Out->BoneParentsPtr = Ptr(P + L.ModelParents, L);
        Out->BoneParentSize = 1;
        Out->RotationsPtr = Ptr(P + L.ModelQuats, L);
        Out->TranslationsPtr = Ptr(P + L.ModelTrans, L);
        Out->BaseMatriciesPtr = Ptr(P + L.ModelBaseMat, L);
        const uint64_t Materials = Ptr(P + L.ModelMaterials, L);
        for (uint8_t Lod = 0; Lod < LodCount; Lod++)
        {
            const uint64_t Info = P + L.ModelLods + Lod * L.LodSize;
            const uint16_t SurfCount = Get<uint16_t>(Info + LodSurfCount);
            const uint16_t SurfIndex = Get<uint16_t>(Info + LodSurfIndex);
            uint64_t ModelSurfs = Ptr(Info + LodModelSurfs, L);
            if (L.StreamedSurfs && ModelSurfs && Ptr(ModelSurfs + L.ModelSurfsSurfs, L) == 0)
                ModelSurfs = L.StreamedSurfs(CoDAssets::GameInstance->ReadNullTerminatedString(Ptr(ModelSurfs, L)));
            Out->ModelLods.emplace_back(SurfCount);
            auto& Ref = Out->ModelLods.back();
            Ref.LodDistance = Get<float>(Info + LodDist);
            const uint64_t Surfs = ModelSurfs ? Ptr(ModelSurfs + L.ModelSurfsSurfs, L) : 0;
            for (uint16_t S = 0; Surfs && S < SurfCount; S++)
            {
                const uint64_t Surf = Surfs + S * L.SurfSize;
                Ref.Submeshes.emplace_back();
                auto& Sub = Ref.Submeshes.back();
                Sub.VertListcount = Get<uint32_t>(Surf + L.SurfVertListCount);
                Sub.RigidWeightsPtr = Ptr(Surf + L.SurfVertList, L);
                Sub.VertexCount = Get<uint16_t>(Surf + L.SurfVerts);
                Sub.FaceCount = Get<uint16_t>(Surf + L.SurfTris);
                Sub.VertexPtr = Ptr(Surf + L.SurfVerts0, L);
                Sub.FacesPtr = Ptr(Surf + L.SurfTriIndices, L);
                for (int K = 0; K < 4; K++) Sub.WeightCounts[K] = (uint16_t)Get<int16_t>(Surf + L.SurfBlendCounts + K * 2);
                Sub.WeightsPtr = Ptr(Surf + L.SurfBlend, L);
                const uint64_t Material = Materials ? Ptr(Materials + (uint64_t)(SurfIndex + S) * L.PointerSize, L) : 0;
                Ref.Materials.emplace_back(Material ? ReadXMaterial(Material, L) : XMaterial_t(0));
            }
        }
        return Out;
    }

    std::unique_ptr<XAnim_t> ReadXAnim(const CoDAnim_t* Animation, const Layout& L)
    {
        const uint64_t P = Animation->AssetPointer;
        auto Anim = std::make_unique<XAnim_t>();
        Anim->AnimationName = Animation->AssetName;
        Anim->FrameCount = Get<uint16_t>(P + L.AnimFrames);
        Anim->FrameRate = Get<float>(P + L.AnimRate);
        Anim->ViewModelAnimation = _strnicmp(Animation->AssetName.c_str(), "viewmodel_", 10) == 0;
        Anim->LoopingAnimation = (Get<uint8_t>(P + L.AnimFlags) & L.LoopMask) != 0;
        // boneCount[PART_TYPE_COUNT] then notifyCount
        uint8_t Counts[11];
        for (int K = 0; K < 11; K++) Counts[K] = Get<uint8_t>(P + L.AnimCounts + K);
        Anim->NoneRotatedBoneCount = Counts[0];
        Anim->TwoDRotatedBoneCount = Counts[1];
        Anim->NormalRotatedBoneCount = Counts[2];
        Anim->TwoDStaticRotatedBoneCount = Counts[3];
        Anim->NormalStaticRotatedBoneCount = Counts[4];
        Anim->NormalTranslatedBoneCount = Counts[5];
        Anim->PreciseTranslatedBoneCount = Counts[6];
        Anim->StaticTranslatedBoneCount = Counts[7];
        Anim->NoneTranslatedBoneCount = Counts[8];
        Anim->TotalBoneCount = Counts[9];
        Anim->NotificationCount = Counts[10];
        const auto Pointer = [&](int K) { return Ptr(P + L.AnimPointers + K * L.PointerSize, L); };
        Anim->BoneIDsPtr = Pointer(0);
        Anim->BoneIndexSize = 2;
        Anim->DataBytesPtr = Pointer(1);
        Anim->DataShortsPtr = Pointer(2);
        Anim->DataIntsPtr = Pointer(3);
        Anim->RandomDataShortsPtr = Pointer(4);
        Anim->RandomDataBytesPtr = Pointer(5);
        Anim->RandomDataIntsPtr = Pointer(6);
        Anim->LongIndiciesPtr = Pointer(7);
        Anim->NotificationsPtr = Pointer(8);
        if (const uint64_t Delta = Ptr(P + L.AnimDelta, L))   // {trans, quat2, quat}
        {
            Anim->DeltaTranslationPtr = Ptr(Delta, L);
            Anim->Delta2DRotationsPtr = Ptr(Delta + L.PointerSize, L);
            Anim->Delta3DRotationsPtr = Ptr(Delta + 2 * L.PointerSize, L);
        }
        Anim->RotationType = AnimationKeyTypes::DivideBySize;
        Anim->TranslationType = AnimationKeyTypes::MinSizeTable;
        Anim->SupportsInlineIndicies = true;
        return Anim;
    }

    namespace
    {
        // What a material's camera region and the state of its colour pass say. The region (u8): 0 lit
        // opaque, 1 lit transparent, 2 emissive, 3 depth hack, 4 none: a material with no lit and no
        // emissive technique, which only casts shadows or draws the 2D screen (shadowcaster,
        // mtl_tree_shadow_caster, caulk_shadow; region 4 and no such technique go together in every
        // one of ~2 700 materials of five zones, MW2 and MW3, both builds). The colour pass: the lit
        // techniques from 9, else the emissive ones from 5 (IwState::Apply)
        // Returns whether that pass keeps some of what lies behind it: a destination factor over ZERO 1 and ONE 2 (added
        // light); a lit one blends by (ONE, INVSRCALPHA), its colour multiplied already, which IwState names nothing
        bool ReadState(XMaterial_t& Material, uint64_t Pointer, uint64_t States, const Layout& L)
        {
            constexpr int64_t CameraRegion = 4, RegionNone = 4, Emissive = 5, Lit = 9;
            const uint64_t Count = Pointer + L.MaterialTextureCount;
            Material.NoDraw = Get<uint8_t>(Count + CameraRegion) == RegionNone;
            const uint8_t StateCount = Get<uint8_t>(Count + 2);
            const auto Entry = [&](int64_t Technique) { return Get<uint8_t>(Count - L.MaterialTechniques + Technique); };
            uint8_t State = 0xff;
            for (int64_t T = Lit; State == 0xff && T < L.MaterialTechniques; T++) State = Entry(T);
            for (int64_t T = Emissive; State == 0xff && T < Lit; T++) State = Entry(T);
            if (Material.NoDraw || States == 0 || State >= StateCount) return false;
            const uint32_t Bits = Get<uint32_t>(States + State * 8ull);
            IwState::Apply(Material, Bits);
            return ((Bits >> 4) & 0xf) > 2 || Material.MultipliesTarget;
        }
    }

    XMaterial_t ReadXMaterial(uint64_t MaterialPointer, const Layout& L)
    {
        const uint8_t Count = Get<uint8_t>(MaterialPointer + L.MaterialTextureCount);
        const uint64_t Table = Ptr(MaterialPointer + L.MaterialTextureTable, L);
        const std::string RawName = CoDAssets::GameInstance->ReadNullTerminatedString(Ptr(MaterialPointer + L.MaterialName, L));
        // a name-only header (a model's handle to a material the zone, or another, defines whole):
        // the game swaps it for that material by name once loaded
        const bool Header = Table == 0 && RawName.size() > 1 && RawName[0] == ',';
        if (Header && L.MaterialByName)
            if (const uint64_t Whole = L.MaterialByName(RawName.substr(1)); Whole != 0 && Whole != MaterialPointer)
                return ReadXMaterial(Whole, L);
        const auto UsageOf = [](uint32_t Hash) {
            switch (Hash)
            {
            case 0xA0AB1041: return ImageUsageType::DiffuseMap;    // colorMap
            case 0x59D30D0F: return ImageUsageType::NormalMap;     // normalMap
            case 0x34ECCCB3: return ImageUsageType::SpecularMap;   // specularMap
            default: return ImageUsageType::Unknown;
            }
        };
        XMaterial_t Result(Count);
        Result.MaterialName = FileSystems::GetFileNameWithoutExtension(RawName);
        // its technique set: the pointer before the texture table (MW2 0x58, MW3 0x60, CoD Online
        // 0x58), its name first (",<name>" when another zone defines it)
        if (const uint64_t Techset = Ptr(MaterialPointer + L.MaterialTextureTable - L.PointerSize, L))
        {
            Result.TechsetName = CoDAssets::GameInstance->ReadNullTerminatedString(Ptr(Techset, L));
            if (!Result.TechsetName.empty() && Result.TechsetName[0] == ',') Result.TechsetName.erase(0, 1);
        }
        for (uint8_t M = 0; Table && M < Count; M++)
        {
            const uint64_t Def = Table + M * L.TextureDefSize;
            if (Get<uint8_t>(Def + TextureSemantic) == SemanticWater) continue;
            const uint32_t Hash = Get<uint32_t>(Def + TextureHash);
            const uint64_t Image = Ptr(Def + TextureImage, L);
            if (Image == 0) continue;
            const std::string Name = CoDAssets::GameInstance->ReadNullTerminatedString(Ptr(Image + L.ImageName, L));
            Result.Images.emplace_back(UsageOf(Hash), Hash, Image, Name);
        }
        // its constants (envMapParms...): the table after the texture table, the count after theirs
        if (Table) GameReaders::AddIwMaterialConstants(Result, Ptr(MaterialPointer + L.MaterialTextureTable + L.PointerSize, L), Get<uint8_t>(MaterialPointer + L.MaterialTextureCount + 1));
        const auto Named = [&](const char* Pass) { return Result.TechsetName.find(Pass) != std::string::npos; };
        const bool Mixes = L.MaterialTechniques == 0 ? !Named("_r0c0") && !Named("_t0c0") : Header || ReadState(Result, MaterialPointer, Ptr(MaterialPointer + L.MaterialTextureTable + 2 * L.PointerSize, L), L);
        // Its sort key: 1 opaque, 2 sky, 6 to 17 what is laid on the world (road lines, blends, stains, posters,
        // puddles, shadows), 18 a curtain, 20 waters, 24 and 25 panes, 29 glass, dust, hair and some vehicle
        // decals, 34 shadow casters (a third of all zones of both titles). An opaque or alpha-tested one of the
        // decals' keys is a fence, a trim, a battery: one mixes with what it lies on, by its state, or where that
        // is not read by its technique set (r0c0 replaces, t0c0 is alpha-tested). The
        // key itself is not kept: the Radiant map leaves out a triangle another of its key covers exactly, and these
        // maps lay one sign or stain over another so (MW3 mp_dome's containers)
        if (L.MaterialSortKey >= 0 && !Header)
        {
            const uint8_t Key = Get<uint8_t>(MaterialPointer + L.MaterialSortKey);
            Result.LiesOnOthers = Key >= 6 && Key <= 17 && Mixes;
        }
        // a material another zone defines: its images by name, that zone's
        std::vector<std::pair<uint32_t, std::string>> Elsewhere;
        if (Header && L.MaterialImagesByName && L.MaterialImagesByName(RawName.substr(1), Elsewhere))
            for (const auto& [Hash, Name] : Elsewhere)
                Result.Images.emplace_back(UsageOf(Hash), Hash, ExportWriters::ImageElsewhere, Name);
        return Result;
    }
}
