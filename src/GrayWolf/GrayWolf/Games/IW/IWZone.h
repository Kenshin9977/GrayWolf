#pragma once

#include "ByteView.h"

// What the Infinity Ward engine's 64-bit zones (Modern Warfare 2 to WWII) share on the disk
// template: the LOD surfaces the game links at load time, the streamed-image table some titles keep
// in the .ff header, and the level's records they have in common.

#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IwBaked.h"
#include "Games/IW/IwLightGrid.h"
#include "Games/IW/IwBesideZones.h"
#include "ZonekitZone.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Maps
{
    struct WorldLayout;
}
namespace IwWeaponDefs
{
    struct Layout;
}
namespace IwWeaponStats
{
    struct ZoneView;
}
namespace IWSoundAliases
{
    struct Layout;
}
class CoDAsset_t;
class CoDPackageCache;
namespace IwEffects
{
    struct Layout;
}
struct XMaterial_t;

class IWZone : public ZonekitZone
{
public:
    using ZonekitZone::ZonekitZone;

    // The zone's script strings (Modern Warfare 2019, MWIII): count u32 at 0, 8-byte slots from 0x20
    // when the list's pointer at 8 is inline; a -2 or -1 slot's text follows the slots, in slot
    // order (iw8 0x2ddc1b0, MWIII 0x3b035b0), any other holds none here
    static std::vector<std::string> InlineScriptStrings(ByteView Z);
    // The localize entries' encrypted texts a zone holds inline (MWIII): {u64 key hash, u64 -2,
    // text}, found by their marker and the cipher's header (CipherFit::Encrypted)
    static void InlineLocalizeTexts(ByteView Z, std::vector<std::string>& Out);

    // An XModel's LOD records: a LOD holds its xmodelsurfs asset at +LodModelSurfs, and at +LodSurfs
    // the surface array the game copies from it at load time (lod.surfs = modelSurfs->surfs), which
    // the live reader follows and the zone leaves empty; XModelSurfs keeps that array at
    // +ModelSurfsSurfs.
    struct LodLayout
    {
        const char* Owner = "xmodel";   // the type holding the LOD records
        int64_t Lods = 0, LodSize = 0, LodCount = 0, LodSurfs = 0;
        int64_t MaxLods = 6, LodModelSurfs = 8, ModelSurfsSurfs = 8;
    };

    // Streamed images (Ghosts, Advanced Warfare, MWR): the .ff header, before the compressed zone,
    // holds a u32 count at 24, then that many 24-byte entries {pak word, start, end} into
    // imagefile<index>.pak, four per streamed image (base level with its whole chain, then
    // MipLevels[0..2]) in the order the zone loads its streamed images. An empty range means the
    // level has no data.
    struct PakEntry
    {
        uint64_t Pak = 0, Start = 0, End = 0;
    };

    // ComWorld's primary lights (com_map: count u32 at 0xc, array at 0x10), typed by a byte (the
    // first by default: 1 sun, 2 spot, 3 omni); the rest of a record where the title keeps it. Def: its
    // definition's name pointer, for the map debug file (-1: none).
    struct LightLayout
    {
        int64_t Size = 0, Color = 0, Dir = 0, Origin = 0, Radius = 0, CosHalfFov = 0, Def = -1;
        int64_t Count = 0xc, Array = 0x10;   // ComWorld's count (u32) and array
        int64_t TypeAt = 0;                  // the type byte (Modern Warfare 2019: 1, after the spawn flags)
        // canUseShadowMap's byte (-1: not read). cosHalfFovInner follows cosHalfFovOuter in every
        // title's record (OAT's IW3-IW5 structs, C2M's later ComPrimaryLights)
        int64_t Shadow = -1;
        int64_t Intensity = -1;              // a float beside a colour that is only a hue (-1: none)
        bool HueTimesIntensity = false;      // the two multiplied into Light::Color (WWII)
        float Unit = 0;   // MapScene::LampUnit (0: not established for the title)
    };

    // A dynamic entity's pose (a quaternion, the origin) and its model in its record
    struct DynPoseLayout
    {
        int64_t Quat = 4, Origin = 20, Model = 32;
    };

