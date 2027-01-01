#include "stdafx.h"
#include "ByteView.h"

// Call of Duty: Black Ops II (T6) on the disk template: a ZonekitZone with the t6 profile (32-bit:
// every pointer 4 bytes, the zone served below 4 GB), served to the live Black Ops II readers
// (GameBlackOps2.cpp's ReadXModel / ReadXAnim / ReadXMaterial). Without OpenAssetTools, whose path
// stays as --game bo2-oat. Images: streamed from the install's .ipak packages by their key, or the
// pixels the zone carries (a GfxImageLoadDef, DXGI formats). Sounds: each SndBank alias's asset by
// its id, in the zone's loaded assets or in the install's sound banks (sound\*.sabl / .sabs).

#include "CoDIWITranslator.h"
#include "Games/Treyarch/TreyarchSoundAliases.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "Games/T5/LightGrid.h"
#include "Games/T6/Blends.h"
#include "Games/T6/Unlit.h"
#include "Games/T6/Water.h"
#include "MapSky.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchGscOwners.h"
#include "Games/Treyarch/TreyarchLevel.h"
#include "Games/Treyarch/TreyarchMaps.h"
#include "ExportWriters.h"
#include "GameBlackOps2.h"
#include "Games/IW3/Iw3Install.h"
#include "Games/IW3/LoadDefImage.h"
#include "IPAKCache.h"
#include "SettingsManager.h"

#include "Image.h"
#include <miniz/miniz.h>
#include "ZonekitZone.h"
#include "Games/OAT/OatWeapons.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace fs = std::filesystem;

namespace
{
    using DiskGame::Context;
    using DiskGame::ExportOptions;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // GfxImage (0x50, Load_GfxImage 0x189c90): texture (its GfxImageLoadDef) at 0, width u16 at
    // 0x14, height 0x16, streamedParts[0].hash 0x28, streamedPartCount u8 0x3c, name 0x48, hash
    // 0x4c. A streamed image's .ipak key is hash << 32 | part hash. GfxImageLoadDef (0xc +
    // resourceSize): levelCount u8, flags u8, a DXGI_FORMAT at 4, resourceSize at 8, the pixels
    // from 0xc, the largest level first.
    // its cardMemory (u32 0x10): the bytes its mips take
    constexpr int64_t ImageNameAt = 0x48, ImageWidth = 0x14, ImageHeight = 0x16, ImagePartHash = 0x28,
                      ImagePartCount = 0x3c, ImageHash = 0x4c, ImageCardMemory = 0x10;
    // RawFile (0xc): name 0, len 4, buffer 8 (len + 1 bytes); an .atr is {u32 size, raw deflate}
    constexpr int64_t RawLen = 4, RawBuffer = 8;
    // SndBank (0x1294, Load_SndBank 0x1830c0): aliasCount 4, alias lists 8 (SndAliasList 0x14:
    // head 8, count 0xc; SndAlias 0x60: assetId 0x10, assetFileName 0x14), streamAssetBank 0x20
    // and loadAssetBank 0x942 (zone 0, language 4: the bank file <zone>.<language>.sabs / .sabl).
    // Its loadedAssets (0x1264) entries are blank on disk: the game fills them from the .sabl.
    constexpr int64_t BankAliasCount = 4, BankAliases = 8, ListHead = 8, ListCount = 0xc, ListSize = 0x14,
                      AliasSize = 0x60, AliasAssetId = 0x10, AliasFile = 0x14, StreamBank = 0x20, LoadBank = 0x942;
    // SndAssetBankEntry (0x14): id, size, offset, frameCount, frameRateIndex u8, channelCount u8,
    // looping u8, format u8 (0 PCM s16, 8 FLAC)
    constexpr uint32_t FrameRates[] = { 8000, 12000, 16000, 24000, 32000, 44100, 48000, 96000, 192000 };

    struct SoundEntry
    {
        uint32_t Size = 0, Offset = 0;
        uint8_t Rate = 0, Channels = 0, Format = 0;
        std::string File;   // the bank file
    };

    // A sound bank file of the install (2UX#, version 14): its entries by id and its dependencies
    bool ReadBank(const fs::path& P, std::map<uint32_t, SoundEntry>& Out, std::vector<std::string>& Depends)
    {
        std::ifstream F(P, std::ios::binary);
        if (!F) return false;
        std::vector<uint8_t> H(0x248);
        F.read(reinterpret_cast<char*>(H.data()), (std::streamsize)H.size());
        if (F.gcount() != (std::streamsize)H.size() || ExportNaming::At<uint32_t>(H, 0) != 0x23585532 ||
            ExportNaming::At<uint32_t>(H, 8) != 0x14)
            return false;
        const uint32_t Count = ExportNaming::At<uint32_t>(H, 0x14), DepCount = ExportNaming::At<uint32_t>(H, 0x18),
                       DepSize = ExportNaming::At<uint32_t>(H, 0x10);
        for (uint32_t K = 0; DepSize && K < DepCount && (K + 1) * DepSize <= 512; K++)
        {
            const char* D = reinterpret_cast<const char*>(H.data() + 0x48 + K * DepSize);
            std::string Name(D, strnlen(D, DepSize));
            if (!Name.empty()) Depends.push_back(Name);
        }
        std::vector<uint8_t> E((size_t)Count * 0x14);
        F.seekg((std::streamoff)ExportNaming::At<int64_t>(H, 0x28));
        F.read(reinterpret_cast<char*>(E.data()), (std::streamsize)E.size());
        if (F.gcount() != (std::streamsize)E.size()) return false;
        for (uint32_t K = 0; K < Count; K++)
        {
            SoundEntry S;
            S.Size = ExportNaming::At<uint32_t>(E, K * 0x14 + 4);
            S.Offset = ExportNaming::At<uint32_t>(E, K * 0x14 + 8);
            S.Rate = E[K * 0x14 + 0x10], S.Channels = E[K * 0x14 + 0x11], S.Format = E[K * 0x14 + 0x13];
            S.File = P.string();
            Out.emplace(ExportNaming::At<uint32_t>(E, K * 0x14), S);
        }
        return true;
    }

    // Every bank of the install's sound folder, entries by id: a sound the zone's own banks do not
    // hold is in another zone's (a loaded asset the zone's blank entries name), read once per install
    std::mutex AllBanksLock;
    std::map<std::string, std::shared_ptr<const std::map<uint32_t, SoundEntry>>> AllBanks;

    std::shared_ptr<const std::map<uint32_t, SoundEntry>> AllBanksOf(const std::string& Install)
    {
        std::lock_guard<std::mutex> G(AllBanksLock);
        auto& P = AllBanks[Install];
        if (!P)
        {
            auto M = std::make_shared<std::map<uint32_t, SoundEntry>>();
            std::error_code Ec;
            std::vector<fs::path> Files;
            for (const auto& E : fs::directory_iterator(fs::path(Install) / "sound", Ec))
            {
                const std::string Ext = ExportNaming::Lower(E.path().extension().string());
                if (Ext == ".sabl" || Ext == ".sabs") Files.push_back(E.path());
            }
            std::sort(Files.begin(), Files.end());
            for (const auto& F : Files)
            {
                std::vector<std::string> Unused;
                ReadBank(F, *M, Unused);
            }
            P = M;
        }
        return P;
    }

