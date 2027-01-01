#include "stdafx.h"
#include "ByteView.h"

// Call of Duty: Black Ops (T5) on the disk template: a ZonekitZone with the t5 profile (32-bit:
// every pointer 4 bytes, the zone served below 4 GB), served to the live Black Ops readers
// (GameBlackOps.cpp's ReadXModel / ReadXAnim / ReadXMaterial). Without OpenAssetTools, whose path
// stays as --game bo1-oat. Images: .iwi in the install's .iwd archives (code images: pixels in the
// zone); sounds: SndBank aliases naming an .iwd .wav (MS-ADPCM) or a loaded RIFF in the zone.

#include "IWDSoundDecoder.h"
#include "CoDIWITranslator.h"
#include "Games/Treyarch/TreyarchSoundAliases.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchGscOwners.h"
#include "Games/Treyarch/TreyarchLevel.h"
#include "Games/Treyarch/TreyarchLook.h"
#include "Games/T5/Water.h"
#include "MapSky.h"
#include "Games/Treyarch/TreyarchMapEffects.h"
#include "LightGrid.h"
#include "PrimaryLights.h"
#include "PackedZones.h"
#include "ExportWriters.h"
#include "GameBlackOps.h"
#include "Games/IW3/Iw3Install.h"
#include "Games/IW3/LoadDefImage.h"
#include "Games/IW3/StoredNormals.h"

