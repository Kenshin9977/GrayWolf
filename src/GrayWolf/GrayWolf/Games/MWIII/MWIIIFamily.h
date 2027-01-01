#pragma once

// Modern Warfare II (2022) and Modern Warfare III (2023): one zone class reads what they share
// (MWIIIFamily.cpp), each title and each of its two builds (the multiplayer's, the campaign's) giving
// what differs: a Spec. What one title alone has (Modern Warfare II's script bundles, Modern Warfare
// III's camos, weapon stats and anim owners) is in its own zone class, in its DiskGame.cpp. The
// family's code never names a title.

#include "CoDXModelTranslator.h"
#include "DiskGame.h"
#include "MapLive.h"
#include "Games/Common/BakedPages.h"
#include "Games/IW/IWZone.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwHeadList.h"
#include "Games/IW/IwLevelNames.h"
#include "Games/IW/IwBesideZones.h"
#include "Games/IW/IwSplines.h"
#include "Games/MWIII/MWIIICamo.h"
#include "Games/MWIII/MWIIIFamilyStructures.h"
#include "Games/Treyarch/TreyarchEffects.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Vfx
{
    struct Layout;
}

namespace MWIIIFamily
{
    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // the names' hashes, as the index keeps them

    // A title's live readers, as the zone calls them
    struct Readers
    {
        void (*Setup)() = nullptr;   // its name indexes, once (SetupOnce)
        const XMaterial_t (*Material)(uint64_t Address) = nullptr;
        std::unique_ptr<XImageDDS> (*Image)(const XImage_t& Image) = nullptr;
    };

    // Where a build's level keeps what its neighbours moved (MWIIIFamilyMap.cpp)
    struct LevelLayout
    {
        // GfxWorld (gfx_map): its surfaces' struct, in it the surfaces, material slots and 128-byte vertex
        // records; a surface's size
        int64_t Surfaces = 0, SurfArray = 0, SurfMaterials = 0, SurfData = 0, SurfSize = 0;
        // a vertex record's byte offsets in its transient zone's buffer: positions (21-bit packed u64),
        // normals, colours, uvs (two floats a layer)
        int64_t DtXyz = 0, DtNormals = 0, DtColors = 0, DtUvs = 0;
        // GfxWorldDpvsStatic, how much later its arrays are
        int64_t Statics = 0, StaticShift = 0;
        const IwSplines::Layout* Splines = nullptr;        // in it, its spline models
        // gfx_map_trzone's baked light: its lightmap record and its models' light boxes' (pointers);
        // GfxWorldDpvsStatic's record of each placement's box (a pointer, 8 bytes a placement)
        int64_t TrLightmap = 0, TrVolumes = 0, DpLights = 0x98;
        int64_t ClipShapeList = 0, ClipShapeListSize = 0;   // col_map's Havok shape list, its u32 size
        IWZone::LightLayout Lights;                         // com_map's
    };
    using Face = std::array<uint32_t, 3>;

    // A build of a title
    struct Spec
    {
        // the game: --game, its title, its other subcommand names, its engine (GameModule's, LiveGames')
        const char *Id = "", *Title = "", *Engine = "";
        std::vector<std::string> Aliases;
        bool Campaign = false;        // the campaign's build: the live readers read its layouts (GameFlags)
        const char* Folder = "";      // the folder its zones are in ("": the install's root)
        const char* Profile = "";     // the zonekit profile
        const char* Exe = nullptr;    // the exe whose build names its published string cipher table
        Readers Read;

        // XModel: its bone ids (Modern Warfare III's multiplayer: its packed skeleton) and its LODs; the
        // name at 8 and the LOD count u8 0x12 in every build
        int64_t ModelBones = 0, ModelLods = 0;
        // GfxImage: its pixels, a primed level (-1: none); the rest up to 0x38 alike in every build
        int64_t ImagePixels = 0x38, ImagePrimed = -1;
        // Material: image count u8, techset, its images: {u32 semantic, image *} records, or (MatSlots
        // set) {u8 semantic, u8 image} slots there, picking from image pointers (count u8 MatTableCount)
        int64_t MatImageCount = 0x18, MatTechset = 0, MatImages = 0x30, MatSlots = -1, MatTableCount = -1;
        // its surface flags, u32 (-1: not checked in this build, every material is drawn)
        int64_t MatFlags = -1;
        // its constants (its camo word, CamoWord, among them): {u8 semantic, u8 row} slots at MatRowSlots picking from
        // 16-byte rows at MatRows, or (MatRowSlots -1) {u32 semantic, 16 bytes} records there; the slots' or records'
        // count u8 (-1: not read in this build)
        int64_t MatRowSlots = -1, MatRowCount = -1, MatRows = 0;
        MWIIICamo::Place CamoWord = MWIIICamo::ModernWarfareIII;
        uint32_t SkyImage = 74, SkyLook = 99;   // its sky material's image slot and constant (Games/IW/IwSky.h)
        // xanim: its fields after the hash, moved by a name pointer at 8 (8), or not (0)
        int64_t AnimFields = 0;
        bool AnimFxNames = false;     // an xanim and a vfx hold their name at 8, as an xmodel
        uint8_t SoundOpus = 0;        // a sndasset's format that is Opus
        const Vfx::Layout& (*VfxLayout)() = nullptr;
        LevelLayout Level;

