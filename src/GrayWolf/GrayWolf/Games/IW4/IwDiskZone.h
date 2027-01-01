#pragma once

// Modern Warfare 2 and 3 on the disk template: a ZonekitZone with the iw4 or iw5 profile (the
// 64-bit rebuild) or iw4x86 / iw5x86 (the original 32-bit build), served to the readers of
// Games/IW4/Iw64Readers.h with that build's Layout. What is theirs: images either in the zone (a
// GfxImageLoadDef) or in the .iwd archives of the install's main folder, loaded sounds as PCM in
// the zone.

#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IWZone.h"
#include "Games/IW4/Iw64Readers.h"
#include "Games/OAT/OatWeapons.h"

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class IWDCache;

namespace Iw64
{
    struct GameInfo
    {
        const char* Id;         // --game
        const char* Title;
        const char* Engine;     // GameModule engine
        const char* Profile;    // zonekit profile
        const char* Live;       // its live game's engine (Games/<ENGINE>/LiveGame.cpp)
        const Layout* Readers;
        Scripts::Vm ScriptVm{};   // its scriptfiles' VM (MW3); MW2's scripts are source rawfiles
        const DiskGame::IDiskGame::LevelNaming* Levels = nullptr;   // its IDiskGame::LevelNames
        // the same title's original 32-bit build (its profile, live game and readers), which the
        // title's zones are read as when their content is 32-bit (IsOriginal); none: never
        const GameInfo* Original = nullptr;
    };

    // Whether the fast file holds a zone of the original 32-bit build: the rebuild kept the
    // container (the same 21-byte header) and the version, only the content widened. Told from the
    // zone's first bytes, the XAssetList after the XFile (Size: 0x28 MW2, 0x2c MW3): 16 bytes
    // {count, strings, count, assets} in the original, 32 with 8-byte pointers in the rebuild.
    bool IsOriginal(const std::string& FastFile, int64_t XFileSize);

    class IwDiskZone final : public IWZone
    {
    public:
        IwDiskZone(const std::string& Path, const GameInfo& G);
        // the string tables, the .arena rawfiles (the multiplayer map list), the GSC source and
        // animtrees, MW3's compiled scripts' strings (<name>.gscsource), the original builds' weapon
        // files (weapons/<name>, as OAT writes the rebuild's): Games/IwClassic/IwClassicAnimOwners.h
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override;
        // the character scripts' bodies and heads (MW2's GSC source, MW3's compiled characters' strings),
        // this zone's then its shared zones' (a multiplayer map's characters are common_mp's):
        // IwClassicAnimOwners::BodyHeads
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override;

    protected:
        const char* Profile() const override { return Game.Profile; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        std::vector<const char*> SoundTypes() const override { return { "sound", "loaded_sound" }; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get(Game.Live); }
        VirtualGameSession::Handlers Handlers() override { return { SlotString, DiskImage }; }
        // an asset pointer's back reference names the slot holding it (resolve_deref, 0xf3f60)
        bool DerefAssetPointers() const override { return true; }
        void Fixups() override;
        // the readers find the material a model's ",name" header stands for among this zone's
        // (Iw64::MaterialDefinedAt)
        void Served(bool On) override;
        // the models and animations, and the images this zone holds whole (pixels or .iwd name)
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override;
        // an image of the .iwd archives (its record alone in the zone): its .iwi's (Sizes::IwiWeight)
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override;
        // (+sounds2: every sound listed from its header, no cap: a zone the dry run stopped at its cap
        // listed them too)
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "|iw64 images 1+sounds2"; }
        // the level of a map zone (Games/IW4/IwMap.cpp): world, placements, entity models, lights, sky
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        // not the shadow casters (Iw4Family::ReadXMaterial: camera region none)
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }

    private:
        static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image);

        std::unique_ptr<XImageDDS> Decode(int64_t Pos, uint64_t& Key);
        std::unique_ptr<XImageDDS> Pixels(int64_t Pos, uint64_t& Key);
        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportStreamedSounds(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportSoundAliases(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportRawfiles(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportStringTables(const DiskGame::Context& C, DiskGame::Totals& T);
        // the n bytes a relocated pointer names, inflated when Packed (zlib) to Size
        bool Payload(uint64_t Pointer, uint32_t N, bool Packed, uint32_t Size, std::vector<uint8_t>& Out) const;
        // a rawfile's content, inflated
        bool RawfileBytes(int64_t Pos, std::vector<uint8_t>& Out) const;
        // the install's .iwd archives, indexed once per install (shared by every zone of a run)
        IWDCache* Packages() const;

        const GameInfo& Game;
        OatWeapons::Source Weapons;   // the weapon kinds, through OpenAssetTools
        // the materials this zone defines whole, by lower-case name: their offsets in the image
        std::unordered_map<std::string, int64_t> Materials;
        bool MaterialsRead = false;
        void ReadMaterials();
        // The material headers this zone does not define: the zones the install index says define
        // them, booked (Games/IW/IWMaterialBooks.h). Once per zone, before its models or its map
        // are read (the index may be built then, this zone's session parked meanwhile).
        void BookMaterialsElsewhere();
        bool BooksTried = false;
        // the readers' lookups into Materials and the books while the zone is served (after what
        // they read: they end first)
        std::optional<CoDAssets::Scoped<decltype(MaterialDefinedAt)>> DefinedServed;
        std::optional<CoDAssets::Scoped<decltype(MaterialImagesElsewhere)>> ElsewhereServed;
    };

    // The IDiskGame of one title: its zones are the unsigned fast files (IWffu100) of the input
    class IwDiskGame final : public DiskGame::IDiskGame
    {
    public:
        explicit IwDiskGame(const GameInfo& G) : Game(G) {}
        const char* Id() const override { return Game.Id; }
        const char* Title() const override { return Game.Title; }
        const char* Engine() const override { return Game.Engine; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<IwDiskZone>(std::string(), Game); }
        const LevelNaming* LevelNames() const override { return Game.Levels; }
        bool Zones(const std::string& Input, const DiskGame::ExportOptions& Options, std::vector<std::string>& Out,
                   std::string& Error) const override;
        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override;
        // zone/dlc/<zone>.ff (MW3's Face Off and DLC maps): the zone folder above, whose language
        // folder holds the shared zones (common_mp, code_post_gfx_mp) with what a map names only
        std::string InstallOfZone(const std::string& Zone) const override;
        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options,
                                                  std::string& Error) const override;
        // its zones open on the index's workers: before its session a zone only decompresses its fast
        // file and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the loaded
        // sounds in the zone, under the package lock too) hold the session lock
        bool IndexInParallel() const override { return true; }
        bool IndexWeighsSounds() const override { return true; }
        // the anims' weapons, player types and characters (Games/IwClassic/IwClassicAnimOwners.h)
        std::vector<std::string> AnimOwnerDocuments() const override;
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override;
        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override;

    private:
        const GameInfo& Game;
    };
}