#include "Image.h"
#include "IWDCache.h"
#include "MapLive.h"
#include "ZipInflate.h"
#include <miniz/miniz.h>
#include "ZonekitZone.h"
#include "WmaSounds.h"
#include "Games/OAT/OatWeapons.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
    using DiskGame::Context;
    using DiskGame::ExportOptions;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // GfxImage (0x34, Load_GfxImage 0x281280): texture (its GfxImageLoadDef) at 0, width u16 at
    // 0x14, height at 0x16, the name at 0x2c. GfxImageLoadDef (0xc + resourceSize): levelCount u8,
    // flags u8, a D3DFORMAT at 4, resourceSize at 8, the pixels from 0xc, the largest level first.
    // The GfxImage's semantic u8 at 5 (Games/IW3/StoredNormals.h).
    constexpr int64_t ImageNameAt = 0x2c, ImageWidth = 0x14, ImageHeight = 0x16, ImageSemantic = 0x5;
    // SndBank (0x28, 0x422b0): alias lists at 8, count at 4; snd_alias_list_t (0x14): aliases at 8,
    // count at 0xc; snd_alias_t (0x54): SoundFile at 0x10; SoundFile (8): the sound at 0, type u8 at
    // 4 (1 loaded); LoadedSound (0x3c): name 0, data_size 0x34, data 0x38; StreamedSound: name 0.
    constexpr int64_t BankAliases = 8, BankCount = 4, ListHead = 8, ListCount = 0xc, AliasSize = 0x54,
                      AliasFile = 0x10, FileType = 4, LoadedDataSize = 0x34, LoadedData = 0x38;
    // RawFile (0xc): name 0, len 4, buffer 8 (len + 1 bytes)
    constexpr int64_t RawLen = 4, RawBuffer = 8;
    // GfxWorld (0x43c, Load_GfxWorld 0x142360): name 0, baseName 4, surfaceCount 0x10, skyImage 0x2c,
    // skyBoxModel 0x34, draw 0x158 (vertexCount +0x9c, 44-byte vertices +0xa0, indexCount +0xb8,
    // u16 indices +0xbc), models 0x250/0x254 (60 bytes: surfaceCount 52, startSurfIndex 56),
    // dpvs 0x344 (smodelCount +0, surfaces +0x58 (0x50 each: srfTriangles_t firstVertex 0x1c,
    // triCount u16 0x22, baseIndex 0x24; the material 0x30), smodelDrawInsts +0x60 (0x4c each: the
    // placement 0, the model 0x38)). ComWorld (0x40): primaryLightCount 8, primaryLights 0xc (0xdc each).
    // The layered materials' layer UVs (TreyarchLevel.h, Level32Layout::LayerData), floats: vertexLayerDataSize
    // draw +0xa8, vld.data +0xac, srfTriangles_t's vertexLayerData 0xc (mp_nuked: the 78 composites' blocks
    // 8 bytes a layer and 4 a normal mapped one to the vertex, "*5n_124n_113" the two UVs then the tangent).
    TreyarchLevelZone::Level32Layout Level()
    {
        constexpr int64_t Draw = 0x158, Dpvs = 0x344;
        TreyarchLevelZone::Level32Layout L;
        L.BaseName = 4, L.SurfaceCount = 0x10, L.SkyImage = 0x2c, L.SkyModel = 0x34;
        L.VertexCount = Draw + 0x9c, L.Vertices = Draw + 0xa0, L.IndexCount = Draw + 0xb8, L.Indices = Draw + 0xbc;
        L.LayerDataSize = Draw + 0xa8, L.LayerData = Draw + 0xac, L.SurfaceLayerData = 0xc;
        L.Format = TreyarchLevelZone::VertexFormat::Records44;
        L.BrushCount = 0x250, L.Brushes = 0x254, L.BrushSize = 60, L.BrushSurfaceCount = 52, L.BrushFirstSurface = 56;
        L.SModelCount = Dpvs, L.Surfaces = Dpvs + 0x58, L.SModels = Dpvs + 0x60, L.SModelSize = 0x4c, L.SModelModel = 0x38;
        // GfxStaticModelDrawInst: cullDist, then the placement (origin, axis, scale; OAT's T5 struct)
        L.SModelPlacement = 4;
        L.SurfaceProbe = 0x35, L.SModelProbe = 0x4a;
        L.SurfaceSize = 0x50, L.SurfaceFirstVertex = 0x1c, L.SurfaceTris = 0x22, L.SurfaceBaseIndex = 0x24, L.SurfaceMaterial = 0x30;
        // Material's stateBitsEntry[130] at 0x28 (after the 0x28-byte MaterialInfo; 0xff where the
        // technique set has no such technique, as its techniques[] slot is null): the scene is drawn
        // with the emissive (5..9) and lit (0xa..0x72) techniques. wc_shadowcaster has only the
        // shadow map builds, unlit and debug ones (2, 3, 4, 121, 122, 125), wc_tools 4, 115, 116,
        // 125 (mp_berlinwall2, zombie_cod5_asylum, mp_nuked: the only world technique sets without)
        L.MaterialTechniques = 0x28, L.DrawnTechniqueFirst = 5, L.DrawnTechniqueEnd = 0x73;
        L.PlaceBrushModels = true;
        L.LightCount = 8, L.Lights = 0xc, L.LightSize = 0xdc;
        // clipMap_t (0x14c, OAT's T5 struct, the t5 tables' col_map): dmaterial_t 0x48 (char[64],
        // surface, contents); cbrush_t 0x60 (mins, contents 0xc, maxs 0x10, numsides 0x1c, sides
        // 0x20, axial cflags 0x24 and sflags 0x3c); cbrushside_t 0xc (plane, cflags, sflags);
        // cmodel_t 0x48 (mins 0, maxs 0xc), its leaf 0x1c (u16 firstCollAabbIndex, u16 collAabbCount,
        // leafBrushNode 0x24); cLeafBrushNode_s 0x14
        Maps::ClipLayout& C = L.Clip;
        C.Info.MaterialCount = 0x18, C.Info.Materials = 0x1c, C.Info.BrushCount = 0x94, C.Info.Brushes = 0x98;
        C.Info.LeafBrushNodeCount = 0x38, C.Info.LeafBrushNodes = 0x3c;
        C.MaterialSize = 0x48, C.MaterialName = 0, C.MaterialNameInline = true, C.MaterialSurface = 0x40, C.MaterialContents = 0x44;
        C.BrushSize = 0x60, C.BrushMins = 0, C.BrushContents = 0xc, C.BrushMaxs = 0x10, C.BrushSideCount = 0x1c, C.BrushSides = 0x20;
        C.AxialContents = 0x24, C.AxialSurface = 0x3c;
        C.SideSize = 0xc, C.SidePlane = 0, C.SideContents = 4, C.SideSurface = 8;
        C.ModelCount = 0x8c, C.Models = 0x90, C.ModelSize = 0x48, C.ModelLeafBrushNode = 0x40, C.ModelAabbs = 0x1c;
        C.NodeSize = 0x14;
        C.VertexCount = 0x50, C.Vertices = 0x54, C.TriangleCount = 0x68, C.Triangles = 0x6c;   // u16 vertex numbers
        // the triangles' materials: CollisionPartition 0x14 (u8 triCount, firstTri 4), the AABB tree (0x20)
        C.PartitionCount = 0x7c, C.Partitions = 0x80, C.PartitionSize = 0x14, C.AabbCount = 0x84, C.Aabbs = 0x88;
        return L;
    }

    // Every file of the install's .iwd archives by its lowercased path, the first archive in the
    // order the OAT path's FindIwdEntry walks them (a recursive directory walk) holding it, each
    // archive opened once: a sound is then one extraction, not a walk over every archive
    class IwdFiles
    {
    public:
        explicit IwdFiles(const std::string& Install)
        {
            std::error_code Ec;
            for (auto It = fs::recursive_directory_iterator(Install, Ec); It != fs::recursive_directory_iterator(); It.increment(Ec))
            {
                if (Ec) break;
                if (!It->is_regular_file(Ec) || ExportNaming::Lower(It->path().extension().string()) != ".iwd") continue;
                auto Zip = std::make_unique<mz_zip_archive>();
                std::memset(Zip.get(), 0, sizeof(mz_zip_archive));
                if (!mz_zip_reader_init_file(Zip.get(), It->path().string().c_str(), 0)) continue;
                const mz_uint N = mz_zip_reader_get_num_files(Zip.get());
                for (mz_uint K = 0; K < N; K++)
                {
                    char Name[512];
                    if (mz_zip_reader_get_filename(Zip.get(), K, Name, sizeof(Name)) == 0) continue;
                    Files.emplace(ExportNaming::ForwardSlashes(ExportNaming::Lower(Name)), std::make_pair(Archives.size(), K));
                }
                Archives.push_back(std::move(Zip));
            }
        }
        ~IwdFiles()
        {
            for (auto& Z : Archives) mz_zip_reader_end(Z.get());
        }
        IwdFiles(const IwdFiles&) = delete;
        IwdFiles& operator=(const IwdFiles&) = delete;

        bool Read(const std::string& Path, std::vector<uint8_t>& Out)
        {
            const auto It = Files.find(ExportNaming::ForwardSlashes(ExportNaming::Lower(Path)));
            if (It == Files.end()) return false;
            // the archive read under the lock, inflated beside the other threads' reads
            return ZipInflate::Extract(Archives[It->second.first].get(), It->second.second, Out, Lock) && !Out.empty();
        }
        // Read's file, its first Max bytes at most (Head) and its size (a dry run's header): false
        // when it is not there, or empty
        bool Head(const std::string& Path, size_t Max, std::vector<uint8_t>& Out, uint64_t& Size)
        {
            const auto It = Files.find(ExportNaming::ForwardSlashes(ExportNaming::Lower(Path)));
            if (It == Files.end()) return false;
            std::lock_guard<std::mutex> G(Lock);
            return ZipInflate::Head(Archives[It->second.first].get(), It->second.second, Max, Out, Size) && Size != 0;
        }

    private:
        std::vector<std::unique_ptr<mz_zip_archive>> Archives;
        std::unordered_map<std::string, std::pair<size_t, mz_uint>> Files;
        std::mutex Lock;
    };

    std::mutex IwdFilesLock;
    std::map<std::string, std::shared_ptr<IwdFiles>> IwdFilesByInstall;

    std::shared_ptr<IwdFiles> IwdFilesOf(const std::string& Install)
    {
        std::lock_guard<std::mutex> G(IwdFilesLock);
        auto& P = IwdFilesByInstall[Install];
        if (!P) P = std::make_shared<IwdFiles>(Install);
        return P;
    }

    // the anim owners' rules and the zones the game loads with a zone (TreyarchGscOwners.h; Bo1Game::AnimOwners)
    TreyarchGscOwners::Setup OwnerSetup()
    {
        TreyarchGscOwners::Setup S;
        S.Rules.PlayerTypes = false;
        S.Options.ByModelPrefix = S.Options.ByNameTokens = true;
        S.Shared = [](const fs::path& Zone) {
            const std::string Stem = ExportNaming::Lower(Zone.stem().string());
            const fs::path Dir = Zone.parent_path();
            const auto In = [&](std::initializer_list<std::string> Names) {
                std::vector<fs::path> Out;
                for (const auto& N : Names) Out.push_back(Dir / (N + ".ff"));
                return Out;
            };
            if (Stem.rfind("zombie", 0) == 0) return In({ Stem + "_patch", "common_zombie_patch", "common_zombie", "patch" });
            if (Stem.rfind("mp_", 0) == 0) return In({ "patch_mp", "common_mp" });
            if (Stem.size() > 3 && Stem.compare(Stem.size() - 3, 3, "_mp") == 0)
            {
                auto Out = In({ "patch_mp", "common_mp" });
                Out.push_back(TreyarchGscOwners::FirstZone(Dir, "mp_*"));
                return Out;
            }
            return In({ Stem + "_patch", "patch", "common" });
        };
        return S;
    }

    class Bo1Zone final : public TreyarchLevelZone
    {
    public:
        Bo1Zone(const std::string& Path, std::string InstallDir) : TreyarchLevelZone(Path), Install(std::move(InstallDir)), Mod(Iw3Family::ModFolderOf(Path)), Weapons(Path)
        {
            // the weapon files and their stats table, through OpenAssetTools (Games/OAT/OatWeapons.h)
            Exports(Kind::Weapons, [this](const Context& C, Totals& T) { OatWeapons::ExportWeapons(Weapons, Name(), C, T); });
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { OatWeapons::ExportWeaponStats(Weapons, Name(), C, T, "Call of Duty: Black Ops"); });
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            // the rawfile kind's loop is ZonekitZone's, its bytes RawfileBytes'
            Exports(Kind::Rawfile, [this](const Context& C, Totals& T) {
                ExportRawfiles(C, T, { { "rawfile", [this](int64_t Pos, std::string& Nm, std::vector<uint8_t>& Bytes) { return RawfileBytes(Pos, Nm, Bytes); } } });
            });
            // stringtable (0x14, OpenAssetTools' layout) {name, i32 columns 4, rows 8, cells 0xc of 8
            // bytes {string, hash}, cell index 0x10}: CSV
            Exports(Kind::Data, [this](const Context& C, Totals& T) {
                ExportStringTables(C, T, "stringtable", [this](int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) {
                    return StringTableCells(Pos, { 4, 8, 0xc, 8 }, Columns, Rows, Cells);
                });
            });
            // the .gsc/.csc rawfiles: source
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                ExportScripts(C, T, {}, { { "rawfile", [this](int64_t Pos, Scripts::Script& S) {
                                  if (!Scripts::IsSourceName(S.Name)) S.Name.clear();
                                  return S.Name.empty() || RawfileBytes(Pos, S.Name, S.Bytes);
                              } } });
            });
            Exports(Kind::Map, [this](const Context& C, Totals& T) { ExportMap(C, T); });
            // Material: its techset, images and blend factors as JSON, its images by the image kind;
            // FxEffectDef (0x3c, elements 0x124) as JSON
            ExportsEffects(GameBlackOps::ReadXMaterial, Treyarch::EffectLayout::Bo1);
        }
        ~Bo1Zone() override
        {
            Serve(false);
        }

        // the character scripts' bodies and heads, this zone's then the zones loaded with it
        // (TreyarchGscOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return TreyarchGscOwners::BodyHeads(*this, FastFilePath(), Docs, OwnerSetup(), [this](const std::string& P) { return OtherZone(P); });
        }

        // its string tables, its rawfiles as text (the scripts, AI types, characters and animtrees
        // the anim owners are read from) and its weapons' models and xanims (TreyarchGscOwners.h).
        // WeaponVariantDef (0xe4): WeaponDef at 8, szXAnims at 0x10 (66); WeaponDef: gunXModel 4 (16), handXModel 8
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
                const std::string Nm = AssetName(Kind::Rawfile, I.Pos);
                std::vector<uint8_t> Bytes;
                bool Inflated = false;
                if (!IsReference(Kind::Rawfile, Nm, I.Pos) && RawfileData(I.Pos, Nm, Bytes, Inflated))
                    Out.emplace_back(Nm, std::string(Bytes.begin(), Bytes.end()));
            }
            WeaponLayout W;
            W.Anims = 0x10, W.AnimCount = 66;
            WeaponDocuments(Out, W);
        }

    protected:
        const char* Profile() const override { return "t5"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T5"); }
        // an asset pointer's back reference is resolved through the slot it names (the Ptr
        // loaders call DB_ConvertOffsetToAlias 0x19bf20: *p = *(block + offset)); a data one is
        // the place itself (DB_ConvertOffsetToPointer 0x1daca0)
        bool DerefAssetPointers() const override { return true; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
        // its model shaders take the vertices' colour (a canopy's: rgb its sway, the alpha its occlusion)
        bool MapModelColors() const override { return true; }
        bool VertexRgbTints(const Maps::Material& M) const override { return M.Techset.find("treecanopy") == std::string::npos; }
        VirtualGameSession::Handlers Handlers() override
        {
            Slots = ZoneStrings(Zone());
            return { SlotString, GameBlackOps::LoadXImage };
        }
        void Served(bool On) override { Serve(On); }
        void Fixups() override { Serve(true); }
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            return StringAt(PointerAt(K == Kind::Image ? Pos + ImageNameAt : Pos));
        }

        // The level (TreyarchLevel.h, Black Ops' places below)
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override
        {
            auto L = Level();
            // baked lighting: GfxSurface's lightmapIndex u8 0x34 (31: none), GfxWorldVertex's lmapCoord
            // (two floats at 28), GfxWorldDraw's lightmapCount +0xc and lightmaps +0x10 (GfxLightmapArray
            // 12 bytes: primary, secondary, secondaryB; OAT's T5 structs)
            L.SurfaceLightmap = 0x34, L.NoLightmap = 31, L.VertexLightmapUv = 28, L.SurfacePrimaryLight = 0x36;
            L.LightmapCount = 0x158 + 0xc, L.Lightmaps = 0x158 + 0x10, L.LightmapArraySize = 12;
            L.LightmapRead = [this](int64_t Array, Maps::Lightmap& Lm) { return DecodeLightmap(Array, Lm); };
            if (!ReadLevel(Scene, Models, L, GameBlackOps::ReadXMaterial)) return false;
            ReadEffects(Scene);
            // its fog and vision set: the map zone's maps/createart/<map>_art.gsc and vision/<name>.vision;
            // a vision file the map zone lacks (the first maps': mp_crisis, mp_nuked, zombie_coast...) from
            // code_post_gfx, which holds every shared one (common_mp the same 86 byte for byte)
            ZoneBytes Shared;
            bool SharedRead = false;
            const TreyarchLook::Tweaks Set = TreyarchLook::Read(Scene, [&](const std::string& Want) {
                std::string Text = RawfileText(Want);
                if (!Text.empty() || Want.rfind("vision/", 0) != 0) return Text;
                if (!SharedRead)
                {
                    SharedRead = true;
                    std::string Error;
                    if (!PackedZones::Read((fs::path(FastFilePath()).parent_path() / "code_post_gfx.ff").string(), Shared, Error)) Shared = ZoneBytes();
                }
                return TreyarchLook::StreamedRawfile(Shared.data(), Shared.size(), Want);
            });
            if (!Scene.Vision.Dvars.empty()) TreyarchLook::BlackOpsPost(Scene.Vision);
            ReadExposure(Scene);
            std::vector<T5PrimaryLights::Light> Lights = PrimaryLightsOf();
            if (Set.SunLight >= 0 && Lights.size() > 1 && Lights[1].Type == 1)   // (Kino's 22 over its worldspawn's 13)
                if (float* D = Lights[1].Diffuse, Most = (std::max)({ D[0], D[1], D[2] }); Most > 0)
                    for (int K = 0; K < 3; K++) D[K] *= Set.SunLight / Most;
            ReadLightGrid(Scene, Set, Lights);
            ReadSkyLook(Scene, Set);
            BakePrimaryLights(Scene, Lights);
            return true;
        }

        // What each water material reflects, as one more texture of it (T5Water::Environment): its
        // own cube (wc_cod7water_cp: customReflectionMap, mp_cairo, zombie_coast), else the reflection
        // probe most of its surfaces name (GfxSurface +0x35; GfxWorldDraw +0 the count, +4 the probes,
        // 0x18 each, the image at 0xc): a DXT1 cube the zone holds whole, every mip of a face then the
        // next face's, as a DDS file; mp_havoc, mp_cracked, mp_villa: probe 0 a black 4 x 4, probe 1
        // the map's. The mip is the one its shader samples (EnvBlurLevel, the probe's full size at 0)
        void CompleteMapMaterials(Maps::MapScene& Scene) override
        {
            const int64_t World = Root("gfx_map");
            if (World < 0) return;
            const auto& Z = Image();
            const TreyarchLevelZone::Level32Layout L = Level();
            const int64_t Probes = Off(PointerAt(World + 0x158 + 4));
            const uint32_t ProbeCount = At<uint32_t>(Z, World + 0x158);
            Scene.Reflections.Formula = "bo1";
            for (uint32_t K = 0; Probes >= 0 && K < ProbeCount && K < 255; K++)   // (probe 0: a black 4 x 4)
            {
                const int64_t Img = Off(PointerAt(Probes + (int64_t)K * 0x18 + 0xc));
                const std::vector<uint8_t> Dds = Img < 0 ? std::vector<uint8_t>() : ProbeDds(Img);
                const uint32_t Mip = Img < 0 || At<uint16_t>(Z, Img + ImageWidth) < 256 ? 0 : 3;
                for (int J = 0; J < 3; J++) Scene.Reflections.Origins.push_back(At<float>(Z, Probes + (int64_t)K * 0x18 + J * 4));
                if (!Scene.Reflections.Add(Dds.data(), Dds.size(), (int)Maps::SkyTexels::Stored, Mip)) Counter("map_reflection_probes_unread")++;
            }
            const std::map<std::string, uint32_t> Used = MaterialProbes(L);
            for (auto& [Name, Mat] : Scene.Materials)
            {
                if (!T5Water::Reflects(Mat.Techset)) continue;
                uint32_t Mip = 0;
                for (size_t K = 0; !Mat.Constants.empty() && K + 0x20 <= Mat.Constants[0].size(); K += 0x20)
                    if (std::memcmp(Mat.Constants[0].data() + K + 4, "EnvBlurLevel", 12) == 0)
                    {
                        float V;
                        std::memcpy(&V, Mat.Constants[0].data() + K + 0x10, 4);
                        Mip = (uint32_t)std::lround(std::clamp(V, 0.0f, 12.0f));
                    }
                std::string Cube;
                std::vector<uint8_t> Dds;
                for (const Maps::Texture& T : Mat.Textures)
                    if (T.Semantic == T5Water::CustomReflection)
                        if (const auto Px = Pixels(Referenced(Kind::Image, T.Image), -1); Px && Px->DataBuffer)
                            Cube = Referenced(Kind::Image, T.Image), Dds.assign((const uint8_t*)Px->DataBuffer, (const uint8_t*)Px->DataBuffer + Px->DataSize);
                if (Dds.empty() && Probes >= 0 && ProbeCount > 0)
                {
                    // (a placed model's water: the probes of the world's surfaces are not its; the last one)
                    uint32_t Probe = ProbeCount - 1;
                    if (const auto It = Used.find(Name); It != Used.end()) Probe = It->second;
                    if (Probe < ProbeCount)
                        if (const int64_t Img = Off(PointerAt(Probes + (int64_t)Probe * 0x18 + 0xc)); Img >= 0)
                            Cube = AssetName(Kind::Image, Img), Dds = ProbeDds(Img);
                }
                Cube.erase(0, Cube.find_first_not_of("*,"));
                const std::string Panorama = Cube + "_panorama" + std::to_string(Mip);
                if (Dds.empty() || Cube.empty()) { Counter("map_water_reflections_unread")++; continue; }
                if (auto& Png = Scene.Images[Panorama].Png; Png.empty() && !Maps::CubePanoramaPng(Dds.data(), Dds.size(), Mip, Png))
                {
                    Scene.Images.erase(Panorama);
                    Counter("map_water_reflections_unread")++;
                    continue;
                }
                Mat.Textures.push_back({ T5Water::Environment, Panorama });
                Counter("map_water_reflections")++;
            }
        }

        // An inline DXT1 cube with its mips (its loadDef: flags, "DXT1", size, data) as a DDS file
        std::vector<uint8_t> ProbeDds(int64_t Img) const
        {
            const auto& Z = Image();
            const int64_t Def = Off(PointerAt(Img));
            const uint32_t W = At<uint16_t>(Z, Img + ImageWidth);
            if (Def < 0 || W == 0 || W != At<uint16_t>(Z, Img + ImageHeight) || At<uint32_t>(Z, Def + 4) != 0x31545844) return {};
            uint32_t Mips = 0;
            uint64_t Bytes = 0;
            for (uint32_t S = W; S > 0; S /= 2, Mips++) Bytes += (uint64_t)(std::max)(S / 4, 1u) * (std::max)(S / 4, 1u) * 8 * 6;
            if (Bytes != At<uint32_t>(Z, Def + 8) || Def + 0xc + (int64_t)Bytes > (int64_t)Z.size()) return {};
            // the magic, then DDS_HEADER (124 bytes): size, flags, height, width, linear size, depth, mips, 11
            // reserved, the pixel format (size, fourcc flag, "DXT1", 5 more), caps, caps2 (a cube's six faces)
            uint32_t H[32] = { 0x20534444, 124, 0xa1007, W, W, W * W / 2, 0, Mips };
            H[19] = 32, H[20] = 4, H[21] = 0x31545844, H[27] = 0x401008, H[28] = 0xfe00;
            std::vector<uint8_t> Out(sizeof(H) + (size_t)Bytes);
            std::memcpy(Out.data(), H, sizeof(H));
            std::memcpy(Out.data() + sizeof(H), Z.data() + Def + 0xc, (size_t)Bytes);
            return Out;
        }

        // ComWorld's primary lights (ComPrimaryLight, 0xdc): 1 the sun, its colour sunlight x suncolor
        std::vector<T5PrimaryLights::Light> PrimaryLightsOf() const
        {
            const int64_t Com = Root("com_map");
            if (Com < 0) return {};
            const auto& Z = Image();
            const int64_t LightsAt = Off(PointerAt(Com + 0xc));
            if (LightsAt < 0) return {};
            std::vector<T5PrimaryLights::Light> Lights(At<uint32_t>(Z, Com + 8));
            for (size_t K = 0; K < Lights.size(); K++)
            {
                const int64_t P = LightsAt + (int64_t)K * 0xdc;
                T5PrimaryLights::Light& Li = Lights[K];
                Li.Type = At<uint8_t>(Z, P);
                Li.CosOuter = At<float>(Z, P + 0x30);
                for (int C = 0; C < 3; C++)
                    Li.Dir[C] = At<float>(Z, P + 0x14 + C * 4), Li.Origin[C] = At<float>(Z, P + 0x20 + C * 4), Li.Diffuse[C] = At<float>(Z, P + 0x48 + C * 4);
                for (int C = 0; C < 4; C++)
                    Li.Atten[C] = At<float>(Z, P + 0x68 + C * 4), Li.Falloff[C] = At<float>(Z, P + 0x78 + C * 4), Li.Angle[C] = At<float>(Z, P + 0x88 + C * 4),
                    Li.AAbB[C] = At<float>(Z, P + 0x98 + C * 4);
                if (FILE* Dbg = Maps::DebugFile(); Dbg && K < 4)
                    std::fprintf(Dbg, "[map] primary light %zu type %u dir %g %g %g colour %g %g %g diffuse %g %g %g\n", K, Li.Type, Li.Dir[0], Li.Dir[1], Li.Dir[2],
                                 At<float>(Z, P + 8), At<float>(Z, P + 0xc), At<float>(Z, P + 0x10), Li.Diffuse[0], Li.Diffuse[1], Li.Diffuse[2]);
            }
            return Lights;
        }

        // The sky's brightness and tint (mc_sky_cubemap_hdr's pixel shader: texel^2 x the matrix of
        // r_skyColorTemp x cloudsHeights.z, read with the material, x skyColorMultiplier, code constant
        // 0xc2): worldspawn's sky_intensity_factor0 to factor1 as the view climbs from angle0 to
        // angle1, here for a level view
        static void ReadSkyLook(Maps::MapScene& Scene, const TreyarchLook::Tweaks& Set)
        {
            std::vector<Maps::Entity> Ents;
            if (!Scene.MapEnts.empty() && Maps::ParseEntities(Scene.MapEnts, Ents))
                for (const Maps::Entity& E : Ents)
                {
                    const auto Class = E.find("classname");
                    if (Class == E.end() || Class->second != "worldspawn") continue;
                    float F0 = 1, F1 = 1, A0 = 0, A1 = 0;
                    Maps::EntityFloats(E, "sky_intensity_factor0", &F0, 1), Maps::EntityFloats(E, "sky_intensity_factor1", &F1, 1);
                    Maps::EntityFloats(E, "sky_intensity_angle0", &A0, 1), Maps::EntityFloats(E, "sky_intensity_angle1", &A1, 1);
                    constexpr float Radian = 3.14159265f / 180;
                    const float S0 = std::sin(A0 * Radian), S1 = std::sin(A1 * Radian);
                    float T = std::fabs(S1 - S0) <= 1e-4f ? 0.0f : std::clamp(-S0 / (S1 - S0), 0.0f, 1.0f);
                    T *= T;
                    Scene.Sky.Look.Scale = (1 - T) * F0 + T * F1;
                    break;
                }
            if (Set.SkyKelvin != 6500)
            {
                Scene.Sky.Look.Tinted = true;
                TreyarchLook::ColorTemperature(Set.SkyKelvin, Scene.Sky.Look.Tint);
            }
            if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] sky intensity %g, %g K\n", Scene.Sky.Look.Scale, Set.SkyKelvin);
        }

        // The primary lights the game draws over each lightmapped surface (PrimaryLights.h), baked
        // into its lightmap's Primary page: ComWorld's lights, GfxSurface's lightmap 0x34 and primary
        // light 0x36, the world's vertices (position 0, normal 36, lightmap UV 28) and indices
        void BakePrimaryLights(Maps::MapScene& Scene, const std::vector<T5PrimaryLights::Light>& Lights)
        {
            const int64_t World = Root("gfx_map");
            if (World < 0 || Lights.empty() || Scene.Lightmaps.empty()) return;
            const auto& Z = Image();
            const TreyarchLevelZone::Level32Layout L = Level();
            const int64_t Surfaces = Off(PointerAt(World + L.Surfaces)), Vertices = Off(PointerAt(World + L.Vertices)),
                          Indices = Off(PointerAt(World + L.Indices));
            const uint32_t SurfaceCount = At<uint32_t>(Z, World + L.SurfaceCount), VertexCount = At<uint32_t>(Z, World + L.VertexCount),
                           IndexCount = At<uint32_t>(Z, World + L.IndexCount);
            if (Surfaces < 0 || Vertices < 0 || Indices < 0) return;
            std::map<int, std::vector<T5PrimaryLights::Triangle>> Tris;
            std::vector<T5PrimaryLights::Triangle> Casters;   // the sun's shadow
            std::map<int64_t, bool> Skies;   // by material: a sky surface (wc_sky) holds the whole map
            const auto IsSky = [&](int64_t Sf) {
                const int64_t M = Off(PointerAt(Sf + L.SurfaceMaterial));
                if (const auto It = Skies.find(M); It != Skies.end()) return It->second;
                std::string Name = M < 0 ? std::string() : AssetName(Kind::Material, M);
                Name.erase(0, Name.find_last_of('/') + 1);   // the scene's names: without wc/
                const auto Mat = Scene.Materials.find(Name);
                const bool Sky = Mat != Scene.Materials.end() && ExportNaming::Lower(Mat->second.Techset).find("_sky") != std::string::npos;
                return Skies[M] = Sky;
            };
            for (uint32_t S = 0; S < SurfaceCount; S++)
            {
                const int64_t Sf = Surfaces + (int64_t)S * L.SurfaceSize;
                const uint8_t Map = At<uint8_t>(Z, Sf + 0x34), Light = At<uint8_t>(Z, Sf + 0x36);
                const uint8_t Flag = At<uint8_t>(Z, Sf + 0x37);
                const bool Casts = (Flag & 1) != 0 && !IsSky(Sf), Drawn = Map != 31 && Light != 0 && Light < Lights.size();
                if (!Casts && !Drawn) continue;
                const uint32_t First = At<uint32_t>(Z, Sf + L.SurfaceFirstVertex), Base = At<uint32_t>(Z, Sf + L.SurfaceBaseIndex);
                const uint16_t Count = At<uint16_t>(Z, Sf + L.SurfaceTris);
                for (uint32_t T = 0; T < Count && (uint64_t)Base + T * 3 + 3 <= IndexCount; T++)
                {
                    T5PrimaryLights::Triangle Tr;
                    Tr.Light = Light;
                    bool Ok = true;
                    for (int K = 0; K < 3 && Ok; K++)
                    {
                        const uint32_t Vi = First + At<uint16_t>(Z, Indices + ((int64_t)Base + T * 3 + K) * 2);
                        if (Vi >= VertexCount) { Ok = false; break; }
                        const int64_t V = Vertices + (int64_t)Vi * 44;
                        const float Scale = ((float)At<uint8_t>(Z, V + 39) + 192.0f) / 32385.0f;
                        for (int C = 0; C < 3; C++)
                            Tr.V[K].Pos[C] = At<float>(Z, V + C * 4), Tr.V[K].Normal[C] = ((float)At<uint8_t>(Z, V + 36 + C) - 127.0f) * Scale;
                        Tr.V[K].Uv[0] = At<float>(Z, V + 28), Tr.V[K].Uv[1] = At<float>(Z, V + 32);
                    }
                    if (Ok && Drawn) Tris[Map].push_back(Tr);
                    if (Ok && Casts) Casters.push_back(Tr);
                }
            }
            const int64_t Arrays = Off(PointerAt(World + 0x158 + 0x10));
            size_t Lit = 0, Pages = 0;
            std::unique_ptr<T5PrimaryLights::SunShadow> Shadow;
            if (Lights.size() > 1 && Lights[1].Type == 1) Shadow = std::make_unique<T5PrimaryLights::SunShadow>(Lights[1].Dir, Casters);
            for (Maps::Lightmap& Lm : Scene.Lightmaps)
            {
                const auto It = Tris.find(Lm.Index);
                if (It == Tris.end() || Arrays < 0 || Lm.Ambient.size() != (size_t)Lm.Width * Lm.Height * 3) continue;
                uint32_t W = 0, H = 0;
                std::vector<float> Vis;
                if (!ZonePixels(Off(PointerAt(Arrays + (int64_t)Lm.Index * 12)), W, H, Vis)) continue;
                size_t N = 0;
                Lm.Primary = T5PrimaryLights::Bake(Lights, It->second, Lm.Width, Lm.Height, Vis, W, H, Shadow.get(), N);
                Lit += N, Pages++;
            }
            if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] primary lights %zu, %zu pages, %zu texels lit, %zu casters (%zu sky materials)\n", Lights.size(), Pages, Lit, Casters.size(),
                             (size_t)std::count_if(Skies.begin(), Skies.end(), [](const auto& S) { return S.second; }));
        }

        // The level's exposure (FUN_006c2170): GfxWorld+0xe0 where the camera is in no exposure volume
        // (count +0x120, 0x18-byte volumes +0x124: u16 first plane, u8 plane count - 1, exposure float +4,
        // -1: the primary light's; planes +0x12c, 16 bytes); the post's input is the linear colour times it
        void ReadExposure(Maps::MapScene& Scene)
        {
            const int64_t World = Root("gfx_map");
            if (World < 0) return;
            const auto& Z = Image();
            const float E = At<float>(Z, World + 0xe0);
            const uint32_t Count = At<uint32_t>(Z, World + 0x120);
            if (FILE* Dbg = Maps::DebugFile())
            {
                std::fprintf(Dbg, "exposure %g volumes %u\n", E, Count);
                const int64_t V = Off(PointerAt(World + 0x124)), Pl = Off(PointerAt(World + 0x12c));
                for (uint32_t K = 0; V >= 0 && K < Count && K < 64; K++)
                {
                    const int64_t At0 = V + (int64_t)K * 0x18;
                    std::fprintf(Dbg, "  volume %u: plane %u n %u light %u exposure %g %g %g %g %g\n", K, At<uint16_t>(Z, At0), At<uint8_t>(Z, At0 + 2) + 1,
                                 At<uint8_t>(Z, At0 + 3), At<float>(Z, At0 + 4), At<float>(Z, At0 + 8), At<float>(Z, At0 + 0xc), At<float>(Z, At0 + 0x10),
                                 At<float>(Z, At0 + 0x14));
                    for (uint32_t P = 0; Pl >= 0 && P <= At<uint8_t>(Z, At0 + 2); P++)
                    {
                        const int64_t Q = Pl + ((int64_t)At<uint16_t>(Z, At0) + P) * 16;
                        std::fprintf(Dbg, "    plane %g %g %g %g\n", At<float>(Z, Q), At<float>(Z, Q + 4), At<float>(Z, Q + 8), At<float>(Z, Q + 12));
                    }
                }
            }
            if (Scene.Vision.Film.Set && E > 0) Scene.Vision.Film.Scale = E;
        }

        // a rawfile stored whole in a zone's bytes (a zone not opened: no session), by name: its
        // a rawfile of the zone by name, as text ("" when absent)
        std::string RawfileText(const std::string& Want) const
        {
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
                const std::string Nm = AssetName(Kind::Rawfile, I.Pos);
                std::vector<uint8_t> Bytes;
                bool Inflated = false;
                if (Nm == Want && !IsReference(Kind::Rawfile, Nm, I.Pos) && RawfileData(I.Pos, Nm, Bytes, Inflated))
                    return std::string(Bytes.begin(), Bytes.end());
            }
            return {};
        }

        // The level's effects as lights and quads (Games/Treyarch/TreyarchMapEffects.h): its createfx
        // placements' omni lights, and the effects its client script plays on a struct once a notify
        // comes (Scripted: their lights and oriented sprites, the quads in a group named after it)
        void ReadEffects(Maps::MapScene& Scene)
        {
            // zombie_theater_fx.csc's projector_screen_fx(): on "sip" (screen in place) the screen and the
            // projector's beam, on the structs struct_theater_screen and struct_theater_projector_beam
            struct Scripted { const char* Map; const char* Struct; const char* Id; const char* Notify; };
            static constexpr Scripted Table[] = { { "zombie_theater", "struct_theater_screen", "projector_screen_0", "sip" },
                                                  { "zombie_theater", "struct_theater_projector_beam", "theater_projector_beam", "sip" } };
            const std::string Map = fs::path(Scene.Name).stem().string();
            // a zombies or campaign map's under clientscripts/, a multiplayer map's under clientscripts/mp/
            std::string Dir = "clientscripts/";
            auto Ids = TreyarchMapEffects::EffectIds(RawfileText(Dir + Map + "_fx.csc"));
            if (Ids.empty()) Dir = "clientscripts/mp/", Ids = TreyarchMapEffects::EffectIds(RawfileText(Dir + Map + "_fx.csc"));
            if (Ids.empty()) return;
            auto Placements = TreyarchMapEffects::CreateFx(RawfileText(Dir + "createfx/" + Map + "_fx.csc"), Ids);
            for (const Scripted& S : Table)
            {
                TreyarchMapEffects::Placement P;
                const auto It = Ids.find(S.Id);
                if (Map != S.Map || It == Ids.end() || !TreyarchMapEffects::Struct(Scene.MapEnts, S.Struct, P.Origin, P.Angles)) continue;
                P.Id = S.Id, P.Fx = It->second, P.State = std::string("scripted: ") + S.Notify;
                Placements.push_back(P);
            }
            std::map<std::string, int64_t> Effects;
            for (const auto& I : Walk().Instances)
                if (I.Parent < 0 && OwnerIs(I, "fx")) Effects.emplace(AssetName(Kind::Fx, I.Pos), I.Pos);
            auto Z = EffectView();
            std::map<std::string, uint64_t> MaterialAt;   // the quads' materials, as the effect reader meets them
            const auto Reader = Treyarch::MaterialReader(GameBlackOps::ReadXMaterial, [this](uint64_t A) { return Off(A); });
            Z.Material = [&](uint64_t A, Treyarch::EffectZone::MaterialInfo& Out) {
                MaterialAt[Z.Asset(A, 4)] = A;
                return Reader(A, Out);
            };
            std::map<std::string, TreyarchMapEffects::Parts> Read;
            std::map<std::string, int> Groups;
            for (const auto& P : Placements)
            {
                const auto E = Effects.find(P.Fx);
                if (P.Fx.empty() || E == Effects.end()) { Counter("map_fx_unread")++; continue; }
                const bool Quads = !P.State.empty();
                const std::string Key = P.Fx + (Quads ? "|q" : "");
                if (!Read.count(Key))
                {
                    std::string Json;
                    Read[Key] = Treyarch::ReadEffect(Z, Treyarch::EffectLayout::Bo1, E->second, P.Fx, Json) ? TreyarchMapEffects::Read(Json, Quads)
                                                                                                         : TreyarchMapEffects::Parts{};
                }
                const auto& Parts = Read[Key];
                float Axis[9];
                TreyarchMapEffects::Axis(P.Angles, Axis);
                for (Maps::Light L : Parts.Lights)
                {
                    const float Off3[3] = { L.Origin[0], L.Origin[1], L.Origin[2] };
                    for (int A = 0; A < 3; A++) L.Origin[A] = P.Origin[A] + Off3[0] * Axis[A] + Off3[1] * Axis[3 + A] + Off3[2] * Axis[6 + A];
                    const bool Glow = L.Def == "glow";
                    L.Def = (Glow ? "fx glow:" : "fx:") + P.Fx + (P.State.empty() ? "" : " (" + P.State + ")");
                    L.Effect = P.State.empty() ? 1 : 2;
                    Scene.Lights.push_back(L);
                    Counter(Glow ? "map_fx_glow_lights" : "map_fx_lights")++;
                }
                for (const auto& Q : Parts.Quads)
                {
                    const auto M = MaterialAt.find(Q.Material);
                    if (M == MaterialAt.end()) continue;
                    const std::string Material = Maps::AddMaterial(Scene, GameBlackOps::ReadXMaterial(M->second));
                    const std::string Model = "fx_quad_" + ExportNaming::SafeFileName(Q.Material);
                    if (!Scene.Models.count(Model))
                    {
                        Maps::Surface Sf;
                        Sf.Material = Material;
                        const float Corner[4][2] = { { 1, 1 }, { -1, 1 }, { -1, -1 }, { 1, -1 } };   // left, up
                        for (const auto& C : Corner)
                        {
                            Maps::Vertex V;
                            V.Pos[0] = Q.Offset[0], V.Pos[1] = Q.Offset[1] + C[0] * Q.Half[0], V.Pos[2] = Q.Offset[2] + C[1] * Q.Half[1];
                            V.Normal[0] = 1, V.Normal[1] = 0, V.Normal[2] = 0;
                            const float S = (1 + C[0]) / 2, Tv = (1 - C[1]) / 2;   // its left is the viewer's right
                            V.Uv[0] = Q.Uv[0] + S * (Q.Uv[2] - Q.Uv[0]), V.Uv[1] = Q.Uv[1] + Tv * (Q.Uv[3] - Q.Uv[1]);
                            Sf.Vertices.push_back(V);
                        }
                        Sf.Indices = { 0, 1, 2, 0, 2, 3 };
                        Scene.Models[Model].Name = Model;
                        Scene.Models[Model].Surfaces.push_back(std::move(Sf));
                    }
                    auto G = Groups.find(P.State);
                    if (G == Groups.end())
                    {
                        Maps::Group Grp;
                        Grp.Name = "effects (" + P.State + ")";
                        Grp.Kind = "effect_scripted";   // map_effects scripted keeps it (Maps::KeepEffects)
                        G = Groups.emplace(P.State, (int)Scene.Groups.size()).first;
                        Scene.Groups.push_back(Grp);
                    }
                    Maps::Instance In;
                    In.Name = "fx_" + P.Id, In.Model = Model, In.Group = G->second;
                    std::copy(Axis, Axis + 9, In.Axis);
                    std::copy(P.Origin, P.Origin + 3, In.Origin);
                    Scene.StaticInstances.push_back(In);
                    Counter("map_fx_quads")++;
                }
            }
        }

        // The light grid (GfxWorld + 0x218, OAT's T5 GfxLightGrid: mins 8, maxs 0xe, colorCount 0x30,
        // colors 0x34, the rest T5LightGrid::ReadRows'): copied, decoded when the export asks
        // (map_lighting, Games/T5/LightGrid.h)
        void ReadLightGrid(Maps::MapScene& Scene, const TreyarchLook::Tweaks& Set, const std::vector<T5PrimaryLights::Light>& Lights)
        {
            const int64_t World = Root("gfx_map");
            if (World < 0) return;
            const auto& Z = Image();
            const int64_t G = World + 0x218;
            T5LightGrid::Raw R;
            if (Set.Grid) R.Intensity = Set.GridIntensity, R.Contrast = Set.GridContrast;
            if (Lights.size() > 1 && Lights[1].Type == 1)
                for (int K = 0; K < 3; K++) R.Sun[K] = Lights[1].Diffuse[K], R.SunDir[K] = Lights[1].Dir[K];
            const auto Target = [this](int64_t Field) { return Off(PointerAt(Field)); };
            if (!T5LightGrid::ReadRows(Z, G, 8, Target, R) ||
                !T5LightGrid::CopyArray(Z, Target(G + 0x34), (uint64_t)At<uint32_t>(Z, G + 0x30) * 168, R.Colors))
                return;
            Scene.Lighting = T5LightGrid::Make(std::move(R));
        }

        // An in-zone image's texels, RGBA from 0 to 1 at the precision stored (A8R8G8B8 21, X8R8G8B8 22,
        // R5G6B5 23, G16R16 34 in r and g: its 16 bits, Kino's ambient a quarter darker on the high
        // byte alone and half its highlight texels 0; one level)
        bool ZonePixels(int64_t Pos, uint32_t& W, uint32_t& H, std::vector<float>& Rgba)
        {
            const auto& Z = Image();
            const int64_t Def = Pos < 0 ? -1 : Off(PointerAt(Pos));
            if (Def < 0) return false;
            W = At<uint16_t>(Z, Pos + ImageWidth), H = At<uint16_t>(Z, Pos + ImageHeight);
            const uint32_t Format = At<uint32_t>(Z, Def + 4);
            if (Format == 0x31545844 && W % 4 == 0 && H % 4 == 0)   // DXT1 (the primary lightmap)
            {
                const uint64_t Bytes = (uint64_t)W * H / 2;
                if (W == 0 || Bytes > At<uint32_t>(Z, Def + 8) || Def + 0xc + (int64_t)Bytes > (int64_t)Z.size()) return false;
                Rgba.assign((size_t)W * H * 4, 1.0f);
                const uint8_t* S = Z.data() + Def + 0xc;
                for (uint32_t By = 0; By < H / 4; By++)
                    for (uint32_t Bx = 0; Bx < W / 4; Bx++, S += 8)
                    {
                        const uint16_t C0 = (uint16_t)(S[0] | S[1] << 8), C1 = (uint16_t)(S[2] | S[3] << 8);
                        float P[4][3];
                        for (int K = 0; K < 2; K++)
                        {
                            const uint16_t C = K ? C1 : C0;
                            P[K][0] = ((C >> 11) & 31) / 31.0f, P[K][1] = ((C >> 5) & 63) / 63.0f, P[K][2] = (C & 31) / 31.0f;
                        }
                        for (int J = 0; J < 3; J++)
                            if (C0 > C1)
                                P[2][J] = (2 * P[0][J] + P[1][J]) / 3, P[3][J] = (P[0][J] + 2 * P[1][J]) / 3;
                            else
                                P[2][J] = (P[0][J] + P[1][J]) / 2, P[3][J] = 0;
                        const uint32_t Bits = (uint32_t)(S[4] | S[5] << 8 | S[6] << 16 | (uint32_t)S[7] << 24);
                        for (int T = 0; T < 16; T++)
                        {
                            const int I = (Bits >> (2 * T)) & 3;
                            float* O = &Rgba[(((size_t)By * 4 + T / 4) * W + Bx * 4 + T % 4) * 4];
                            O[0] = P[I][0], O[1] = P[I][1], O[2] = P[I][2];
                        }
                    }
                return true;
            }
            const uint64_t N = (uint64_t)W * H, Bytes = N * (Format == 23 ? 2 : 4);
            if ((Format != 21 && Format != 22 && Format != 23 && Format != 34) || N == 0 || Bytes > At<uint32_t>(Z, Def + 8) ||
                Def + 0xc + (int64_t)Bytes > (int64_t)Z.size())
            {
                if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap image format %u %ux%u unread\n", Format, W, H);
                return false;
            }
            const uint8_t* S = Z.data() + Def + 0xc;
            if (FILE* Dbg = Maps::DebugFile())
                std::fprintf(Dbg, "[map] lightmap image format %u %ux%u levels %u flags %x size %u def %llx\n", Format, W, H, At<uint8_t>(Z, Def),
                             At<uint8_t>(Z, Def + 1), At<uint32_t>(Z, Def + 8), (long long)Def);
            Rgba.resize(N * 4);
            for (uint64_t P = 0; P < N; P++)
            {
                float* O = &Rgba[4 * P];
                if (Format == 23)   // R5G6B5: each field over its maximum
                {
                    const uint16_t V = (uint16_t)(S[2 * P] | (S[2 * P + 1] << 8));
                    O[0] = ((V >> 11) & 31) / 31.0f, O[1] = ((V >> 5) & 63) / 63.0f, O[2] = (V & 31) / 31.0f, O[3] = 1;
                }
                else if (Format == 34)   // G16R16: two 16-bit UNORM (r low word, g high word)
                {
                    O[0] = (uint16_t)(S[4 * P] | (S[4 * P + 1] << 8)) / 65535.0f;
                    O[1] = (uint16_t)(S[4 * P + 2] | (S[4 * P + 3] << 8)) / 65535.0f;
                    O[2] = 0, O[3] = 1;
                }
                else
                {
                    O[0] = S[4 * P + 2] / 255.0f, O[1] = S[4 * P + 1] / 255.0f, O[2] = S[4 * P] / 255.0f;
                    O[3] = Format == 21 ? S[4 * P + 3] / 255.0f : 1;
                }
            }
            return true;
        }

        // A Black Ops lightmap as its world pixel shaders decode it (wc_l_sm_r0c0n0s0x0 on zombie_theater,
        // 2026-12-18): lightmapSamplerSecondary is two pages stacked (top at v / 2, bottom at v / 2 + 1/2),
        // lightmapSamplerSecondaryB one (its r, g times 31.875 the two luminances). Ambient = r_B *
        // 31.875 * (4 top.r, 2 (1 - top.r - top.b), 4 top.b); highlight the same of the bottom page with
        // g_B; their direction a tangent-space slope (top.g, bottom.g) * 4 - 2. Diffuse = ambient *
        // (0.4 + 0.6 exp(-|n|^2)) + highlight * saturate(w (1 + dot(d, n))), w = (0.4 + 0.6
        // exp(-|d|^2)) (0.4 + 0.6 exp(-|n|^2)), n the normal map's slope (the import script's lightmap
        // group evaluates it per pixel). Written as three pages: ambient, highlight (linear RGB) and the
        // slope d as stored (top.g, bottom.g bytes: MapScene.h's Lightmap::Slope).
        bool DecodeLightmap(int64_t Array, Maps::Lightmap& Lm)
        {
            uint32_t W = 0, H = 0, Wb = 0, Hb = 0;
            std::vector<float> Sec, SecB;
            if (!ZonePixels(Off(PointerAt(Array + 4)), W, H, Sec) || !ZonePixels(Off(PointerAt(Array + 8)), Wb, Hb, SecB) || H % 2) return false;
            const uint32_t Hp = H / 2;
            Lm.Width = W, Lm.Height = Hp;
            Lm.Ambient.resize((size_t)W * Hp * 3);
            Lm.Highlight.resize((size_t)W * Hp * 3);
            Lm.Slope.resize((size_t)W * Hp * 2);
            Lm.TangentSlope = true;
            for (uint32_t Y = 0; Y < Hp; Y++)
                for (uint32_t X = 0; X < W; X++)
                {
                    const size_t K = (size_t)Y * W + X;
                    const float* T = &Sec[K * 4];
                    const float* B = &Sec[((size_t)(Y + Hp) * W + X) * 4];
                    const float* L2 = &SecB[((size_t)(Y * Hb / Hp) * Wb + X * Wb / W) * 4];
                    const float La = L2[0] * 31.875f, Lh = L2[1] * 31.875f;
                    const float Tr = T[0], Tb = T[2], Br = B[0], Bb = B[2];
                    const float Amb[3] = { 4 * Tr, 2 * (1 - Tr - Tb), 4 * Tb }, Hi[3] = { 4 * Br, 2 * (1 - Br - Bb), 4 * Bb };
                    for (int C = 0; C < 3; C++)
                    {
                        Lm.Ambient[K * 3 + C] = (std::max)(0.0f, La * Amb[C]);
                        Lm.Highlight[K * 3 + C] = (std::max)(0.0f, Lh * Hi[C]);
                    }
                    Lm.Slope[K * 2] = (uint8_t)std::lround(T[1] * 255), Lm.Slope[K * 2 + 1] = (uint8_t)std::lround(B[1] * 255);
                }
            if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap %d %ux%u (B %ux%u)\n", Lm.Index, W, Hp, Wb, Hb);
            return true;
        }

    private:
        std::string Install;
        std::string Mod;
        OatWeapons::Source Weapons;
        std::shared_ptr<IWDCache> Iwd;
        std::set<std::string> NormalsByName;   // MaterialNormals, for ExportImages

        // the live image handler reads the .iwd through CoDAssets::GamePackageCache while the
        // zone is served; the previous cache comes back when it is not
        void Serve(bool On)
        {
            if (Install.empty()) return;
            ServePackages(On, [this] {
                if (!Iwd) Iwd = Iw3Family::IwdPackagesOf(Install, Mod);
                return SharedPackages(Iwd);
            });
        }

        // The zone's script strings: count at 0x24, the list pointer at 0x28 (any
        // non-null value: present), u32 slots from 0x34, then the text of every -1 slot
        static std::vector<std::string> ZoneStrings(ByteView Z)
        {
            const uint32_t Count = At<uint32_t>(Z, 0x24);
            if (At<uint32_t>(Z, 0x28) == 0 || Count == 0 || 0x34 + (size_t)Count * 4 > Z.size()) return {};
            return InlineStrings(Z, 0x34, Count, 4, 0xFFFFFFFFu);
        }

        // Every image the zone names (its own and its materials'): from the .iwd by name, or from
        // the pixels the zone carries (a loadDef: the code images). A "," name is a reference, read
        // from the .iwd by name too: a localized archive's image (localized_<language>_iw*.iwd: the
        // waypoint_* icons common_mp names) is held whole by no zone.
        void ExportImages(const Context& C, Totals& T)
        {
            NormalsByName = MaterialNormals();
            ExportNamedImages(C, T, [this](const std::string& N, int64_t Pos) { return Decode(N, Pos); },
                              "neither in the .iwd archives nor in the zone", true);
        }

        // The images the zone's materials sample as a normal map, by name: a reference read by
        // name has no GfxImage here to give its semantic, the material's texture does (Material
        // 0xb4 the textureTable, 0xaa textureCount; MaterialTextureDef 0x10: semantic u8 at 7,
        // the image at 0xc). Measured on mp_nuked (2026-11-12): 27 references read by name,
        // decal_flag_n, glass_shattered_nml, metal_bumps_n... among them.
        std::set<std::string> MaterialNormals() const
        {
            constexpr int64_t TextureTable = 0xb4, TextureCount = 0xaa, TextureSize = 0x10, TextureSemantic = 7, TextureImage = 0xc;
            std::set<std::string> Out;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "material")) continue;
                const int64_t Table = Off(PointerAt(I.Pos + TextureTable));
                if (Table < 0) continue;
                for (int64_t K = 0; K < At<uint8_t>(Image(), I.Pos + TextureCount); K++)
                {
                    const int64_t Entry = Table + K * TextureSize;
                    if (At<uint8_t>(Image(), Entry + TextureSemantic) != StoredNormals::NormalMapSemantic) continue;
                    const int64_t Img = Off(PointerAt(Entry + TextureImage));
                    if (Img < 0) continue;
                    std::string N = AssetName(Kind::Image, Img);
                    if (IsReference(Kind::Image, N, Img)) N = Referenced(Kind::Image, N);
                    if (!N.empty()) Out.insert(N);
                }
            }
            return Out;
        }

        // (+sounds2: every sound listed from its header, no cap: a zone the dry run stopped at its cap
        // listed them too)
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "_images1+sounds2"; }
        // the images this zone holds whole, for the install index (a texture another zone names)
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            DefineImages(Out);
        }

        // an image of the .iwd archives, as Decode reads it first: its .iwi's (Sizes::IwiWeight);
        // one in the zone weighs its GfxImageLoadDef there
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K != DiskGame::Kind::Image || Install.empty()) return;
            const auto Packages = Iw3Family::IwdPackagesOf(Install, Mod);
            const std::string N = AssetName(DiskGame::Kind::Image, Pos);
            PackageCacheObject O;
            if (Packages && !N.empty() && Packages->Find(Packages->HashPackageID(N), O)) W = DiskGame::Sizes::IwiWeight(O.UncompressedSize);
        }

        // An image's pixels, a normal map's as the unit normal when "patchnormals" is on (StoredNormals.h: its
        // GfxImage's semantic, one read by name, Pos < 0, its materials')
        std::unique_ptr<XImageDDS> Decode(const std::string& ImageName, int64_t Pos)
        {
            auto Dds = Pixels(ImageName, Pos);
            const uint8_t Semantic = Pos >= 0 ? At<uint8_t>(Image(), Pos + ImageSemantic)
                                   : NormalsByName.count(ImageName) ? StoredNormals::NormalMapSemantic : 0;
            if (StoredNormals::Patch(Dds.get(), Semantic, ImageName)) Counter(Pos >= 0 ? "images_normal_expanded" : "images_normal_expanded_by_name")++;
            return Dds;
        }

        std::unique_ptr<XImageDDS> Pixels(const std::string& ImageName, int64_t Pos)
        {
            if (!Install.empty())
            {
                if (!Iwd) Iwd = Iw3Family::IwdPackagesOf(Install, Mod);
                uint32_t Size = 0;
                auto Data = Iwd->ExtractPackageObject(Iwd->HashPackageID(ImageName), Size);
                if (Data)
                {
                    Counter("images_iwd")++;
                    return CoDIWITranslator::TranslateIWI(Data, Size);
                }
            }
            auto Inline = LoadDef(Pos);
            if (Inline) Counter("images_in_zone")++;
            return Inline;
        }

        std::unique_ptr<XImageDDS> LoadDef(int64_t Pos)
        {
            const int64_t Def = Off(PointerAt(Pos));
            if (Def < 0) return nullptr;
            const auto& Z = Image();
            const uint32_t W = At<uint16_t>(Z, Pos + ImageWidth), H = At<uint16_t>(Z, Pos + ImageHeight);
            const uint32_t Format = At<uint32_t>(Z, Def + 4), Size = At<uint32_t>(Z, Def + 8);
            ImageFormat Fmt = ImageFormat::DDS_BC1_UNORM;
            uint64_t Level = 0;
            LoadDefImage::Convert How = LoadDefImage::Convert::None;
            const bool Packed = Format == 23 || Format == 34;   // 23 R5G6B5, 34 G16R16 (the lightmaps): widened to 8-bit RGBA
            if (Packed)
                Fmt = ImageFormat::DDS_Standard_A8R8G8B8, Level = (uint64_t)W * H * (Format == 23 ? 2 : 4);
            else if (!LoadDefImage::D3dFormat(Format, W, H, Fmt, Level, How))
            {
                Counter("images_in_zone_unknown_format")++;
                return nullptr;
            }
            if (W == 0 || H == 0 || Level > Size || Def + 0xc + (int64_t)Level > (int64_t)Z.size()) return nullptr;
            const uint8_t* Src = Z.data() + Def + 0xc;
            if (!Packed) return LoadDefImage::Dds(W, H, Fmt, Src, Level, How);
            std::vector<uint8_t> Dst((size_t)W * H * 4);
            if (Format == 23)
                for (uint64_t P = 0; P < (uint64_t)W * H; P++)
                {
                    const uint16_t V = (uint16_t)(Src[2 * P] | (Src[2 * P + 1] << 8));
                    Dst[4 * P] = (uint8_t)(((V >> 11) & 31) * 255 / 31);
                    Dst[4 * P + 1] = (uint8_t)(((V >> 5) & 63) * 255 / 63);
                    Dst[4 * P + 2] = (uint8_t)((V & 31) * 255 / 31);
                    Dst[4 * P + 3] = 255;
                }
            else
                for (uint64_t P = 0; P < (uint64_t)W * H; P++)
                {
                    Dst[4 * P] = Src[4 * P + 1];       // R16's high byte
                    Dst[4 * P + 1] = Src[4 * P + 3];   // G16's high byte
                    Dst[4 * P + 2] = 0;
                    Dst[4 * P + 3] = 255;
                }
            return LoadDefImage::Dds(W, H, Fmt, Dst.data(), Dst.size());
        }

        // Every alias of every SndBank: a loaded sound is a whole RIFF/WAVE in the zone, written as
        // it is; a streamed one names a .wav of the .iwd archives (block MS-ADPCM), decoded to PCM.
        void ExportSounds(const Context& C, Totals& T)
        {
            ExportSoundFiles(C, T);
            if (!SoundAliasCsv::Wanted(C)) return;
            // a SoundFile's file as ExportSoundFiles writes it: its sound's name, .wav added
            const auto File = [&](int64_t Spec) -> std::string {
                const int64_t Snd = Spec < 0 ? -1 : Off(PointerAt(Spec));
                std::string Nm = Snd < 0 ? std::string() : ExportNaming::ForwardSlashes(StringAt(PointerAt(Snd)));
                if (!Nm.empty() && (Nm.size() < 4 || ExportNaming::Lower(Nm.substr(Nm.size() - 4)) != ".wav")) Nm += ".wav";
                return Nm.empty() ? Nm : ExportWriters::SoundFileName(Nm, ExportWriters::SoundFormatSetting());
            };
            SoundAliasCsv::Rows Rows;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "sound") && I.Parent < 0) Treyarch::ReadBo1SoundBank(AliasView(), I.Pos, File, Rows);
            SoundAliasCsv::Write(C, T, Name(), Rows);
        }

        // A WMA loaded sound (format 7) as the RIFF XWMA World at War keeps the same packets in (fmt
        // 0x161), for WmaSounds to decode (no librempeg: false, the sound left out). The
        // packets are fixed-size (mp_nuked: 2230 bytes at 44.1 kHz mono, 4096 at 48 kHz stereo), one
        // a seek table entry (snd_asset seek_table_count 0x2c, seek_table 0x30), each entry the bytes
        // decoded at the end of its packet: xWMA's dpds (its last frames x 2 x channels). The bit rate
        // xWMA's fmt carries is not kept: World at War's 12000 bytes a second for mono, 20000 for
        // stereo (the one ffmpeg decodes the stereo ones with), else WmaSounds tries the others.
        bool WrapWma(int64_t Snd, const uint8_t* Data, uint32_t Size, std::vector<uint8_t>& Out)
        {
            const auto& Z = Image();
            if (!WmaSounds::Available())
            {
                Counter(WmaSounds::NoFfmpegCounter)++;
                return false;
            }
            const uint32_t Frames = At<uint32_t>(Z, Snd + 8), Rate = At<uint32_t>(Z, Snd + 0xc), Channels = At<uint32_t>(Z, Snd + 0x10);
            const uint32_t Packets = At<uint32_t>(Z, Snd + 0x2c);
            const int64_t Seek = Off(PointerAt(Snd + 0x30));
            if (Channels == 0 || Channels > 2 || Rate == 0 || Packets == 0 || Seek < 0 || Size % Packets != 0 ||
                (uint64_t)Seek + Packets * 4ull > Z.size() || Size / Packets > 0xffff)
            {
                Counter("sounds_loaded_wma_unread")++;
                return false;
            }
            std::vector<uint32_t> Dpds(Packets);
            std::memcpy(Dpds.data(), Z.data() + Seek, Packets * 4ull);
            if (!std::is_sorted(Dpds.begin(), Dpds.end()) || Dpds.back() != (uint64_t)Frames * 2 * Channels)
            {
                Counter("sounds_loaded_wma_seek_table_odd")++;
                return false;
            }
            Out = WmaSounds::Xwma((uint16_t)Channels, Rate, Channels == 1 ? 12000 : 20000, (uint16_t)(Size / Packets), Dpds.data(),
                                  Dpds.size(), Data, Size);
            Counter("sounds_loaded_wma")++;
            return true;
        }

        // A loaded sound without a container (LoadedSound: its snd_asset at 4, OAT's T5 layout: frame
        // count 8, rate 0xc, channels 0x10, block size 0x18, format 0x20): MS-ADPCM (6) as a WAV of
        // that format, every block's predictors checked (below 7); WMA (7) as an xWMA (WrapWma);
        // false for any other
        bool WrapLoaded(int64_t Snd, const uint8_t* Data, uint32_t Size, std::vector<uint8_t>& Out)
        {
            const auto& Z = Image();
            const uint32_t Frames = At<uint32_t>(Z, Snd + 8), Rate = At<uint32_t>(Z, Snd + 0xc), Channels = At<uint32_t>(Z, Snd + 0x10);
            const uint32_t Format = At<uint32_t>(Z, Snd + 0x20);
            if (Format == 7) return WrapWma(Snd, Data, Size, Out);
            // the block size field (67072) is the streaming chunk, as in the .iwd files: the blocks are
            // the standard 512-sample ones (IWDSoundDecoder), 262 bytes a channel (mp_nuked: 16 of 16
            // sizes are a whole number of them, frames / 512 x 262)
            const uint32_t Block = 262 * Channels;
            if (Format != 6 || Channels == 0 || Channels > 2 || Rate == 0) return false;
            for (uint32_t B = 0; B + Block <= Size; B += Block)
                for (uint32_t Ch = 0; Ch < Channels; Ch++)
                    if (Data[B + Ch] >= 7)
                    {
                        Counter("sounds_loaded_adpcm_bad_block")++;
                        return false;
                    }
            if (Size % Block != 0)
            {
                Counter("sounds_loaded_adpcm_partial_block")++;
                return false;
            }
            const uint16_t PerBlock = 512;
            static constexpr int16_t Coefs[7][2] = { { 256, 0 }, { 512, -256 }, { 0, 0 }, { 192, 64 }, { 240, 0 }, { 460, -208 }, { 392, -232 } };
            Out.clear();
            const auto U16 = [&](uint32_t V) { Out.push_back((uint8_t)V), Out.push_back((uint8_t)(V >> 8)); };
            const auto U32 = [&](uint32_t V) { U16(V & 0xffff), U16(V >> 16); };
            const auto Tag = [&](const char* T4) { Out.insert(Out.end(), T4, T4 + 4); };
            Tag("RIFF"), U32(0), Tag("WAVE");
            Tag("fmt "), U32(50);
            U16(2), U16(Channels), U32(Rate), U32((uint32_t)((uint64_t)Rate * Block / PerBlock)), U16(Block), U16(4), U16(32), U16(PerBlock), U16(7);
            for (const auto& C2 : Coefs) U16((uint16_t)C2[0]), U16((uint16_t)C2[1]);
            Tag("fact"), U32(4), U32(Frames);
            Tag("data"), U32(Size);
            Out.insert(Out.end(), Data, Data + Size);
            if (Size & 1) Out.push_back(0);
            const uint32_t Riff = (uint32_t)Out.size() - 8;
            std::memcpy(Out.data() + 4, &Riff, 4);
            return true;
        }

        void ExportSoundFiles(const Context& C, Totals& T)
        {
            auto& Kt = T.Kinds[Kind::Sound];
            const auto& Z = Image();
            std::map<std::string, int64_t> Loaded;   // file -> its LoadedSound
            std::set<std::string> Streamed;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "sound") || I.Parent >= 0) continue;
                const int64_t Lists = Off(PointerAt(I.Pos + BankAliases));
                const uint32_t Lcount = At<uint32_t>(Z, I.Pos + BankCount);
                for (uint32_t L = 0; Lists >= 0 && L < Lcount; L++)
                {
                    const int64_t List = Lists + (int64_t)L * 0x14;
                    const int64_t Head = Off(PointerAt(List + ListHead));
                    const uint32_t Count = At<uint32_t>(Z, List + ListCount);
                    for (uint32_t K = 0; Head >= 0 && K < Count && K < 4096; K++)
                    {
                        const int64_t File = Off(PointerAt(Head + (int64_t)K * AliasSize + AliasFile));
                        if (File < 0) continue;
                        const int64_t Snd = Off(PointerAt(File));
                        if (Snd < 0) continue;
                        std::string Nm = ExportNaming::ForwardSlashes(StringAt(PointerAt(Snd)));
                        if (Nm.empty()) continue;
                        if (Nm.size() < 4 || ExportNaming::Lower(Nm.substr(Nm.size() - 4)) != ".wav") Nm += ".wav";
                        if (At<uint8_t>(Z, File + FileType) == 1) Loaded.emplace(Nm, Snd);
                        else Streamed.insert(Nm);
                    }
                }
            }
            size_t N = 0;
            const size_t All = Loaded.size() + Streamed.size();
            // read here, decoded and written by the sink's pool
            ExportWriters::SoundSink Sink;
            const auto Done = [&] { FinishSoundFiles(Sink); };
            for (const auto& [F, Snd] : Loaded)
            {
                if (!C.Advance(N++, All, F)) return Done();
                if (!C.Wants(Kind::Sound, F)) continue;
                const uint32_t Size = At<uint32_t>(Z, Snd + LoadedDataSize);
                const int64_t Data = Off(PointerAt(Snd + LoadedData));
                std::vector<uint8_t> Wrapped;
                if (Size >= 12 && Data >= 0 && (uint64_t)Data + Size <= Z.size() && std::memcmp(Z.data() + Data, "RIFF", 4) != 0 &&
                    WrapLoaded(Snd, Z.data() + Data, Size, Wrapped))
                {
                    Kt.Seen++;
                    if (!TellWhole(C, T, F, Wrapped.data(), Wrapped.size())) WriteSoundFile(C, T, F, Wrapped.data(), Wrapped.size(), "sounds_loaded_wrapped", &Sink);
                    continue;
                }
                if (Size < 12 || Data < 0 || (uint64_t)Data + Size > Z.size() || std::memcmp(Z.data() + Data, "RIFF", 4) != 0 ||
                    std::memcmp(Z.data() + Data + 8, "WAVE", 4) != 0)
                {
                    Counter("sounds_loaded_not_riff")++;
                    Counter("sounds_loaded_format_" + std::to_string(At<uint32_t>(Z, Snd + 4 + 0x1c)) + "_size_" +
                            (Size == 0 ? "0" : "n"))++;
                    continue;
                }
                Kt.Seen++;
                if (!TellWhole(C, T, F, Z.data() + Data, Size)) WriteSoundFile(C, T, F, Z.data() + Data, Size, "sounds_loaded", &Sink);
            }
            for (const auto& F : Streamed)
            {
                if (!C.Advance(N++, All, F)) return Done();
                if (Loaded.count(F) || !C.Wants(Kind::Sound, F) || Install.empty()) continue;
                Kt.Seen++;
                if (C.OnSoundHeader && TellIwdSound(C, T, F)) continue;
                // the IWD's block MS-ADPCM decoded to PCM16, or an entry that is a RIFF already
                std::vector<uint8_t> Raw, Wav;
                const bool Found = IwdFilesOf(Install)->Read(F, Raw);
                const bool Riff = Raw.size() >= 12 && std::memcmp(Raw.data(), "RIFF", 4) == 0 && std::memcmp(Raw.data() + 8, "WAVE", 4) == 0;
                const std::vector<uint8_t>* Payload = !Found ? nullptr : DecodeIWDSound(Raw, Wav) ? &Wav : Riff ? &Raw : nullptr;
                if (Payload == nullptr)
                {
                    Counter("sounds_iwd_missing")++;
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, F, "not in the .iwd archives"); });
                }
                else
                    WriteSoundFile(C, T, F, Payload->data(), Payload->size(), "sounds_iwd", &Sink);
            }
            Done();
        }

        // A dry run's (Context::OnSoundHeader) sound file, what WriteSoundFile would be handed for
        // File: its path as WriteSoundFile writes it
        fs::path SoundPath(const Context& C, const std::string& File) const
        {
            const std::string Out = ExportWriters::SoundFileName(File, ExportWriters::SoundFormatSetting());
            return (fs::path(C.KindDir(Kind::Sound)) / fs::path(std::u8string(Out.begin(), Out.end()))).make_preferred();
        }
        // ... a sound in the zone, told by its header (no copy handed over); false outside a dry run
        bool TellWhole(const Context& C, Totals& T, const std::string& File, const uint8_t* Data, size_t Size)
        {
            return C.OnSoundHeader && TellSoundHead(C, T, ExportWriters::SoundSource::OfFile(Data, Size, File), SoundPath(C, File), Size);
        }
        // ... a streamed one, told from its file's first bytes: an IWD sound by the WAV its decoder
        // would write (its header worked out, its first samples decoded from the head), a RIFF by its
        // own header; false when the head does not tell it (read whole then, as before)
        bool TellIwdSound(const Context& C, Totals& T, const std::string& File)
        {
            constexpr size_t HeadBytes = 8192;   // the 2096-byte IWD header and the first blocks
            std::vector<uint8_t> Head, Wav, Decoded;
            uint64_t Size = 0;
            uint32_t DataBytes = 0;
            if (!IwdFilesOf(Install)->Head(File, HeadBytes, Head, Size) || Head.size() >= Size) return false;
            if (IWDSoundDecodedHeader(Head, (size_t)Size, Wav, DataBytes))
            {
                // (DecodeIWDSound's samples of the head: the first of the whole file's)
                constexpr size_t First = 32;
                const size_t Take = std::min<size_t>(First, DataBytes);
                if (!DecodeIWDSound(Head, Decoded) || Decoded.size() < Wav.size() + Take) return false;
                Wav.insert(Wav.end(), Decoded.begin() + (ptrdiff_t)Wav.size(), Decoded.begin() + (ptrdiff_t)(Wav.size() + Take));
                return TellSoundHead(C, T, ExportWriters::SoundSource::OfFile(Wav.data(), 44 + (size_t)DataBytes, File), SoundPath(C, File), Wav.size());
            }
            if (Head.size() < 12 || std::memcmp(Head.data(), "RIFF", 4) != 0 || std::memcmp(Head.data() + 8, "WAVE", 4) != 0) return false;
            return TellSoundHead(C, T, ExportWriters::SoundSource::OfFile(Head.data(), (size_t)Size, File), SoundPath(C, File), Head.size());
        }

        bool RawfileBytes(int64_t Pos, const std::string& Nm, std::vector<uint8_t>& Bytes)
        {
            bool Inflated = false;
            const bool Ok = RawfileData(Pos, Nm, Bytes, Inflated);
            if (Inflated) Counter("rawfiles_inflated")++;
            return Ok;
        }

        // RawFile: a .gsc/.csc buffer is {u32 decompressed size, u32 compressed size, zlib}; any
        // other file is its bytes
        bool RawfileData(int64_t Pos, const std::string& Nm, std::vector<uint8_t>& Bytes, bool& Inflated) const
        {
            const auto& Z = Image();
            const uint32_t Len = At<uint32_t>(Z, Pos + RawLen);
            const int64_t Data = Off(PointerAt(Pos + RawBuffer));
            bool Ok = Len == 0 || (Data >= 0 && (uint64_t)Data + Len <= Z.size());
            if (Ok && Len)
            {
                const std::string Ext = ExportNaming::Lower(fs::path(Nm).extension().string());
                const uint32_t Full = At<uint32_t>(Z, Data), Packed = At<uint32_t>(Z, Data + 4);
                if ((Ext == ".gsc" || Ext == ".csc") && Len >= 8 && (uint64_t)Packed + 8 <= Len && Z[Data + 8] == 0x78)
                {
                    Bytes.resize(Full);
                    mz_ulong Got = Full;
                    Ok = mz_uncompress(Bytes.data(), &Got, Z.data() + Data + 8, Packed) == MZ_OK;
                    Bytes.resize(Got);
                    if (!Bytes.empty() && Bytes.back() == 0) Bytes.pop_back();   // the size counts the NUL
                    Inflated = Ok;
                }
                else
                    Bytes.assign(Z.data() + Data, Z.data() + Data + Len);
            }
            return Ok;
        }

    };


    class Bo1Game final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "bo1"; }
        const char* Title() const override { return "Call of Duty: Black Ops"; }
        const char* Engine() const override { return "T5"; }
        std::vector<std::string> Aliases() const override { return { "t5" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<Bo1Zone>(std::string(), std::string()); }
        // multiplayer maps by MPUI_ (mp_nuked "Nuketown"), zombies by MENU_ (zombie_moon "Moon"),
        // World at War's remakes by WAW_MENU_, the campaign by MENU_LEVEL_<level>_CAPS
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "??_code_post_gfx_mp", "??_code_post_gfx", "??_patch", "??_patch_mp" },
                                             { { "mp_*", { "MPUI_{REST}" } },
                                               { "zombie_cod5_*", { "WAW_MENU_ZOMBIE_{REST}_CAPS" } },
                                               { "zombie_*", { "MENU_{NAME}", "MENU_{NAME}_CAPS" } },
                                               { "*", { "MENU_LEVEL_{NAME}_CAPS" } } } };
            return &Naming;
        }

        // zone\Common\<zone>.ff: the zone folder above, its language's zones beside (zone\French\
        // fr_zombie_theater.ff holds zombie_theater's lobby doors), all in the install index
        std::string InstallOfZone(const std::string& Zone) const override
        {
            const fs::path Dir = fs::path(Zone).parent_path();
            if (ExportNaming::Lower(Dir.filename().string()) == "common" && ExportNaming::Lower(Dir.parent_path().filename().string()) == "zone")
                return Dir.parent_path().string();
            return IDiskGame::InstallOfZone(Zone);
        }

        // the anims' AI types, players and weapons, from the zones' scripts, animtrees and weapons
        // (TreyarchGscOwners.h): a zombie level's zones loaded with it (<zone>_patch,
        // common_zombie_patch, common_zombie, patch), multiplayer's (patch_mp, common_mp; the shared
        // ones the first level's, for its create-a-class players), the campaign's (<zone>_patch,
        // patch, common). The multiplayer types (mptype) are left out: no zone holds their bodies.
        std::vector<std::string> AnimOwnerDocuments() const override { return GscAnimOwners::Documents(); }
        // the char_heads setting (its zones' CharacterHeads), map_effects (ReadEffects)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::MapEffects };
            return Own;
        }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            TreyarchGscOwners::Fill(*this, Options, Zones, Out, OwnerSetup());
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the loaded sounds in the
        // zone, the streamed ones in the .iwd archives, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const ExportOptions& Options, std::string& Error) const override
        {
            auto Zone = std::make_unique<Bo1Zone>(Path, Iw3Family::InstallOf(Path, Options.Install));
            Zone->OpenedBy(this, Options);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }
    };

    const Bo1Game Game;
    const DiskGame::Registration Registered(Game);
}
