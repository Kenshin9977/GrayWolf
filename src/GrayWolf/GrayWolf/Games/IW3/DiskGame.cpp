#include "stdafx.h"

// Call of Duty 4 (IW3) on the disk template: an IW3-family zone (Games/IW3/IwdZone.h) with the
// iw3 profile (32-bit: every pointer 4 bytes, the zone served below 4 GB), served to the live CoD4
// readers (GameModernWarfare.cpp's ReadXModel / ReadXAnim / ReadXMaterial). Without
// OpenAssetTools. What is CoD4's own: loaded sounds are PCM in the zone (LoadedSound: data at
// +0x28, its size at +0xc), its XFile is 0x2c bytes, its aliases 0x5c.

#include "DiskGame.h"
#include "CoDAssets.h"
#include "ExportWriters.h"
#include "MapSky.h"
#include "GameModernWarfare.h"
#include "Games/IwClassic/IwClassicAnimOwners.h"
#include "Games/IW3/IwdZone.h"
#include "Games/IW3/Water.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/OAT/OatWeapons.h"
#include "SettingsManager.h"
#include "Strings.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <format>

namespace fs = std::filesystem;

namespace
{
    using DiskGame::Context;
    using DiskGame::ExportOptions;
    using DiskGame::Kind;
    using DiskGame::Totals;

    // LoadedSound (0x2c): name at 0, MssSound's _AILSOUNDINFO from +4 (format, data_ptr, data_len
    // at +0xc, rate +0x10, bits +0x14, channels +0x18, samples +0x1c), its data pointer at +0x28
    // (the loader's BYTES*|0x24 of +4)
    constexpr int64_t SoundFormat = 4, SoundSize = 0xc, SoundRate = 0x10, SoundBits = 0x14, SoundChannels = 0x18,
                      SoundSamples = 0x1c, SoundData = 0x28;

    class Cod4Zone final : public Iw3Family::IwdZone
    {
    public:
        Cod4Zone(const std::string& Path, std::string InstallDir) : IwdZone(Path, std::move(InstallDir)), Weapons(Path)
        {
            // the weapon files and their stats table, through OpenAssetTools (Games/OAT/OatWeapons.h)
            Exports(Kind::Weapons, [this](const Context& C, Totals& T) { OatWeapons::ExportWeapons(Weapons, Name(), C, T); });
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { OatWeapons::ExportWeaponStats(Weapons, Name(), C, T, "Call of Duty 4: Modern Warfare"); });
            // Material: its techset, images and blend factors as JSON, its images by the image kind;
            // FxEffectDef (0x20, elements 0xfc) as JSON, Black Ops' layout's ancestor
            ExportsEffects(GameModernWarfare::ReadXMaterial, Treyarch::EffectLayout::Iw3);
        }

