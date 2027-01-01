#pragma once

// IDiskZone for every game read by the zonekit table walker (BO4, Ghosts, and the next ones).
// Open() does what is the same for all of them: load the zone, walk it with the game's profile
// (layout on), serve it relocated as the game's memory (VirtualGameSession) with every pointer
// linked - inline data, asset-list references, data back references through the stream layout,
// and asset pointers followed the way resolve_deref does - then ask the game for its fixups.
// Models and animations then go through the game's own live readers (ExportWriters). A game
// supplies the hooks below; images and sounds, whose storage differs per game, it Exports() itself.

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "ICoDGame.h"
#include "MapCollision.h"
#include "MapScene.h"
#include "MovieLayout.h"
#include "ResumeIndex.h"
#include "ScriptExport.h"
#include "SoundAliasCsv.h"
#include "VirtualGameSession.h"

#include <wolff/ZoneLinks.h>

#include <functional>
#include <map>
#include <set>
#include <memory>
#include <optional>
#include <unordered_map>

class CoDPackageCache;
namespace Techsets
{
    class Format;
}
namespace Gdt
{
    class Type;
    struct Memory;
}
namespace Treyarch
{
    struct EffectZone;
    enum class EffectLayout;
}

// The pointers of a layout walk resolved, partial walks grown, the profile cache and its key, a
// zone walked with a profile: Wolff's (wolff/ZoneLinks.h)
using wolff::ZoneTables::MissingOwners;
using wolff::ZoneTables::ProfileKey;
using wolff::ZoneTables::ProfileWalk;
using wolff::ZoneTables::ResolveHints;
using wolff::ZoneTables::ResolvedLinks;
using wolff::ZoneTables::ResolveLinks;
using wolff::ZoneTables::WalkReached;
// A fast file's zone walked by the zonekit tables of its game (DiskGame::Detect), the layout on:
// what the commands reporting on one zone read (decompress-ff). False with Error when the file's
// game is not read by zonekit tables or its profile does not load
bool WalkWithProfile(const std::string& FastFilePath, ByteView Zone, ProfileWalk& Out,
                     std::string& Error);

// A script bundle value's kind (ZonekitZone::ScriptBundleLayout)
enum class BundleValue : uint8_t { Raw, Bool, Int, Float, Localize, String, Struct, KeyedStruct, Array, Anim, Hash, Asset };

class ZonekitZone : public DiskGame::IDiskZone
{
public:
    explicit ZonekitZone(std::string FastFilePath);
    ~ZonekitZone() override;

    // Another zonekit profile than Profile() (--profile), set before Open.
    void SetProfile(const std::string& Name) { ProfileName = Name; }
    // The game and options it was opened with, for a hook reading another of its zones (CharacterHeads):
    // OtherZone opens one as the game's Open does (nullptr when none was set, or it does not open)
    void OpenedBy(const DiskGame::IDiskGame* G, const DiskGame::ExportOptions& O)
    {
        OpenerGame = G;
        OpenerOptions = std::make_shared<const DiskGame::ExportOptions>(O);
    }
    std::unique_ptr<DiskGame::IDiskZone> OtherZone(const std::string& Path) const;
    // The profile Open walks with
    std::string ProfileUsed() const { return ProfileName.empty() ? Profile() : ProfileName; }
    // Packages the zone holds and serves as CoDAssets' package cache whenever it is served (the
    // live readers stream mesh, pixel and sound data from there), set before Open
    void ServesPackages(std::shared_ptr<CoDPackageCache> Packages)
    {
        Held = std::move(Packages);
        Streams = true;
    }
    // Whether its game streams from packages and the export has none (no --install); why an asset
    // whose data is there is absent (Totals::Lacks)
    bool LacksPackages() const override { return Streams && Held == nullptr; }
    static constexpr const char* StreamedNoInstall = "streamed: in the install's packages, no --install";
    // Those packages, served or not (nullptr: none, the export has no --install)
    CoDPackageCache* ZonePackages() const { return Held.get(); }
    // Loads, walks and relocates; false with Error when the zone does not read. Inside a
    // DiskGame::PartialScope, a zone that OpensPartially walks only the assets asked and what they
    // reach, from its resume index (ResumeIndex.h); without the index, or when the walk falls short,
    // the whole zone, which writes the index for the next time.
    bool Open(std::string& Error);
    bool OpenedPartially() const override { return Partial; }
    bool HasEverySound() const override { return SoundsWalked; }
    std::string ReadWholeWhy() const override { return WholeWhy; }
    bool ReadWholeAsQuick() const override { return WholeIsQuicker; }
    std::vector<DiskGame::AssetId> NotAlone(const std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Listed) const override;
    bool OpensBetterAgain() const override { return BetterAgain; }
    std::unique_ptr<DiskGame::FileRead> TakeRead() override;
    // (the session serves a copy-on-write copy: Bytes stay as LoadBytes decoded them)
    std::span<const uint8_t> Decoded() const override { return Partial ? std::span<const uint8_t>() : std::span<const uint8_t>(Bytes.data(), Bytes.size()); }

