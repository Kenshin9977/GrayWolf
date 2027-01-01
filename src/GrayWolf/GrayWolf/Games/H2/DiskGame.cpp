#include "stdafx.h"

// Modern Warfare 2 Campaign Remastered (H2): a RemasteredZone (Games/H1/RemasteredZone.h) with the
// h2 profile and h2-mod's struct layouts, its zones and packages names in a Battle.net storage
// (casc:<pattern> --install). graywolf-tools/docs/games/H2.md.

#include "CoDPackageCache.h"
#include "Siren.h"
#include "DiskGame.h"
#include "ExportNaming.h"
#include "GameModernWarfare2RM.h"
#include "GameReaders.h"
#include "PAKCache.h"

#include "Games/H1/RemasteredZone.h"
#include "Games/H2/EntityKeys.h"
#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IWSoundAliases.h"
#include "Games/IW/IwEffects.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwWeaponDefs.h"
#include "Games/IW/IwZoneAnimOwners.h"
#include "Games/Treyarch/TreyarchPackages.h"

#include <filesystem>
#include <map>

namespace fs = std::filesystem;

namespace
{
    // XModel (0x2b8): six 0x48 LOD records from 0x78, their count at 0x228, a LOD's surfaces at +0x30
    IWZone::LodLayout ModelLods()
    {
        IWZone::LodLayout L;
        L.Lods = 0x78, L.LodSize = 0x48, L.LodCount = 0x228, L.LodSurfs = 0x30;
        return L;
    }

    // GfxImage's name (0x68, MWR's)
    constexpr int64_t ImageNameAt = 0x60;

    // Material (0x270): image count at 0x12c, its slots at 0x140; a header (",name") is defined in
    // the level's techsets_<level> zone or a common one
    IWMaterialBooks::Layout MaterialLayout()
    {
        IWMaterialBooks::Layout L;
        L.Profile = "h2";
        L.ImageCount = 0x12c, L.Images = 0x140, L.ImageName = ImageNameAt;
        L.WithSlotsOnly = true;
        // MaterialInfo's atlas rows 0xa and columns 0xb
        L.AtlasRows = 0xa, L.AtlasCols = 0xb, L.Whole = &IwMaterial::CampaignRemastered;
        return L;
    }

    // The zones defining a zone's material headers, in the game's load order, beside its .ff:
    // pulled there from the install's storage when missing
    std::vector<fs::path> BookZones(const std::string& FastFilePath, const std::shared_ptr<CoDPackageCache>& Packages)
    {
        const fs::path Dir = fs::path(FastFilePath).parent_path();
        const std::string Zone = fs::path(FastFilePath).stem().string();
        std::vector<std::string> Names = { "techsets_" + Zone };
        if (Zone.rfind("patch_", 0) == 0) Names.insert(Names.end(), { "techsets_" + Zone.substr(6), Zone.substr(6) });
        Names.insert(Names.end(), { "techsets_common", "patch_common", "common" });
        std::vector<fs::path> Out;
        std::error_code Ec;
        for (const auto& N : Names)
        {
            if (N == Zone) continue;
            const fs::path P = Dir / (N + ".ff");
            if (!fs::exists(P, Ec) && Packages != nullptr)
            {
                std::string Error;
                TreyarchPackages::ExtractFastFiles(Packages.get(), N + ".ff", Dir.string(), Error, ".fd");
            }
            if (fs::exists(P, Ec)) Out.push_back(P);
        }
        return Out;
    }

