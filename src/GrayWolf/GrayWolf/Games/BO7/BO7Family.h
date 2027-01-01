#pragma once

// The titles on Black Ops 7's engine (Black Ops 7, Modern Warfare 4): one zone class reads them all
// (Games/BO7/DiskGame.cpp, its readers in GameBlackOps7.cpp), each game giving what differs: its
// profile and folder, and the offsets its loaders moved (a Spec). A game on this engine is a Spec
// and a Game; the zone class never names a title.

#include "DiskGame.h"
#include "ZonekitZone.h"
#include "Games/IW/IwLevelNames.h"
#include "Games/IW/IwCamoBook.h"
#include "Games/IW/IwCamoLayers.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwHeadList.h"
#include "Games/IW/IwSplines.h"
#include "Games/IW/IwTerrain.h"
#include "Games/IW/IwWeaponStats.h"
#include "Games/Common/BakedPages.h"
#include "Games/BO7/GameBlackOps7.h"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Techsets
{
    struct Format;
}
namespace Vfx
{
    struct Layout;
}

namespace BO7Family
{
    // a struct dumps kind's type (ZonekitZone::ExportsStructDumps): its name field, its fields
    // proven so far, the field holding its 63-bit name hash
    struct DumpType
    {
        std::string Type;
        int64_t NameAt = -1;
        std::map<std::string, ZonekitZone::DumpField> Fields = {};
        int64_t IdAt = 0;
    };

    struct Spec
    {
        // the game: --game, its title, GameModule engine, the live readers' engine (LiveGames)
        const char *Id = "", *Title = "", *Engine = "", *LiveGame = "";
        const char* Profile = "";             // the zonekit profile
        const char* Folder = "";              // its folder in Call of Duty HQ (cod25)
        const char* Exe = nullptr;            // its exe, whose build names its published string cipher table
        const char* PartlyTested = nullptr;   // IDiskGame::PartlyTested: tested on part of the game only
        std::vector<const char*> NamePackages;   // the package index's name files, first wins
        std::string IndexSuffix = "+parts1+skins";   // IndexKey's: the parts the index lists (+skins: the skins' bodies)
        // the zones the game loads before a level (code, global, the mode's ingame zones; their
        // techsets_ zones are added) and those holding the mode's anim sets and characters; empty:
        // Black Ops 7's (multiplayer, or zombies for a zm_ level)
        std::vector<std::string> LevelZones, AnimZones;

        // material: its fields (Black Ops 7's 0x78; GameBlackOps7.h)
        BO7MaterialLayout Material;
        // camo: its image slots' end (from 8, 8 bytes each) and its other assets' pointers (Black Ops
        // 7's: images to 0x120, its materialanimation at 0x128); its layers (nullptr: not proven)
        int64_t CamoImagesTo = 0x128;
        std::vector<std::pair<std::string, int64_t>> CamoAssets = { { "materialanimation", 0x128 } };
        const IwCamoLayers::Layout& (*CamoLayers)() = &IwCamoLayers::BlackOps7;
        IwCamoLook::Slots CamoSlots;   // how its weapons' materials take a camo
        // movie (Black Ops 7's 0xb0): its film and a second encoding, each {flags 0, its stream's pointer 8} at
        // 0x10 and 0x28, the stream (0x18) {keys 0, u32 count 8, a piece's u32 size 0xc, the file's u64 size 0x10}
        MovieLayout Movies = { "movie", { { 0x18, 0, 8, 0xc, 0x10, true }, { 0x30, 0, 8, 0xc, 0x10, true } } };
        // character: its body, head and archetype script strings (Black Ops 7's 0xe8: 0x68, 0x70, 0x88)
        std::array<int64_t, 3> CharacterStrings = { 0x68, 0x70, 0x88 };
        // operator skin: its type and its (body, head) xmodel hashes, the game's and the front end's
        // (Black Ops 7's 0xc8 and Modern Warfare 4's 0xd8, in global: body 0x40, head 0x30, front end
        // 0x48, 0x38; arms 0x50). Where a body held alone in its zone (mp_bd_*) finds its head
        // (mp_hd_*): the install index lists the bodies each zone's skins dress (IndexSuffix)
        const char* SkinType = "operatorskin";
        std::vector<std::pair<int64_t, int64_t>> SkinModels = { { 0x40, 0x30 }, { 0x48, 0x38 } };
        // soundbank: aliases, u32 count, alias size, its hash, entries, u16 count, entry size, its sndasset
        std::array<int64_t, 8> SoundLinks{};
        std::shared_ptr<const Techsets::Format> (*Techsets)() = nullptr;   // nullptr: no techsets kind
        const Vfx::Layout& (*VfxLayout)() = nullptr;                        // particlesystem
        // script bundle value codes read otherwise than Black Ops 7's (ScriptBundleLayout::Types)
        std::vector<std::pair<uint8_t, BundleValue>> BundleTypes;
        // the scriptable kind's types (scriptable, scriptablevariant), the weapons kind's
        std::vector<DumpType> Scriptables, Weapons;
        const IwWeaponStats::Layout* (*Stats)() = nullptr;                  // nullptr: no weapon stats kind
        // perk: its settings (a script bundle's key/value table) and the assets it names (the perks
        // kind, Games/BO7/Perks.h); Black Ops 7's perk (0x60, 0x387e940): the table at 8, an
        // impulsemotion at 0x40
        int64_t PerkTable = 8;
        std::vector<std::pair<std::string, int64_t>> PerkAssets = { { "impulsemotion", 0x40 } };