    // World vertices kept as separate streams (WWII) instead of 44-byte records: a pointer per
    // stream, the positions 3 floats, the colours 4 bytes, the uvs 2 floats, the packed normals a u32
    struct VertexStreams
    {
        int64_t Positions = 0;   // 0: the records at MapLayout::Vertices
        int64_t Colors = 0, Uvs = 0, Normals = 0, LightmapUvs = 0;
    };

    // The level of a Ghosts, Advanced Warfare or MWR map zone, where the title keeps it. GfxWorld:
    // name 8, surface count 0x1c, skies at 0x28 (their count at 0x20, a sky's image at 0x10), the
    // 44-byte vertices and u16 indices (counts, arrays), the brush models (count, array; a model's
    // size, first surface and surface count), GfxWorldDpvsStatic's static model count, 0x28-byte
    // surfaces (first vertex 4, material 0x18; triangle count, first index) and static models
    // (record size, model at 0x38). clipMap_t: two dynamic entity lists. A later title names its
    // types otherwise, moves some of these (the defaults are the Ghosts to MWR places), keeps its
    // vertices in a transient zone asset (WWII, Infinite Warfare) or as Streams (WWII).
    struct MapLayout
    {
        const char* World = "gfx_map";     // GfxWorld's type
        const char* Com = "com_map";       // ComWorld's
        const char* VertexAsset = nullptr;   // the type holding VertexCount and Vertices (null: GfxWorld)
        int64_t VertexCount = 0, Vertices = 0, IndexCount = 0, Indices = 0;
        VertexStreams Streams;
        int64_t BrushCount = 0, Brushes = 0, BrushSize = 0, BrushFirstSurface = 0, BrushSurfaceCount = 0;
        int64_t SModelCount = 0, Surfaces = 0, SModels = 0, SModelSize = 0, SModelModel = 0x38;
        int64_t SModelPlacement = 0;   // a static model's GfxPackedPlacement (MW2 Campaign Remastered: 8, after the model)
        int64_t SurfaceSize = 0x28, SurfaceFirstVertex = 4, SurfaceMaterial = 0x18;
        int64_t SurfaceTris = 0, SurfaceBaseIndex = 0;
        // the transient zone a surface's vertices are in (i32 at SurfaceTransient, -1: not read) and
        // each VertexAsset's number (i32 at TransientNumber): a level split over several (Infinite
        // Warfare's campaign, its other zones' from TransientsBeside)
        int64_t SurfaceTransient = -1, TransientNumber = 0;
        // a surface's vertices' other UV sets (WorldLayout::MoreUvs; WWII's blended surfaces)
        std::function<uint32_t(int64_t Surface, uint32_t Local, float* Out, uint32_t Max)> MoreUvs;
        // else the layer block (vertexLayerDataSize u32, vld.data; -1: not read) in the asset holding
        // the vertices: the layered materials' later layers' UVs (Maps::NamedLayerUvs), a level in one zone
        int64_t LayerDataSize = -1, LayerData = -1;
        bool LayerSecondColour = true;   // a composite of more than four layers keeps a second colour there
        const char* Clip = nullptr;
        int64_t DynCounts = 0x188, DynLists = 0x190;   // clipMap_t's two u16 counts and two pointers
        int64_t DynSize = 0, DynDestroyed = -1;
        DynPoseLayout DynPose;
        LightLayout Lights;
        int64_t ImageNameAt = 0;   // GfxImage's name, for the sky
        // Material's constants (32 bytes each: a hash, 12 bytes of name, four floats): their pointer and count
        // (u8); -1: not read. The sky's: hdrColorParms, skyRotationParms
        int64_t MaterialConstants = -1, MaterialConstantCount = 0;
        int64_t SortedSurfaces = -1;   // GfxWorldDpvsStatic's sortedSurfIndex (u32), for the skies' surfaces (-1: not read)
        // clipMap_t's brushes (MapCollision.h; none when BrushSize is 0) in the asset of type Clip
        // (col_map_sp when unset), and the MapTriggers in MapEnts (-1: not read) with its records' shapes
        Maps::ClipLayout ClipBrushes;
        int64_t Triggers = -1;
        Maps::TriggerLayout TriggerShapes;
        IwBaked::Layout Baked;         // the lightmaps (Count -1: not read)
        // the level's look, for a game whose vision scales its lights: read once they are, before the lamps are baked;
        // returns that scale
        std::function<float(Maps::MapScene&)> Look;
        IwLightGrid::Layout LightGrid;   // the placed models' light (Grid -1: not read)
        // the entity string's keys by number (Ghosts on: their script strings' token ids)
        std::span<const std::pair<uint32_t, const char*>> EntityKeys;
    };
    // Advanced Warfare's and MWR's clipMap_t brushes (the same shapes in both)
    static Maps::ClipLayout AwClipBrushes();