        // The LODs whose xmodelsurfs another zone holds (a transient `_tr` one most of the time): those
        // zones indexed for their parts and loaded beside. False (Modern Warfare III's campaign): the
        // transient zones are not indexed, such a LOD is left out
        bool MeshesBeside = true;
        // the index lists the zone's materials from here: a build whose material kind is not read
        // (no MaterialType)
        bool DefinesMaterials = false;

        // ---- where the two titles' readers were written apart and behave otherwise, each kept as it
        // was (graywolf-tools docs/games/MWIII.md, "The family with Modern Warfare II")
        bool MapMeshesBeside = true;         // a map's placed models get their meshes beside too
        bool FxMaterialsElsewhere = true;    // an effect's material headers read as the zones defining them have them
        int64_t FxEmitters = -1;             // a vfx without emitters there is a name-only header (-1: none told)
    };

    void LoadLocalizeNames();   // fnv1a_localize.wni: localize key names (FNV-1a 64 of the lower-case key)
    // Readers::Setup of a title: Initial (its name indexes) and the localize keys', once
    template <void (*Initial)()>
    void SetupOnce()
    {
        static std::once_flag Once;
        std::call_once(Once, [] {
            Initial();
            LoadLocalizeNames();
        });
    }

    class FamilyZone : public IWZone
    {
    public:
        FamilyZone(const std::string& Path, const Spec& Build);

        bool IsReference(DiskGame::Kind K, const std::string& Name, int64_t Pos) const override;
        const char* Unwritable(DiskGame::Kind K, int64_t Pos) const override;
        bool ListsMaterials() const override { return S.DefinesMaterials || ZonekitZone::ListsMaterials(); }
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override;
        std::string IndexKey() const override;
        void Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const override;
        // a weapon part's zone (WeaponPartZone): the models it defines, listed (never a reference's zone)
        void Listed(std::vector<DiskGame::AssetId>& Out) const override;
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override;
        bool SoundHeaders(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out, std::vector<int64_t>* At) const override;
        void Served(bool On) override;
        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }

    protected:
        const Spec& S;

