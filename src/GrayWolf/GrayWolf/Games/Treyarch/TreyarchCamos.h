#pragma once

// The weapon camos of a Black Ops 4 or Cold War install, for a weapon of any of its zones. A camo
// (weapon_camo, weaponcamo) names the materials of the weapons it covers and the camo materials it lays
// on them; core_common holds most of them and the tables naming them, the zombies' maps and the modes'
// common zones their own weapons'. A weapon is read from whichever zone holds it (a map's prop, the
// menu's model), often one without any of that. What each zone says is kept beside the install index
// (<index>.<zone>.camos: written while the index reads the zone,
// else behind the GUI (KeepAll), else the first time it is asked), so
// that a weapon's camos are listed and worn without opening those zones.

#include "CamoDescription.h"
#include "DiskGame.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct XMaterial_t;

namespace Treyarch
{
    // How a record lays its camo material on its base (the games' channel, record)
    struct CamoLay
    {
        float Translation[2]{}, Scale[2]{}, Rotation = 0, NormalBlend = 0, GlossBlend = 0, DetailHeight = 0;
        bool operator==(const CamoLay&) const = default;
    };
    // A record in names: Material and Mask as Wear asks for them back (CamoBook::Material)
    struct CamoRecord
    {
        std::string Base, Mask, Detail;
        uint64_t Material = 0;   // 0: none
        CamoLay Lay;
    };

    // What one zone says of the camos
    struct CamoPart
    {
        struct Camo
        {
            uint32_t Number = 0;
            std::string Name;
            bool Named = false;   // by the game's tables; false: a stand-in made of its number
        };
        struct Image
        {
            std::string Name;
            uint32_t Semantic = 0;
            bool Opaque = false;   // no transparent pixel, where the reader looked (a light map of a moving camo)
        };
        struct Material
        {
            std::string Name, Techset;
            bool NoDraw = false;
            std::vector<std::vector<uint8_t>> Constants;
            std::vector<Image> Images;
        };
        // a set of records: their bases, masks, detail maps (Names) and Lays; and their camo materials,
        // apart: a weapon's sets differ from a camo to the next by those alone
        struct Place { uint32_t Base = 0, Mask = 0, Detail = 0, Lay = 0; };
        struct Set { uint32_t Camo = 0, Ground = 0, Coat = 0; };
        // What a list says of a camo material worn by a camo, whose stage may still it (ICamoZone::LookOf). Whole: it
        // asks no mask, and covers its base everywhere
        struct Look { bool Moves = false, Whole = false; };
        struct Seen { uint32_t Camo = 0, Material = 0, Moves = 0, Whole = 0; };

        std::vector<Camo> Camos;
        std::vector<Material> Materials;
        std::vector<std::string> Names{ std::string() };   // 0: ""
        std::vector<CamoLay> Lays;
        std::vector<std::vector<Place>> Grounds;
        std::vector<std::vector<uint32_t>> Coats;
        std::vector<Set> Sets;                             // in the zone's order
        // each camo's materials seen, those whose images the zone has: describing them is most of a list's time
        std::vector<Seen> Looks;
    };

    // Fills a CamoPart from a zone's records, each asset by its place there (named once)
    class CamoPartMaker
    {
    public:
        struct Raw
        {
            int64_t Base = -1, Mask = -1, Detail = -1, Material = -1;
            CamoLay Lay;
        };
        std::function<std::string(int64_t Pos)> BaseName, ImageName;
        std::function<CamoPart::Material(int64_t Pos)> Material;

        // a camo's records over one weapon's materials; those without a base or a camo material dress nothing
        void Add(uint32_t Camo, const std::vector<Raw>& Records);
        CamoPart Out;

    private:
        uint32_t NameOf(int64_t Pos, const std::function<std::string(int64_t)>& Of);
        std::unordered_map<int64_t, uint32_t> NameAt, MaterialAt;
        std::unordered_map<std::string, uint32_t> NameIds;
        std::map<std::vector<uint8_t>, uint32_t> LayIds, GroundIds, CoatIds;
    };

    // A zone telling its camos
    class ICamoZone
    {
    public:
        virtual ~ICamoZone() = default;
        virtual CamoPart OwnCamos() = 0;   // (the zone read whole)
        // the camo material M under the camo of that number, as the game's Materials::ICamo describes it
        virtual CamoPart::Look LookOf(const CamoPart::Material& M, uint32_t Camo) const = 0;
    };