        // its string tables, then its GSC source and animtrees (the anim owners': IwClassicAnimOwners.h)
        // the character scripts' bodies and heads, this zone's then its shared zones' (a multiplayer
        // map's characters are common_mp's): IwClassicAnimOwners::BodyHeads
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return IwClassicAnimOwners::BodyHeads(*this, FastFilePath(), Docs, [this](const std::string& Path) { return OtherZone(Path); });
        }

        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            for (const auto& I : Walk().Instances)
            {
                if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
                const std::string Nm = AssetName(Kind::Rawfile, I.Pos), L = ExportNaming::Lower(Nm);
                if (!L.ends_with(".gsc") && !L.ends_with(".csc") && !L.ends_with(".atr")) continue;
                std::vector<uint8_t> Bytes;
                if (!IsReference(Kind::Rawfile, Nm, I.Pos) && RawBytes(I.Pos, { 4, 8 }, Bytes))
                    Out.emplace_back(Nm, std::string(Bytes.begin(), Bytes.end()));
            }
        }

    protected:
        const char* Profile() const override { return "iw3"; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound", "loaded_sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("IW3"); }
        int64_t XFileSize() const override { return 0x2c; }
        LoadXImageHandler ImageHandler() const override { return GameModernWarfare::LoadXImage; }
        // snd_alias_t (0x5c): its SoundFile at +0x10; SoundFile (0xc): streamed, the folder at +4
        // and the file at +8
        SoundLayout Sounds() const override { return { 0x5c, 0x10, 4, 8, SoundSize }; }
        // snd_alias_t (0x5c, OAT's IW3_Assets.h): subtitle 4, secondary 8, SoundFile 0x10, volumes
        // 0x18/0x1c, pitches 0x20/0x24, distances 0x28/0x2c, flags 0x30 (looping 0; no 3D bit),
        // probability 0x38, center 0x40, start delay 0x44, envelope 0x4c/0x50/0x54
        IWSoundAliases::Layout AliasLayout() const override
        {
            IWSoundAliases::Layout L;
            L.ListCount = 8, L.ListCountBytes = 4, L.Size = 0x5c;
            L.Subtitle = 4, L.Secondary = 8, L.SoundFile = 0x10, L.VolMin = 0x18, L.VolMax = 0x1c, L.PitchMin = 0x20, L.PitchMax = 0x24;
            L.DistMin = 0x28, L.DistMax = 0x2c, L.Flags = 0x30, L.Probability = 0x38, L.CenterPercentage = 0x40, L.StartDelay = 0x44;
            L.EnvelopMin = 0x4c, L.EnvelopMax = 0x50, L.EnvelopPercentage = 0x54;
            return L;
        }
        // ExportLoadedSounds: flat, its stem, the sound format's extension
        std::string LoadedSoundFile(const std::string& Name) const override
        {
            return ExportNaming::SafeFileName(fs::path(Name).stem().string()) + ExportWriters::SoundExtension(ExportWriters::SoundFormatSetting());
        }
        // The level (the iw3 tables): GfxWorld (0x2dc) indices 0x10/0x14, surface count 0x18, sky
        // image 0x28, vertices 0x30/0x34 (44 bytes), brush models 0x150/0x154 (0x38: u16 surface
        // count at 48, first surface at 50), GfxWorldDpvsStatic at 0x244 (surfaces 0x294, 0x30
        // each, material at 0x10; static models 0x29c, 0x4c each); clipMap_t (0x11c) dynamic
        // entities u16 0xf4/0xf6, lists 0xf8/0xfc, 0x60 each; ComPrimaryLight 0x44, colour at 4; the
        // layer block vertexLayerDataSize 0x3c, vld.data 0x40 (CoD4 as World at War, mp_shipment
        // holds 4 bytes and no composite)
        MapLayout Map() const override
        {
            MapLayout M{ 0x10, 0x14, 0x18, 0x28, -1, 0x30, 0x34, 0x150, 0x154, 0x38, 48, 50, 2,
                         0x244, 0x294, 0x30, 0x10, 0x29c, 0x4c, 0xf4, 0xf8, 0x60, 0x44, 4 };
            M.LayerDataSize = 0x3c, M.LayerData = 0x40;
            M.GammaLights = true;   // its lit shaders use the colour maps as sampled (gamma-space lighting)
            return M;
        }
        XMaterial_t Material(uint64_t Address) const override { return GameModernWarfare::ReadXMaterial(Address); }

        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw && IwdZone::MaterialDrawn(M); }

        std::vector<std::string> MapModelZones() const override { return IwClassicAnimOwners::SharedZones(FastFilePath()); }

        // What each water material reflects, as one more texture of it (Iw3Water::Environment): the
        // reflection probe most of its triangles name (GfxSurface +0x15; GfxWorld +0xe4 the count, +0xe8
        // the probes, 0x10 each: an origin, the image at 0xc). Probe 0 is a plain red: none was baked
        void CompleteMapMaterials(Maps::MapScene& Scene) override
        {
            const int64_t World = Root("gfx_map");
            if (World < 0) return;
            const auto& Z = Image();
            const MapLayout M = Map();
            const int64_t Surfaces = Off(PointerAt(World + M.Surfaces)), Probes = Off(PointerAt(World + 0xe8));
            const uint32_t ProbeCount = At<uint32_t>(Z, World + 0xe4);
            if (Surfaces < 0 || Probes < 0) return;
            std::map<std::string, std::map<uint8_t, size_t>> Used;   // triangles by probe, by material
            for (uint32_t S = 0; S < At<uint32_t>(Z, World + M.SurfaceCount); S++)
            {
                const int64_t Sf = Surfaces + (int64_t)S * M.SurfaceSize, Mat = Off(PointerAt(Sf + M.SurfaceMaterial));
                if (Mat < 0) continue;
                std::string Name = AssetName(Kind::Material, Mat);
                Name.erase(0, Name.find_last_of('/') + 1);
                Used[Name][At<uint8_t>(Z, Sf + 0x15)] += At<uint16_t>(Z, Sf + 0xa);
            }
            for (auto& [Name, Mat] : Scene.Materials)
            {
                const auto It = Used.find(Name);
                if (!Iw3Water::Reflects(Mat.Techset) || It == Used.end()) continue;
                const uint8_t Probe = std::max_element(It->second.begin(), It->second.end(), [](const auto& A, const auto& B) { return A.second < B.second; })->first;
                const int64_t Img = Probe == 0 || Probe >= ProbeCount ? -1 : Off(PointerAt(Probes + (int64_t)Probe * 0x10 + 0xc));
                const std::vector<uint8_t> Dds = Img < 0 ? std::vector<uint8_t>() : ProbeDds(Img);
                const std::string Panorama = "reflection_probe" + std::to_string(Probe) + "_panorama";
                if (auto& Png = Scene.Images[Panorama].Png; Dds.empty() || (Png.empty() && !Maps::CubePanoramaPng(Dds.data(), Dds.size(), 0, Png)))
                {
                    Scene.Images.erase(Panorama);
                    Counter("map_water_reflections_unread")++;
                    continue;
                }
                Mat.Textures.push_back({ Iw3Water::Environment, Panorama });
                Counter("map_water_reflections")++;
            }
        }

        // A reflection probe (its loadDef: the size u16 at 2, D3DFMT_A8R8G8B8 at 8, the bytes from 0x10,
        // every mip of a face then the next face's) as a one-mip cube DDS of what its shaders make of it,
        // saturate(4 rgb a)
        std::vector<uint8_t> ProbeDds(int64_t Img) const
        {
            const auto& Z = Image();
            const int64_t Def = Off(PointerAt(Img + 4));
            if (Def < 0) return {};
            const uint32_t W = At<uint16_t>(Z, Def + 2), Bytes = At<uint32_t>(Z, Def + 0xc), Face = Bytes / 6;
            const uint64_t Top = (uint64_t)W * W * 4;
            if (W == 0 || W != At<uint16_t>(Z, Def + 4) || At<uint32_t>(Z, Def + 8) != 21 || Top > Face || Def + 0x10 + (int64_t)Bytes > (int64_t)Z.size()) return {};
            // the magic, then DDS_HEADER: size, flags, height, width, pitch, depth, mips, 11 reserved, the pixel
            // format (size, RGB + alpha, fourcc, bits, masks), caps, caps2 (a cube's six faces)
            uint32_t H[32] = { 0x20534444, 124, 0x100f, W, W, W * 4, 0, 1 };
            H[19] = 32, H[20] = 0x41, H[22] = 32, H[23] = 0xff0000, H[24] = 0xff00, H[25] = 0xff, H[26] = 0xff000000, H[27] = 0x1008, H[28] = 0xfe00;
            std::vector<uint8_t> Out(sizeof(H) + (size_t)Top * 6);
            std::memcpy(Out.data(), H, sizeof(H));
            for (uint32_t F = 0; F < 6; F++)
                for (uint32_t K = 0; K < Top; K += 4)
                {
                    const uint8_t* In = Z.data() + Def + 0x10 + (size_t)F * Face + K;
                    uint8_t* To = Out.data() + sizeof(H) + (size_t)F * Top + K;
                    for (int C = 0; C < 3; C++) To[C] = (uint8_t)(std::min)((4u * In[C] * In[3] + 127) / 255, 255u);
                    To[3] = 255;
                }
            return Out;
        }
        // clipMap_t (OAT's IW3 struct, the iw3 tables' col_map): World at War's records (dmaterial_t
        // 0x48, cbrush_t 0x50, cbrushside_t 0xc, cmodel_t 0x48), its fields from 0x58 on 8 bytes
        // nearer (no brush vertices): brushes u16 0x8c / 0x90, brush models 0x84 / 0x88
        Maps::ClipLayout ClipBrushes() const override
        {
            Maps::ClipLayout C;
            C.Info.MaterialCount = 0x18, C.Info.Materials = 0x1c, C.Info.BrushCount = 0x8c, C.Info.Brushes = 0x90;
            C.Info.LeafBrushNodeCount = 0x40, C.Info.LeafBrushNodes = 0x44;
            C.MaterialSize = 0x48, C.MaterialNameInline = true, C.MaterialSurface = 0x40, C.MaterialContents = 0x44;
            C.BrushSize = 0x50, C.BrushMins = 0, C.BrushContents = 0xc, C.BrushMaxs = 0x10, C.BrushSideCount = 0x1c, C.BrushSides = 0x20;
            C.AxialMaterial = 0x24;
            C.SideSize = 0xc, C.SidePlane = 0, C.SideMaterial = 4;
            C.ModelCount = 0x84, C.Models = 0x88, C.ModelSize = 0x48, C.ModelLeafBrushNode = 0x40, C.ModelAabbs = 0x1c;
            C.VertexCount = 0x58, C.Vertices = 0x5c, C.TriangleCount = 0x60, C.Triangles = 0x64;   // u16 vertex numbers
            // the triangles' materials: CollisionPartition 0xc (u8 triCount, firstTri 4), the AABB tree
            // (0x20: CoD4 keeps its material number and child count after the half size, 0x18 and 0x1a)
            C.PartitionCount = 0x74, C.Partitions = 0x78, C.PartitionSize = 0xc, C.AabbCount = 0x7c, C.Aabbs = 0x80;
            C.AabbMaterial = 0x18, C.AabbChildCount = 0x1a, C.AabbHalfSize = 0xc;
            return C;
        }

        // Loaded sounds: PCM in the zone, written as WAV through the live sound writer (the others,
        // whose header names a file of the archives, are written by the family's file export)
        void ExportLoadedSounds(const Context& C, Totals& T) override
        {
            auto& Kt = T.Kinds[Kind::Sound];
            // read here in the zone's order, decoded and written by the sink's pool
            ExportWriters::SoundSink Sink;
            const std::string Extension = ExportWriters::SoundExtension(Sink.Format());
            const std::string Dir = C.KindDir(Kind::Sound);
            std::vector<int64_t> Found;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "loaded_sound")) Found.push_back(I.Pos);
            for (size_t N = 0; N < Found.size(); N++)
            {
                const int64_t Pos = Found[N];
                const std::string Full = AssetName(Kind::Sound, Pos);
                if (!C.Advance(N, Found.size(), Full)) break;
                // (picked by the zone's name, or by the file's, written without its folder: the list has both)
                if (Full.empty() || (!C.Wants(Kind::Sound, Full) && !(C.Only && C.Wants(Kind::Sound, ExportNaming::SafeFileName(fs::path(Full).stem().string()))))) continue;
                const uint32_t Size = At<uint32_t>(Image(), Pos + SoundSize);
                const uint64_t Data = PointerAt(Pos + SoundData);
                if (Size == 0 || !Live().Contains(Data)) continue;   // a file of the archives
                Kt.Seen++;
                const uint32_t Format = At<uint32_t>(Image(), Pos + SoundFormat), Bits = At<uint32_t>(Image(), Pos + SoundBits);
                if (Format != 1 || Bits != 16)
                {
                    // not 16-bit PCM (an ADPCM sound): written behind a PCM header it would be noise
                    Counter("sounds_not_pcm")++;
                    Sink.Locked([&] { T.Fail(Name(), Kind::Sound, Full, std::format("format {}, {} bits", Format, Bits)); });
                    continue;
                }
                CoDSound_t Sound;
                Sound.AssetName = ExportNaming::SafeFileName(fs::path(Full).stem().string());
                Sound.FullPath = ExportNaming::SafeSubPath(fs::path(Full).parent_path()).string();
                Sound.AssetPointer = Data;
                Sound.AssetSize = Size;
                Sound.FrameRate = At<uint32_t>(Image(), Pos + SoundRate);
                Sound.ChannelsCount = At<uint32_t>(Image(), Pos + SoundChannels);
                Sound.FrameCount = At<uint32_t>(Image(), Pos + SoundSamples);
                Sound.IsFileEntry = false;
                Sound.DataType = SoundDataTypes::WAV_NeedsHeader;
                if (C.OnSoundHeader && TellWavNeedsHeader(C, T, Sound, fs::path(Dir) / (Sound.AssetName + Extension))) continue;
                Sink.Export(CoDAssets::Game, Sound, Dir, Extension, SoundExported(T, Full));
            }
            Sink.Finish();
        }

    private:
        OatWeapons::Source Weapons;
    };

    class Cod4Game final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "cod4"; }
        const char* Title() const override { return "Call of Duty 4: Modern Warfare"; }
        const char* Engine() const override { return "IW3"; }
        std::vector<std::string> Aliases() const override { return { "iw3" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<Cod4Zone>(std::string(), std::string()); }
        // multiplayer maps by MPUI_ (mp_crossfire "Crossfire"), the campaign by MENU_SP_
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "localized_code_post_gfx_mp", "code_post_gfx" },
                                             { { "mp_*", { "MPUI_{REST}" } }, { "*", { "MENU_SP_{NAME}" } } } };
            return &Naming;
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the loaded sounds in the
        // zone, the streamed ones in the .iwd archives, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const ExportOptions& Options, std::string& Error) const override
        {
            auto Zone = std::make_unique<Cod4Zone>(Path, Iw3Family::InstallOf(Path, Options.Install));
            Zone->OpenedBy(this, Options);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }

        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }

        // the anims' weapons, player types and characters (IwClassicAnimOwners.h)
        std::vector<std::string> AnimOwnerDocuments() const override { return IwClassicAnimOwners::Documents(); }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            IwClassicAnimOwners::Fill(*this, Options, Zones, Out);
        }
    };

    const Cod4Game Game;
    const DiskGame::Registration Registered(Game);
}