    std::vector<uint8_t> WavHeader(uint32_t Channels, uint32_t Rate, uint32_t Bytes)
    {
        std::vector<uint8_t> H(44);
        const auto Put = [&H](size_t At, uint32_t V, int N) { for (int K = 0; K < N; K++) H[At + K] = (uint8_t)(V >> (8 * K)); };
        std::memcpy(H.data(), "RIFF", 4), Put(4, 36 + Bytes, 4), std::memcpy(H.data() + 8, "WAVEfmt ", 8);
        Put(16, 16, 4), Put(20, 1, 2), Put(22, Channels, 2), Put(24, Rate, 4), Put(28, Rate * Channels * 2, 4);
        Put(32, Channels * 2, 2), Put(34, 16, 2), std::memcpy(H.data() + 36, "data", 4), Put(40, Bytes, 4);
        return H;
    }

    // The install's .ipak packages, opened once per install and zone folder: a language folder's
    // own packages (zone\french\fr_base.ipak) first, then zone\all's (the first package holding a
    // key serves it)
    std::mutex PackagesLock;
    std::map<std::string, std::shared_ptr<IPAKCache>> Packages;

    std::shared_ptr<IPAKCache> PackagesOf(const std::string& Install, const std::string& Folder)
    {
        std::lock_guard<std::mutex> G(PackagesLock);
        auto& P = Packages[Install + "|" + Folder];
        if (!P)
        {
            P = std::make_shared<IPAKCache>();
            std::vector<fs::path> Files;
            std::error_code Ec;
            for (const std::string& Dir : { Folder, std::string("all") })
            {
                std::vector<fs::path> In;
                for (const auto& E : fs::directory_iterator(fs::path(Install) / "zone" / Dir, Ec))
                    if (ExportNaming::Lower(E.path().extension().string()) == ".ipak") In.push_back(E.path());
                std::sort(In.begin(), In.end());
                Files.insert(Files.end(), In.begin(), In.end());
                if (ExportNaming::Lower(Folder) == "all") break;
            }
            for (const auto& F : Files) P->LoadPackage(F.string());
            P->SetLoadedState();
        }
        return P;
    }

    // An alias's asset file without its raw/ or devraw/ root, as the sound kind writes it
    std::string WithoutRawRoot(std::string Rel)
    {
        for (const char* Prefix : { "raw/", "devraw/" })
            if (Rel.rfind(Prefix, 0) == 0) Rel = Rel.substr(std::strlen(Prefix));
        return Rel;
    }

    // A DXGI format's DDS format and the bytes of a W x H level (0: not one we write)
    uint64_t LevelOf(uint32_t Dxgi, uint32_t W, uint32_t H, ImageFormat& Fmt)
    {
        const uint64_t Blocks = (uint64_t)std::max(1u, (W + 3) / 4) * std::max(1u, (H + 3) / 4), Pixels = (uint64_t)W * H;
        switch (Dxgi)
        {
        case 71: Fmt = ImageFormat::DDS_BC1_UNORM; return Blocks * 8;
        case 72: Fmt = ImageFormat::DDS_BC1_SRGB; return Blocks * 8;
        case 74: Fmt = ImageFormat::DDS_BC2_UNORM; return Blocks * 16;
        case 75: Fmt = ImageFormat::DDS_BC2_SRGB; return Blocks * 16;
        case 77: Fmt = ImageFormat::DDS_BC3_UNORM; return Blocks * 16;
        case 78: Fmt = ImageFormat::DDS_BC3_SRGB; return Blocks * 16;
        case 80: Fmt = ImageFormat::DDS_BC4_UNORM; return Blocks * 8;
        case 81: Fmt = ImageFormat::DDS_BC4_SNORM; return Blocks * 8;
        case 83: Fmt = ImageFormat::DDS_BC5_UNORM; return Blocks * 16;
        case 84: Fmt = ImageFormat::DDS_BC5_SNORM; return Blocks * 16;
        case 28: Fmt = ImageFormat::DDS_Standard_R8G8B8A8; return Pixels * 4;
        case 29: Fmt = ImageFormat::DDS_Standard_R8G8B8A8_SRGB; return Pixels * 4;
        case 87: Fmt = ImageFormat::DDS_Standard_A8R8G8B8; return Pixels * 4;     // B8G8R8A8
        case 10: Fmt = ImageFormat::DDS_Standard_R16G16B16A16_FLOAT; return Pixels * 8;
        case 24: Fmt = ImageFormat::DDS_Standard_R10G10B10A2_UNORM; return Pixels * 4;
        case 61: Fmt = ImageFormat::DDS_Standard_R8_UNORM; return Pixels;
        case 65: Fmt = ImageFormat::DDS_Standard_A8_UNORM; return Pixels;
        default: return 0;
        }
    }