        // ---- the level
        // gfx_map_trzone (0x190): its index i32, its draw data's inline struct (position data size
        // u32 0, its pointer 0x18, the u16 indices 0x20, the 32-byte packed tables 0x28, the packed
        // indices 0x30)
        int64_t TzIndex = 0x14, TzDraw = 0x18;
        // its lightmap record and its models' light boxes' (pointers; TzLightmap 0: not looked for), as Light lays them out
        int64_t TzLightmap = 0x58, TzBoxes = 0xa0;
        const BakedPages::Layout* Light = &BakedPages::BlackOps7;
        bool MapLook = false;        // its map's look read (Games/BO7/LevelLook.h): Black Ops 7 only, checked on no other
        float LightUnit = 1000.0f;   // what a baked light of 1 is, cd/m^2 (inferred from the maps' medians: Modern Warfare 4's 1)
        // map_ents: the spawn points' u32 count and pointer (-1: none there), the scriptable
        // instances' count and records (0x60 each)
        int64_t SpawnCount = 0x38, Spawns = 0x40, ScriptableCount = 0x318, ScriptableRecords = 0x388;
        // map_spawn_points: where its spawn list is (u16 count, the records' pointer 8 bytes on; -1: no
        // such asset read)
        int64_t SpawnPoints = -1;
        // scriptable: its size, its models' u32 count and xmodel pointer list
        int64_t ScriptableSize = 0xd8, ScriptableModelCount = 0xb4, ScriptableModels = 0xb8;
        const IwSplines::Layout* Splines = &IwSplines::BlackOps7();
        const IwTerrain::Layout* Terrain = &IwTerrain::BlackOps7;          // nullptr: no terrain read
        // the collision (Games/Common/HavokTagfile.h): col_map's shape list tagfile (pointer, u32
        // size), each collisiontile's tagfiles (pointer, u32 size: the mesh, the compound)
        int64_t ClipShapeList = 0x18, ClipShapeListSize = 0xd8;
        std::array<std::pair<int64_t, int64_t>, 2> TileShapes = { { { 0x28, 0x4c }, { 0x30, 0x50 } } };

        // ---- zones held in packages (Games/BO7/PackedZones.cpp): the packages whose objects are
        // whole fast files (relative to the HQ root, '*' wildcards, first match first), and the zones
        // whose streaminginfo names them (Folder's, file names without extension, '?' and '*'); none:
        // every zone is a .ff (Black Ops 7)
        std::vector<std::string> PackedPackages, PackedNamers;
    };

    // A zone held as an object of one of a Spec's PackedPackages (PackedZones.h), as the install lists it
    struct PackedZone
    {
        std::string Package;   // the .xpak, relative to the install listed
        uint64_t Key = 0;      // its object
        std::string Name;      // from the streaminginfo naming it, else zone_<key>
        std::string Listed() const;   // <package>\<name>.ff
    };
    struct PackedZoneList
    {
        std::vector<PackedZone> Zones;   // by package (PackedPackages' order), then name
        // lower-case listed name (backslashes), lower-case name alone (its first package's): Zones' index
        std::unordered_map<std::string, size_t> ByListed, ByName;
    };

    // The folder holding the title's (Folder: cod26) in Install: Install (Steam's Call of Duty HQ, or
    // a folder of one title), else the folder below it that holds one, _retail_ first (Battle.net)
    std::string HqRoot(const std::string& Install, const char* Folder);