    // The weapon fields (IwWeaponDefs.h): the WeaponDef (0xf08) at h2-mod's offsets, its enums
    // h2-mod's (no exe to read them from)
    const IwWeaponDefs::Layout& WeaponLayout()
    {
        static const IwWeaponDefs::Layout L = [] {
            IwWeaponDefs::Layout L;
            L.Name = 0, L.Display = 8;
            L.Types = { "none", "bullet", "grenade", "projectile", "riotshield", "energy" };
            L.Classes = { "none", "rifle", "sniper", "mg", "smg", "spread", "pistol", "rocketlauncher", "turret", "throwingknife",
                          "non-player", "item", "cone", "beam", "shield", "hover", "cloak", "ping", "repulsor", "adrenaline",
                          "health", "mute", "underwater", "ball" };
            L.FireTypes = { "Full Auto", "Single Shot", "2-Round Burst", "3-Round Burst", "4-Round Burst", "Double Barrel" };
            constexpr int64_t Timers = 0x710;   // stateTimers (StateTimers, 0x12c, MWR's)
            L.Fields = { { "weaponType", 0x5cc }, { "weaponClass", 0x5d0 }, { "fireType", 0x5e4 }, { "startAmmo", 0x6d4 }, { "maxAmmo", 0x6e8 },
                         { "clipSize", 0x6f0 }, { "shotCount", 0x6f4 }, { "damage", 0x700 }, { "meleeDamage", 0x708 },
                         { "fireTime", Timers + 0x10 }, { "reloadTime", Timers + 0x34 }, { "reloadEmptyTime", Timers + 0x3c },
                         { "reloadAddTime", Timers + 0x40 }, { "reloadEmptyAddTime", Timers + 0x44 }, { "reloadStartTime", Timers + 0x48 },
                         { "reloadEndTime", Timers + 0x50 }, { "dropTime", Timers + 0x6c }, { "raiseTime", Timers + 0x70 },
                         { "quickRaiseTime", Timers + 0x80 }, { "firstRaiseTime", Timers + 0x84 }, { "sprintOutTime", Timers + 0x9c },
                         { "adsTransInTime", 0xa70 }, { "adsTransOutTime", 0xa78 },
                         { "explosionRadius", 0xb4c }, { "explosionRadiusMin", 0xb50 }, { "explosionInnerDamage", 0xb54 },
                         { "explosionOuterDamage", 0xb58 }, { "projectileSpeed", 0xb68 },
                         { "minDamage", 0xd84 }, { "maxDamageRange", 0xd90 }, { "minDamageRange", 0xd94 }, { "locationDamageMultipliers", 0x500 } };
            L.Notes = IwWeaponDefs::GameNotes("MW2 Campaign Remastered", "french/fra_patch_code_post_gfx", "common",
                                              "the WeaponDef (the weapon asset itself) at the offsets of h2-mod's assets.hpp",
                                              "no exe to check them on: MWR's fields where h2-mod puts them");
            L.Notes.Source += "minDamage is the i32 h2-mod calls midDamage (0xd84), the one MWR's game reads as its minimum.\n";
            return L;
        }();
        return L;
    }

    // The anim owners (IwZoneAnimOwners.h): the view model, the first of the models at 0x28, the
    // hands at 0x30 (h2-mod's WeaponDef); a campaign: the level's AI and the common zones
    const IwZoneAnimOwners::Layout& AnimOwnerLayout()
    {
        static const IwZoneAnimOwners::Layout L = [] {
            IwZoneAnimOwners::Layout L;
            L.Gun = { 0x28, 0 }, L.Hands = { 0x30 };
            L.PlayerTrees = {};
            L.SharedSp = { "patch_common", "common" };
            L.LevelTrees = { "generic_human" };
            return L;
        }();
        return L;
    }

    // snd_alias_t (0x100, h2-mod): MWR's with an hpfCurve at 0xb0, allowDoppler at 0xec
    // By the exe's setter, a field by its column's name: 0x4f4d01 sets flags bit 7 for "2d",
    // the other fields where MWR has them (0x4f4a18..0x4f4d9d); probability 0x78 is the variant's weight
    IWSoundAliases::Layout AliasLayout()
    {
        IWSoundAliases::Layout L;
        L.ListCount = 0x18, L.ListCountBytes = 1, L.Size = 0x100;
        L.Subtitle = 8, L.Secondary = 0x10, L.SoundFile = 0x20, L.VolMin = 0x44, L.VolMax = 0x48, L.PitchMin = 0x50, L.PitchMax = 0x54;
        L.DistMin = 0x58, L.DistMax = 0x5c, L.Flags = 0x64, L.Is2DBit = 7, L.CenterPercentage = 0x90;
        L.StartDelay = 0x94, L.EnvelopMin = 0xa0, L.EnvelopMax = 0xa4, L.AllowDoppler = 0xec;
        L.Priority = 0x37, L.Poly = 0x30, L.PolyUnlimited = 174, L.PlaybackPercentage = 0x74, L.PlaybackPercentageBytes = 1;
        L.PrimedLoaded = 8;
        return L;
    }