        const char* Profile() const override { return S.Profile; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        const ICoDGame& LiveGame() const override;
        VirtualGameSession::Handlers Handlers() override;
        // an asset's back reference names the slot holding its pointer (resolve_deref: Modern Warfare II
        // 0x6a588c0, III 0x3ad90d0)
        bool DerefAssetPointers() const override { return true; }
        void Fixups() override;
        std::string AssetName(DiskGame::Kind K, int64_t Pos) const override;

        // the live material reader, the usage of the colour (semantic 0) by the reader
        virtual decltype(Treyarch::EffectZone::Material) Materials();
        // The material kind: a material as JSON with its atlas (what an effect's frames are), its images by
        // the image kind. Called by a title's constructor (Materials is the title's)
        void ExportsFamilyMaterials();
        // Work (the model kind's reader, the map's) with the material headers read as the zones
        // defining them have them, their images named as the image kind names them
        void WithMaterialsElsewhere(const std::function<void()>& Work);

        // ---- the level, what a title reads its own way
        // the surface at Surface's triangles (Out, sized) as indices of its vertices, from the
        // gfx_map_trzone at TrZone; false: not read
        virtual bool SurfaceFaces(int64_t TrZone, int64_t Surface, std::vector<Face>& Out) const = 0;
        // the level's entities, their text into Scene
        virtual std::vector<Maps::Entity> ReadEntities(Maps::MapScene& Scene) = 0;
        virtual void ReadTerrain(Maps::MapScene&) {}
        // the zone's bytes at an address (N of them), nullptr outside
        std::function<const uint8_t*(uint64_t Address, uint64_t N)> Locate() const;

    private:
        IwBeside::Set Beside;
        bool BesideTried = false;
        bool BooksTried = false;
        Unpainted LeftUnpainted;   // the materials read so far with a layer left unpainted

        static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image);
        void BookMaterialsElsewhere();
        void EachLod(const std::function<void(int64_t Lod)>& Visit) const;
        size_t LinkLods();
        std::vector<std::pair<int64_t, uint64_t>> LodsElsewhere() const;
        void LoadMeshesBeside();
        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T);
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T);
        void WriteOtherSound(const SndAsset& Snd, uint64_t Key, const std::string& Full, const std::string& Dir, const std::string& Extension,
                             ExportWriters::SoundSink& Sink, DiskGame::Totals& T);
        void ExportFx(const DiskGame::Context& C, DiskGame::Totals& T);
        bool ReadWorld(Maps::MapScene& Scene, int64_t World);
        void ReadStaticModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, int64_t Dp);
        std::vector<BakedPages::Records> LightRecords() const;
        void ReadVision(Maps::MapScene& Scene);
        void ReadExposureAndSun(Maps::MapScene& Scene);
        void ReadCollision(Maps::MapScene& Scene);
        void PlaceEntityModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const std::vector<Maps::Entity>& Entities);
    };

    // A title's game: its multiplayer's zones, or its campaign's (another build, its own profile). A zone
    // in the campaign's folder reads as the campaign's whichever is asked, its install index too
    // (GameOfZone; each indexes its own zones)
    // a weapon part's transient zone (mp_av_, mp_aw_, mp_ww_, mp_wv_ ... _tr), whose models the index lists
    bool WeaponPartZone(const std::string& Zone);

    class Game : public DiskGame::IDiskGame
    {
    public:
        Game(const Spec& Multiplayer, const Spec& Campaign, bool IsCampaign);
        const char* Id() const override { return S.Id; }
        const char* Title() const override { return S.Title; }
        const char* Engine() const override { return S.Engine; }
        const LevelNaming* LevelNames() const override { return IwLevelNames::Presence<HashMask>(); }   // PRESENCE/<ZONE>
        std::vector<std::string> Aliases() const override { return S.Aliases; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return MakeZone(std::string(), S); }
        bool ImagesFromCdn() const override { return true; }
        // its weapon parts' zones list their models beside the index (1: mp_av_, mp_aw_, mp_ww_, mp_wv_)
        bool IndexLists(const std::string& Zone) const override { return WeaponPartZone(Zone); }
        int ListedVersion() const override { return 1; }
        // a zone's camos, films and models counted by its own asset list (IwHeadList)
        bool HeadCounts(const std::string& Path, std::map<DiskGame::Kind, size_t>& Out) const override
        {
            return IwHeadList::Counts(S.Profile, Path, IwHeadList::SideTypes("vfx"), Out);
        }
        // the index opens the zones that define shared assets: not the localized or server ones, nor the
        // techsets_ ones (no material there); the transient (_tr) zones for their LOD meshes (MeshesBeside)
        bool IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                          std::string& Error) const override;
        // its zones open on the index's workers: their decompression and walk share nothing, its
        // handlers and fixups run under the session lock, ResolveZones is serialized
        bool IndexInParallel() const override { return true; }
        // its sounds listed from the zones' own sndassets (SoundHeaders), beside the index
        bool SoundsBesideIndex() const override { return true; }
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override
        {
            if (K == DiskGame::Kind::Fx) return IwctxReaders::MayHoldEffects(Zone);
            return K != DiskGame::Kind::Video || IwctxReaders::MayHoldMovies(Zone);
        }
        // the string cipher's strings (DiskGame::EnsureStringCipher): every zone's script strings but
        // the transient ones', and the localize texts of a language's zones
        const DiskGame::CipherSource* CipherStrings() const override { return &Cipher; }
        const DiskGame::IDiskGame& GameOfZone(const std::string& Path) const override;
        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options, std::string& Error) const override;

    protected:
        const Spec &S, &Solo;   // the game's build, the title's campaign build

        virtual std::unique_ptr<FamilyZone> MakeZone(const std::string& Path, const Spec& Build) const = 0;
        // whether the campaign's zones can be read; else Error says why
        virtual bool CampaignReadable(std::string& Error) const { return true; }

    private:
        // the build a zone is of: the campaign's in its folder (a copy elsewhere reads as multiplayer)
        const Spec& BuildOf(const std::string& Path) const;

        const Spec& Multi;
        DiskGame::CipherSource Cipher;
    };
}