    // GfxWorld (0x404, the t6 tables): name 0, baseName 4, surfaceCount 0x10, skyBoxModel 0x24,
    // draw 0x18c (vertexCount +0x1c, vertexDataSize0 +0x20, vd0.data +0x24, indexCount +0x38,
    // u16 indices +0x3c), models 0x218/0x21c (64 bytes: surfaceCount 56, startSurfIndex 60), dpvs
    // 0x310 (smodelCount +0, surfaces +0x58 (0x50 each: srfTriangles_t vertexDataOffset0 0xc, a
    // byte offset into vd0, triCount u16 0x2a, baseIndex 0x2c; the material 0x30), smodelDrawInsts
    // +0x5c (0x98 each: cullDist, the placement 4, the model 0x38)). ComWorld (0x10):
    // primaryLightCount 8, primaryLights 0xc (0xc4 each). vd0's vertices: the T6 packed-vertex format
    // (OatInProcess.cpp, ExportMapGlbT6). The layered materials' layer UVs: vertexDataSize1 draw +0x2c,
    // vd1.data +0x30, srfTriangles_t's vertexDataOffset1 0x1c (TreyarchLevel.h, Level32Layout::LayerData).
    TreyarchLevelZone::Level32Layout Level()
    {
        constexpr int64_t Draw = 0x18c, Dpvs = 0x310;
        TreyarchLevelZone::Level32Layout L;
        L.BaseName = 4, L.SurfaceCount = 0x10, L.SkyModel = 0x24;
        L.VertexCount = Draw + 0x1c, L.VertexBytes = Draw + 0x20, L.Vertices = Draw + 0x24;
        L.LayerDataSize = Draw + 0x2c, L.LayerData = Draw + 0x30, L.SurfaceLayerData = 0x1c;
        L.IndexCount = Draw + 0x38, L.Indices = Draw + 0x3c;
        L.Format = TreyarchLevelZone::VertexFormat::Packed;
        L.BrushCount = 0x218, L.Brushes = 0x21c, L.BrushSize = 64, L.BrushSurfaceCount = 56, L.BrushFirstSurface = 60;
        L.SModelCount = Dpvs, L.Surfaces = Dpvs + 0x58, L.SModels = Dpvs + 0x5c, L.SModelSize = 0x98, L.SModelPlacement = 4,
        L.SModelModel = 0x38;
        L.SurfaceSize = 0x50, L.SurfaceFirstVertex = 0xc, L.SurfaceTris = 0x2a, L.SurfaceBaseIndex = 0x2c, L.SurfaceMaterial = 0x30;
        L.SurfaceProbe = 0x35, L.SModelProbe = 0x62;
        L.MaterialGameFlags = 4;
        L.PlaceBrushModels = true;
        L.PlaceDestructibles = true;
        L.LightCount = 8, L.Lights = 0xc, L.LightSize = 0xc4;
        L.LightAttenuation = 0x48, L.LightFalloff = 0x60;   // OAT's T6 ComPrimaryLight dAttenuation, falloff
        // baked lighting: GfxSurface's lightmapIndex u8 0x34 (31: none), the packed vertex's
        // lightmap UV at 32, GfxWorldDraw's lightmapCount +0xc and lightmaps +0x10 (the surface's
        // index N: "*lightmapN_secondary", the only page set the PC shaders bind, t13); its
        // reflectionProbeCount +0 and reflectionProbes +4 (GfxReflectionProbe 0x4c: origin 0,
        // lightingSH 0xc, reflectionImage 0x3c). mp_nuketown_2020: 2 lightmaps 1024 x 3072, 4779 + 750
        // surfaces, 85 none; 25 probes (BC3 cubes 128, 8 mips)
        L.SurfaceLightmap = 0x34, L.NoLightmap = 31, L.VertexLightmapUv = 32;
        L.LightmapCount = Draw + 0xc, L.Lightmaps = Draw + 0x10;
        L.ProbeCount = Draw, L.Probes = Draw + 4, L.ProbeSize = 0x4c, L.ProbeImage = 0x3c;
        // clipMap_t (0x14c, OAT's T6 struct, the t6 tables' col_map): the world's ClipInfo at 8
        // (ClipMaterial 0xc: name, surface, contents; brushes, a u16 count at 0x38); cbrush_t 0x60
        // as Black Ops'; cbrushside_t 0xc (plane, cflags, sflags); cmodel_t 0x4c: a ClipInfo pointer at
        // 0x1c (null in the zones seen: its brushes are the world table's), its leaf's leafBrushNode at 0x44
        Maps::ClipLayout& C = L.Clip;
        C.InfoAt = 8;
        C.Info.MaterialCount = 8, C.Info.Materials = 0xc, C.Info.BrushCount = 0x38, C.Info.Brushes = 0x3c;
        C.Info.LeafBrushNodeCount = 0x18, C.Info.LeafBrushNodes = 0x1c;
        C.MaterialSize = 0xc, C.MaterialName = 0, C.MaterialSurface = 4, C.MaterialContents = 8;
        C.BrushSize = 0x60, C.BrushMins = 0, C.BrushContents = 0xc, C.BrushMaxs = 0x10, C.BrushSideCount = 0x1c, C.BrushSides = 0x20;
        C.AxialContents = 0x24, C.AxialSurface = 0x3c;
        C.SideSize = 0xc, C.SidePlane = 0, C.SideContents = 4, C.SideSurface = 8;
        C.ModelCount = 0x90, C.Models = 0x94, C.ModelSize = 0x4c, C.ModelInfo = 0x1c, C.ModelLeafBrushNode = 0x44, C.ModelAabbs = 0x20;
        C.VertexCount = 0x6c, C.Vertices = 0x70, C.TriangleCount = 0x74, C.Triangles = 0x78;   // u16 vertex numbers
        // the triangles' materials: CollisionPartition 0x10 (u8 triCount, firstTri 4), the AABB tree (0x20)
        C.PartitionCount = 0x80, C.Partitions = 0x84, C.PartitionSize = 0x10, C.AabbCount = 0x88, C.Aabbs = 0x8c;
        return L;
    }

    // the anim owners' rules and the zones the game loads with a zone (TreyarchGscOwners.h; Bo2Game::AnimOwners)
    TreyarchGscOwners::Setup OwnerSetup()
    {
        TreyarchGscOwners::Setup S;
        S.Options.ByModelPrefix = S.Options.ByNameTokens = true;
        S.Shared = [](const fs::path& Zone) {
            const std::string Stem = ExportNaming::Lower(Zone.stem().string());
            const fs::path Dir = Zone.parent_path();
            const auto In = [&](std::initializer_list<std::string> Names) {
                std::vector<fs::path> Out;
                for (const auto& N : Names) Out.push_back(Dir / (N + ".ff"));
                return Out;
            };
            const auto Ends = [&](const char* Suffix) {
                const size_t N = strlen(Suffix);
                return Stem.size() > N && Stem.compare(Stem.size() - N, N, Suffix) == 0;
            };
            if (Stem.rfind("zm_", 0) == 0) return In({ Stem + "_patch", "patch_zm", "common_zm" });
            if (Ends("_zm"))
            {
                auto Out = In({ "patch_zm", "common_zm" });
                Out.push_back(TreyarchGscOwners::FirstZone(Dir, "zm_*_patch"));
                return Out;
            }
            if (Stem.rfind("mp_", 0) == 0 || Stem.rfind("faction_", 0) == 0) return In({ "patch_mp", "common_patch_mp", "common_mp" });
            if (Ends("_mp"))
            {
                auto Out = In({ "patch_mp", "common_patch_mp", "common_mp", "faction_seals_mp", "faction_pmc_mp" });
                Out.push_back(TreyarchGscOwners::FirstZone(Dir, "mp_*"));
                return Out;
            }
            return In({ Stem + "_patch", "patch", "common" });
        };
        return S;
    }

