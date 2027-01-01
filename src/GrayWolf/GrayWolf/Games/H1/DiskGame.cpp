#include "stdafx.h"

// Modern Warfare Remastered (H1) on the disk template: a RemasteredZone (RemasteredZone.h) with the h1\r
// profile, served to the live MWR readers (GameModernWarfareRM.cpp): its layouts, and the install\r
// folder its .pak files are in.

#include "CoDAssets.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "ExportWriters.h"
#include "GameModernWarfareRM.h"
#include "GameReaders.h"
#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IWSoundAliases.h"
#include "Games/IW/IWZone.h"
#include "Games/IW/IwEffects.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwWeaponDefs.h"
#include "Games/IW/IwZoneAnimOwners.h"
#include "Games/H1/EntityKeys.h"
#include "Games/H1/RemasteredZone.h"

#include <filesystem>
#include <format>
#include <map>
#include <set>

namespace fs = std::filesystem;

namespace
{
    // XModel (0x2a8, MWRXModel): six 0x40 LOD records from 0x80, the LOD count at 0x200, a LOD's
    // surfaces at +0x30
    IWZone::LodLayout ModelLods()
    {
        IWZone::LodLayout L;
        L.Lods = 0x80, L.LodSize = 0x40, L.LodCount = 0x200, L.LodSurfs = 0x30;
        return L;
    }

    // GfxImage's name (0x68: RemasteredZone.cpp)
    constexpr int64_t ImageNameAt = 0x60;

    // The install folder: a localized zone (french/fra_*.ff) reads the root's image paks, and the
    // sound reader finds its language folder from there.
    fs::path InstallRoot(const std::string& FastFilePath)
    {
        return IWMaterialBooks::InstallDir(FastFilePath, "imagefile1.pak");
    }

    // Material (0x250): name at 0, image count at 0x120, its slots at 0x130. A level's models and
    // the cosmetic zones name their materials by header only (",name", no slot): the material is
    // defined in the level's techsets_<level> zone or a common one.
    IWMaterialBooks::Layout MaterialLayout()
    {
        IWMaterialBooks::Layout L;
        L.Profile = "h1";
        L.ImageCount = 0x120, L.Images = 0x130, L.ImageName = ImageNameAt;
        L.WithSlotsOnly = true;
        // MaterialInfo's atlas rows 0xa and columns 0xb
        L.AtlasRows = 0xa, L.AtlasCols = 0xb, L.Whole = &IwMaterial::Remastered;
        return L;
    }

    // Where a zone's material headers are defined, in the order the game loads them: the level's
    // techsets zone, then the mode's common zones (MP: *_mp).
    std::vector<fs::path> BookZones(const std::string& FastFilePath)
    {
        const fs::path Dir = fs::path(FastFilePath).parent_path();
        const std::string Zone = fs::path(FastFilePath).stem().string();
        const bool Mp = Zone.rfind("mp_", 0) == 0 || Zone.find("_mp") != std::string::npos;
        std::vector<std::string> Names = { "techsets_" + Zone };
        // a level's patch zone (patch_<level>) takes its materials from the level's
        if (Zone.rfind("patch_", 0) == 0) Names.insert(Names.end(), { "techsets_" + Zone.substr(6), Zone.substr(6) });
        if (Mp) Names.insert(Names.end(), { "techsets_common_mp", "patch_common_mp", "common_mp", "techsets_common_core_mp", "common_core_mp" });
        else Names.insert(Names.end(), { "techsets_common", "patch_common", "common" });
        std::vector<fs::path> Out;
        std::error_code Ec;
        for (const auto& N : Names)
            if (N != Zone && fs::exists(Dir / (N + ".ff"), Ec)) Out.push_back(Dir / (N + ".ff"));
        return Out;
    }