    // The install whose index says which zones hold what this one names only (ZonesHolding)
    void SetInstall(const DiskGame::IDiskGame* G, const DiskGame::ExportOptions& O, const std::string& I)
    {
        Owner = G, Options = O, Install = I;
    }
    // with the material headers other zones' books filled (BookMaterialsElsewhere), and those none did
    void Measures(DiskGame::Totals& T) const override;

protected:
    // GfxWorld's skies: their count and array, a GfxSky's size and its skyStartSurfs (u32, their count
    // first in it), and the table those number, GfxWorldDpvsStatic's sortedSurfIndex (u16 or u32)
    struct SkyList
    {
        int64_t Count = 0, Skies = 0, Size = 0x20, Surfaces = 8, Sorted = -1;
        int SortedBytes = 4;
    };
    // The surfaces of the world at World (its surfaces as L has them) drawn with its skies' images: the
    // boxes left out of an export whose sky is that image, which the import script draws in the world's
    // background (WorldLayout::Skip). Counted: map_sky_triangles_skipped.
    std::unordered_set<uint32_t> SkySurfaces(int64_t World, const SkyList& S, const Maps::WorldLayout& L);
    const DiskGame::IDiskGame* Owner = nullptr;
    DiskGame::ExportOptions Options;
    std::string Install;
    // The install index's zones holding what this zone names only (IWZone.Elsewhere.cpp): Find gives
    // the index's zones for wanted item K (DefinedIn, PartIn), this zone left out. First: each
    // item's first such zone, in the install's order; else the fewest holding them all, the one
    // holding the most first (IwBeside::Cover). The index is read, or built (this zone's session
    // parked meanwhile). Paths: their fast files; NotIndexed: the items no zone holds. False when
    // there is no install or no index.
    bool ZonesHolding(size_t Count, const std::function<std::vector<size_t>(const DiskGame::ZoneIndex& Index, size_t K)>& Find, bool First,
                      std::vector<std::string>& Paths, size_t& NotIndexed);
    // The LODs whose xmodelsurfs is a name-only header here (",name": the game finds the surfaces by
    // name in the zone defining them, Modern Warfare 2019's viewhands_base_iw8 of common_mp in
    // global_stream_mp): a LOD's offset, its xmodelsurfs' key
    using LodList = std::vector<std::pair<int64_t, uint64_t>>;
    // an xmodelsurfs' key in the install index's parts: the FNV-1a of its lower-case name
    static uint64_t SurfsKey(const std::string& Name);
    // what other zones' LODs name only and this one holds (IDiskZone::Parts): its xmodelsurfs with
    // surfaces, by that key
    void SurfsParts(const LodLayout& L, std::vector<std::pair<std::string, uint64_t>>& Out) const;
    // those LODs of the models (by their offset) Wanted says
    LodList LodsElsewhere(const LodLayout& L, const std::function<bool(int64_t Model)>& Wanted);
    // Points each LOD whose xmodelsurfs one of From's zones holds at it and its surfaces, as the
    // game's load-time fixup would (lod.surfs = modelSurfs->surfs); returns how many
    size_t LinkLods(const LodLayout& L, const IwBeside::Set& From, const LodList& Lods);
    // The zones the install index's parts say hold them loaded beside (Games/IW/IwBesideZones.h, the
    // zone giving the most first), placed from Above up when it is past this zone's end, and the
    // LODs linked. Once per zone, before the models are read; the title serves MeshZones (Served)
    void LoadMeshesBeside(const LodLayout& L, const std::function<bool(int64_t Model)>& Wanted, uint64_t Above = 0);
    IwBeside::Set MeshZones;
    bool MeshZonesTried = false;
    // The material books (Games/IW/IWMaterialBooks.h) of those zones, kept under --cache (or the
    // temporary folder) by profile
    std::unique_ptr<IWMaterialBooks::Lookup> MaterialBooks(const IWMaterialBooks::Layout& L, std::vector<std::string> Paths) const;
    // The materials this zone names only (headers, IsReference) and defines nowhere, by the name
    // they stand for (Referenced)
    std::vector<std::string> MaterialHeaders() const;
    // The books (L) of the zones holding the materials this zone's models name only (Count wanted
    // items found as ZonesHolding finds them): MaterialsElsewhere, what a model reader looks a
    // material up in. Once per zone, before its models are read.
    void BookMaterialsElsewhere(size_t Count, const std::function<std::vector<size_t>(const DiskGame::ZoneIndex& Index, size_t K)>& Find,
                                bool First, const IWMaterialBooks::Layout& L);
    std::unique_ptr<IWMaterialBooks::Lookup> MaterialsElsewhere;
    size_t MaterialsNotIndexed = 0;
    // A hashed material's images as MaterialsElsewhere has them, each named by Named(its image's
    // hash); the engine's fill-ins ($white, $black...) are no zone's to write and left out
    bool HashedImagesElsewhere(const std::string& Hash, IWMaterialBooks::ImageList& Out, const std::function<std::string(uint64_t)>& Named) const;
    // A zone string's text through the profile's string cipher (Games/Common/StringCipher.h,
    // strings.cipher.txt): false when it is encrypted and no table knows its cipher; Sure as
    // StringCipher::Decrypt's
    bool CipherDecrypt(const std::string& Raw, std::string& Text, bool* Sure = nullptr) const;
    // A localized text (LocalizeEntry's): decrypted, and left empty when a table rebuilt from the
    // zones may have it wrong (StringCipher::Trusted; counted localize_hash_failed, localize_guessed)
    bool LocalizedText(const std::string& Raw, std::string& Text) const;
    // Whether the cipher's table is one rebuilt from the install's zones (no strings.cipher.txt in
    // the profile, none published for the build): its texts may be wrong, as its hash check tells
    // (StringCipher::HashChecks)
    bool CipherRebuilt() const;
    // A zone string's text, decrypted when it is encrypted (CipherDecrypt), else as it is
    std::string Decrypted(const std::string& Raw) const
    {
        std::string Text;
        return CipherDecrypt(Raw, Text) ? Text : Raw;
    }
    // A transient zone's vertex records held by another zone (a level's _tr zone): its bytes, where
    // the records are in them, how many
    struct TransientVertices
    {
        ByteView Bytes;
        int64_t Vertices = -1;
        uint32_t Count = 0;
    };
    // The transient zones of the level other zones hold, by number (none by default)
    virtual void TransientsBeside(std::map<int32_t, TransientVertices>&) {}
    // ReadMap for a title of MapLayout's family, its materials read by the live reader
    bool ReadLevel(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const MapLayout& M,
                   const std::function<XMaterial_t(uint64_t)>& Material);
    // clipMap_t's two dynamic entity lists (u16 counts at Counts, pointers at Lists): records of
    // Size bytes, a quaternion at 4, the origin at 20, the model at 32 unless Pose says otherwise
    // (the destroyed one at Destroyed, -1: none), placed as dynent_<list>_<k>
    void AddDynamicEntities(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const char* Clip, int64_t Counts,
                            int64_t Lists, int64_t Size, int64_t Destroyed, const DynPoseLayout& Pose);
    // with the default pose (an overload: clang builds no `= {}` of a nested struct with member
    // initializers inside the enclosing class)
    void AddDynamicEntities(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const char* Clip, int64_t Counts,
                            int64_t Lists, int64_t Size, int64_t Destroyed = -1)
    {
        AddDynamicEntities(Scene, Models, Clip, Counts, Lists, Size, Destroyed, DynPoseLayout());
    }
    void AddPrimaryLights(Maps::MapScene& Scene, const LightLayout& L, const char* ComType = "com_map");
    // what the lightmaps' reader (Games/IW/IwBaked.h) needs of the zone: the world at World, the lights
    IwBaked::Source BakedSource(int64_t World, const LightLayout& L, const char* ComType, int64_t Exponent);
    // The level's look (IWZone.Look.cpp, Games/IW/IwLook.h). The four floats of the constant of the material at
    // Pos whose name starts with Name (MapLayout's places); false when it has none
    bool MaterialConstant(int64_t Pos, const MapLayout& M, const char* Name, float Out[4]) const;
    // the sky's look from the material it is drawn with (its factor, its turn), the panorama then in the sun's unit
    void SkyFromMaterial(Maps::MapScene& Scene, int64_t Material, const MapLayout& M);
    // a rawfile's text by its name, "" when the zone holds none
    std::string RawfileText(const std::string& Name, const RawLayout& L) const;
    // vision/<map>.vision into Scene.Vision; the one Infinite Warfare names by a string of a list (its name not read)
    // Common: the zones that may hold it when the level's own has none, the first read first
    bool ReadVision(Maps::MapScene& Scene, const RawLayout& L, const std::vector<std::string>& Common = {});
    // A zone file beside this one, or in a folder there (a language's), read and walked; false: none
    bool LoadBeside(const std::string& File, IwBeside::Set& Beside);
    // the light set of maps/createart/<map>_lightsets_hdr.csv, this zone's or the localized zones' the game loads
    // with it (fra_<map>, fra_patch_<map>)
    bool ReadLightSet(Maps::MapScene& Scene);
    // the two and what the games' passes make of them, for the titles from Advanced Warfare on: the frame's exposure,
    // its tone curve, the film, and the sky's factor when the vision holds it (Infinite Warfare)
    void ReadLook(Maps::MapScene& Scene, const std::vector<std::string>& Common = {});
    // the level's fog off its art script (maps/createart/<map>_art.gsc, _fog.gsc, or _fog_hdr.gsc first) or its vision
    void ReadFog(Maps::MapScene& Scene, const RawLayout& L);
    // Ghosts' look: the vision's sky factor and its tonemapping asset (the frame's exposure, a Hable curve)
    // Returns that strength of the primary lights, for the lamps baked with the lightmaps
    float ReadIrisLook(Maps::MapScene& Scene);
    // Modern Warfare 2's and 3's look, drawn in display values without an exposure: the vision's film and its
    // strength of the primary lights, whose colours the exe then makes linear from sRGB (after AddPrimaryLights)
    static void DisplayLight(const Maps::MapScene& Scene, float Color[3]);   // one light's colour made so
    void ReadDisplayLook(Maps::MapScene& Scene, const RawLayout& L);
    // brings a zone file of the install beside this one when its storage holds it (Battle.net); false: none
    virtual bool PullBeside(const std::string&) { return false; }