    class Bo2Zone final : public TreyarchLevelZone
    {
    public:
        Bo2Zone(const std::string& Path, std::string InstallDir) : TreyarchLevelZone(Path), Install(std::move(InstallDir)), Weapons(Path)
        {
            // the weapon files and their stats table, through OpenAssetTools (Games/OAT/OatWeapons.h)
            Exports(Kind::Weapons, [this](const Context& C, Totals& T) { OatWeapons::ExportWeapons(Weapons, Name(), C, T); });
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { OatWeapons::ExportWeaponStats(Weapons, Name(), C, T, "Call of Duty: Black Ops II"); });
            Exports(Kind::Map, [this](const Context& C, Totals& T) { ExportMap(C, T); });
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
            // scriptparsetree {name, u32 len, buffer}: a GSCOBJ of the T6 VM, decompiled by gsc-tool
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                ExportScripts(C, T, { Scripts::Tool::GscTool, "t6", "pc", "c" },
                              { { "scriptparsetree", [this](int64_t Pos, Scripts::Script& S) {
                                     S.Compiled = true;
                                     return BytesAt(PointerAt(Pos + 8), At<uint32_t>(Image(), Pos + 4), S.Bytes);
                                 } } });
            });
            // Material: its techset, images and blend factors as JSON, its images by the image kind;
            // FxEffectDef (0x4c, elements 0x124) as JSON
            ExportsEffects(GameBlackOps2::ReadXMaterial, Treyarch::EffectLayout::Bo2);
        }
        ~Bo2Zone() override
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

        // its string tables, its rawfiles (the animtrees inflated), its compiled scripts (AI types,
        // characters, player bodies, levels: GSCOBJ, read by GscAnimOwners) and its weapons' models
        // and xanims, for the anim owners (TreyarchGscOwners.h). WeaponVariantDef (0x2cc): WeaponDef
        // at 8, szXAnims at 0x20 (88); WeaponDef: gunXModel 4 (16), handXModel 8;
        // WeaponAttachmentUnique (0x1a8): szXAnims at 0xe8 (88)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0) continue;
                const bool Raw = OwnerIs(I, "rawfile");
                if (!Raw && !OwnerIs(I, "scriptparsetree")) continue;
                const std::string Nm = AssetName(Kind::Rawfile, I.Pos);
                if (IsReference(Kind::Rawfile, Nm, I.Pos)) continue;
                std::vector<uint8_t> Bytes;
                bool Inflated = false;
                if (Raw ? RawfileData(I.Pos, Nm, Bytes, Inflated) : BytesAt(PointerAt(I.Pos + 8), At<uint32_t>(Image(), I.Pos + 4), Bytes))
                    Out.emplace_back(Nm, std::string(Bytes.begin(), Bytes.end()));
            }
            WeaponLayout W;
            W.Anims = 0x20, W.AnimCount = 88, W.UniqueAnims = 0xe8, W.UniqueAnimCount = 88;
            WeaponDocuments(Out, W);
        }

    protected:
        const char* Profile() const override { return "t6"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T6"); }
        // an asset pointer's back reference is resolved through the slot it names (the Ptr
        // loaders call DB_ConvertOffsetToAlias 0x19b7d0: *p = *(block + offset)); a data one is
        // the place itself (DB_ConvertOffsetToPointer 0x19b800)
        bool DerefAssetPointers() const override { return true; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
        // its model shaders take the vertices' colour (a canopy's: rgb its sway, the alpha its occlusion)
        bool MapModelColors() const override { return true; }
        bool VertexRgbTints(const Maps::Material& M) const override { return M.Techset.find("treecanopy") == std::string::npos; }
        VirtualGameSession::Handlers Handlers() override
        {
            Slots = ZoneStrings(Zone());
            return { SlotString, GameBlackOps2::LoadXImage };
        }
        void Served(bool On) override { Serve(On); }
        void Fixups() override { Serve(true); }
        std::string AssetName(Kind K, int64_t Pos) const override
        {
            return StringAt(PointerAt(K == Kind::Image ? Pos + ImageNameAt : Pos));
        }
        // The level (TreyarchLevel.h, Black Ops II's places above; its composite materials named
        // whole there)
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override
        {
            auto L = Level();
            // a lightmap's secondary image: in the zone (its GfxImageLoadDef), R8G8B8A8 or B8G8R8A8, one level
            L.LightmapPixels = [this](int64_t Pos, uint32_t& W, uint32_t& H, std::vector<uint8_t>& Rgba) {
                const auto& Z = Image();
                const int64_t Def = Off(PointerAt(Pos));
                if (Def < 0 || At<uint8_t>(Z, Pos + ImagePartCount) > 0) return false;
                W = At<uint16_t>(Z, Pos + ImageWidth), H = At<uint16_t>(Z, Pos + ImageHeight);
                const uint32_t Format = At<uint32_t>(Z, Def + 4);
                const uint64_t Bytes = (uint64_t)W * H * 4;
                if ((Format != 28 && Format != 29 && Format != 87) || Bytes == 0 || Bytes > At<uint32_t>(Z, Def + 8) ||
                    Def + 0xc + (int64_t)Bytes > (int64_t)Z.size())
                    return false;
                Rgba.assign(Z.data() + Def + 0xc, Z.data() + Def + 0xc + Bytes);
                if (Format == 87)
                    for (size_t P = 0; P + 3 < Rgba.size(); P += 4) std::swap(Rgba[P], Rgba[P + 2]);
                return true;
            };
            if (!ReadLevel(Scene, Models, L, GameBlackOps2::ReadXMaterial)) return false;
            // the sun (its direct light, which the lightmaps leave out): the import script's sun lamp
            Treyarch::SunFromLights(Scene);
            ReadSun(Scene);
            ReadLightGrid(Scene);
            return true;
        }

        // The sun's colour and light (sunCd, GfxWorld + 0x88: rgb, intensity) and the map's exposure
        // (+ 0xb8), in the lightmaps' unit: the world's pixel shaders add alpha * sunDiffuse * sat(N.L)
        // to the lightmap's light and multiply all, the sky too, by hdrControl0.x, which the exe
        // (0x4137c0) makes 1 / 2^(exposure + 2): the 2 is the target's headroom
        void ReadSun(Maps::MapScene& Scene)
        {
            const int64_t World = Root("gfx_map");
            if (World < 0 || World + 0xbc > (int64_t)Image().size()) return;
            float Rgb[3];
            for (int K = 0; K < 3; K++) Rgb[K] = At<float>(Image(), World + 0x88 + K * 4);
            const float Most = (std::max)({ Rgb[0], Rgb[1], Rgb[2] }), Light = Most * At<float>(Image(), World + 0x94);
            const float Exposure = At<float>(Image(), World + 0xb8);
            if (!(Light >= 0.0f && Light < 1e4f) || !(std::fabs(Exposure) < 16.0f)) { Counter("map_sun_unread")++; return; }
            for (int K = 0; K < 3 && Most > 0.0f; K++) Scene.Sky.SunColor[K] = Rgb[K] / Most;
            Scene.Sky.HasLight = true, Scene.Sky.SunLight = Light, Scene.Sky.Exposure = Exposure;
        }

        // What each water shows and reflects (Games/T6/Water.h): a shore sea's colour out of its control
        // and foam maps and its own cube, a pool's reflection probe, the one most of its triangles name
        // (GfxReflectionProbe 0x4c: lightingSH 0xc, the cube 0x3c), rgb / a times the lightmap's light over
        // the probe's own, 1 / max(0.1, SH0.rgb (SH0.a + SH1.b + SH1.a)) (the vertex shader's o6)
        // The reflection probes as one image, with the light each was captured in (lightingSH, twelve floats)
        void ReadProbes(Maps::MapScene& Scene, int64_t World, const Level32Layout& L)
        {
            const auto& Z = Image();
            const int64_t Probes = Off(PointerAt(World + L.Probes));
            const uint32_t Count = At<uint32_t>(Z, World + L.ProbeCount);
            Maps::ReflectionAtlas& A = Scene.Reflections;
            A.Formula = "bo2";
            for (uint32_t K = 0; Probes >= 0 && K < Count && K < 255; K++)
            {
                const int64_t P = Probes + (int64_t)K * L.ProbeSize, Img = Off(PointerAt(P + L.ProbeImage));
                const std::unique_ptr<XImageDDS> Px = Img < 0 ? nullptr : LoadDef(Img);
                const uint32_t Mip = Img < 0 || At<uint16_t>(Z, Img + ImageWidth) < 128 ? 0 : 2;
                if (!A.Add(Px ? Px->DataBuffer : nullptr, Px ? Px->DataSize : 0, (int)Maps::SkyTexels::OverAlpha, Mip)) Counter("map_reflection_probes_unread")++;
                for (int J = 0; J < 3; J++) A.Origins.push_back(At<float>(Z, P + J * 4));
                for (int J = 0; J < 12; J++) A.Harmonics.push_back(At<float>(Z, P + 0xc + J * 4));
            }
        }

        void CompleteMapMaterials(Maps::MapScene& Scene) override
        {
            const int64_t World = Root("gfx_map");
            if (World >= 0) ReadProbes(Scene, World, Level());
            if (World < 0 || std::none_of(Scene.Materials.begin(), Scene.Materials.end(), [](const auto& M) {
                    const std::string& T = M.second.Techset;
                    return T.find("cod7water") != std::string::npos || T.find("cod7debrisflow") != std::string::npos || T6Blends::Painted(T) || T6Unlit::Molten(T); }))
                return;
            const auto& Z = Image();
            const Level32Layout L = Level();
            std::map<std::string, int64_t> Images;   // this zone's own, by name
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image"))
                    if (const std::string Name = AssetName(Kind::Image, I.Pos); !IsReference(Kind::Image, Name, I.Pos)) Images.emplace(Name, I.Pos);
            const auto Load = [&](const Maps::Material& Mat, uint32_t Semantic, std::string* Found = nullptr) {
                std::unique_ptr<XImageDDS> Px;
                bool TwoChannel = false;
                for (const Maps::Texture& T : Mat.Textures)
                    if (const auto It = Images.find(T.Image); T.Semantic == Semantic && It != Images.end())
                    {
                        Px = Pixels(It->second, TwoChannel);
                        if (Found) *Found = T.Image;
                    }
                if (Px && !Px->DataBuffer) Px.reset();
                return Px;
            };
            const std::map<std::string, uint32_t> Used = MaterialProbes(L);
            const int64_t Probes = Off(PointerAt(World + L.Probes));
            const uint32_t ProbeCount = At<uint32_t>(Z, World + L.ProbeCount);
            // SunLightParseParams' sunCd (GfxWorld + 0x88: a colour, its intensity): the exe adds their
            // product to the grid's light where the sun shines (0x44eaba); mp_castaway 1 0.71 0.45, 22
            float Sun[3];
            for (int K = 0; K < 3; K++) Sun[K] = At<float>(Z, World + 0x88 + K * 4) * At<float>(Z, World + 0x94);
            std::map<std::string, float> Brightest;   // the panoramas made, by name
            for (auto& [Name, Mat] : Scene.Materials)
            {
                if (T6Blends::Painted(Mat.Techset))
                {
                    if (std::none_of(Mat.Textures.begin(), Mat.Textures.end(), [](const auto& T) { return T.Semantic == T6Blends::PaintGradient; })) continue;
                    T6Water::Texels T;
                    if (const auto Map = Load(Mat, T6Blends::PaintGradient); Map && Maps::StoredTexels(Map->DataBuffer, Map->DataSize, T.W, T.H, T.Rgba))
                        T6Blends::PaintColor(Mat.Constants, T), Counter("map_paint_gradients")++;
                    else Counter("map_paint_gradients_unread")++;
                    continue;
                }
                if (Mat.Techset.find("cod7debrisflow") != std::string::npos)
                {
                    T6Water::DebrisTile(Scene, Mat);
                    continue;
                }
                if (T6Unlit::Molten(Mat.Techset))
                {
                    const auto Read = [&](uint32_t Semantic) {
                        T6Water::Texels T;
                        if (const auto Map = Load(Mat, Semantic); !Map || !Maps::StoredTexels(Map->DataBuffer, Map->DataSize, T.W, T.H, T.Rgba)) T = {};
                        return T;
                    };
                    Counter(T6Unlit::LavaImage(Scene, Mat, Read(T6Unlit::LavaHi), Read(T6Unlit::LavaLo), Read(T6Unlit::LavaNoise), Read(T6Unlit::LavaGradient)) ?
                        "map_lava_images" : "map_lava_unread")++;
                    continue;
                }
                const bool Shore = T6Water::Shore(Mat.Techset), Flow = T6Water::Flow(Mat.Techset), Own = Shore || Flow;
                if ((!Own && !T6Water::Pool(Mat.Techset)) || Mat.Constants.empty()) continue;
                std::string Cube;
                std::unique_ptr<XImageDDS> Px;
                float Reflect[3] = { 1, 1, 1 };
                const auto Texels = [&](uint32_t Semantic) {
                    T6Water::Texels T;
                    if (const auto Map = Load(Mat, Semantic); !Map || !Maps::StoredTexels(Map->DataBuffer, Map->DataSize, T.W, T.H, T.Rgba))
                        Counter("map_water_maps_unread")++, T = {};
                    return T;
                };
                if (Flow)
                {
                    T6Water::FlowColor(Mat.Constants, Texels(T6Water::Control));
                    Px = Load(Mat, T6Water::FlowReflection, &Cube);
                }
                else if (Shore)
                {
                    T6Water::ShoreColor(Scene, Mat, Texels(T6Water::Control), Texels(T6Water::Foam), Sun, (std::max)(0.0f, Scene.Sky.Sun[2]));
                    Px = Load(Mat, T6Water::CustomReflection, &Cube);
                }
                else if (const auto It = Used.find(Name); Probes >= 0 && It != Used.end() && It->second < ProbeCount)
                {
                    const int64_t P = Probes + (int64_t)It->second * L.ProbeSize, Img = Off(PointerAt(P + L.ProbeImage));
                    bool TwoChannel = false;
                    if (Img >= 0) Cube = AssetName(Kind::Image, Img), Px = Pixels(Img, TwoChannel);
                    const float Up = At<float>(Z, P + 0x18) + At<float>(Z, P + 0x24) + At<float>(Z, P + 0x28);
                    for (int K = 0; K < 3; K++) Reflect[K] = 1 / (std::max)(0.1f, At<float>(Z, P + 0xc + K * 4) * Up);
                }
                Cube.erase(0, Cube.find_first_not_of("*,"));
                const std::string Panorama = Cube + "_panorama0";
                if (!Px || !Px->DataBuffer || Cube.empty()) { Counter("map_water_reflections_unread")++; continue; }
                if (auto& Png = Scene.Images[Panorama].Png;
                    Png.empty() && !Maps::CubePanoramaPng(Px->DataBuffer, Px->DataSize, 0, Png, Own ? nullptr : &Brightest[Panorama]))
                {
                    Scene.Images.erase(Panorama);
                    Counter("map_water_reflections_unread")++;
                    continue;
                }
                Mat.Textures.push_back({ T6Water::Environment, Panorama });
                for (float& V : Reflect) V *= Own ? 1 : Brightest[Panorama];
                if (!Own) T6Water::SetConstant(Mat.Constants, "graywolfReflect", Reflect);
                Counter("map_water_reflections")++;
            }
        }

    private:
        // The light grid (GfxWorld + 0x1d0, OAT's T6 GfxLightGrid: mins 4, maxs 0xa, the rest
        // T5LightGrid::ReadRows', coeffCount 0x38, coeffs 0x3c, boxes' count 0x40, boxes 0x44). Its light is in the lightmaps' unit:
        // at the centres of 48 000 world triangles, toward their normals, the median of the grid's light
        // over the lightmap's is 1.20, 0.97 and 1.06 (mp_castaway, mp_raid, mp_nuketown_2020). The sun
        // is left out: the import script's lamp gives it. A grid with colours instead of coefficients (0x200) is not read: none was seen
        void ReadLightGrid(Maps::MapScene& Scene)
        {
            const int64_t World = Root("gfx_map");
            if (World < 0) return;
            const auto& Z = Image();
            const int64_t G = World + 0x1d0;
            const auto Target = [this](int64_t Field) { return Off(PointerAt(Field)); };
            T5LightGrid::Raw R;
            if (!T5LightGrid::ReadRows(Z, G, 4, Target, R) ||
                !T5LightGrid::CopyArray(Z, Target(G + 0x3c), (uint64_t)At<uint32_t>(Z, G + 0x38) * 54, R.Coeffs))
            {
                Counter("map_light_grid_unread")++;
                return;
            }
            T5LightGrid::CopyArray(Z, Target(G + 0x44), (uint64_t)At<uint32_t>(Z, G + 0x40) * 0x28, R.Boxes);
            Scene.Lighting = T5LightGrid::Make(std::move(R));
            ReadModelLight(Scene, World + 0x310);
        }

        // Where the game lights each placed model from (OAT's T6 structs, dpvs): GfxStaticModelInst 0x24
        // at 0x54, lightingOrigin 0x18 (in the model's bounds for 1 294 of mp_castaway's 1 297). The
        // "mlv/" models (817 of them) have their own light instead: GfxStaticModelDrawInst's
        // lmapVertexInfo 0x68, the first level's: RGBA8 a vertex, their count at 8, the light the
        // square of rgb times 32 (mlv_sw4_3d's vertex shader, 0x71e1ae in its zone), a how much of the sun
        // it sees (not used: the sun is the import script's lamp)
        void ReadModelLight(Maps::MapScene& Scene, int64_t Dpvs)
        {
            const auto& Z = Image();
            const Level32Layout L = Level();
            const int64_t Insts = Off(PointerAt(Dpvs + 0x54)), Draws = Off(PointerAt(Dpvs + 0x5c));
            const uint32_t Count = At<uint32_t>(Z, Dpvs);
            for (Maps::Instance& In : Scene.StaticInstances)
            {
                constexpr size_t Prefix = 7;   // "smodel_<k>" (AddStaticModels)
                if (In.Name.rfind("smodel_", 0) != 0) continue;
                const uint32_t K = (uint32_t)std::strtoul(In.Name.c_str() + Prefix, nullptr, 10);
                if (K >= Count) continue;
                if (Insts >= 0)
                    for (int A = 0; A < 3; A++) In.LightAt.push_back(At<float>(Z, Insts + (int64_t)K * 0x24 + 0x18 + A * 4));
                const int64_t Info = Draws + (int64_t)K * L.SModelSize + 0x68;
                std::vector<uint8_t> Colors;
                if (Draws < 0 || !T5LightGrid::CopyArray(Z, Off(PointerAt(Info)), (uint64_t)At<uint16_t>(Z, Info + 8) * 4, Colors)) continue;
                In.VertexLight.reserve(Colors.size() / 4 * 3);
                for (size_t V = 0; V < Colors.size(); V++)
                    if (V % 4 != 3) In.VertexLight.push_back(Colors[V] / 255.0f * (Colors[V] / 255.0f) * 32.0f);
                Counter("map_vertex_lit_models")++;
            }
        }

        std::string Install;
        OatWeapons::Source Weapons;
        std::shared_ptr<IPAKCache> Ipak;

        // the live image handler reads the .ipak through CoDAssets::GamePackageCache while the
        // zone is served; the previous cache comes back when it is not
        void Serve(bool On)
        {
            if (Install.empty()) return;
            ServePackages(On, [this] {
                if (!Ipak) Ipak = PackagesOf(Install, fs::path(FastFilePath()).parent_path().filename().string());
                return SharedPackages(Ipak);
            });
        }

        // The zone's script strings: count at 0x28, the list pointer at 0x2c (any
        // non-null value: present), u32 slots from 0x40, then the text of every -1 slot
        static std::vector<std::string> ZoneStrings(ByteView Z)
        {
            const uint32_t Count = At<uint32_t>(Z, 0x28);
            if (At<uint32_t>(Z, 0x2c) == 0 || Count == 0 || 0x40 + (size_t)Count * 4 > Z.size()) return {};
            return InlineStrings(Z, 0x40, Count, 4, 0xFFFFFFFFu);
        }

        // Every image the zone names (its own and its materials'): streamed ones from the .ipak
        // packages, the others from the pixels the zone carries. A "," name is a reference.
        void ExportImages(const Context& C, Totals& T)
        {
            ExportNamedImages(C, T, [this](const std::string&, int64_t Pos) { return Decode(Pos); },
                              "neither in the .ipak packages nor in the zone");
        }

        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "_images1"; }
        // the images this zone holds whole, for the install index (a texture another zone names)
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            DefineImages(Out);
        }

        // a streamed image in the install's .ipak: what its record says its mips take
        // (Sizes::CardMemoryWeight; the .ipak's LZO bytes are no measure of it); one in the zone
        // weighs its GfxImageLoadDef there
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            const auto& Z = Image();
            if (K != DiskGame::Kind::Image || At<uint8_t>(Z, Pos + ImagePartCount) == 0 || Install.empty()) return;
            const auto Packages = PackagesOf(Install, fs::path(FastFilePath()).parent_path().filename().string());
            const uint64_t Key = (uint64_t)At<uint32_t>(Z, Pos + ImageHash) << 32 | At<uint32_t>(Z, Pos + ImagePartHash);
            PackageCacheObject O;
            if (Packages && Packages->Find(Key, O))
                W = DiskGame::Sizes::CardMemoryWeight(At<uint32_t>(Z, Pos + ImageCardMemory), At<uint16_t>(Z, Pos + ImageWidth),
                                                      At<uint16_t>(Z, Pos + ImageHeight));
        }

        // An image's pixels. A two-channel one (BC5: IWI format 0x0e, DXGI 83/84) is a normal map
        // stored as two slopes, its blue 0: written as the unit normal the shaders light with
        // (normalize(sx, sy, 1), NormalSlope::Bo2) when "patchnormals" is on. Measured over
        // mp_nuketown_2020, zm_transit, angola and common_mp: every image the materials use as
        // normalMap is BC5 but two, which carry their own Z (glass_clear_wall_n BC3, the RGBA
        // $identitynormalmap); the BC5 ones they use otherwise are normals too (detail, tension,
        // camo normals). The material sidecar's "xyz" reads either file the same ("slope" when
        // "patchnormals" is off).
        std::unique_ptr<XImageDDS> Decode(int64_t Pos)
        {
            bool TwoChannel = false;
            auto Dds = Pixels(Pos, TwoChannel);
            if (Dds && TwoChannel && SettingsManager::GetSetting("patchnormals", "true") == "true")
            {
                Dds->ImagePatchType = ImagePatch::Normal_Slope_Bo2;
                Counter("images_normal_expanded")++;
            }
            return Dds;
        }

        std::unique_ptr<XImageDDS> Pixels(int64_t Pos, bool& TwoChannel)
        {
            const auto& Z = Image();
            if (At<uint8_t>(Z, Pos + ImagePartCount) > 0)
            {
                if (Install.empty()) return nullptr;
                if (!Ipak) Ipak = PackagesOf(Install, fs::path(FastFilePath()).parent_path().filename().string());
                const uint64_t Key = (uint64_t)At<uint32_t>(Z, Pos + ImageHash) << 32 | At<uint32_t>(Z, Pos + ImagePartHash);
                uint32_t Size = 0;
                auto Data = Ipak->ExtractPackageObject(Key, Size);
                if (!Data) return nullptr;
                Counter("images_ipak")++;
                TwoChannel = Size > 4 && Data[4] == 0x0e;   // IWIInfo's format, after the 4-byte header
                return CoDIWITranslator::TranslateIWI(Data, Size);
            }
            auto Inline = LoadDef(Pos);
            if (Inline)
            {
                Counter("images_in_zone")++;
                const uint32_t Format = At<uint32_t>(Z, Off(PointerAt(Pos)) + 4);
                TwoChannel = Format == 83 || Format == 84;
            }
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
            const uint64_t Level = LevelOf(Format, W, H, Fmt);
            if (Level == 0)
            {
                Counter("images_in_zone_format_" + std::to_string(Format))++;
                return nullptr;
            }
            if (W == 0 || H == 0 || Level > Size || Def + 0xc + (int64_t)Level > (int64_t)Z.size()) return nullptr;
            // B8G8R8A8 (87): its blue first, written as R8G8B8A8
            const auto How = Format == 87 ? LoadDefImage::Convert::SwapRB : LoadDefImage::Convert::None;
            // a cube (mapType u8 at 4: 5) holds its six faces one after the other, each with all
            // its levels, the largest first: as many as make the resourceSize (levelCount, u8 0 of
            // the GfxImageLoadDef and 0x1a of the GfxImage, is 0 in the zones seen). The
            // reflection probes: BC3 128 x 128, 8 levels (6 x 21 872 = 131 232 bytes), probe 0 4 x 4
            // (3 levels, 288 bytes); written whole
            if (At<uint8_t>(Z, Pos + 4) == 5)
            {
                uint64_t Chain = 0;
                uint32_t Mips = 0;
                while (Mips < 16 && Chain * 6 < Size)
                {
                    Chain += LevelOf(Format, std::max(1u, W >> Mips), std::max(1u, H >> Mips), Fmt);
                    Mips++;
                }
                if (Chain * 6 == Size && Def + 0xc + (int64_t)Size <= (int64_t)Z.size())
                {
                    Counter("images_in_zone_cubes")++;
                    return LoadDefImage::Dds(W, H, Fmt, Z.data() + Def + 0xc, Chain, How, 6, Chain, Mips);
                }
            }
            return LoadDefImage::Dds(W, H, Fmt, Z.data() + Def + 0xc, Level, How);
        }

        // Every alias of every SndBank with an asset file: its data by asset id, in the bank files the
        // SndBank names and the banks they depend on, else in any bank of the install
        void ExportSounds(const Context& C, Totals& T)
        {
            ExportSoundFiles(C, T);
            if (C.OnSoundHeader || !SoundAliasCsv::Wanted(C)) return;   // (a dry run writes no file)
            // an alias's asset file as ExportSoundFiles writes it: without raw/ or devraw/, .flac or .wav
            const fs::path Root = C.KindDir(Kind::Sound);
            const std::string Format = ExportWriters::SoundFormatSetting();
            const auto File = [&](const std::string& Asset) -> std::string {
                const std::string Rel = WithoutRawRoot(ExportNaming::ForwardSlashes(Asset));
                if (Rel.empty()) return Rel;
                if (Format != "WAV") return Rel + ExportWriters::SoundExtension(Format);
                std::error_code Ec;
                return Rel + (fs::is_regular_file(Root / fs::path(Rel + ".flac"), Ec) ? ".flac" : ".wav");
            };
            SoundAliasCsv::Rows Rows;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "sound") && I.Parent < 0) Treyarch::ReadBo2SoundBank(AliasView(), I.Pos, File, Rows);
            SoundAliasCsv::Write(C, T, Name(), Rows);
        }

        void ExportSoundFiles(const Context& C, Totals& T)
        {
            auto& Kt = T.Kinds[Kind::Sound];
            const auto& Z = Image();
            if (C.OnSoundHeader) T.Counters["sound_headers"] = 1;
            std::map<uint32_t, SoundEntry> Entries;
            std::map<std::string, uint32_t> Files;   // asset file -> asset id
            std::vector<std::string> Banks;
            for (const auto& I : Walk().Instances)
            {
                if (!OwnerIs(I, "sound") || I.Parent >= 0) continue;
                const int64_t Lists = Off(PointerAt(I.Pos + BankAliases));
                const uint32_t Lcount = At<uint32_t>(Z, I.Pos + BankAliasCount);
                for (uint32_t L = 0; Lists >= 0 && L < Lcount; L++)
                {
                    const int64_t List = Lists + (int64_t)L * ListSize;
                    const int64_t Head = Off(PointerAt(List + ListHead));
                    const uint32_t Count = At<uint32_t>(Z, List + ListCount);
                    for (uint32_t K = 0; Head >= 0 && K < Count && K < 4096; K++)
                    {
                        const int64_t A = Head + (int64_t)K * AliasSize;
                        const uint32_t Id = At<uint32_t>(Z, A + AliasAssetId);
                        const std::string F = ExportNaming::ForwardSlashes(StringAt(PointerAt(A + AliasFile)));
                        if (Id != 0 && !F.empty()) Files.emplace(F, Id);
                    }
                }
                for (const auto& [At_, Ext] : { std::pair<int64_t, const char*>{ StreamBank, ".sabs" }, { LoadBank, ".sabl" } })
                {
                    const std::string Zn = StringAt(PointerAt(I.Pos + At_)), Lang = StringAt(PointerAt(I.Pos + At_ + 4));
                    if (!Zn.empty()) Banks.push_back(Zn + (Lang.empty() ? "" : "." + Lang) + Ext);
                }
            }
            if (Files.empty()) return;
            if (!Install.empty())
            {
                std::set<std::string> Opened;
                while (!Banks.empty())
                {
                    const std::string B = Banks.back();
                    Banks.pop_back();
                    if (!Opened.insert(ExportNaming::Lower(B)).second) continue;
                    std::map<uint32_t, SoundEntry> Got;
                    std::vector<std::string> Depends;
                    if (!ReadBank(fs::path(Install) / "sound" / B, Got, Depends))
                    {
                        Counter("sound_banks_missing")++;
                        continue;
                    }
                    Counter("sound_banks")++;
                    Entries.insert(Got.begin(), Got.end());
                    Banks.insert(Banks.end(), Depends.begin(), Depends.end());
                }
            }
            const fs::path Root = C.KindDir(Kind::Sound);
            size_t N = 0;
            std::map<std::string, std::ifstream> Open;
            std::shared_ptr<const std::map<uint32_t, SoundEntry>> Others;
            // read here in the files' order, decoded and written by the sink's pool
            ExportWriters::SoundSink Sink;
            for (const auto& [F, Id] : Files)
            {
                if (!C.Advance(N++, Files.size(), F)) return;
                if (!C.Wants(Kind::Sound, F)) continue;
                Kt.Seen++;
                const auto It = Entries.find(Id);
                const SoundEntry* Found = It == Entries.end() ? nullptr : &It->second;
                if (!Found && !Install.empty())
                {
                    if (!Others) Others = AllBanksOf(Install);
                    const auto O = Others->find(Id);
                    if (O != Others->end())
                    {
                        Found = &O->second;
                        Counter("sounds_other_banks")++;
                    }
                }
                if (!Found)
                {
                    Counter("sounds_without_data")++;
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, F, "in no sound bank of the install"); });
                    continue;
                }
                const SoundEntry& S = *Found;
                if ((S.Format != 0 && S.Format != 8) || (S.Format == 0 && S.Rate >= std::size(FrameRates)))
                {
                    Counter("sounds_format_" + std::to_string(S.Format))++;
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, F, "format " + std::to_string(S.Format)); });
                    continue;
                }
                if (C.OnSoundHeader)
                {
                    // a dry run: the entry as its bank's table says - PCM behind the WAV header
                    // written for it, or a FLAC file kept as it is under WAV
                    DiskGame::SoundHeader H;
                    H.Name = WithoutRawRoot(F);
                    H.KeptUnderWav = true;
                    H.Channels = S.Channels;
                    H.Rate = S.Rate < std::size(FrameRates) ? FrameRates[S.Rate] : 0;
                    if (S.Format == 0)
                    {
                        H.Is = DiskGame::SoundHeader::Form::Wav;
                        H.Stored = WavHeader(S.Channels, FrameRates[S.Rate], S.Size).size() + (uint64_t)S.Size;
                        if (S.Channels) H.Frames = S.Size / (2ull * S.Channels);
                    }
                    else
                    {
                        H.Is = DiskGame::SoundHeader::Form::Flac;
                        H.Stored = S.Size;
                    }
                    C.OnSoundHeader(H);
                    Kt.Written++;
                    continue;
                }
                std::vector<uint8_t> Data(S.Size);
                auto& Fs = Open[S.File];
                if (!Fs.is_open()) Fs.open(S.File, std::ios::binary);
                Fs.clear();
                Fs.seekg(S.Offset);
                Fs.read(reinterpret_cast<char*>(Data.data()), (std::streamsize)S.Size);
                if (Fs.gcount() != (std::streamsize)S.Size)
                {
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, F, "data not read"); });
                    continue;
                }
                // the asset file without its raw/ or devraw/ root, the format's extension added
                const std::string Rel = WithoutRawRoot(F);
                const std::string Own = S.Format == 8 ? ".flac" : ".wav";
                const std::string& Format = Sink.Format();
                const fs::path Out = Root / fs::path(Rel + ExportWriters::SoundExtension(Format, Own, true)).make_preferred();
                auto File = std::make_shared<std::vector<uint8_t>>();
                if (S.Format == 0)
                {
                    *File = WavHeader(S.Channels, FrameRates[S.Rate], S.Size);
                    File->insert(File->end(), Data.begin(), Data.end());
                }
                else
                    File->swap(Data);
                WriteSoundTo(T, Sink, ExportWriters::SoundSource::OfFile(File->data(), File->size(), Own, true), Out, F, nullptr, File);
            }
            Sink.Finish();
        }

        bool RawfileBytes(int64_t Pos, const std::string& Nm, std::vector<uint8_t>& Bytes)
        {
            bool Inflated = false;
            const bool Ok = RawfileData(Pos, Nm, Bytes, Inflated);
            if (Inflated) Counter("rawfiles_inflated")++;
            return Ok;
        }

        // RawFile: an .atr (animtree) buffer is {u32 inflated size, raw deflate}; any other file is
        // its bytes
        bool RawfileData(int64_t Pos, const std::string& Nm, std::vector<uint8_t>& Bytes, bool& Inflated) const
        {
            const auto& Z = Image();
            const uint32_t Len = At<uint32_t>(Z, Pos + RawLen);
            const int64_t Data = Off(PointerAt(Pos + RawBuffer));
            bool Ok = Len == 0 || (Data >= 0 && (uint64_t)Data + Len <= Z.size());
            if (Ok && Len)
            {
                const std::string Ext = ExportNaming::Lower(fs::path(Nm).extension().string());
                if (Ext == ".atr" && Len > 4)
                {
                    size_t Got = 0;
                    void* Out = tinfl_decompress_mem_to_heap(Z.data() + Data + 4, Len - 4, &Got, 0);
                    Ok = Out != nullptr;
                    if (Ok)
                    {
                        Bytes.assign((uint8_t*)Out, (uint8_t*)Out + Got);
                        mz_free(Out);
                        Inflated = true;
                    }
                }
                else
                    Bytes.assign(Z.data() + Data, Z.data() + Data + Len);
            }
            return Ok;
        }
    };


    class Bo2Game final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "bo2"; }
        const char* Title() const override { return "Call of Duty: Black Ops II"; }
        const char* Engine() const override { return "T6"; }
        std::vector<std::string> Aliases() const override { return { "t6" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<Bo2Zone>(std::string(), std::string()); }
        // the rich presence strings name every level: PRESENCE_ZM_HIGHRISE "Die Rise",
        // PRESENCE_MP_NUKETOWN2020, PRESENCE_ANGOLA; the survival modes their ZMUI_ name
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "??_code_post_gfx_mp", "??_code_post_gfx_zm", "??_patch", "??_patch_zm" },
                                             { { "so_*", { "ZMUI_{REST}" } },
                                               { "*", { "PRESENCE_{NAME}", "MENU_LEVEL_{NAME}_CAPS" } } } };
            return &Naming;
        }

        // the anims' AI types, players and weapons, from the zones' compiled scripts, animtrees and
        // weapons (TreyarchGscOwners.h): a zombie level's zones loaded with it (<zone>_patch,
        // patch_zm, common_zm; the shared ones the first level's patch, for its players),
        // multiplayer's (patch_mp, common_patch_mp, common_mp; the shared ones the default factions'
        // seals and pmc, for their bodies, and the first level, for its dog), the campaign's
        // (<zone>_patch, patch, common)
        std::vector<std::string> AnimOwnerDocuments() const override { return GscAnimOwners::Documents(); }
        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            TreyarchGscOwners::Fill(*this, Options, Zones, Out, OwnerSetup());
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the .sabs/.sabl banks
        // beside the zone, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const ExportOptions& Options, std::string& Error) const override
        {
            auto Zone = std::make_unique<Bo2Zone>(Path, Iw3Family::InstallOf(Path, Options.Install));
            Zone->OpenedBy(this, Options);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }
    };

    const Bo2Game Game;
    const DiskGame::Registration Registered(Game);
}