    // How far a partial open goes: at most Assets asked, at most Walks assets walked for them (what
    // they reach included, the asked first); past either, the zone is read whole. What a walk of
    // what is asked costs is what it reaches: a few assets may reach most of the zone.
    struct PartialLimits
    {
        size_t Assets = 256;
        size_t Walks = 4000;
    };
    virtual PartialLimits Partially() const { return {}; }
    // The asset types a game's sound kind walks, when its sounds are not assets of their own (an alias list naming
    // files, a bank): a partial open asked for sounds walks every asset of them, so any sound is found as the whole
    // zone gives it, and the zone is kept for the next (HasEverySound). Empty: the sounds are found by name
    // (SoundsAt). The resume index finds those assets as the sounds SoundHolderKey(0), (1)...
    virtual std::vector<const char*> SoundTypes() const { return {}; }
    static std::string SoundHolderKey(size_t N) { return "?holder" + std::to_string(N); }

private:
    bool OpenPartially(const DiskGame::Selection& Want, const std::string& File, const std::function<void(const char*)>& Lap);
    // Want only images the resume index File holds whole (Heads): served from their records alone,
    // the zone neither read nor walked; false otherwise
    bool OpenFromHeads(const DiskGame::Selection& Want, const std::string& File, const std::function<void(const char*)>& Lap);
    void WriteResume(const std::string& File) const;
    void ResumeSounds(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const;
    // what the resume index finds: what the install index lists (DefinesAt, and its sounds: SoundTypes' or
    // SoundsAt's), so that an asset listed is one a partial open finds
    void Resumed(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const
    {
        DefinesAt(Out);
        ResumeSounds(Out);
    }
    // Want only assets of the kinds BesideZone names: served with an empty zone, its file not read
    bool OpenUnread(const DiskGame::Selection& Want, std::string& Error, const std::function<void(const char*)>& Lap);
    // the names the resume index keeps the camos' items by (CamoLayout::ItemAt), of the script bundles' type (which
    // lists no other): "camo:<camo>", and "camo:" alone, there in every index written since they are kept
    static std::string CamoItemKey(const std::string& Camo) { return "camo:" + Camo; }
    // the resume index's types: one per kind at its place in DiskGame::Kinds (the ids its files
    // keep), named by the zone's type of it (ModelType, AnimType, ImageType, the materials'), else
    // by the kind's name (a kind no single type of the zone holds)
    std::vector<std::string> ResumeTypes() const;
    // the heads the game keeps (Heads) are beside the resume index File, or it keeps none
    bool HeadsKept(const std::string& ResumeFile) const;
    // one of Assets is among those the zone defines (Resumed)
    bool DefinesAny(const std::vector<DiskGame::AssetId>& Assets) const;
    // every asset asked is among those the zone defines (Resumed)
    bool DefinesAll(const DiskGame::Selection& Assets) const;
    std::vector<DiskGame::AssetId> Unlisted;   // asked of a partial open, not in its resume index
    bool NoCamoItems = false;                  // a camo asked, its resume index from before the camos' items were kept
    bool BetterAgain = false;                  // OpensBetterAgain
    const char* FellBack = nullptr;            // why a partial open was read whole (its step's name)

public:
    // the full walk and what it walked (the bytes before relocation), its profile's tables and type
    // names, its stream rules (LayoutOffset applied): what a partial walk of the zone needs
    const ZoneTables::ZoneResult& FullWalk() const { return R; }
    bool ResolvesDerefs() const { return DerefAssetPointers(); }
    ByteView WalkedBytes() const { return Bytes; }
    const ExportWriters::LoadedProfile* WalkProfile() const { return Loaded; }
    ZoneTables::StreamRules WalkRules()
    {
        ZoneTables::StreamRules Rs = Loaded->Profile.Rules;
        Rs.StartOffset = LayoutOffset();
        return Rs;
    }

    const std::string& Name() const override { return ZoneName; }
    bool WalkedToEnd() const override { return Walked; }
    std::string WalkStop() const override { return Walked ? std::string() : R.Why; }
    void Measures(DiskGame::Totals& T) const override;
    // DefinesAt's assets (the install index's)
    void Defines(std::vector<DiskGame::AssetId>& Out) const final;
    // with each one's weight: the bytes its instance's reads hold in the zone (an asset inlined in
    // it that the index weighs on its own, or that another asset's kind is, left out), then Weigh
    void Weighs(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out) const final;
    // the entries of its LocalizeType() assets, by LocalizeEntry
    void Strings(std::vector<std::pair<std::string, std::string>>& Out) const override;
    // its stringtable assets: name at 0, column and row counts, the cells (a string pointer each)
    // after them, laid out by the pointer width
    void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override;
    std::string IndexKey() const override;   // the profile's files, hashed
    uint64_t Footprint() const override;
    void OpenTimes(std::vector<std::pair<std::string, double>>& Out) const override { Out = Steps; }
    // Parked: the session ended (its lock freed), the relocated zone kept; Resume serves it again.
    bool Park() override;
    void Resume() override;
    // its MaterialType materials' images through ReadsMaterials' reader (ZonekitZone.Materials.cpp)
    bool MaterialImages(DiskGame::MaterialBook& Out) override;
    // Visit each zone-level asset of the profile's gdt type Id (<profile>/gdt/<Id>/) with the type
    // and how it reads the zone (Gdt::Type::Values), then each one another type's assets point at
    // (the type's found_in); false and Error when the profile has no such type
    bool ForEachGdtAsset(const std::string& Id, const std::function<void(const Gdt::Type&, const Gdt::Memory&, int64_t Pos)>& Visit,
                         std::string& Error) const;

protected:
    // What the game must say
    virtual const char* Profile() const = 0;                 // zonekit profile name
    virtual const ICoDGame& LiveGame() const = 0;            // whose live readers serve the zone
    virtual VirtualGameSession::Handlers Handlers() = 0;     // its string and image handlers

    // What the game may change
    virtual bool LoadBytes(ZoneBytes& Zone, std::string& Error);   // PackedZones::Read: FastFile::Decompress
    // the files LoadBytes reads (a resume index is kept for them as they are: path, size, time
    // written); none when it reads from inside an archive or a package (the index is then kept for
    // the bytes)
    virtual std::vector<std::string> SourceFiles() const;
    // IW6: an ASSET pointer's back reference names the pointer field to follow (resolve_deref)
    virtual bool DerefAssetPointers() const { return false; }
    // before the walk (the profile loaded): where in its start block the zone's reads begin, the
    // game having loaded something there first (Infinite Warfare: the shared stream, in block 8)
    virtual int64_t LayoutOffset() { return 0; }
    // after relocation: what the game's load-time fixups write (Ghosts: LOD surfaces)
    virtual void Fixups() {}
    // a game whose readers and Fixups work on a partial walk's result (only the walked assets in it)
    virtual bool OpensPartially() const { return false; }
    // the types whose instances the game counts over the whole zone (a streamed image's records
    // are the stream table's by its rank among them): a resume index keeps where each one is, for
    // AllOf after a partial open
    virtual std::vector<std::string> Ranked() const { return {}; }
    // the assets this zone holds whole, each with where it is (its instance's position; -1 for one
    // a resume index cannot name): what the install index lists and a resume index finds. The
    // models, animations and materials; a game adds its own kinds
    virtual void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const;
    // the sounds found by name in a resume index, each named as the install index lists it, at its asset: those
    // SoundHeaders lists (a game whose index hears them from a dry run instead says where they are itself)
    virtual void SoundsAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const;
    // a kind whose exporter reads files beside the zone (its sound banks) and nothing of the zone: a run
    // asking for assets of such kinds alone does not read the zone
    virtual bool BesideZone(DiskGame::Kind) const { return false; }
    // what the game's reader knows of the asset at Pos beyond its bytes in the zone (W.Bytes, set):
    // its data streamed from packages (added), its pixels or samples (DiskGame::Weight)
    virtual void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const {}
    // the zone becomes the one the game's plain handler functions reach (On: opened or resumed),
    // or stops being it (parked)
    virtual void Served(bool On) {}
    // an asset's name: by default the string its first field points to
    virtual std::string AssetName(DiskGame::Kind K, int64_t Pos) const { return StringAt(PointerAt(Pos)); }
    // a name-only header, defined in another zone ("," names by default), and the name of the
    // asset it stands for (without the ",")
    virtual bool IsReference(DiskGame::Kind K, const std::string& Name, int64_t Pos) const { return Name.empty() || Name[0] == ','; }
    virtual std::string Referenced(DiskGame::Kind, const std::string& Name) const
    {
        return !Name.empty() && Name[0] == ',' ? Name.substr(1) : Name;
    }
    // An asset of K the live reader cannot write (WWII's composite models, a list of other
    // models): left out of the export and of Defines, counted under the counter it names
    virtual const char* Unwritable(DiskGame::Kind K, int64_t Pos) const { return nullptr; }
    // Whether AssetName reads the asset's own name (false: a name the walk leaves elsewhere, which
    // the rawfile kind fails rather than write under a wrong one)
    virtual bool NameInPlace(DiskGame::Kind K, int64_t Pos) const { return true; }
    virtual const char* ModelType() const { return "xmodel"; }
    virtual const char* AnimType() const { return "xanim"; }
    virtual const char* ImageType() const { return "image"; }   // what a texture slot points at
    // Whether a texture slot's address is an image of a zone served beside this one (its pixels
    // then pulled by name from the zone that defines it, as any texture this zone lacks)
    virtual bool ImageBeside(uint64_t Address) const { return false; }
    // The camo of that name (its asset's or its display name) as the zone's models may wear it; null:
    // none of it here (CamoDescription.h)
    virtual std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) { (void)Name; return nullptr; }
    // what its models wear without a camo: their pieces that only some camos show (CamoSet::PieceBones); null: none
    virtual std::shared_ptr<const Materials::ICamo> Undressed() { return nullptr; }
    // a model of the zone: its largest LOD's materials, as an adapter describes them
    std::vector<Materials::Source> MaterialsOf(const std::string& Model);
    // localized strings: the zone-level type, and an entry's key and text (value at +0, name at
    // +8 by default); an empty key is a reference, defined in another zone
    virtual const char* LocalizeType() const { return "localize"; }
    virtual void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const
    {
        Text = TextAt(Pos);
        Key = StringAt(PointerAt(Pos + Rules().PointerSize));
    }
    // the code page of its strings that are not UTF-8: by the language its path names by default
    // (ExportWriters::LanguageCodePage)
    virtual unsigned LocalizeCodePage() const { return ExportWriters::LanguageCodePage(Path); }
    // how a model file names its textures: <out>/images, seen from models/<name>/
    virtual ExportWriters::ModelTextures Textures(const DiskGame::Context& C) const;
    // The level this zone holds, when it holds one (false otherwise): its world surfaces,
    // lights, placements and sky in Scene, a placement's Model named by ModelAt, and where each
    // placed model is (Models, its address). ExportMap reads the models and writes the rest.
    virtual bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) { return false; }
    // The level's materials once its placed models' are among them, before its images are named and
    // written: what a reader adds to them (Black Ops' water: the panorama it reflects)
    virtual void CompleteMapMaterials(Maps::MapScene& Scene) { (void)Scene; }
    // The zones beside this one that define the models its map places and it only names (loaded with
    // it: common_mp), read first; the rest from the zones the install index says define them
    virtual std::vector<std::string> MapModelZones() const { return {}; }
    // Names left: the placed models no zone gave, their instances without a mesh
    void AddModelsElsewhere(Maps::MapScene& Scene, std::set<std::string>& Names, const DiskGame::Context& C);
    // Whether the game draws a material as geometry (false: a shadow caster): ExportMap leaves the
    // placed models' surfaces of the others out
    virtual bool MaterialDrawn(const XMaterial_t& M) const { return true; }
    // Each static model's reflection probe (a u8 at Field of its record), over what AddStaticModels added
    void NameModelProbes(Maps::MapScene& Scene, int64_t Array, int64_t Stride, int64_t Field) const;
    // Whether the map's placed models keep their vertices' colours: the game's shaders multiply the
    // colour by them. Read whatever "exportvtxcolor" says (a model file's setting, off by default);
    // false: white, as that setting leaves them
    virtual bool MapModelColors() const { return false; }
    // Whether the vertices' rgb of that placed model's material is a colour (false: something else, a
    // tree's sway: written white, the alpha kept)
    virtual bool VertexRgbTints(const Maps::Material& M) const { (void)M; return true; }
    // The heads each body wears, as the game's character data says (body -> its heads, the default
    // first; lower case, as the model kind names them): with the char_heads setting on, the model kind
    // also writes each body this zone exports joined with its head(s) this zone holds, as
    // models/<body>+<head>/ (ExportWithHeads). Asked only then; none by default.
    // (it may park the zone a while to read another: one session at a time)
    virtual std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() { return {}; }
    // The heads each of Bodies (models this zone exported that CharacterHeads pairs with none; lower
    // case) wears as the game's data in other zones says, for a body whose characters another zone
    // holds (a body exported alone: Modern Warfare 4's and Black Ops 7's operator skins in global,
    // found through the install index). None by default. (it may park the zone a while)
    virtual std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeadsElsewhere(const std::vector<std::string>& Bodies)
    {
        return {};
    }
    // A model this zone does not hold (a head CharacterHeads names: its name, lower case, or
    // xmodel_<hash>), served beside it for ExportWithHeads (its zone loaded beside, found through
    // the install index): its position (address - origin, past the zone) and name, -1 when none
    virtual int64_t ModelBeside(const std::string& Name, std::string& Shown) { return -1; }