    // Writes every LOD's surface pointer as that fixup does; Elsewhere gives the surfaces of a LOD
    // whose xmodelsurfs (its zone position) holds none here, 0 for none. Returns the LODs left
    // without surfaces.
    size_t LinkLodSurfaces(const LodLayout& L, const std::function<uint64_t(int64_t ModelSurfs)>& Elsewhere = nullptr);

    std::unordered_map<int64_t, std::array<PakEntry, 4>> Streams;   // image position -> entries
    // Streams for the images whose byte at StreamedAt is set, in walk order
    void ReadStreams(int64_t StreamedAt);
    // What a pak word means to the game's order (its own whole word unless the title packs more)
    virtual uint64_t PakOf(const PakEntry& E) const { return E.Pak; }
    // Streams' images in pak order: the game lays its streamed data out to be read front to back
    std::vector<int64_t> StreamOrder() const;
    // An image's pak entries mixed into its content key
    void MixStreams(int64_t Pos, ExportWriters::ContentKey& Key) const;
    // The file a stream entry names (Ghosts, Advanced Warfare): imagefile<word >> 16>.pak beside the
    // .ff, the .ff itself for index 0
    std::string StreamPak(const PakEntry& E) const;
    // The zone's script strings (Ghosts, Advanced Warfare, MWR): count u64 at 0x48, the list's
    // marker at 0x50, marker-tested slots from 0x70, then their text
    std::vector<std::string> HeaderScriptStrings() const;
    // The sound kind of Ghosts, Advanced Warfare and MWR (IWZone.Sounds.cpp): every alias list's
    // file specs through the live reader (Add: the game's AddAliasSounds over the list at Address),
    // written from Install's soundfile<N>.pak (a language folder when localized), then the alias CSV
    using AliasSounds = std::function<void(uint64_t Address, const std::string& Name, std::set<uint64_t>& Unique, std::vector<CoDAsset_t*>& Found)>;
    // (Packages: the install's packages already open, a Battle.net storage's; else Install's folder)
    void ExportPakSounds(const DiskGame::Context& C, DiskGame::Totals& T, const std::string& Install, bool EmptyFileFails,
                         const IWSoundAliases::Layout& Aliases, const AliasSounds& Add, std::shared_ptr<CoDPackageCache> Packages = nullptr);
    // The sounds of the sound banks (.sabl, .sabs) at these paths, through SABSupport, each written
    // under its folder in the bank (sounds/cp/dlc4/p6/i/) in the saved sound format; a sound both
    // banks hold once, from the one holding more of it. Patches: the zone's patch_ banks (Modern
    // Warfare 2019), loaded with its own: an entry of theirs replaces the bank entry of the same key
    // and adds the keys the banks lack
    void ExportSoundBanks(const std::vector<std::string>& Banks, const DiskGame::Context& C, DiskGame::Totals& T,
                          const std::vector<std::string>& Patches = {});
    // The file ExportSoundBanks writes a bank's sound Name (cp\dlc4\x.pn.75.36000.french) to,
    // under the sound kind's folder: cp/dlc4/x<Extension>, each part made safe
    static std::string SoundBankFile(const std::string& Name, const std::string& Extension);
    // Defines' images: Streams' and Also's, those named in place (at their position + NameAt)
    void DefineStreamed(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out, int64_t NameAt, const std::vector<int64_t>& Also = {}) const;
    // The rawfile kind as Ghosts to MW2019 keep it (IwRawData.cpp): rawfile {name, u32 compressed
    // size 8, size 0xc, buffer 0x10} (zlib when compressed), LuaType {name, i32 size 8, buffer 0x10}
    // named .lua/.luac
    void ExportsIwRawfiles(const char* LuaType = "luafile");
    // The data kind's string tables as Ghosts to WWII keep them: stringtable {name, columns 8, rows
    // 0xc, 16-byte cells {string, hash} at 0x10}
    void ExportsIwStringTables();
    // The weapons kind (the weapon and attachment assets as struct dumps, named by the string at
    // their 0, the layout's fields named) and the weaponstats kind (IwWeaponDefs) of the games
    // keeping the classic WeaponDef, Ghosts to WWII
    void ExportsIwWeapons(const IwWeaponDefs::Layout& L);
    // The zone's weapons as the weapon files IwWeaponDefs makes, documents "weapons/<name>" in the
    // order of their paths (OAT's paths and order: the anim owners read them as OAT's weapon files)
    void IwWeaponFiles(const IwWeaponDefs::Layout& L, std::vector<std::pair<std::string, std::string>>& Out) const;
    // what IwWeaponDefs reads of the walked zone
    IwWeaponStats::ZoneView WeaponView() const;
    // The material kind (its techset, images and blend as JSON, its images by the image kind) and
    // the fx kind (IwEffects.h, a material visual with its images when the run exports images) of
    // Ghosts, Advanced Warfare and MWR: Read the game's material reader, TechsetAt where its
    // Material keeps the techniqueSet pointer (IwEffects.cpp)
    void ExportsIwEffects(const IwEffects::Layout& L, std::function<XMaterial_t(uint64_t Address)> Read, int64_t TechsetAt);
};