    // The weapon fields (IwWeaponDefs.h): the weapon asset is the WeaponDef itself (0xe20), at x64-zt's
    // H1 structs.hpp offsets (zonetool rebuilds these zones), checked on common_mp's weapons (README).
    // weapType, weapClass, fireType and the hit locations are named by the exe's tables (h1_mp64_flat
    // RVAs: 0x10b2460 entries 0, 6 and 37; 0x10b5370).
    const IwWeaponDefs::Layout& WeaponLayout()
    {
        static const IwWeaponDefs::Layout L = [] {
            IwWeaponDefs::Layout L;
            L.Name = 0, L.Display = 8;
            L.Types = { "none", "bullet", "grenade", "projectile", "riotshield", "energy" };
            L.Classes = { "rifle", "sniper", "mg", "smg", "spread", "pistol", "grenade", "rocketlauncher",
                          "turret", "throwingknife", "non-player", "item", "cone", "beam", "shield", "hover",
                          "cloak", "ping", "repulsor", "adrenaline", "health", "mute", "underwater", "ball" };
            L.FireTypes = { "Full Auto", "Single Shot", "2-Round Burst", "3-Round Burst", "4-Round Burst", "5-Round Burst", "Double Barrel" };
            constexpr int64_t Timers = 0x668;   // stateTimers (StateTimers, 0x12c)
            L.Fields = { { "weaponType", 0x53c }, { "weaponClass", 0x540 }, { "fireType", 0x554 }, { "startAmmo", 0x62c }, { "maxAmmo", 0x640 },
                         { "clipSize", 0x648 }, { "shotCount", 0x64c }, { "damage", 0x658 }, { "meleeDamage", 0x660 },
                         { "fireTime", Timers + 0x10 }, { "reloadTime", Timers + 0x34 }, { "reloadEmptyTime", Timers + 0x3c },
                         { "reloadAddTime", Timers + 0x40 }, { "reloadEmptyAddTime", Timers + 0x44 }, { "reloadStartTime", Timers + 0x48 },
                         { "reloadEndTime", Timers + 0x50 }, { "dropTime", Timers + 0x6c }, { "raiseTime", Timers + 0x70 },
                         { "quickRaiseTime", Timers + 0x80 }, { "firstRaiseTime", Timers + 0x84 }, { "sprintOutTime", Timers + 0x9c },
                         { "adsTransInTime", 0x9a0 }, { "adsTransOutTime", 0x9a8 },
                         { "explosionRadius", 0xa7c }, { "explosionRadiusMin", 0xa80 }, { "explosionInnerDamage", 0xa84 },
                         { "explosionOuterDamage", 0xa88 }, { "projectileSpeed", 0xa98 },
                         { "minDamage", 0xca4 }, { "maxDamageRange", 0xcb0 }, { "minDamageRange", 0xcb4 }, { "locationDamageMultipliers", 0x470 } };
            L.Notes = IwWeaponDefs::GameNotes("MW Remastered", "french/fra_code_post_gfx_mp", "common_mp",
                                              "the WeaponDef (the weapon asset itself) at the offsets of x64-zt's H1 structs.hpp",
                                              "M4 857 rpm, 30 rounds, 30-20 damage; AK-47 706 rpm, 40-30; MP5 800 rpm; M1014 8 pellets");
            L.Notes.Source += "The damage falls linearly from damage (0x658) at maxDamageRange (0xcb0) to minDamage at\n"
                              "minDamageRange (0xcb4) (h1_mp64_flat 0x2e5c50, through the getters 0x2e19c0 and 0x2e17d0 that take\n"
                              "a field's offset); that minDamage is the i32 at 0xca4, the one x64-zt calls midDamage (its 0xca0 is\n"
                              "read but not used there).\n";
            return L;
        }();
        return L;
    }

    // The anim owners (IwZoneAnimOwners.h): the weapon's view model, the first of its models array at
    // 0x18, its hands at 0x20 (the weapons' struct dumps); the multiplayer body and head, a player's of
    // the install (mp_shirt_003_tr, mp_head_003_tr: the Marines' SMG body and head); the zones a
    // zone loads with it
    const IwZoneAnimOwners::Layout& AnimOwnerLayout()
    {
        static const IwZoneAnimOwners::Layout L = [] {
            IwZoneAnimOwners::Layout L;
            L.Gun = { 0x18, 0 }, L.Hands = { 0x20 };
            L.Trees["multiplayer"] = { { "body_usmc_desert_smg_mp", "head_usmc_desert_smg_mp" },
                                       "the install's player zones mp_shirt_003_tr, mp_head_003_tr" };
            L.SharedMp = { "patch_common_mp", "common_mp", "patch_common_core_mp", "common_core_mp" };
            L.SharedSp = { "patch_common", "common" };
            L.LevelTrees = { "generic_human" };
            return L;
        }();
        return L;
    }

