#pragma once

// A zone of the H1 engine's titles on the disk template: Modern Warfare Remastered, and Modern
// Warfare 2 Campaign Remastered built on it. A ZonekitZone with the title's profile, served to its
// live readers; what the engine keeps its own way: the streamed-image table in the .ff header, the
// LOD surfaces the game fills in at load time, the pixels of loaded images inside the zone, the
// material headers other zones define (books), and sounds through the aliases. What differs
// between the titles is their Title: layouts, readers, and where the install's packages are.

#include "CoDAssetType.h"
#include "CoDAssets.h"
#include "GameReaders.h"
#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IWSoundAliases.h"
#include "Games/IW/IWZone.h"
#include "Games/IW/IwZoneAnimOwners.h"
#include "ScriptExport.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace IwEffects
{
    struct Layout;
}
namespace IwWeaponDefs
{
    struct Layout;
}

class RemasteredZone final : public IWZone
{
public:
    struct Title
    {
        const char* Profile = "";                      // its zonekit profile
        const char* Live = "";                         // its live readers' engine (LiveGames)
        LodLayout Lods;                                // XModel's LOD records, its LOD count byte at Lods.LodCount
        bool MeshesElsewhere = false;                  // a LOD's xmodelsurfs other zones hold loaded from there (the index lists them)
        // a composite XModel (a weapon's view and world models): its part count (u8) and its list of
        // part model pointers; -1: not read
        int64_t CompositeCount = -1, CompositeList = 0;
        const char* IndexSuffix = "";                  // what Defines lists beyond MWR's
        IWMaterialBooks::Layout Materials;             // the material books' layout
        Scripts::Vm ScriptVm;
        const IwWeaponDefs::Layout* Weapons = nullptr;
        const IwZoneAnimOwners::Layout* AnimOwners = nullptr;
        const IwEffects::Layout* Effects = nullptr;
        XMaterial_t (*ReadMaterial)(uint64_t) = nullptr;   // its live material reader
        int64_t TechsetAt = 0;                         // Material's techniqueSet
        IWSoundAliases::Layout Aliases;
        size_t AliasEntrySize = 0;                     // snd_alias_t
        MapLayout Level;
        // its live material reader's lookup of the images a name-only header's material has elsewhere
        GameReaders::ImagesElsewhereFn& (*ImagesElsewhere)() = nullptr;
        // and of its techset's name, sort key and state (the books' layout reading them); null: none
        using DetailsElsewhereFn = std::function<bool(const std::string&, std::string&, int&, uint8_t&)>;
        DetailsElsewhereFn& (*DetailsElsewhere)() = nullptr;
    };

    // Where the install's image and sound packages are: the folder holding imagefile<N>.pak and the
    // language folders; Storage, when set, the install's packages open (a Battle.net storage), the
    // packages names in its file system. BookZones: the zones defining the material headers this
    // one names, in the order the game loads them.
    struct Install
    {
        std::string Root;
        std::shared_ptr<CoDPackageCache> Storage;
    };
    RemasteredZone(const Title& G, const std::string& Path, std::string BookDir, std::function<std::vector<std::filesystem::path>()> BookZones,
                   Install Packages);

    // the material headers the books filled, and those they did not
    void Measures(DiskGame::Totals& T) const override
    {
        ZonekitZone::Measures(T);
        Books.Measure(T, "materials_from_books", "materials_in_no_book");
    }

protected:
    const char* Profile() const override { return G.Profile; }
    // its readers and Fixups work from the walk's instances: a partial walk serves them
    bool OpensPartially() const override { return true; }
    // a streamed image's stream records are the table's by its rank among the zone's images
    std::vector<std::string> Ranked() const override { return { "image" }; }
    const ICoDGame& LiveGame() const override;
    VirtualGameSession::Handlers Handlers() override { return { SlotString, DiskImage }; }
    bool DerefAssetPointers() const override { return true; }
    void Fixups() override;
    void Served(bool On) override;
    void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override;
    void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override;
    void Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const override
    {
        if (G.MeshesElsewhere) SurfsParts(G.Lods, Out);
    }
    // a stream entry's word: {u16 locale, u16 pak index, u32 checksum}
    uint64_t PakOf(const PakEntry& E) const override { return (E.Pak >> 16) & 0xffff; }
    // shadow casters (region 12) are left out of a map
    bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
    bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
    // its characters' bodies and heads, from its compiled scripts' strings (IwZoneAnimOwners::BodyHeads)
    std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override { return IwZoneAnimOwners::BodyHeads(OwnerView()); }
    // the string tables, then what the anim owners read (IwZoneAnimOwners.h)
    void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
    {
        ZonekitZone::Documents(Out);
        IwZoneAnimOwners::Documents(*G.AnimOwners, OwnerView(), Out);
    }
    // what Defines lists beyond the profile's walk: images, names by reference, model headers
    std::string IndexKey() const override { return ZonekitZone::IndexKey() + "_images_names1" + G.IndexSuffix; }
    // a model with no LOD and no bone, named in place (a weapon's view model): another zone defines
    // it, unless it is a composite
    bool IsReference(DiskGame::Kind K, const std::string& Name, int64_t Pos) const override;
    // a composite is no model the live reader writes: ExportComposites merges its parts
    const char* Unwritable(DiskGame::Kind K, int64_t Pos) const override
    {
        return K == DiskGame::Kind::Model && IsComposite(Pos) ? "models_composite" : nullptr;
    }

private:
    static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image);

    // how the anim owners and the heads read it (IwZoneAnimOwners.h)
    IwZoneAnimOwners::ZoneView OwnerView() const;
    std::unique_ptr<XImageDDS> Decode(int64_t Pos);
    std::unique_ptr<XImageDDS> DecodeAt(int64_t Pos, ImageUsageType Usage);
    // a streamed level's pixels from imagefile<Pak>.pak
    std::unique_ptr<uint8_t[]> PakPixels(unsigned Pak, uint64_t Start, uint64_t Size, uint32_t& Out) const;
    bool HasPixels(int64_t Pos) const;
    bool IsComposite(int64_t Pos) const
    {
        return G.CompositeCount >= 0 && At<uint8_t>(Zone(), Pos + G.CompositeCount) != 0 && At<uint8_t>(Zone(), Pos + G.Lods.LodCount) == 0;
    }
    // the meshes other zones hold of the models Wanted says, a composite's parts with it
    // (Title::MeshesElsewhere)
    void LoadMeshes(const std::function<bool(int64_t Model)>& Wanted);
    // each composite as one model of its parts this zone holds (<name>/<name>.parts.json: their names)
    void ExportComposites(const DiskGame::Context& C, DiskGame::Totals& T);
    void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T);
    void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T);

    const Title& G;
    Install Packages;
    std::vector<int64_t> Loaded;   // images whose pixels are in the zone
    IWMaterialBooks::Lookup Books;
    // the readers' lookup into Books while the zone is served (after Books: it ends first)
    std::optional<CoDAssets::Scoped<GameReaders::ImagesElsewhereFn>> ImagesServed;
    std::optional<CoDAssets::Scoped<Title::DetailsElsewhereFn>> DetailsServed;
};