    class CamoBook
    {
    public:
        // A name the package indexes give a hash today, "" none: a part keeps the names of when it was read
        using Naming = std::function<std::string(uint64_t Hash, bool Material)>;

        // The camos of the install Asking was opened from, its parts not kept yet read from their zones
        // (Asking parked meanwhile); without an install, Asking's own
        static std::shared_ptr<const CamoBook> For(DiskGame::IDiskZone& Asking, const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options,
                                                   const Naming& Names);
        // The zones whose part is not kept, or not for the game's files as they are
        static std::vector<std::string> Missing(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options);
        // Reads those zones, one after the other, and keeps their parts
        static void KeepAll(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step,
                            const std::atomic<bool>* Cancel);
        // Keeps the part of a zone the install index is reading
        static void Keep(DiskGame::IDiskZone& Zone, const std::string& Name, const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options);

        // each camo once, by number, as the first part naming it does (the zones in the index's order, core_common first)
        const std::vector<CamoPart::Camo>& Camos() const { return All; }
        // the camo of that name, its asset's or its display name; null for none
        const CamoPart::Camo* Named(const std::string& Name, const std::function<std::string(const std::string&)>& Display) const;
        // The camos a model of these materials can wear, by display name: those the game's Materials::ICamo describes
        // on them, told by the kept records alone. By: a zone of the game, for what a part does not say (a material of
        // another zone's); Adapter: the game's (Materials::AdapterFor)
        std::vector<DiskGame::IDiskZone::CamoChoice> Of(const std::vector<Materials::Source>& Model, const ICamoZone& By, const char* Adapter,
                                                        const std::function<std::string(const std::string&)>& Display) const;
        // The sets of a camo, the zones in turn
        std::vector<std::vector<CamoRecord>> Sets(uint32_t Camo) const;
        // A record's camo material, as the game's reader gives one (ReaderMaterial)
        XMaterial_t Material(uint64_t Id, const std::function<uint64_t(const std::string& Image)>& Here) const;
        bool Opaque(uint64_t Id, uint32_t Semantic) const;

        explicit CamoBook(std::vector<std::shared_ptr<const CamoPart>> Parts);

    private:
        const CamoPart::Material* At(size_t Part, uint32_t Material) const;
        struct Part
        {
            std::shared_ptr<const CamoPart> P;
            std::unordered_map<uint32_t, std::vector<uint32_t>> SetsOf;      // camo number -> its sets
            std::vector<std::vector<uint32_t>> SetsOn;                       // ground -> its sets
            std::unordered_map<std::string_view, std::vector<uint32_t>> Over;   // base -> the grounds holding it
            mutable std::unordered_map<uint64_t, CamoPart::Look> Looks;         // camo number << 32 | its material
        };
        std::vector<Part> Parts;
        mutable std::mutex Lock;   // Looks'
        std::vector<CamoPart::Camo> All;
        std::unordered_map<std::string, const CamoPart::Material*> Defined;   // the camo materials with their images: a zone may name another's
    };

    // What a camo material's own mask slot holds, white: the engine's stand-in for the base's mask map
    constexpr const char* WhiteMask = "$camo_base_mask";
    // Whether a record without a mask covers a base that has no mask map either: whole, when the base is opaque
    // (the bodies of Black Ops 4's VKM 750 and Grav and Cold War's RPG-7 have no other record, gold's included);
    // not a clan tag, a lens or a hidden effect, blended, nor the pieces made for a camo, seen as they are.
    // Adapter: the game's (Materials::AdapterFor)
    bool CoveredWhole(const Materials::Source& Base, const char* Adapter);
    // The base material's own mask map, by semantic
    constexpr uint32_t BaseMask = 0x77151208;
    // The file of the mask a record covers a base through: Record, its own; else the base's; else the camo material's
    // white placeholder (CoveredWhole). "$black...": covered nowhere
    std::string MaskFile(const std::string& Record, const Materials::Source& Base, const char* Adapter);

    // a camo material as the game's reader gives it, for a part
    CamoPart::Material PartMaterial(const XMaterial_t& M);
    // and back; Here: where the asking zone holds an image, ExportWriters::ImageElsewhere when it does not
    XMaterial_t ReaderMaterial(const CamoPart::Material& M, const std::function<uint64_t(const std::string& Image)>& Here);

    // A camo's display name as the install index keeps it ("" not known)
    std::function<std::string(const std::string&)> CamoDisplay(const DiskGame::IDiskGame* Game, const DiskGame::ExportOptions& Options);
}