    // snd_alias_t (0xf8, zonetool's H1 Structs.hpp): subtitle 8, secondary 0x10, SoundFile 0x20,
    // volumes 0x44/0x48, pitches 0x50/0x54, distances 0x58/0x5c, flags 0x64 (looping 0, 2D 7),
    // center 0x90, start delay 0x94, envelope 0xa0/0xa4, allowDoppler 0xe4; the list's
    // count a byte at 0x18; a primed SoundFile's LoadedSound at 8
    // By the exe's setter, a field by its column's name: 0x441b71 sets flags bit 7 for "2d";
    // priority u8 0x37, poly i16 0x30 (174, every voice: no limit), playbackPercentage u8 0x74 (h1_mp64_ship, 0x441888..0x441c0d); probability 0x78 is the variant's weight
    IWSoundAliases::Layout AliasLayout()
    {
        IWSoundAliases::Layout L;
        L.ListCount = 0x18, L.ListCountBytes = 1, L.Size = 0xf8;
        L.Subtitle = 8, L.Secondary = 0x10, L.SoundFile = 0x20, L.VolMin = 0x44, L.VolMax = 0x48, L.PitchMin = 0x50, L.PitchMax = 0x54;
        L.DistMin = 0x58, L.DistMax = 0x5c, L.Flags = 0x64, L.Is2DBit = 7, L.CenterPercentage = 0x90;
        L.StartDelay = 0x94, L.EnvelopMin = 0xa0, L.EnvelopMax = 0xa4, L.AllowDoppler = 0xe4;
        L.Priority = 0x37, L.Poly = 0x30, L.PolyUnlimited = 174, L.PlaybackPercentage = 0x74, L.PlaybackPercentageBytes = 1;
        L.PrimedLoaded = 8;
        return L;
    }

    // The level (the h1 tables): GfxWorld (gfx_map, 0xb30) with GfxWorldDraw at 0xb0 and
    // GfxWorldDpvsStatic at 0x748 (surfaces at +0x298, static models 0x50 each at +0x2a8), 96-byte
    // brush models, surfaces whose indices tile the index array (triangle count 18, first index
    // 20); ComWorld's primary lights 0x90 each; col_map_mp's dynamic entities 0x88 each
    IWZone::MapLayout Level()
    {
        IWZone::MapLayout M;
        M.VertexCount = 0x130, M.Vertices = 0x138, M.IndexCount = 0x170, M.Indices = 0x178;
        // the layer block (Maps::NamedLayerUvs): mp_shipment's 324 ranges end its 2 296 820 bytes
        M.LayerDataSize = 0x150, M.LayerData = 0x158;
        M.BrushCount = 0x5e8, M.Brushes = 0x5f0, M.BrushSize = 96, M.BrushFirstSurface = 84, M.BrushSurfaceCount = 88;
        M.SModelCount = 0x748, M.Surfaces = 0x9e0, M.SModels = 0x9f0, M.SModelSize = 0x50;
        M.SortedSurfaces = 0x9e0 - 0x10;
        M.SurfaceTris = 18, M.SurfaceBaseIndex = 20;
        M.Clip = "col_map_mp", M.DynSize = 0x88;
        M.Lights.Size = 0x90, M.Lights.Color = 8, M.Lights.Dir = 20, M.Lights.Origin = 44, M.Lights.Radius = 80, M.Lights.CosHalfFov = 84, M.Lights.Shadow = 1;
        M.Lights.Unit = Maps::CandelaAtOneInch;
        M.Baked.Count = 0xb0 + 0x38, M.Baked.Pages = 0xb0 + 0x40, M.Baked.EnvCount = 0x18, M.Baked.Envs = 0x20;   // Games/IW/IwBaked.h
        M.Baked.InverseSquare = true, M.Baked.LightExponent = 3;
        M.LightGrid.Grid = 0x1b0, M.LightGrid.Flags = 0x42, M.LightGrid.Light = 0x748 + 0x2c0;   // Games/IW/IwLightGrid.h
        M.MaterialConstants = 0x138, M.MaterialConstantCount = 0x121;
        M.ImageNameAt = ImageNameAt;
        M.EntityKeys = H1Keys::EntityKeys;
        // Advanced Warfare's shapes, its partitions and AABB tree too (h1 f377c40 and f377e90, the
        // ClipInfo's readers); MapEnts' MapTriggers at 0x18
        M.ClipBrushes = IWZone::AwClipBrushes(), M.Triggers = 0x18;
        return M;
    }