    // The level (h2-mod's GfxWorld 0xb50, ComWorld, clipMap_t): the offsets MWR's Level has, moved
    IWZone::MapLayout Level()
    {
        IWZone::MapLayout M;
        M.VertexCount = 0x140, M.Vertices = 0x148, M.IndexCount = 0x180, M.Indices = 0x188;
        M.LayerDataSize = 0x160, M.LayerData = 0x168;
        M.BrushCount = 0x5f8, M.Brushes = 0x600, M.BrushSize = 96, M.BrushFirstSurface = 84, M.BrushSurfaceCount = 88;
        // GfxStaticModelDrawInst (0x50): the model at 0, the placement at 8
        M.SModelCount = 0x758, M.Surfaces = 0x9f8, M.SModels = 0xa08, M.SModelSize = 0x50, M.SModelModel = 0, M.SModelPlacement = 8;
        M.SurfaceTris = 18, M.SurfaceBaseIndex = 20;
        M.SortedSurfaces = 0x9f8 - 0x10;
        M.Clip = "col_map_mp", M.DynSize = 0x88;
        M.Lights.Size = 0xa0, M.Lights.Color = 8, M.Lights.Dir = 0x20, M.Lights.Origin = 0x38, M.Lights.Radius = 0x5c, M.Lights.CosHalfFov = 0x60, M.Lights.Shadow = 1;
        M.Lights.Unit = Maps::CandelaAtOneInch;
        M.Baked.Count = 0xc0 + 0x38, M.Baked.Pages = 0xc0 + 0x40, M.Baked.EnvCount = 0x18, M.Baked.Envs = 0x20;   // Games/IW/IwBaked.h
        M.Baked.InverseSquare = true, M.Baked.LightExponent = 3;
        M.LightGrid.Grid = 0x1c0, M.LightGrid.Flags = 0x3e, M.LightGrid.Light = 0x758 + 0x2c8;   // Games/IW/IwLightGrid.h
        M.MaterialConstants = 0x148, M.MaterialConstantCount = 0x12d;
        M.ImageNameAt = ImageNameAt;
        // the entity string's keys by token id (gsc-tool's h2_token.cpp; 170 classname, 1050 sundirection)
        M.EntityKeys = H2Keys::EntityKeys;
        M.ClipBrushes = IWZone::AwClipBrushes(), M.Triggers = 0x18;
        return M;
    }

    const RemasteredZone::Title& H2()
    {
        static const RemasteredZone::Title G = [] {
            RemasteredZone::Title G;
            G.Profile = "h2", G.Live = "H2";
            G.Lods = ModelLods();
            // a composite (numCompositeModels u8 at 0xd, compositeModels at 0x2a8: XModel pointers):
            // the weapons' view and world models
            G.CompositeCount = 0xd, G.CompositeList = 0x2a8, G.IndexSuffix = "_composites1+parts1";
            // (dc_whitehouse's h1_food_fruit_lemon_chunk1: its one LOD names common's xmodelsurfs)
            G.MeshesElsewhere = true;
            G.Materials = MaterialLayout();
            G.ScriptVm = Scripts::GscToolBin("h2");
            G.Weapons = &WeaponLayout(), G.AnimOwners = &AnimOwnerLayout();
            // Material's techniqueSet at 0x138
            G.Effects = &IwEffects::ModernWarfare2CampaignRemastered(), G.ReadMaterial = GameModernWarfare2RM::ReadXMaterial, G.TechsetAt = 0x138;
            G.Aliases = AliasLayout(), G.AliasEntrySize = GameModernWarfare2RM::AliasEntrySize;
            G.Level = Level();
            G.ImagesElsewhere = []() -> GameReaders::ImagesElsewhereFn& { return GameModernWarfare2RM::ImagesElsewhere; };
            return G;
        }();
        return G;
    }