    // A title on this engine: its zones opened by the family's zone class with its Spec
    class Game : public DiskGame::IDiskGame
    {
    public:
        // an asset named since the install index was built: the hash name it keeps (IwctxReaders)
        std::vector<std::string> IndexAliases(DiskGame::Kind K, const std::string& Name) const override
        {
            return IwctxReaders::HashedAliases(K, Name);
        }
        explicit Game(const Spec& S) : S(S) {}
        const char* Id() const override { return S.Id; }
        const char* Title() const override { return S.Title; }
        const char* Engine() const override { return S.Engine; }
        const LevelNaming* LevelNames() const override { return IwLevelNames::Presence<>(); }   // PRESENCE/<ZONE>
        const char* PartlyTested() const override { return S.PartlyTested; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override;
        // the large mips on the CDN (its *_cdn.xpak, *_cdn_stub.xpak: XSUBCache)
        bool ImagesFromCdn() const override { return true; }
        // an install holding its folder (Call of Duty HQ's root: cod25, cod26 and sp26 side by
        // side): that folder's zones only; any other folder: all of them
        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override;
        // a zone held in a package (PackedZones.h) by its listed name, or its name alone (the first
        // package's); any other as IDiskGame's
        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const DiskGame::ExportOptions& Options,
                          std::vector<std::string>& Out, std::string& Error) const override;
        // every listed zone but those only the game's CDN holds (PackedZones::ListedOnCdn): they
        // are downloaded when exported, never to be indexed
        bool IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                          std::string& Error) const override;
        // the model each of those zones is named after (mp_av_<model>_tr: Games/BO7/PackedZones.cpp)
        std::vector<DiskGame::CdnAsset> AssetsOnCdn(const std::string& Install, const DiskGame::ExportOptions& Options,
                                                    const std::set<std::string>& Models) const override;
        // a zone held in a package: the package's folder
        std::string InstallOfZone(const std::string& Zone) const override;
        // The zones the install holds in its packages (Spec::PackedPackages), named by the zones
        // Spec::PackedNamers says; kept beside the install index, read again when those files change
        std::shared_ptr<const PackedZoneList> PackedZones(const std::string& Install, const DiskGame::ExportOptions& Options) const;
        // its zones open on the index's workers: their decompression and walk share nothing, its
        // handlers and fixups run under the session lock, ResolveZones is serialized
        bool IndexInParallel() const override { return true; }
        // its sounds listed from the zones' own sndassets (SoundHeaders), beside the index
        bool SoundsBesideIndex() const override { return true; }
        // a zone's camos and films counted by its own asset list (IwHeadList)
        bool HeadCounts(const std::string& Path, std::map<DiskGame::Kind, size_t>& Out) const override
        {
            return IwHeadList::Counts(S.Profile, Path, IwHeadList::SideTypes("particlesystem"), Out);
        }
        // the zones holding camos (Black Ops 7: cod25\global_shared_mp 2 412 of 2 422, ww_global_shared_mp,
        // code_post_gfx), which an index of before them reads again (Modern Warfare 4 alike, and its global_stream_mp 30,
        // global_stream_cfwd_mp 3 of 379)
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override
        {
            if (K == DiskGame::Kind::Video) return IwctxReaders::MayHoldMovies(Zone);
            if (K == DiskGame::Kind::Fx) return IwctxReaders::MayHoldEffects(Zone);
            if (K != DiskGame::Kind::Camo) return true;
            const std::string S = ExportNaming::Lower(std::filesystem::path(Zone).stem().string());
            return S == "global" || S == "code_post_gfx" || S.ends_with("global_shared_mp") || S.rfind("global_stream", 0) == 0;
        }
        bool MayWearCamo(const std::string& Model) const override { return S.CamoLayers != nullptr && IwCamoBook::WeaponModel(Model); }
        // (its camos kept beside the index behind the GUI, IwCamoBook)
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return S.CamoLayers == nullptr || IwCamoBook::Kept(*this, Options); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            if (S.CamoLayers != nullptr) IwCamoBook::Keep(*this, Options, Step, Cancel);
        }
        const DiskGame::CipherSource* CipherStrings() const override;
        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override;
        std::vector<std::string> AnimOwnerDocuments() const override;
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override;
        // the char_heads and char_pieces settings (its zones' CharacterHeads, WornPieces)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads, DiskGame::CharacterPieces };
            return Own;
        }

    protected:
        const Spec& S;
    };
}