    // Modern Warfare Remastered on RemasteredZone: its layouts and readers
    const RemasteredZone::Title& Mwr()
    {
        static const RemasteredZone::Title G = [] {
            RemasteredZone::Title G;
            G.Profile = "h1", G.Live = "H1";
            G.Lods = ModelLods();
            G.Materials = MaterialLayout();
            G.ScriptVm = Scripts::GscToolBin("h1");
            G.Weapons = &WeaponLayout(), G.AnimOwners = &AnimOwnerLayout();
            // the material and fx kinds: FxEffectDef 0x40, elements 0x140; Material's techniqueSet at
            // 0x128 (the h1 tables f36c7d0 and f375ba0, x64-zt's H1 structs.hpp)
            G.Effects = &IwEffects::ModernWarfareRemastered(), G.ReadMaterial = GameModernWarfareRM::ReadXMaterial, G.TechsetAt = 0x128;
            G.Aliases = AliasLayout(), G.AliasEntrySize = sizeof(MWRSoundAliasEntry);
            G.Level = Level();
            G.ImagesElsewhere = []() -> GameReaders::ImagesElsewhereFn& { return GameModernWarfareRM::ImagesElsewhere; };
            return G;
        }();
        return G;
    }

    std::unique_ptr<RemasteredZone> MakeZone(const std::string& Path, std::string BookDir)
    {
        return std::make_unique<RemasteredZone>(Mwr(), Path, std::move(BookDir), [Path] { return BookZones(Path); },
                                                RemasteredZone::Install{ InstallRoot(Path).string(), nullptr });
    }

    class MwrGame final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "mwr"; }
        const char* Title() const override { return "Call of Duty: Modern Warfare Remastered"; }
        const char* Engine() const override { return "H1"; }
        std::vector<std::string> Aliases() const override { return { "h1" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return MakeZone(std::string(), std::string()); }
        // the patch's strings, the language's own (fra_patch_) after the install's: multiplayer
        // maps by MPUI_ (mp_crash_snow "Winter Crash"), the campaign by its rich presence
        // PRESENCE_SP_ (ac130 "Death from Above")
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "patch_code_post_gfx", "patch_code_post_gfx_mp", "???_patch_code_post_gfx",
                                               "???_patch_code_post_gfx_mp" },
                                             { { "mp_*", { "MPUI_{REST}", "PRESENCE_{NAME}" } },
                                               { "*", { "PRESENCE_SP_{NAME}", "LUA_MENU_MAPNAME_{NAME}" } } } };
            return &Naming;
        }

        // the anims' weapons, trees and animclasses (IwZoneAnimOwners.h)
        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }
        std::vector<std::string> AnimOwnerDocuments() const override { return IwZoneAnimOwners::Patterns(); }
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            IwZoneAnimOwners::Fill(*this, AnimOwnerLayout(), Options, Zones, Out);
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the .pak files beside the
        // zone, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override { return K != DiskGame::Kind::Fx || IwctxReaders::MayHoldEffects(Zone); }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override
        {
            const fs::path Cache = Options.Cache.empty() ? fs::temp_directory_path() / "greyhound_mwr" : fs::path(Options.Cache);
            auto Zone = MakeZone(Path, (Cache / "material_books").string());
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }
    };

    const MwrGame Game;
    const DiskGame::Registration Registered(Game);
}