    class CampaignRemasteredGame final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "mw2cr"; }
        const char* Title() const override { return "Call of Duty: Modern Warfare 2 Campaign Remastered"; }
        const char* Engine() const override { return "H2"; }
        std::vector<std::string> Aliases() const override { return { "h2" }; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override
        {
            return std::make_unique<RemasteredZone>(H2(), std::string(), std::string(), [] { return std::vector<fs::path>(); }, RemasteredZone::Install{});
        }
        // the patch's strings, the language's own (fra_patch_) after the install's: a level by its
        // rich presence (PRESENCE_SP_)
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming{ { "patch_code_post_gfx", "???_patch_code_post_gfx" },
                                             { { "*", { "PRESENCE_SP_{NAME}", "LUA_MENU_MAPNAME_{NAME}" } } } };
            return &Naming;
        }

        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }
        // the anims' weapons, trees and animclasses (IwZoneAnimOwners.h)
        std::vector<std::string> AnimOwnerDocuments() const override { return IwZoneAnimOwners::Patterns(); }
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            IwZoneAnimOwners::Fill(*this, AnimOwnerLayout(), Options, Zones, Out);
        }

        // a .ff, a folder of them, or casc:<pattern> pulled from the install (--install)
        bool Zones(const std::string& Input, const DiskGame::ExportOptions& Options, std::vector<std::string>& Out,
                   std::string& Error) const override
        {
            if (Input.rfind("casc:", 0) != 0) return IDiskGame::Zones(Input, Options, Out, Error);
            const auto P = Packages(Options.Install);
            if (P == nullptr)
            {
                Error = Options.Install.empty() ? "casc: zones need --install" : "could not open the storage of " + Options.Install;
                return false;
            }
            Out = TreyarchPackages::ExtractFastFiles(P.get(), Input.substr(5), FastFileDir(Options), Error, ".fd");
            if (Out.empty()) Error = "no fast file matches " + Input + " " + Error;
            return !Out.empty();
        }
        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            if (const auto P = Packages(Install)) Names = TreyarchPackages::ListFastFiles(P.get());
            if (Names.empty()) Error = "no fast file in " + Install;
            return !Names.empty();
        }
        bool IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                          std::string& Error) const override
        {
            return ListZones(Install, Options, Names, Error);
        }
        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const DiskGame::ExportOptions& Options,
                          std::vector<std::string>& Out, std::string& Error) const override
        {
            return TreyarchPackages::ExtractZones(Packages(Install).get(), Install, Names, FastFileDir(Options), Out, Error, ".fd");
        }

        // its zones open on the index's workers: before its session a zone only decompresses and
        // is walked; its weights and its sounds' dry run hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override { return K != DiskGame::Kind::Fx || IwctxReaders::MayHoldEffects(Zone); }
        // its fast files and packages are LZ4: no Oodle, none looked for in its install
        bool OodleFromInstall() const override { return false; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override
        {
            // the storage the image and sound packages are read from (--install; none: the
            // zone's own pixels and sounds only)
            auto P = Packages(Options.Install);
            if (!Options.Install.empty() && P == nullptr)
            {
                Error = "could not open the storage of " + Options.Install;
                return nullptr;
            }
            const fs::path Books = fs::path(FastFileDir(Options)) / "material_books";
            auto Zone = std::make_unique<RemasteredZone>(H2(), Path, Books.string(), [Path, P] { return BookZones(Path, P); },
                                                         RemasteredZone::Install{ Options.Install, P });
            Zone->SetInstall(this, Options, Options.Install);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }

    private:
        static std::string FastFileDir(const DiskGame::ExportOptions& Options)
        {
            return !Options.Cache.empty() ? Options.Cache : (fs::temp_directory_path() / "greyhound_mw2cr").string();
        }
        // the install's Battle.net storage, nullptr when it does not open
        static std::shared_ptr<CoDPackageCache> Packages(const std::string& Install)
        {
            if (Install.empty()) return nullptr;
            Siren::NeverSearch(fs::path(Install).wstring());   // before its cache adds the install (OodleFromInstall)
            return TreyarchPackages::Open<PAKCache>(Install);
        }
    };

    const CampaignRemasteredGame Game;
    const DiskGame::Registration Registered(Game);
}