    // A model the game attaches to another when it spawns (an armour plate, a helmet), as its data says
    struct WornPiece
    {
        std::string Name;   // as the model kind names it
        std::string Tag;    // the body's bone it hangs from ("": its own bones say)
    };
    // What the model at Pos wears, intact: with the char_pieces setting on, the model kind also writes
    // each such body whole, as models/<body>/<body>_COMPLETE (ExportComplete). None by default.
    virtual std::vector<WornPiece> WornPieces(int64_t Pos) { (void)Pos; return {}; }

    // For the game's own overrides
    // views kept as members, so a reader may hold their address (a ZoneView)
    const ByteView& Zone() const { return ZoneView = Bytes; }
    const ByteView& Image() const { return ImageView = Session->Image(); }
    const ZoneTables::ZoneResult& Walk() const { return R; }
    const ZoneTables::StreamRules& Rules() const;
    VirtualGameSession& Live() { return *Session; }
    const std::string& FastFilePath() const { return Path; }
    bool OwnerIs(const ZoneTables::ZoneResult::Instance& I, const char* Type) const;
    std::string StringAt(uint64_t Address) const;   // a relocated string pointer's text, "" if outside
    // The text of the string pointer field at Field: relocated, else a back reference the walk left
    // unlinked (a string loader its tables test as an IF chain) found through the stream layout;
    // "" when neither
    std::string TextAt(int64_t Field) const;
    // The model asset at a relocated address, by name (a name-only header's referenced name)
    std::string ModelAt(uint64_t Address) const;
    // The zone-level asset of a type (the first), -1 when the zone has none
    int64_t Root(const char* Type) const;
    // the zone lists an asset of Type: from its asset list, so a partial open (where Root finds
    // only the walked ones) answers as a full one
    bool Lists(const char* Type) const;
    // where every instance of a Ranked type is, in walk order: the walk's, or after a partial open
    // its resume index's (the whole zone)
    std::vector<int64_t> AllOf(const char* Type) const;
    // a partial open's: the whole zone's keys and assets by (type, hash) from its resume index (the
    // games resolving by key and hash), nullptr after a full open (the walk holds them)
    const std::vector<std::pair<uint64_t, int64_t>>* WholeKeys() const { return Partial ? &Whole.Keys : nullptr; }
    const std::map<std::pair<std::string, uint64_t>, int64_t>* WholeHashes() const { return Partial ? &Whole.ByHash : nullptr; }
    // Where a relocated pointer's data is in the zone, -1 when it is elsewhere
    int64_t Off(uint64_t Address) const
    {
        return Session && Session->Contains(Address) ? (int64_t)(Address - Session->Origin()) : -1;
    }
    // The relocated pointer field at a zone offset, the game's pointer width (8, or 4 on x86)
    uint64_t PointerAt(int64_t Pos) const
    {
        return Rules().PointerSize == 4 ? (uint64_t)At<uint32_t>(Image(), Pos) : At<uint64_t>(Image(), Pos);
    }
    // The map kind's exporter, for a game whose ReadMap reads its level: Exports(Kind::Map, ...)
    void ExportMap(const DiskGame::Context& C, DiskGame::Totals& T);
    // For ReadMap: the static model placements of a GfxWorldDpvsStatic array, each record the
    // origin (0), the axis rows (12) and the scale (48) from Placement (0, Black Ops II 4), its
    // model pointer at ModelField (Ghosts 0xb0 records / 0x38, BO3 0x98 / 0x58); named
    // smodel_<k>. And the map's entity string.
    void AddStaticModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, int64_t Array,
                         uint32_t Count, int64_t Stride, int64_t ModelField, int64_t Placement = 0);
    void AddMapEnts(Maps::MapScene& Scene, const char* Type = "map_ents");
    // the models the entity string's vehicles (script_vehicle*) name and no placement holds,
    // this zone's, added to Models (exported with the placed ones): the Radiant export keeps a
    // vehicle as a script_model of its model (counters map_vehicle_models, *_elsewhere)
    void AddVehicleModels(const Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models);
    // the destructibles the entity string places (a script_model with a destructibledef), each as a
    // dynamic instance "destructible_<k>" of its definition's model (DestructibleDef 4: a car's
    // "_whole", which its entity does not name), else of its own, when this zone holds it
    // (map_destructibles, *_elsewhere)
    void AddDestructibles(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models);
    // The clip map's brushes (MapCollision.h) into Scene.Collision: the zone-level asset of the
    // first of Types the zone holds, read with the game's layout. False when there is none.
    bool AddCollision(Maps::MapScene& Scene, const std::vector<const char*>& Types, const Maps::ClipLayout& L);
    // The entity string's trigger volumes (Maps::ReadTriggers): the MapTriggers at At in the map
    // entities AddMapEnts reads (Type)
    bool AddTriggers(Maps::MapScene& Scene, int64_t At, const char* Type = "map_ents", const Maps::TriggerLayout& L = {});
    // The navigation assets' buffers (Maps::NavBuffer, kept raw for the navmesh writer): every
    // zone-level asset of Type, its Buffers {count, pointer} pairs from Count (the first count),
    // Stride apart, the pointer Pointer bytes after its count; a count is of bytes, or with
    // LastPoints of 12-byte points (three floats, world units) for the last pair
    void AddNavigation(Maps::MapScene& Scene, const char* Type, int Buffers, int64_t Count, int64_t Pointer, int64_t Stride,
                       bool LastPoints = false);
    // The served zone as MapCollision reads it
    Maps::ClipSource ClipSource() const;
    size_t& Counter(const std::string& Name) { return Counters[Name]; }
    // A sound file (File: its path under the sound kind's folder, UTF-8) written as WriteSound
    // writes it in the run's sound format: counted written and under Written, else failed with why.
    // With Sink: Data copied and handed to its pool, the counts held until FinishSoundFiles (the
    // reader's own failures meanwhile through Sink.Locked)
    void WriteSoundFile(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& File, const uint8_t* Data, size_t Size, const char* Written,
                        ExportWriters::SoundSink* Sink = nullptr);
    // Sink's sound files written, what they counted added to the zone's counters
    void FinishSoundFiles(ExportWriters::SoundSink& Sink);
    // A sound handed to Sink's pool for Path (Keep: what holds S's bytes, else they are copied):
    // counted written, and under Written (none: not) once FinishSoundFiles; else Asset failed with why
    void WriteSoundTo(DiskGame::Totals& T, ExportWriters::SoundSink& Sink, const ExportWriters::SoundSource& S, const std::filesystem::path& Path,
                      const std::string& Asset, const char* Written, std::shared_ptr<const void> Keep = nullptr);
    // What SoundSink::Export calls back for Asset: counted written, else failed with its code
    ExportWriters::SoundSink::ExportDone SoundExported(DiskGame::Totals& T, const std::string& Asset);
    // A dry run's (Context::OnSoundHeader) sound, what WriteSound would be handed at Path, told from
    // its first Have bytes (S.Data, S.Size the whole sound's): true when its header is in them (the
    // same header the whole sound gives), false when it is not (the caller reads it whole)
    bool TellSoundHead(const DiskGame::Context& C, DiskGame::Totals& T, const ExportWriters::SoundSource& S, const std::filesystem::path& Path, size_t Have);
    // ... a loaded sound of the zone (SoundDataTypes::WAV_NeedsHeader) as SoundSink::Export reads it
    // (the live ReadXSound: a 16-bit PCM WAV header for its AssetSize bytes, then them) written at
    // Path: told from its header and first samples alone; false when its samples are not all in
    // the zone (the reader then reads it, as before)
    bool TellWavNeedsHeader(const DiskGame::Context& C, DiskGame::Totals& T, const CoDSound_t& Sound, const std::filesystem::path& Path);
    // The relocated zone as a sound alias reader reads it (SoundAliasCsv::ZoneView)
    SoundAliasCsv::ZoneView AliasView() const
    {
        return { &Image(), [this](uint64_t A) { return Off(A); }, [this](uint64_t A) { return StringAt(A); }, Rules().PointerSize };
    }
    // The N bytes a relocated pointer names, false when they are not all in the zone
    bool BytesAt(uint64_t Address, uint64_t N, std::vector<uint8_t>& Out) const;

    // The scripts kind, for a game whose zones hold scripts (Exports(Kind::Script, ...)): each
    // top-level asset of a type of Readers, named by AssetName, read by its reader (false: not
    // read, a failure) and written through a Scripts::Sink for the game's VM. A reader leaves
    // Out.Name empty for an asset that is not a script (a rawfile of another kind).
    using ScriptReader = std::function<bool(int64_t Pos, Scripts::Script& Out)>;
    void ExportScripts(const DiskGame::Context& C, DiskGame::Totals& T, const Scripts::Vm& Vm,
                       const std::vector<std::pair<const char*, ScriptReader>>& Readers);
    // The image kind of a zone whose images are found by name (an archive's file, else the pixels
    // the zone carries): each image it holds, once per name in name order, decoded by Decode; a
    // "," name no image here has is needed from the zone defining it. Unread says where an image
    // that does not decode was looked for. ReferencesByName: a "," name is first decoded by its
    // name alone (Pos -1: an archive file no zone holds whole, a localized .iwd's), needed from
    // another zone only when it does not.
    using NamedImageDecoder = std::function<std::unique_ptr<XImageDDS>(const std::string& Name, int64_t Pos)>;
    void ExportNamedImages(const DiskGame::Context& C, DiskGame::Totals& T, const NamedImageDecoder& Decode, const char* Unread,
                           bool ReferencesByName = false);
    // ... with these options (each image named at its position + NameAt)
    struct NamedImages
    {
        NamedImageDecoder Decode;
        // in place of Decode: the image and its ImageSink content key (0: none); an image whose
        // key the run already wrote is a link to that file (counted known)
        std::function<std::unique_ptr<XImageDDS>(const std::string& Name, int64_t Pos, uint64_t& Key)> KeyedDecode;
        const char* Unread = "";
        int64_t NameAt = 0;
        bool ReferencesByName = false;
        // the images in the zone's order, once per name ignoring case, each "," instance counted a
        // reference (else in name order, a name needed counted once); not with ReferencesByName
        bool ZoneOrder = false;
    };
    void ExportNamedImages(const DiskGame::Context& C, DiskGame::Totals& T, const NamedImages& O);
    // Defines' images for such a zone: every named image it holds whole
    void DefineImages(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const;

    // The image kind of a zone whose images the game lists itself (Order: their positions, in the
    // order to write them), each named at its position + NameAt: identical content written once
    // (KeyOf: an ImageSink content key for the extension), a reference ("," name, or one Held says
    // is not here) needed from the zone defining it unless an image here has that name.
    struct ImageList
    {
        std::vector<int64_t> Order;
        int64_t NameAt = 0;
        std::function<uint64_t(int64_t Pos, const std::string& Extension)> KeyOf;
        // the pixels; Name is "" when the sink rebuilds a file it could not link
        std::function<std::unique_ptr<XImageDDS>(int64_t Pos, const std::string& Name)> Decode;
        std::function<bool(int64_t Pos)> Held;             // unset: every image listed is here
        std::function<std::string(int64_t Pos)> FailWhy;   // what a failure says, "" unset
        // an image not read whose pixels the install does not hold (its mips in no package: a texture
        // the game streams on demand, a pack not installed): reported as absent (Totals::Lacks), not
        // failed, with what Absent returns; "" or unset: a failure
        std::function<std::string(int64_t Pos)> Absent;
        // before any is decoded, the images this export will decode (their Pos): what their pixels
        // need from the game's CDN fetched together (Progress(done, of): false cancels); unset: none
        std::function<void(const std::vector<int64_t>& Positions, const std::function<bool(size_t, size_t)>& Progress)> Prefetch;
        bool OnePerName = false;     // a later image of a name already written is left out
        bool NamesChecked = false;   // an unnamed image is left out, an unreadable name failed
    };
    void ExportImageList(const DiskGame::Context& C, DiskGame::Totals& T, const ImageList& L);

    // An image a run may serve from the zone's heads alone (ResumeIndex::Heads), the zone not read:
    // its type, its record's size, where its name pointer is (-1: named by a hash in the record), and
    // the data its record points at that its export reads (its pixels when the zone holds them, its
    // mips' table), each kept after the record: a pointer the zone does not resolve is left as it
    // is when null, else the image is not kept, nor is one whose data is past Max bytes. Size 0: the
    // game keeps none.
    // Reads: for a reader that finds an image's data by the walk's reads, not by its pointers
    // (Black Ops 4's DescribeZone): the record as loaded (not relocated) and each later read of
    // its type within it (its size and bytes, ReadsMax bytes in all, else the image is not kept),
    // served as the walk of those images alone records them (ZoneResult's reads); an image whose
    // name another image of the zone has with other bytes is not kept.
    struct HeadSpec
    {
        struct Pointed
        {
            int64_t At = 0;                                   // the pointer's offset in the record
            std::function<uint64_t(ByteView Record)> Bytes;  // how many bytes it points at
            uint64_t Max = ~0ull;
        };
        const char* Type = nullptr;
        int64_t Size = 0;
        int64_t NameAt = -1;
        std::vector<Pointed> Data;
        bool Reads = false;
        uint64_t ReadsMax = 0;
    };
    // the images of IwctxReaders::LoadXImage and ModernIwReaders::LoadMipImage (MWIII, Black Ops 6
    // and 7): a 0x40 record, the hash at 0, its in-zone pixels at 0x38 (u32 size 0x18), its mips'
    // table at 0x30 (24 bytes per mip, u8 count 0x2e)
    static HeadSpec ModernIwHeads();
    // ... and what their readers write of the image at Pos: its pixels in the zone (u32 0x18 bytes
    // at 0x38), else the largest level the packages hold (its mips' table at 0x30, u8 count 0x2e,
    // 24 bytes each {key, pad, packed: the running size from bit 30}), its size u16 0x20 by 0x22
    // halved per level below the last. Dxgi, when given, makes a level's bytes from its size and
    // its format (u8 0x2a) instead (Black Ops 7's packed field is no size)
    DiskGame::Weight ModernIwImageWeight(int64_t Pos, uint32_t (*Dxgi)(uint8_t Format) = nullptr) const;
    virtual HeadSpec Heads() const { return {}; }

    // The gdt kind (Gdt.h), for a game whose profile has gdt/<type>/ folders: each top-level asset
    // of every type's zone type, as BO3 GDT blocks, one <zone>.gdt per zone.
    void ExportsGdt();
    // A sound alias's name by its hash, "" when the zone does not say (the gdt kind's alias fields)
    virtual std::string AliasName(uint32_t Hash) const { return std::string(); }
    // The fx kind, for a game that reads its effects (Exports(Kind::Fx, ...)): each top-level asset
    // of Type, named by AssetName(Kind::Fx) (a reference left out), read by Read into JSON text
    // (false: not read, a failure) and written as fx/<name>.json, the name's folders kept.
    using EffectReader = std::function<bool(int64_t Pos, const std::string& Name, std::string& Json)>;
    // What each draws and runs comes with it (Context::Brings): its materials, when the run exports images,
    // and, of an effect picked, its models, the effects it starts and the vector fields other zones hold
    void ExportEffects(const DiskGame::Context& C, DiskGame::Totals& T, const char* Type, const EffectReader& Read);
    // The fx kind's exporter, its assets of Type listed by the install index
    void ExportsFx(const char* Type, Exporter E)
    {
        EffectType = Type;
        Exports(DiskGame::Kind::Fx, std::move(E));
    }
    // Whether the install index lists the zone's materials (ExportsMaterials' Indexed)
    virtual bool ListsMaterials() const { return MaterialType != nullptr; }
    // The served zone as the effect readers read it (Treyarch::EffectZone); and the material and
    // fx kinds of a game whose effects Treyarch's reader reads with layout L, its materials
    // through the live reader Read (both in Games/Treyarch/TreyarchEffects.cpp)
    Treyarch::EffectZone EffectView() const;
    void ExportsEffects(std::function<XMaterial_t(uint64_t Address)> Read, Treyarch::EffectLayout L);
    // The material kind, for a game that reads its materials (ExportsMaterials): each top-level
    // asset of Type (a reference needed from the zone that defines it), read by Read into JSON
    // text and the names of its images, written as materials/<name>.json, its images by the
    // image kind (ExportTextures). The install index then lists the zone's materials, so an
    // effect's material defined in another zone is pulled from there (C.Needs(Kind::Material)).
    // Indexed false: the zone's materials are complete without another zone's (Black Ops 4's
    // books), the index does not list them.
    using MaterialReader = std::function<bool(const std::string& Name, uint64_t Address, std::string& Json, std::set<std::string>& Images)>;
    void ExportsMaterials(const char* Type, MaterialReader Read, bool Indexed = true);
    // The live material reader: the model kind then gives a name-only material header (a material
    // of Type, ExportsMaterials', this zone or another defines whole) that one's images
    // (Context::MaterialsElsewhere; ExportsEffects sets it). ZonekitZone.Materials.cpp
    void ReadsMaterials(std::function<XMaterial_t(uint64_t Address)> Read) { MaterialOf = std::move(Read); }
    // Images some materials name (a game's own fx kind), as the material kind writes them: by the
    // image kind, those not in the zone needed from the one that defines them
    void ExportMaterialImages(std::set<std::string> Images, const DiskGame::Context& C, DiskGame::Totals& T);
    // The camo kind (ZonekitZone.Materials.cpp), for Modern Warfare 2019, III and 4, Vanguard, Black Ops 6
    // and 7: each camo asset of Type {its 63-bit name hash at 0, image pointers from ImagesFrom to
    // ImagesTo, 8 bytes each, null for a slot it leaves empty; other assets' pointers at Assets},
    // named AssetName(Kind::Camo), written as camos/<name>.json (each slot's image with its size and
    // format, the assets it names, what Describe says of it) and its images by the image kind, as a
    // material's (those another zone holds needed from there). The install index lists the zone's camos.
    struct CamoLayout
    {
        const char* Type = "camo";
        int64_t ImagesFrom = 8, ImagesTo = 0x120;
        std::vector<std::pair<std::string, int64_t>> Assets;   // {type, offset} of its other asset pointers
        // an image's record: GfxImage (0x40) {hash 0, width u16 0x20, height u16 0x22, format u8 0x2a}
        int64_t ImageHash = 0, ImageWidth = 0x20, ImageHeight = 0x22, ImageFormat = 0x2a;
        // an asset another zone defines (bit 63 set: its hash alone) named as the game names one of
        // its type ("image" as the image kind does)
        std::function<std::string(const std::string& Type, uint64_t Hash)> HashName;
        // what the game says of its camos beyond the asset (the camo items: display name, weapon,
        // unlock), for the camos written (63-bit id -> name), by id: each object's members added to
        // the camo's JSON
        std::function<void(const std::map<uint64_t, std::string>& Camos, std::map<uint64_t, nlohmann::ordered_json>& Out)> Describe;
        // Modern Warfare 2019's and Vanguard's camo: its images a list (ImagesFrom/To unused) {its
        // pointer at ImageList, its u32 count at ImageListCount}, records of ImageStride bytes {u32
        // semantic at ImageSemantic, image* at ImageRecordImage}, as a material's image slots
        int64_t ImageList = -1, ImageListCount = 0, ImageStride = 0x10, ImageSemantic = 0, ImageRecordImage = 8;
        // the camo, its images and assets named by text (a string at 0, AssetName; "," a header
        // another zone defines) rather than by a hash: no ids written
        bool Hashed = true;
        // an image's full size when its record gives the level the zone holds only (IW8's GfxImage:
        // its largest streamed level), from its record here; {0, 0}: the record's
        std::function<std::pair<uint32_t, uint32_t>(int64_t Image)> FullSize;
        // what else the camo holds, written into its JSON
        std::function<void(int64_t Camo, nlohmann::ordered_json& Out)> Extra;
        // the asset that says the camo's name and what Describe tells (its camo item, a script bundle), which no
        // pointer of the camo reaches: where it is in the zone, -1 for none. A partial open of a camo walks it too
        // (the resume index keeps it); without it the camo is camo_<hash> there, and nothing asked by its name is found
        std::function<int64_t(int64_t Camo)> ItemAt;
    };
    void ExportsCamos(CamoLayout L);
    // The video kind (ZonekitZone.Movies.cpp), for Modern Warfare II, III and 4, Black Ops 6 and 7: each
    // movie asset's film, named by AssetName(Kind::Video), its pieces read from the packages one at a time,
    // written as videos/<name>.bk2 (.bik) and with video_mp4 an .mp4. One whose pieces only the CDN holds is
    // told absent, never downloaded. The install index lists the zone's films
    void ExportsMovies(MovieLayout L);

    // The rawfile kind (ZonekitZone.Data.cpp), for a game whose zones hold rawfiles or Lua files
    // (Exports(Kind::Rawfile, ...)): each top-level asset of a type of Readers, its name first
    // AssetName(Kind::Rawfile) (a reference left out), its bytes read by its reader (false: not
    // read, a failure; the reader may complete the name, an extension for a Lua file or a hashed
    // name), each name written once, as rawfiles/<name>, the name's folders kept.
    using RawfileReader = std::function<bool(int64_t Pos, std::string& Name, std::vector<uint8_t>& Bytes)>;
    void ExportRawfiles(const DiskGame::Context& C, DiskGame::Totals& T, const std::vector<std::pair<const char*, RawfileReader>>& Readers);
    // A rawfile's bytes in the shape most games keep: Size bytes (u32 at SizeAt) at the pointer at
    // DataAt, or, when PackedAt (-1: none) holds a non-zero u32, that many zlib bytes inflating to
    // Size (Size + 1 when the game counts the NUL: what inflates is cut to Size)
    struct RawLayout
    {
        int64_t SizeAt = 0, DataAt = 0, PackedAt = -1;
    };
    bool RawBytes(int64_t Pos, const RawLayout& L, std::vector<uint8_t>& Out) const;
    // The rawfile kind of Modern Warfare III, Black Ops 6 and 7: rawfile (0x20) {hash, u32 extension
    // hash 8 (FNV-1a 32 of ".json"...), compressed size 0xc, size 0x10, buffer 0x18}, a name no
    // index knows rawfile_<hash> with its extension; luafile {hash, i32 size at LuaSize, buffer at
    // LuaData}
    void ExportsHashedRawfiles(int64_t LuaSize, int64_t LuaData);
    // The material links kind (Exports(Kind::MaterialLinks, ...)), for Modern Warfare III, Black Ops
    // 6 and 7: a material's texture slots {u8 semantic, u8 image index} (u8 count at SlotCount) at
    // Slots and its image pointers (u8 count at ImageCount) at Images, an image GfxImage (0x40)
    // {hash 0, width u16 0x20, height u16 0x22, format u8 0x2a}; with Slots -1 (Modern Warfare
    // III's campaign) Images holds SlotCount records {u32 semantic, image pointer at 8}. One CSV
    // per zone, a row per slot:
    // material_id,slot,semantic,image_id,image,width,height,format (ids on 63 bits; image: "zone"
    // its data is here, "named" the zone holds its hash alone, "hash" the pointer is the hash with
    // bit 63 set, "beside" in a zone served with this one); the engine's default images left out
    // With Techset (the techset pointer's offset), materials/<zone>.csv beside it, a row per
    // material: material_id,techset_id,flags,layers,constants,constants_id (flags: the u32 at
    // Flags; layers: the u8 at Layers, how many layers a layered material blends, 0 for any
    // other; constants: the 16-byte constants at Constants, u8 count at ConstantCount, and the
    // FNV-1a 64 of their bytes). The techset decides the prefix of the material's name (m, tm,
    // twc...). With ModelMaterials (an xmodel's material handles: name 8, u16 count 0x10),
    // models/<zone>.csv: model_id,model,surface,material_id, a model's materials in surface order.
    // With ModelLods instead (Black Ops 4, Cold War): an xmodel's list of ModelLodStride-byte
    // entries, one per LOD (u16 count at ModelLodCount), each {u16 count 0, material handles 8}:
    // the first LOD's surfaces, the model named as the model kind names it
    struct MaterialLinkLayout
    {
        int64_t SlotCount = 0, ImageCount = 0, Slots = 0, Images = 0;
        int64_t Techset = -1, Flags = 0, Layers = 0, Constants = 0, ConstantCount = 0, ModelMaterials = -1;
        int64_t ModelLods = -1, ModelLodCount = 0, ModelLodStride = 0;
        // the records of Slots -1, and the image's fields: Black Ops 4's records are 0x20 {image 0,
        // semantic hash u32 8}, its image {hash 0x20, width u16 0x68, height 0x6a, format u32 0x64}
        int64_t RecordSize = 16, RecordSemantic = 0, RecordImage = 8;
        int64_t ImageHash = 0, ImageWidth = 0x20, ImageHeight = 0x22, ImageFormat = 0x2a;
        bool WideFormat = false;   // the format a u32, else a u8
    };
    void ExportsMaterialLinks(const MaterialLinkLayout& L);
    // The sound links kind (Exports(Kind::SoundLinks, ...)), for Modern Warfare III, Black Ops 6
    // and 7: a soundbank (or soundbanktransient) holds its aliases at Aliases (u32 count at
    // AliasCount), AliasSize bytes each {hash at AliasHash, entries at Entries, u16 count at
    // EntryCount}, an entry EntrySize bytes with its sndasset at EntrySound (in this zone, or, bit
    // 63, its hash alone). One TSV per zone, a row per entry: alias_id<TAB>file_id<TAB>index (ids
    // on 63 bits in hex, index: the entry's rank in its alias)
    struct SoundLinkLayout
    {
        int64_t Aliases = 0, AliasCount = 0, AliasSize = 0, AliasHash = 0, Entries = 0, EntryCount = 0, EntrySize = 0, EntrySound = 0;
        // Black Ops 4: the bank is the "sound" asset (SndBank) and an entry holds its file's hash
        // itself (SndAlias assetId), not a pointer
        const char* Bank = nullptr;   // nullptr: soundbank and soundbanktransient
        bool SoundIsHash = false;
    };
    void ExportsSoundLinks(const SoundLinkLayout& L);
    // The asset references kind (Exports(Kind::AssetRefs, ...)): what each zone-level asset (but
    // the bulk ones: images, materials, models, meshes, anims, sounds, shaders, the map's world)
    // names. One CSV per zone, asset_type,asset_id,what,value: "hash" a 64-bit value of its data
    // that is an asset's hash (bit 63 set) or could be one (not a pointer, 2^40 or more), "ptr" the
    // id of a zone-level asset of this zone it points to (with its type), "str" a string it holds
    // (through Decrypt when the game encrypts them). Ids on 63 bits (an asset that keeps no hash
    // in front: @ and its position in the zone); values are not checked: a join on known ids
    // sorts them out. Kept: bulk types written all the same (Cold War's materials, models and
    // images), their reads of more than KeptReadMax bytes (pixels, vertices, constants) giving
    // their pointers alone
    static constexpr int64_t KeptReadMax = 0x200;
    void ExportsAssetRefs(std::function<std::string(const std::string&)> Decrypt = nullptr, std::set<std::string, std::less<>> Kept = {});
    // The techsets kind (Exports(Kind::Techsets, ...), Techsets.h), for Modern Warfare III, Black
    // Ops 6 and 7: the zone's techsets, their shaders (bytecode from the zone or the install's
    // packages) and its materials' bindings, read by the game's Format. Names: an asset's name from
    // the u64 at its start (Vanguard's: a string pointer), in place of the known hashes'
    void ExportsTechsets(std::shared_ptr<const Techsets::Format> F, std::function<std::string(uint64_t)> Names = nullptr);
    // The script bundles kind (Exports(Kind::ScriptBundles, ...), ZonekitZone.Bundles.cpp), for Black
    // Ops 6 and 7: a scriptbundle {hash 0, settings type hash, key/value table}; a table {keys'
    // FNV-1a 64 (sorted), script identifier hashes (var_<hash>), entries {u8 type, value at 8}, u32
    // count}; Types maps a type code to its value. One JSON per bundle, bundles/<zone>/<name>.json
    struct ScriptBundleLayout
    {
        int64_t TypeHash = 8, Table = 0x10;
        int64_t Keys = 0, ScriptHashes = 8, Entries = 0x10, Count = 0x18;
        // an array: Black Ops 7 {u8 element type, 8-byte elements at 8, u32 count 0x18}; Black Ops 6
        // {16-byte entries typed one by one at 0, u32 count 0x10} (ArrayType -1, ArrayStride 0x10)
        int64_t ArrayType = 0, ArrayElements = 8, ArrayCount = 0x18, ArrayStride = 8;
        // by type code, Black Ops 6 and 7's loader (BO7 0x3888060): 6 and 7 a table, 8 an array,
        // 9 and 18 a record, 11 and 17 a hash, 4 a localized string's hash, 15 an asset's; 10,
        // 12-14, 16 written raw
        std::vector<BundleValue> Types = { BundleValue::Raw,    BundleValue::Bool,   BundleValue::Int,         BundleValue::Float,
                                           BundleValue::Localize, BundleValue::String, BundleValue::Struct,     BundleValue::KeyedStruct,
                                           BundleValue::Array,  BundleValue::Anim,   BundleValue::Raw,         BundleValue::Hash,
                                           BundleValue::Raw,    BundleValue::Raw,    BundleValue::Raw,         BundleValue::Asset,
                                           BundleValue::Raw,    BundleValue::Hash,   BundleValue::Anim };
        // the settings type's name hash, which proves a name found for it ("type_name"): Black Ops 6
        // and 7's FNV-1a 64 of the lowercase name, 63 bits (itemspawnlist 729e042db93842a1)
        std::function<uint64_t(const std::string&)> TypeNameHash = [](const std::string& S) {
            uint64_t H = 0xCBF29CE484222325ull;
            for (const char C : S) H = (H ^ (uint8_t)(C >= 'A' && C <= 'Z' ? C + 0x20 : C)) * 0x100000001B3ull;
            return H & 0x7FFFFFFFFFFFFFFFull;
        };
    };
    void ExportsScriptBundles(const ScriptBundleLayout& L, std::function<std::string(const std::string&)> Decrypt = nullptr);
    // The zone's script bundles holding a string field Must (the FNV-1a 64 of its key), read
    // without their trees: their top-level strings (through Decrypt) and hashes (a localize, hash
    // or asset value: its raw 8 bytes) by key, and each record among their fields holding a
    // localized "label" with its "arguments" (each argument record's first string, in key order:
    // what the label's &&1, &&2... stand for). Bundle: its name as the script bundles kind gives
    // it (Context::Wants')
public:
    struct BundleItem
    {
        struct Label
        {
            uint64_t Key = 0;
            std::vector<std::string> Args;
        };
        std::string Bundle;
        int64_t Pos = -1;   // the bundle in the zone
        std::map<uint64_t, std::string> Strings;
        std::map<uint64_t, uint64_t> Hashes;
        std::vector<Label> Labels;
    };
    std::vector<BundleItem> BundleItems(const ScriptBundleLayout& L, uint64_t Must,
                                        const std::function<std::string(const std::string&)>& Decrypt = nullptr) const;

protected:
    // Another asset type holding a script bundle's key/value table at Table (Black Ops 7's mapinfo
    // at 0xc8), written by K the same way: <kind>/<zone>/<name>.json, plus its string fields (by
    // name, from Strings) and hash fields (Hashes); its name, when no index knows its hash, the one
    // of its strings or of the zone's name whose NameHash equals it
    struct BundleOwner
    {
        std::string Type;
        int64_t Table = 0x10, TypeHash = -1;
        std::vector<std::pair<std::string, int64_t>> Strings, Hashes;
        std::function<uint64_t(const std::string&)> NameHash;
        // set: each tree once read (its name and settings type found), before it is written or
        // handed to Context::OnTree: a game names the fields it has proven (Black Ops 7's perks)
        std::function<void(nlohmann::ordered_json&)> Annotate;
    };
    void ExportsBundleTrees(DiskGame::Kind K, std::vector<BundleOwner> Owners, const ScriptBundleLayout& L,
                            std::function<std::string(const std::string&)> Decrypt = nullptr);
    // A struct dumps kind (Exports(K, ...), ZonekitZone.Dump.cpp), for assets whose fields nobody
    // has named yet: each asset of Types (zone-level or inlined in another), once per type and
    // hash, as JSON: its struct by offset, each 4-byte word read as a plausible float or an
    // integer, a pointer field followed: a string, another asset (its type and name), or a block
    // the walk read (its size: the largest read starting there), dumped the same way; a pointer
    // left unlinked by the walk (an asset of another zone) as its hash and the type its chain
    // reads. Keys are offsets: two assets of a type diff field by field. An asset is named by its
    // hash, else by the string its NameAt field points to, else after the one asset of Types
    // pointing to it (#n: the n-th of its type there). <kind>/<zone>/<type>/<name>.json
    // A field named once proven: shown as "<offset> <name>" (the offset kept, so a dump still diffs
    // by offset), its value read as Kind says ("i32", "f32", "u16x2" two u16 as [low, high]; "" the
    // dump's own guess; "hash" an 8-byte hash, {"id", "name" when known}, or 0); public: a game
    // family's helpers name them
public:
    // "rows": a pointer the walk links to nothing (the zone keeps it as -1, inline), to CountAt's u32 (the same
    // block's) times Stride bytes: the asset's one read of that size that no pointer of it names
    struct DumpField
    {
        std::string Name, Kind;
        int64_t CountAt = 0, Stride = 0;
    };

protected:
    struct DumpType
    {
        std::string Type;
        int64_t NameAt = -1;   // the field pointing to its name, -1: none
        // its named fields by path from the asset ("0x0020/0x1afb": a field of the block at 0x20)
        std::map<std::string, DumpField> Fields;
        int64_t IdAt = 0;   // the field holding its 63-bit name hash
    };
    // NamesFrom: a gdt type of the profile (<profile>/gdt/<type>/, Gdt::Type::NamedFields) whose layouts
    // name more fields of these types: the names the game's own field list gives ("source": "engine"),
    // a 4-byte number as its form says (an array's elements name[i]), a pointer or hash as the dump
    // guesses; bytes and the "observed" names are left out, a field the game names itself kept
    void ExportsStructDumps(DiskGame::Kind K, std::vector<DumpType> Types, std::function<std::string(const std::string&)> Decrypt = nullptr,
                            std::string NamesFrom = std::string());
    // A kind written as one JSON per zone-level asset of Type (Black Ops 4 and Cold War's script
    // bundles): Read gives its text and the folder it goes in under its zone ("" none; false: not
    // read, a failure; true with no text: nothing to write, a name-only header). Reads: the asset's
    // reads (position, size) in walk order, where a block the zone keeps inline is. Named by the hash
    // at its offset 0 (HashName, else <Type>_<hex>): <kind>/<zone>/[<folder>/]<name>.json, indexed
    using JsonAssetReader =
        std::function<bool(int64_t Pos, const std::vector<std::pair<int64_t, int64_t>>& Reads, std::string& Folder, std::string& Json)>;
    void ExportJsonAssets(DiskGame::Kind K, const DiskGame::Context& C, DiskGame::Totals& T, const char* Type, const JsonAssetReader& Read);
    // A Lua file's name ending as its bytes are: .luac for compiled bytecode (ESC "Lua", LuaJIT's
    // ESC "LJ"), else .lua (in place of the name's own .lua or .luac); deflated bytecode (zlib)
    // inflated first
    static void NameLua(std::string& Name, std::vector<uint8_t>& Bytes);

    // The data kind's string tables (ZonekitZone.Tables.cpp, Exports(Kind::Data, ...)): each
    // top-level asset of Type, named by AssetName(Kind::Data) (a reference left out), its cells
    // read by Read (Columns x Rows, row by row; false: not read, a failure) and written as CSV by
    // ExportWriters::WriteStringTable.
    using StringTableReader = std::function<bool(int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells)>;
    void ExportStringTables(const DiskGame::Context& C, DiskGame::Totals& T, const char* Type, const StringTableReader& Read);
    // The classic string table: i32 column and row counts at ColumnsAt and RowsAt, the cells at the
    // pointer at CellsAt, Cell bytes each, a string pointer first (CoD4 to WWII, CODOL)
    struct StringTableLayout
    {
        int64_t ColumnsAt = 8, RowsAt = 0xc, CellsAt = 0x10, Cell = 0x10;
    };
    bool StringTableCells(int64_t Pos, const StringTableLayout& L, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) const;
    // A hash a table cell or a hashed name holds, by name: HashName's, else the package index's
    // asset and string names; "" when none knows it
    std::string KnownHash(uint64_t Hash) const;
    // The column string table of Modern Warfare III, Black Ops 6 and 7 (0x28): {hash, i32 columns 8,
    // rows 0xc, columns 0x18 of 0x28 bytes {type u8 0, u16 values 2, u16 rows 4, a u16 value index
    // per row 0x10, the values 0x20}}, each value written as acts writes it: a string as it is
    // (through Text: a cipher), an int, a float, TRUE/FALSE, a hash as its prefix and name (#, %#,
    // @#, x32#; Black Ops 6 and 7 also o#, s#, &#; MWIII's localized strings & and a&)
    enum class ColumnTypes { Mwiii, Bo6 };
    bool ColumnTableCells(int64_t Pos, ColumnTypes Types, const std::function<std::string(const std::string&)>& Text, uint32_t& Columns,
                          uint32_t& Rows, std::vector<std::string>& Cells) const;
    // The data kind's string tables of Modern Warfare III, Black Ops 6 and 7, by ColumnTableCells
    void ExportsColumnTables(ColumnTypes Types, std::function<std::string(const std::string&)> Text);

    // A hash field's name ("" when the index does not know it) and the bits a hash field holds
    // (the gdt kind); a game whose fields hold hashes says both.
    virtual std::string HashName(uint64_t Hash) const { return std::string(); }
    virtual uint64_t HashBits() const { return ~0ull; }
    // The asset of a type at Pos by name: a model or an animation as their exporters name them,
    // any other by the hash at its first field (hash_<hex> when not known)
    std::string NamedAsset(const std::string& Type, int64_t Pos) const;

    // A ScriptReader for an IW scriptfile, 64-bit: name 0, compressedLen 8, len 0xc, bytecodeLen
    // 0x10, the zlib stack 0x18, the bytecode 0x20; read as gsc-tool's .gscbin
    bool ReadScriptFile(int64_t Pos, Scripts::Script& Out) const;
    // The scripts kind of a game whose scripts are its scriptfile assets (ReadScriptFile)
    void ExportsScriptFiles(const Scripts::Vm& Vm);

    template <class T>
    static T At(ByteView Buf, int64_t Off) { return ExportNaming::At<T>(Buf, Off); }

    // CoDAssets' package cache, which the live readers read pixels and meshes through, set to the
    // one Make gives while the zone is served (On), the previous one back when it is not
    void ServePackages(bool On, const std::function<std::shared_ptr<CoDPackageCache>()>& Make);
    // A package cache that reads through one every zone of the run shares (its objects only:
    // Exists and the file system answer as an empty cache's)
    static std::shared_ptr<CoDPackageCache> SharedPackages(std::shared_ptr<CoDPackageCache> Packages);

    // The zone's script strings by slot, which SlotString names bones and notetracks with: the
    // game fills them when the zone opens (Fixups, or Handlers when they depend on the bytes only)
    std::vector<std::string> Slots;
    // Count script string slots of SlotSize bytes (4 or 8) from First: a slot equal to Marker holds
    // a string whose text follows the slots, in slot order; the others hold none ("")
    static std::vector<std::string> InlineStrings(ByteView Zone, int64_t First, uint64_t Count, int SlotSize,
                                                  uint64_t Marker);
    // A string handler for Handlers(): the served zone's slot, else bone_<n>
    static std::string SlotString(uint64_t Index);
    // The session's handlers are plain functions: they reach the zone served now (opened or
    // resumed last, not parked since) through this
    template <class Z>
    static Z* ServedZone() { return static_cast<Z*>(Serving); }
    bool IsServed() const { return Serving == this; }
    // The textures the models (or an effect's materials) named, written by this zone's image
    // exporter (Only those names); what it does not hold is needed from the zone that defines it.
    void ExportTextures(const std::set<std::string>& Names, const DiskGame::Context& C, DiskGame::Totals& T);
    // the kind's assets of the type, each by the live reader (a game wrapping its model kind calls it)
    void ExportLive(DiskGame::Kind K, const char* Type, const DiskGame::Context& C, DiskGame::Totals& T);

private:
    static ZonekitZone* Serving;

    bool OpenSteps(std::string& Error);   // Open's steps, each lapped

    // the session just began (opened or resumed, its lock held): the zone becomes Serving, its
    // held packages CoDAssets' package cache until it is parked or destroyed
    void BeginServing();
    void Relocate(const ResolvedLinks& L);
    void ExportLocalize(const DiskGame::Context& C, DiskGame::Totals& T);
    // the char_heads setting's models (CharacterHeads): Bodies the model kind exported here, by
    // lower-case name -> position; written with the model kind's textures
    // (Held: the models this zone holds whole, by lower-case name)
    using HeldModels = std::unordered_map<std::string, std::pair<int64_t, std::string>>;
    HeldModels ModelsHeld() const;
    // a model of Held, or one served beside (ModelBeside), then held; nullptr when neither
    const std::pair<int64_t, std::string>* Holding(HeldModels& Held, const std::string& Name);
    // the char_pieces setting's: each of Bodies the game dresses with other models (WornPieces), whole
    void ExportComplete(const std::unordered_map<std::string, int64_t>& Bodies, const ExportWriters::ModelTextures& Tex,
                        const DiskGame::Context& C, DiskGame::Totals& T);
    void ExportWithHeads(const std::unordered_map<std::string, int64_t>& Bodies, const ExportWriters::ModelTextures& Tex,
                         const DiskGame::Context& C, DiskGame::Totals& T);
    void ExportGdt(const DiskGame::Context& C, DiskGame::Totals& T);
    // the profile's gdt types (<profile>/gdt/<type>/), read once per profile; empty and Error when they do not read
    std::vector<std::shared_ptr<const Gdt::Type>> GdtTypes(std::string& Error) const;
    // how the gdt layouts read this zone (its image, names, strings)
    Gdt::Memory GdtMemory() const;

    std::string Path, ZoneName, ProfileName;
    const DiskGame::IDiskGame* OpenerGame = nullptr;   // OpenedBy's
    std::shared_ptr<const DiskGame::ExportOptions> OpenerOptions;
    ZoneBytes Bytes;
    ZoneTables::ZoneResult R;
    mutable std::unique_ptr<ZoneTables::BlockMap> Memory;   // R's stream layout, built by TextAt
    const ExportWriters::LoadedProfile* Loaded = nullptr;
    std::shared_ptr<CoDPackageCache> Held;   // ServesPackages'
    bool Streams = false;                    // ServesPackages was asked, with packages or none
    std::unique_ptr<VirtualGameSession> Session;
    ZoneMemory::Copy ParkedImage;   // the session's relocated zone while parked
    // Serving set to this zone while served, CoDAssets' package cache while ServePackages serves:
    // under the session's lock (after Session: they end first, an exception's unwinding too)
    std::optional<CoDAssets::Scoped<ZonekitZone*>> ServingThis;
    std::optional<CoDAssets::Scoped<std::shared_ptr<CoDPackageCache>>> ServedPackages;
    bool Walked = false;
    bool SoundsWalked = false;        // a partial open's walk took every asset the sounds come from (SoundTypes)
    bool NoSoundHolders = false;      // its resume index lists none of them (one from before they were): written again
    std::string WholeWhy;             // why it was read whole for a few assets asked
    bool WholeIsQuicker = false;      // the assets asked are so much of the zone that it was read whole at once, as quick
    std::string WhyShort;             // what a partial walk stopped on
    bool Partial = false;             // opened from the resume index, only some assets walked
    std::set<std::string> Listed;     // a partial open's: the types its asset list names
    mutable ByteView ZoneView, ImageView;   // Zone() and Image()
    struct
    {
        std::vector<std::pair<uint64_t, int64_t>> Keys;
        std::map<std::pair<std::string, uint64_t>, int64_t> ByHash;
    } Whole;                          // a partial open's: its resume index's keys and hashes
    // (TakeRead) what the zone read, and when its files were written; its resume index as read, but for Whole's and WholeRanked's
    struct Read;
    std::string SourcesKey;
    std::string ResumeFile;
    ZoneResume ResumeRead;
    std::map<std::string, std::vector<int64_t>> WholeRanked;   // a partial open's: Ranked's instances
    const char* MaterialType = nullptr;   // ExportsMaterials' type: Defines lists those materials
    const char* EffectType = nullptr;     // ExportsFx's type: Defines lists those effects
protected:
    // A type whose assets the fx kind also writes, as fx/<name>.json, and Defines lists with the effects:
    // the classic Infinity Ward vector fields (vectorfields/<name>), which effects of other zones name
    const char* EffectFieldType = nullptr;
private:
    std::function<int64_t(int64_t)> CamoItemAt;   // CamoLayout::ItemAt
    const char* CamoType = nullptr;       // ExportsCamos' type: Defines lists those camos
    const char* MovieType = nullptr;      // ExportsMovies' type: Defines lists those films
    std::optional<MovieLayout> Movie;      // ExportsMovies' layout: Weighs tells each film's size and place
    // a movie asset's encodings, the largest first, each with where its pieces are; Why when one does not read
    std::vector<MovieFilm> MovieFilms(int64_t Pos, std::string& Why) const;
    // what the install index keeps of a film: its size and place (DiskGame::FilmPlace)
    void WeighMovie(int64_t Pos, DiskGame::Weight& W) const;
    std::function<XMaterial_t(uint64_t Address)> MaterialOf;   // ReadsMaterials'
    // the model kind's: the images of the material headers this zone names (MaterialImages, its
    // own or Context::MaterialsElsewhere's), for ModelTextures::Fill; empty when none is
    std::function<void(XMaterial_t& Material)> HeaderFiller(const DiskGame::Context& C);
    std::map<std::string, size_t> Counters;   // Measures() adds them to the run's totals
    std::map<std::string, size_t> SoundFileCounts;   // WriteSoundFile's with a sink, under its lock
    std::vector<std::pair<std::string, double>> Steps;   // Open's, in seconds
};
