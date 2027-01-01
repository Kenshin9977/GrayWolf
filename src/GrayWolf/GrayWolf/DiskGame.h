#pragma once

#include "InGameNames.h"

// The template every game's offline extraction fills in. A game gives an IDiskGame (what it is,
// which zones to read, how to open one, the settings it takes) and its zones an IDiskZone (an
// exporter per asset kind it supports). Export is the one use case: the zone loop, the kinds, the
// output layout out/<game>/<kind>/ and the failures - no game writes its own. The CLI
// (DiskGameCli.h) and the GUI's disk panel are its two adapters; both fill ExportOptions.
// A reader family implements IDiskZone once (ZonekitZone for the zonekit table walker); a game
// then only supplies that family's hooks. Games register from Games/<game>/DiskGame.cpp.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json_fwd.hpp>
#include <wolff/InstallIndex.h>

#include "Languages.h"

namespace AnimOwners { struct Book; }

namespace DiskGame
{
    // The asset kinds, one row each in Kinds below. A new kind is a row there (and here) plus its
    // exporter in the readers that support it: --type, the report and the GUI read the table.
    enum class Kind { Model, Anim, Image, Sound, Rawfile, Data, Localize, Map, Script, Gdt, Fx, MaterialLinks, SoundLinks, AssetRefs, Techsets, ScriptBundles, Weapons, WeaponStats, MapInfo, Scriptables, MapEnts, AiTypes, Material, Perks, Camo, Video, AnimClasses };

    struct KindInfo
    {
        Kind Id;
        const char* Name;     // --type and the saved GUI choice: "model"
        const char* Folder;   // <out>/<game>/<folder>/ and the report's prefix: "models"
        const char* Label;    // the GUI checkbox
        bool ByDefault = true; // part of a run that names no kind
        bool Research = false; // a data dump for naming or reading the game, not an asset: the GUI folds it away
    };
    // A vector field an effect of another zone names, listed with the effects (vectorfields/<name>) for an
    // export to find it: never an effect to pick
    inline bool IsEffectField(Kind K, const std::string& Name) { return K == Kind::Fx && Name.starts_with("vectorfields/"); }
    inline constexpr KindInfo Kinds[] = {
        { Kind::Model, "model", "models", "Models" },
        { Kind::Anim, "anim", "anims", "Anims" },
        { Kind::Image, "image", "images", "Images" },
        { Kind::Sound, "sound", "sounds", "Sounds" },
        { Kind::Rawfile, "rawfile", "rawfiles", "Rawfiles" },
        { Kind::Data, "data", "data", "Data" },
        { Kind::Localize, "localize", "localize", "Localize" },
        // the level itself: world geometry, static models, clip map, entities
        { Kind::Map, "map", "maps", "Maps" },
        // the game's scripts, source or compiled (ScriptExport.h); asked for by name only
        { Kind::Script, "script", "scripts", "Scripts", false },
        // assets as Black Ops 3 Mod Tools GDT entries: BO3 own, a later title ported (Gdt.h); by name only
        { Kind::Gdt, "gdt", "gdt", "BO3 GDT entries", false },
        // effects as data: each effect's elements, their timings and what they draw, as JSON
        // (Games/Treyarch/TreyarchEffects.h); asked for by name only. A side kind of the install index, on a
        // shelf of its own (ZoneIndex). A picked one brings what it draws and runs (Context::Brings)
        { Kind::Fx, "fx", "fx", "Effects (JSON)", false },
        // which images each material names, one CSV per zone (ZonekitZone::ExportsMaterialLinks):
        // for naming work on hashed images; asked for by name only
        { Kind::MaterialLinks, "matlinks", "matlinks", "Material image links (CSV)", false, true },
        // which sound files each sound alias plays, one TSV per zone (ZonekitZone::ExportsSoundLinks):
        // for naming work on hashed sounds; asked for by name only
        { Kind::SoundLinks, "sndlinks", "sndlinks", "Sound alias links (TSV)", false, true },
        // what each asset of a zone references, one CSV per zone (ZonekitZone::ExportsAssetRefs):
        // for naming work; asked for by name only
        { Kind::AssetRefs, "refs", "refs", "Asset references (CSV)", false, true },
        // each techset of a zone: its techniques, their shaders (bytecode and reflection), the
        // arguments binding code and material data to registers, the materials' bindings, one folder
        // per zone (Techsets.h): for porting materials into the game; asked for by name only
        { Kind::Techsets, "techsets", "techsets", "Techsets, shaders and material bindings", false, true },
        // the settings assets scripts read with getscriptbundle, one JSON per bundle under its zone
        // (ZonekitZone::ExportsScriptBundles): the numbers behind perks, upgrades, ammo mods...;
        // asked for by name only
        { Kind::ScriptBundles, "bundles", "bundles", "Script bundles (JSON)", false, true },
        // the weapon assets (weapon, its tunables, accuracy, trigger, archetype, blueprint, attachments)
        // as raw struct dumps, one JSON per asset under its zone and type (ZonekitZone::ExportsStructDumps):
        // every field by offset, the blocks it points to followed; for naming the fields; by name only
        { Kind::Weapons, "weapons", "weapons", "Weapon data (struct dumps, JSON)", false, true },
        // the weapons' stats in user units, one row per weapon and tunables set (CSV + JSON, README with
        // the units and formulas), only the proven fields; each zone adds its facts, the table is
        // rebuilt from all of them (Games/IW/IwWeaponStats.h); by name only
        { Kind::WeaponStats, "weaponstats", "weaponstats", "Weapon stats (CSV + JSON)", false, true },
        // each map's settings asset as JSON, its key/value tree as the bundles kind writes it (Black
        // Ops 7's mapinfo: what getactivemapinfobundle() returns: destructibles, their loot...); by name only
        { Kind::MapInfo, "mapinfo", "mapinfo", "Map info (JSON)", false, true },
        // the scriptable assets (and their variants) as struct dumps, one JSON per asset under its zone
        // and type (ZonekitZone::ExportsStructDumps); by name only
        { Kind::Scriptables, "scriptables", "scriptables", "Scriptables (struct dumps, JSON)", false, true },
        // a map zone's entities, one line per key/value pair "entity_index<TAB>key<TAB>value", one TSV per
        // zone (Black Ops 6 and 7: the entity strings, spawn points, scriptable instances); by name only
        { Kind::MapEnts, "mapents", "mapents", "Map entities (TSV)", false, true },
        // each AI type's settings as JSON, its key/value tree as the bundles kind writes it (Black Ops
        // 7's aitype: the AI's settings bundle, its shared functions' settings...); by name only
        { Kind::AiTypes, "aitypes", "aitypes", "AI types (JSON)", false, true },
        // each material as JSON (its techset, images and blend factors) and its images: what an
        // effect draws with, pulled from the zone that defines it (ZonekitZone::ExportMaterials,
        // FxPreview reads them); by name only
        { Kind::Material, "material", "materials", "Materials (JSON + images)", false, true },
        // the perks (Black Ops 7 and Modern Warfare 4's perk asset: its key/value settings tree, the
        // values the game reads from it named with their units) and the player's base settings
        // they scale (health, sprint speeds), one JSON per asset under its zone; by name only
        { Kind::Perks, "perks", "perks", "Perks (JSON)", false, true },
        // the weapon camos (Black Ops 4, Cold War, 6 and 7, Modern Warfare 2019, III and 4, Vanguard:
        // the images a camo puts on a weapon), one JSON per camo (its images, their sizes, what the
        // game says of it: display name, weapon, unlock) and its images by the image kind
        // (ZonekitZone::ExportsCamos, Bo4Camos, ColdWarZone::ExportCamos); by name only. The install
        // index keeps them beside its file with their display names (a side kind, ZoneIndex)
        { Kind::Camo, "camo", "camos", "Camos (JSON + images)", false },
        // the films the fast files name and the packages hold in pieces (Modern Warfare II and III, Black
        // Ops 6 and 7, Modern Warfare 4: ZonekitZone::ExportsMovies), each joined back into its Bink 2
        // file, with video_mp4 also an MP4; by name only (tens of GB). A side kind of the install index
        { Kind::Video, "video", "videos", "Videos (Bink 2)", false },
        // each AI's anim state machine as JSON: which anims answer each state its scripts ask for, the sounds
        // the anims' notes play (Ghosts, Advanced Warfare, WWII: Games/IW/IwAnimClass.h); by name only
        { Kind::AnimClasses, "animclasses", "animclasses", "Anim classes (JSON)", false, true },
    };
    constexpr bool KindsInOrder()
    {
        for (size_t I = 0; I < std::size(Kinds); I++)
            if (static_cast<size_t>(Kinds[I].Id) != I) return false;
        return true;
    }
    static_assert(KindsInOrder(), "DiskGame::Kinds: one row per Kind, in enum order");
    const std::vector<Kind>& AllKinds();   // in table order, the order a zone exports them
    const KindInfo& Info(Kind K);
    inline const char* KindName(Kind K) { return Info(K).Name; }
    inline std::string KindFolder(Kind K) { return Info(K).Folder; }
    // "model,anims": names or folders, comma-separated; the kinds ByDefault when empty
    bool ParseKinds(const std::string& Text, std::set<Kind>& Out, std::string& Error);

    struct ExportOptions;

    // A sound as a dry run of the sound kind tells it (Context::OnSoundHeader): what its reader
    // would hand ExportWriters::WriteSound, read from the game's headers, without its samples
    struct SoundHeader
    {
        std::string Name;          // its file under sounds/ without extension: the same file once
        // Decoded: a file WriteSound decodes to 16-bit PCM under WAV (WMA)
        enum class Form { Wav, Flac, Pcm16, Opus, Other, Decoded } Is = Form::Wav;
        uint64_t Stored = 0;       // its bytes as given (a whole .wav or .flac file, samples, packets)
        uint32_t Rate = 0, Channels = 0;
        uint64_t Frames = 0;       // samples per channel, 0 when the header does not say
        uint32_t Bits = 16;        // bits per sample (a FLAC's STREAMINFO says; 16 otherwise)
        bool KeptUnderWav = false; // a FLAC file written as it is under WAV (Black Ops II's)
    };

    // An asset by kind and name, the name as its reader writes it (its file, without extension),
    // compared without case: what a run can be limited to (Context::Only), what one zone needs
    // from another (Context::Needs) and what the install index lists.
    struct AssetId
    {
        Kind K = Kind::Model;
        std::string Name;
        bool operator<(const AssetId& O) const;
    };
    // A selection's name may end in '*' (a CdnAsset whose name is cut short): every asset of its
    // kind whose name starts with the rest, CutNameAtLeast characters or more (Context::Wants)
    using Selection = std::set<AssetId>;
    inline constexpr size_t CutNameAtLeast = 40;

    // An asset of a zone only the game's CDN holds, as the zone's name tells it (IDiskGame::AssetsOnCdn):
    // Modern Warfare 4's Warzone cosmetics, mp_av_<model>_tr. Cut: the zone's name was cut short,
    // Id's name is then the model's first characters and a '*'
    struct CdnAsset
    {
        AssetId Id;
        std::string Zone;     // as ListZones names it
        uint64_t Bytes = 0;   // the zone's size, as the package's index says
        bool Cut = false;
    };

    // What an asset weighs, as the install index keeps it (ZoneIndex::Weights) for the size
    // estimate: Bytes what its zone holds of it, its data streamed from packages included when its
    // reader knows (0: not known); A, B and C each kind's own, 0 when not known (Sizes::ImageShape,
    // Sizes::SoundShape write and read them):
    // - an image: Bytes the pixel data its reader writes (behind a DDS header), A its width, B its
    //   height, C its faces or slices << 16
    // - a sound: Bytes its data as stored (SoundHeader::Stored), A its frames, B its rate, C its
    //   channels | its SoundHeader::Form << 8 | KeptUnderWav << 12 | its bits << 16
    // - a model: A its vertices, B its triangles; an anim: A its frames, B its bones
    // - a video (a film of the packages): Bytes the file's size, A where it is (FilmPlace, its low byte)
    //   with FilmHdr / FilmSdrTwin above it (PlaceOf takes the place alone)
    using Weight = wolff::AssetWeight;
    enum class FilmPlace : uint32_t { Unknown = 0, OnDisk = 1, OnCdn = 2, Elsewhere = 3 };
    // the film is HDR (Modern Warfare 4's Bink 2 header flag 0x4); its other encoding is the same film in SDR
    constexpr uint32_t FilmHdr = 1u << 8, FilmSdrTwin = 1u << 9;
    inline FilmPlace PlaceOf(uint32_t A) { return (FilmPlace)(A & 0xff); }

    // A choice a game takes, shown in the GUI only while one of its kinds is ticked; the CLI maps
    // its own flag onto the same key. Of() is the value a run asked for, or the default.
    struct Setting
    {
        const char* Key;                                          // "ui_res"
        const char* Label;
        std::vector<std::pair<std::string, std::string>> Values;  // (value, label)
        std::string Default;
        std::set<Kind> Concerns;
        std::string Of(const ExportOptions& O) const;
        std::string Of(const std::map<std::string, std::string>& Values) const;
        // a value or a label (case-insensitive) as its value; false when it is neither
        bool Parse(const std::string& Text, std::string& Value) const;
    };

    // How a run reads its zones: what the games' hooks take, filled by the CLI or the GUI.
    struct ExportOptions
    {
        std::string Install;          // the game's install (BO4: its CASC packages)
        std::string Cache;            // where pulled/unpacked files go; a temp folder when empty
        std::string Profile;          // another zonekit profile than the game's own
        std::string AudioFormat;      // wav|flac|opus (BO3 reads it; every game the exportsnd setting it sets), the saved setting when empty
        std::string ActsExe;          // acts.exe (BO3 rawfiles, scripts), located when empty
        std::string GscToolExe;       // gsc-tool.exe (scripts), located when empty
        std::string GameExe;          // the game's dumped exe (encrypted script strings), acts' deps one when empty
        std::string OatModelFormat, OatImageFormat;   // OAT dumps; OAT's defaults when empty
        bool OatGdt = false;          // OAT: also write source_data/<zone>.gdt
        unsigned Threads = 0;         // the install index's workers (0: the default, the physical cores but two, 2 to 8; at most 8)
        // set on what the install index opens a zone with: only its Defines, Parts and Footprint are
        // asked, so a game may leave out what only an export reads (Black Ops 7: the zones beside a map)
        bool Indexing = false;
        // the install index's side file caught up behind the GUI (ZoneIndex::Kept's upgrade): its
        // workers at background priority (CPU and disk), the machine and the GUI first
        bool IndexInBackground = false;
        // the run needs the list of the install's effects (ZoneIndex's effects shelf): an index kept before
        // it gets it first, most zones read again once. Else it is read when there, never waited for
        bool EffectsIndexed = false;
        // the same of its sounds (IDiskGame::SoundsBesideIndex)
        bool SoundsIndexed = false;
        // set by a run whose kinds read each zone alone (material links): a game may then leave out
        // the zones it loads beside a map
        bool ZoneAlone = false;
        std::map<std::string, std::string> Settings;  // Setting::Key -> value
        // The languages exported (Languages::Resolve): "auto" the install's (RunLanguages), "all",
        // "en,fr"; Languages::CliDefault when empty. Content of no language is always exported.
        std::string Languages;
    };

    // The settings every game takes, beside its own (IDiskGame::AllSettings).
    // map_png: PNG copies of a map's colour maps under maps/textures/ for glTF tools other than
    // Blender (the .glb then names them; else it names the image kind's files, which the import
    // script reads, DDS included).
    extern const Setting MapPng;
    // map_textures: full, 2k or 1k: a map's textures larger than that are copied under
    // maps/textures/ at that size with mips (ExportWriters::ResizedDdsCopies), and read from there.
    extern const Setting MapTextures;
    // map_textures_encoder: how those copies are compressed when the game holds no such mip: best
    // (DirectXTex, BC7 and BC6H on the GPU) or fast (BlockEncoder: the same formats, a little less exact).
    extern const Setting MapTexturesEncoder;
    // map_cast: also the map as a Cast scene (MapCastWriter.h): <map>.cast, its placements referring
    // to maps/models/<model>.cast, for Maya and Cast's importers (the .glb stays the Blender one).
    extern const Setting MapCast;
    // map_radiant: also the map as a Radiant source (MapRadiantWriter.h): <map>.map, its clip map's
    // brushes, entities and model placements, its world and models as XMODEL_EXPORT, for the mod tools
    extern const Setting MapRadiant;
    // map_surfaces: the drawn world no brush side draws, in the Radiant source, as models (tiles of
    // the world, few for Radiant to draw) or as patches, joined into meshes; for a game whose surfaces tell
    // what they were (Black Ops III) the brushes textured as its source had them
    extern const Setting MapSurfaces;
    // map_props: the placements the Radiant source keeps: all, all but foliage (grass, weeds, bushes:
    // a modern map's tens of thousands), or neither foliage nor small props (under 24 units), for a
    // level the Black Ops III tools build in less time and fewer static models
    extern const Setting MapProps;
    // map_fit: a mod tools level fitted to Black Ops III's tools' limits while it is written (fit: at 0.85 of
    // each, what a player misses least left out first; strict: at 0.7; off: only told, <map>.limits.txt)
    extern const Setting MapFit;
    // material_gdt: also Black Ops III Mod Tools GDT entries for the exported materials (MaterialGdt.h):
    // the models' as source_data/graywolf_<out folder>.gdt (their XMODEL_BIN or XMODEL_EXPORT files
    // naming them: with neither format on, the run writes XMODEL_BIN, ModelsNeedXmodel),
    // a map's in its Radiant GDT (with map_radiant). auto: the models' alone, when their XMODEL_BIN or
    // XMODEL_EXPORT and their images are written anyway (ModelGdtOf), in the export folder unless
    // mod_tools is on
    extern const Setting GdtMaterials;
    // sound_aliases: also the zone's sound aliases as a Black Ops III Mod Tools alias CSV beside the
    // audio (SoundAliasCsv.h), sounds/<zone>.csv
    extern const Setting SoundAliases;
    // mod_tools: the mod tools files above (the Radiant map, the GDTs, the alias CSVs and the files
    // they name) written into an installed Black Ops III Mod Tools tree, in GrayWolf names, instead
    // of under the export folder (ModToolsTree.h). auto: those asked for (map_radiant, material_gdt or
    // sound_aliases on), not the GDT material_gdt's auto adds
    extern const Setting ModToolsOutput;
    // bo3_usermap: with the map's Radiant source in a Mod Tools tree, a ZM usermap around it,
    // zm_<map> (ModToolsUsermap.h), then (build) compiled, lit and linked as the launcher does
    extern const Setting Bo3Usermap;
    // bo3_usermap_debug: an in-game diagnostic in that usermap ("prone": measures and prone attempts
    // logged to the console, ModToolsUsermap::SetDebug), and the template's room as the
    // zm_graywolf_ref usermap to compare with; off takes it out again
    extern const Setting Bo3UsermapDebug;
    // map_collision: also the map's collision as JSON (MapCollisionWriter.h):
    // <map>_collision.json, its clip map's brushes, brush models and triangles
    extern const Setting MapCollision;
    // map_navmesh: also the map's AI navigation mesh as JSON (MapNavmeshWriter.h): <map>_navmesh.json,
    // its faces, edges, adjacency and per-face data, when the game's reader keeps its navigation assets
    extern const Setting MapNavmesh;
    // video_mp4: also each film as an MP4 (H.264, AAC) beside its Bink file
    extern const Setting VideoMp4;
    // video_hdr (a game whose films may be HDR: its Settings()): sdr (the film's SDR encoding when it has
    // one, else the HDR one mapped to SDR in the MP4) or hdr (the HDR encoding, its MP4 HDR10)
    extern const Setting VideoHdr;
    // map_lighting: the level's baked lighting (MapScene::Lighting, the games that read it: Black
    // Ops III's probe volumes) baked into the .glb: each world vertex's light (_BAKED_LIGHT), each
    // placed model's ambient cube (extras.baked_light_cube); raw also writes the game's volumes.
    // On by default and Hidden: the GUI always bakes (a value an older graywolf.json saved is not
    // applied), off and raw are the command line's (--map-lighting)
    extern const Setting MapLighting;
    // map_lighting_state: which of the level's lighting states the baked light is read from (Black
    // Ops III: a lighting volume's four; most maps have data for 0 only, zm_factory for 0 and 1):
    // 0-3, or all (one .glb per state with data, <map>_state<n> beside <map>). Hidden, as
    // map_lighting: the command line's (--map-lighting-state)
    extern const Setting MapLightingState;
    // map_effects: the level's placed effects (Black Ops: its createfx placements) as lights: off, on
    // (their light elements, and a lamp's glow as a stand-in), scripted (also what the level's client
    // script plays later, as its scripted state: Kino's projector screen and beam once "sip")
    extern const Setting MapEffects;
    // map_content: everything, or the terrain alone (its meshes "terrain*" and their materials: a
    // quick look at a terrain, and the regress's terrain witnesses), or the materials alone: those of an earlier
    // export of the map here described again (its .materials.json, its material GDT), its geometry left as it is
    extern const Setting MapContent;
    // decompile: compiled scripts also decompiled (acts or gsc-tool, by the game's VM), and the
    // compiled Lua files (LuaExport.h), else written as bytecode (ScriptExport.h)
    extern const Setting ScriptDecompile;
    // split_maps: also the packed maps the models' and maps' materials read (a "nog", a specular
    // with its gloss in alpha) split into standard files beside them (MaterialSplit.h). auto, the
    // default: for what the run writes in Cast, whose slots name whole files (CastMaterials.h)
    extern const Setting SplitMaps;
    struct Context;
    // split_maps as it applies to this run's models (export_castmdl) and to its maps (map_cast)
    bool SplitsModelMaps(const Context& C);
    bool SplitsMapMaps(const Context& C);
    // model_images: each model's textures also in its own models/<model>/images/ folder (material:
    // images/<material>/), hard links to the shared images/ files (no disk space), which its files
    // then name (ModelImages.h)
    extern const Setting ModelImagesFolder;
    const std::vector<Setting>& CommonSettings();

    // What a map is exported for (the GUI's "Map format", the CLI's --target): a few settings a
    // destination needs set together, written at once. Nothing of its own is kept: the choice shown
    // is the target the settings match (TargetOf), "Custom" when none does. Its Label names its
    // files; the CLI takes its Name (or its Label, or the Label's words before " (").
    //   blender       map_radiant off, material_gdt auto, mod_tools off, bo3_usermap off
    //   radiant       map_radiant on,  material_gdt on,  mod_tools off, bo3_usermap off
    //   bo3-modtools  map_radiant on,  material_gdt on,  mod_tools on,  bo3_usermap off (+ sound_aliases on)
    //   bo3-usermap   as bo3-modtools, bo3_usermap build
    struct Target
    {
        const char* Name;    // "bo3-usermap" (--target)
        const char* Label;   // "Black Ops III usermap (zm_<map>, built)"
        const char* Tip;
        std::vector<std::pair<const Setting*, std::string>> Values;
        bool SoundAliases = false;   // also sound_aliases on, for a game that exports sounds
    };
    const std::vector<Target>& Targets();
    // by its name or label (case-insensitive); null when neither
    const Target* FindTarget(const std::string& Text);
    // the settings ("key" -> value) a target writes for Game: only those Game takes
    class IDiskGame;
    std::vector<std::pair<std::string, std::string>> TargetValues(const Target& T, const IDiskGame& Game);
    // the target Values match, null for none ("Custom"). Compared as they take effect: bo3_usermap
    // is moot without map_radiant, mod_tools without anything it places (map_radiant, material_gdt,
    // sound_aliases off); sound_aliases is not compared.
    const Target* TargetOf(const std::map<std::string, std::string>& Values);
    // the settings a target drives, and the expert ones beside them: the GUI shows both under
    // "Advanced", folded; Hidden ones it never shows (the CLI's alone)
    bool Advanced(const Setting& S);
    bool Hidden(const Setting& S);
    // a mix no target makes that cannot work (bo3_usermap without map_radiant or mod_tools on): why,
    // as a run's warning; empty when it can
    std::string Inconsistent(const std::map<std::string, std::string>& Values);
    // material_gdt on (models into the Mod Tools or a GDT beside them): the GDT's xmodel entries name
    // each model's XMODEL_BIN or XMODEL_EXPORT, so one of them stays on (the GUI keeps it ticked)
    bool ModelsNeedXmodel(const std::map<std::string, std::string>& Values);
    // the models' GDT under Values and the formats set: written, not, or left out by auto because the
    // models' images are off (its materials would name none)
    enum class ModelGdt { None, NoImages, Written };
    ModelGdt ModelGdtOf(const std::map<std::string, std::string>& Values);
    // mod_tools on, or auto with something asked for that goes there
    bool PlacesInModTools(const std::map<std::string, std::string>& Values);

    // What a map export writes, by the setting that writes it (DiskGame.Discover.cpp): the GUI's
    // "Writes:" line under Map format, the "Also available" line after a run, the settings search's
    // file names, as doc/maps.md ("Where a map goes") says them. Files under maps/, "<map>" the
    // map's name.
    struct MapOutput
    {
        const char* What;      // "Radiant .map"
        const char* Files;     // "<map>.map, <map>_radiant/ (XMODEL_EXPORT, GDT)"
        const Setting* By;     // the setting that turns it on (a game that does not take it never writes it); null: always
        bool (*Written)(const std::map<std::string, std::string>& Values);
        const char* Row;       // the settings search's row it belongs to (SearchText)
        const char* Pick;      // where to ask for it ("Map format: Radiant"); empty: By's label and the value Offer names
        const char* Offer;     // By's value that writes it, for "Also available" (empty: not offered there)
    };
    const std::vector<MapOutput>& MapOutputs();
    // the outputs a run with Values writes (Written true) or does not, those Game takes when given
    std::vector<const MapOutput*> MapOutputsOf(const std::map<std::string, std::string>& Values, const IDiskGame* Game, bool Written);
    // "<map>.glb, <map>_import.py, <map>.map_ents...": the files a map export with Values writes
    std::string MapFiles(const std::map<std::string, std::string>& Values, const IDiskGame* Game);
    // "Radiant .map (Map format: Radiant), Cast scene (Map scene: + Cast...)...": the offered outputs
    // Values does not write, each with the setting that does; empty when all are written
    std::string MapAlsoAvailable(const std::map<std::string, std::string>& Values, const IDiskGame* Game);

    // The settings search (the Load Game panel's): a row is found by its label, its key, its values'
    // labels, the map files it writes (MapOutputs) and the synonyms naming it. A row is a setting's
    // key, "kind:<kind name>", or one of the panel's own rows: "map_format" (the targets),
    // "model_format", "anim_format", "image_format", "sound_format", "languages", "name_filter".
    struct SearchSynonym
    {
        const char* Words;                 // space-separated: "d3dbsp bsp compiled"
        std::vector<const char*> Rows;     // the rows they find
        const char* Note;                  // said under the box when the query names them; may be empty
    };
    const std::vector<SearchSynonym>& SearchSynonyms();
    // each word of Query (case-insensitive) in Text; true for an empty Query
    bool SearchMatches(const std::string& Query, const std::string& Text);
    // what Row is found by: Label, Extra, Row itself, its synonyms' words, its map outputs' files
    std::string SearchText(const std::string& Row, const std::string& Label, const std::string& Extra = std::string());
    std::string SearchText(const Setting& S);
    // the notes of the synonyms whose words hold every word of Query (d3dbsp: none is written...)
    std::vector<std::string> SearchNotes(const std::string& Query);
    // MapOutputs, the targets' labels and the search on its synonyms checked: failures, one per line
    std::string DiscoverySelfTest();

    // A setting an export needs for what else is on: set for that run only (a run setting, never
    // saved), said once in the log and the report (Totals::Forced, Report), shown on and locked by
    // the GUI (Why its tooltip).
    //   material_gdt + models: XMODEL_BIN when no xmodel format is on (the GDT's xmodel entries
    //     name it); the models' images (exportmodelimg) when off (the GDT's materials name them)
    //   sound_aliases + sounds: WAV when the sounds would be Opus (the alias CSV names them for the
    //     Black Ops III Mod Tools, which read WAV and FLAC), ExportOptions::AudioFormat too
    struct Forced
    {
        std::string Key, Value, Why, Report;
    };
    std::vector<Forced> ForcedSettings(const ExportOptions& Options, const std::set<Kind>& Kinds);
    // char_heads: also each character's body with its head joined, one model on one skeleton
    // (models/<body>+<head>/), as the game's character data pairs them: off, the first head, every
    // head. Not common: a game whose zones give the pairs (ZonekitZone::CharacterHeads) lists it
    // among its Settings().
    extern const Setting CharacterHeads;
    // char_pieces: a body the game dresses with other models (a boss's armour plates, its cannon) also
    // whole, as models/<body>/<body>_COMPLETE, one model on one skeleton, the list of what it wears in
    // <body>_COMPLETE.parts.json. Not common: a game whose zones say (ZonekitZone::WornPieces) lists it
    extern const Setting CharacterPieces;
    // model_hitboxes: beside each model, its bones' hit boxes (<model>_HITBOX, on the same skeleton).
    // Not common: a game whose live adapter translates them (ICoDGame::TranslateHitboxModel) lists it.
    extern const Setting ModelHitboxes;
    // bo3_skeleton: the characters' bones on Black Ops III's axes (Core's Bo3Skeleton.h), for its stock anims to
    // play on them; an XANIM_BIN written on such a model (--xanim-rig) is on them too.
    extern const Setting Bo3Axes;

    // A material's images as its zone's reader reads them (XImage_t's usage as a number, the
    // semantic's hash, the image's name), by the material's name as the install index lists it
    struct MaterialImage
    {
        uint8_t Usage = 0;
        uint32_t Hash = 0;
        std::string Image;
    };
    struct BookedMaterial
    {
        std::vector<MaterialImage> Images;
        bool NoDraw = false;   // XMaterial_t's
        // XMaterial_t's, for a game whose zones say so (IDiskZone::BooksShading): what draws it
        std::string Techset;
        std::vector<std::vector<uint8_t>> Constants;
    };
    using MaterialBook = std::map<std::string, BookedMaterial>;
    class IDiskZone;

    // What an open read of a zone's file, kept for the next one of it (IDiskZone::TakeRead)
    struct FileRead
    {
        virtual ~FileRead() = default;
        virtual uint64_t Footprint() const = 0;
    };

    // What a run writes, the same for every game.
    struct Context
    {
        std::string OutRoot;       // <--out>/<game id>
        std::string NameFilter;    // --name-filter, "a,b" (ExportNaming::NameFilter)
        std::set<Kind> Kinds;      // --type, all kinds when empty on the command line
        double ResolveSeconds = 0; // the adapter's naming or pulling of the zones (a CASC extract), logged
        std::string KindDir(Kind K) const;   // OutRoot/<folder>, created
        // An exporter's place within its kind: Done of Count assets, and the asset it starts now
        // when it names it (the run log times it until the next call: its slowest assets, what a
        // stall is stuck on). Export sets Step and throttles what reaches the progress callback,
        // so a reader may call Advance for every asset.
        std::function<void(size_t Done, size_t Count, const std::string* Asset)> Step;
        // False once the run is cancelled: the reader stops the kind there.
        bool Advance(size_t Done, size_t Count) const
        {
            if (Step) Step(Done, Count, nullptr);
            return !Cancelled();
        }
        bool Advance(size_t Done, size_t Count, const std::string& Asset) const
        {
            if (Step) Step(Done, Count, &Asset);
            return !Cancelled();
        }
        const std::atomic<bool>* Cancel = nullptr;
        bool Cancelled() const { return Cancel != nullptr && Cancel->load(); }
        // Work of a kind's that is not its assets (a map's Radiant source, written once its images
        // are): Phase ("writing the Radiant .map: texturing brushes"), Done of Count (0 of 0: no
        // count), "" once it ends. Export logs each phase's time, shows it on the progress instead
        // of the last asset and keeps the watchdog quiet while it moves; one thread at a time.
        // False once the run is cancelled: the writer stops there.
        std::function<void(const std::string& Phase, size_t Done, size_t Count)> OnPhase;
        bool Working(const std::string& Phase, size_t Done = 0, size_t Count = 0) const
        {
            if (OnPhase) OnPhase(Phase, Done, Count);
            return !Cancelled();
        }

        // Only these assets when set, whatever NameFilter says: the dependencies a run pulls from
        // the zone that defines them, or the assets a user picked.
        std::shared_ptr<const Selection> Only;
        // The models of Only are one selection: those that fit one skeleton are also written joined, as the
        // viewport shows them together (ModelAssembly.h)
        bool JoinPicked = false;
        // The camo the run's models wear, by its asset's name or its display name: what a camo's preview
        // exports. "" none. Read by the zones that know camos (ZonekitZone::CamoNamed). "list": none, the
        // camos each model can wear written beside it (camos.txt). "none": none, but the pieces of a model only
        // some camos show said beside it, for a preview to leave out (ZonekitZone::Undressed)
        std::string Camo;
        // Set: the run's first zone, read for what Only asks and kept from one run to the next (a weapon's
        // camos previewed one after the other): taken from it, or opened and left in it, parked
        struct HeldZone
        {
            std::string Path;
            std::shared_ptr<const Selection> Only;   // what the zone was read for (null: read whole)
            std::unique_ptr<IDiskZone> Zone;
            std::string Options;                     // what it was opened with (HeldWith)
            bool Sounds = false;                     // it has the sounds alone, all of them (HasEverySound)
            // Set: kept for any asset previewed next, when it weighs no more than this: the zone when it was
            // read whole, else what it read of its file (Read)
            uint64_t AtMost = 0;
            std::unique_ptr<FileRead> Read;
        };
        // AtMost for previews: 4 GB, and a third of the memory free now
        static uint64_t HeldForPreviews();
        std::shared_ptr<HeldZone> Held;
        // --limit: at most this many assets of each kind, the first ones Wants accepts in the run
        // (all its zones); 0 for all. Not applied to Only (the dependencies those assets pull).
        size_t Limit = 0;
        struct Limited;
        std::shared_ptr<Limited> LimitSeen;   // Wants' count, shared by the run's copies (Export)
        // False: what the exported assets need from other zones is not pulled (Export's last
        // phase): a run measuring a sample of a zone's own assets (DiskGameSizes.h).
        bool PullDependencies = true;
        // Set: a dry run of the sound kind. A reader that can tells each sound it would write, as
        // the game's headers give it, reads no sample, writes nothing and counts the zone under
        // the counter "sound_headers" (DiskGameSizes.h); one that cannot exports as usual.
        std::function<void(const SoundHeader&)> OnSoundHeader;
        // The run's settings (ExportOptions::Settings, set by Export): Setting::Of reads them. The
        // tools given in ExportOptions too, as acts_exe and gsc_tool_exe; a decompiler not given there
        // as graywolf.json names it (acts_exe, gsc_tool_exe, cod_luajit_decompiler_exe, cod_lua_decompiler_exe).
        std::map<std::string, std::string> Settings;
        // The run's languages (ExportOptions::Languages resolved for the install, set by Export): a
        // reader leaves out the content of a language it does not Want. Every language by default.
        // Export also sets it as Languages::Scope::Current() on its thread, for a reader the
        // Context does not reach.
        Languages::Choice Languages;
        // One of Settings by its key, "" when unset
        std::string Setting(const char* Key) const
        {
            const auto It = Settings.find(Key);
            return It == Settings.end() ? std::string() : It->second;
        }
        // What a reader asks of every asset it may export: in Only when set (a sound by its SoundNameKey),
        // else NameFilter.
        bool Wants(Kind K, const std::string& Name) const;
        // An asset this zone cannot give whole (a name-only reference, a texture whose pixels are
        // elsewhere): the run exports it from the zone that defines it.
        void Needs(Kind K, const std::string& Name) const { if (OnNeeds) OnNeeds({ K, Name }); }
        // An asset an exported one goes with (what an effect draws and runs: its materials, models, effects),
        // in this zone or another: the run exports it with it, from this zone when it defines it, else as
        // a dependency.
        void Brings(Kind K, const std::string& Name) const { if (OnBrings) OnBrings({ K, Name }); }
        // Whether what is exported comes with its images: the run exports images, or picked assets, whole
        bool WithImages() const { return Kinds.count(Kind::Image) != 0 || Only != nullptr; }
        // Work that needs what the run writes later (a map's textures pulled from another
        // zone): run once the dependencies are written, in the order given. What: what it does,
        // for the progress and the log ("the map's textures as PNG").
        void After(std::function<void()> Work, const std::string& What = std::string()) const
        {
            if (OnAfter) OnAfter(std::move(Work), What);
            else Work();
        }
        // Export's own: what Wants accepted and what Needs asked, zone by zone; the After work.
        std::function<void(const AssetId&)> OnWanted, OnNeeds, OnBrings;
        std::function<void(std::function<void()>, const std::string& What)> OnAfter;
        // The materials a zone names only (a model's name-only material headers), as the zones the
        // install index says define them read them (IDiskZone::MaterialImages), into Out by name:
        // Export's own, the asking zone parked meanwhile; unset, none is looked up.
        std::function<void(IDiskZone& Asking, const std::set<std::string>& Names, MaterialBook& Out)> MaterialsElsewhere;
        // The zones the install index says define Wanted (Asking left out), each opened once for what it gives, those
        // of Asking's folder then the one giving the most first: Read takes from it what it can and erases that from Left (what it leaves is
        // asked of the next zone defining it). Asking is parked by the caller. Export's own, unset like the one above.
        using ZoneReader = std::function<void(IDiskZone& Zone, Selection& Left)>;
        std::function<void(const IDiskZone& Asking, const Selection& Wanted, const ZoneReader& Read)> ReadElsewhere;
        // Set: a JSON tree kind (script bundles, AI types: ZonekitZone::ExportsBundleTrees; the camos) hands
        // each asset's tree here, (file stem, tree), and writes nothing: a game's anim owners read
        // the trees of a zone it holds open
        std::function<void(const std::string& Stem, nlohmann::ordered_json& Tree)> OnTree;
    };

    struct KindTotals
    {
        size_t Seen = 0, Written = 0;
        size_t Known = 0;        // same content already written by an earlier asset: not read again
        size_t Linked = 0;       // written as a hard link to an identical file
        size_t References = 0;   // name-only headers: another zone defines the asset
    };

    // A sound's name without what its readers and the index spell differently: case, slashes, the
    // extension, a root ("raw/", "/", "../"). What the asset list shows is the path a dry run would write
    // (WeighSounds), its reader asks Wants with the game's own spelling: both are the same sound.
    std::string SoundNameKey(std::string Name);

    // What a run did, reported the same way for every game.
    struct Totals
    {
        size_t Zones = 0, ZonesWalked = 0, ZonesFailed = 0;
        std::map<Kind, KindTotals> Kinds;
        std::set<Kind> Unsupported;                // asked for, and this game cannot export it
        std::map<std::string, size_t> Counters;    // a reader's own measures (links_*, images_streamed...)
        std::vector<std::string> Failures;         // "<zone>: <kind> <name> <why>"
        size_t NotFound = 0;                       // of Failures, the assets asked by name no zone read knew
        std::vector<std::string> ZoneErrors;       // "<zone file>: <why>" for a zone that did not open
        // dependencies: what the exported assets needed, written from the zones that define it
        std::map<Kind, size_t> Pulled;
        std::map<Kind, std::set<std::string>> PulledFrom;
        std::vector<std::string> Unresolved;       // "<kind> <name>: <why>", a dependency not pulled
        std::vector<std::string> IndexRenamed;     // the install index built by the run: ZoneIndex::Renamed
        bool Cancelled = false;
        // the Black Ops III Mod Tools tree written into (the mod_tools setting, ModToolsTree.h): its
        // root ("" when off), the files a user opens there, those set aside as .bak, the files linked
        // or copied in, what is left to do in the mod tools; Error when no tree was found
        struct ModToolsWritten
        {
            std::string Root, Error;
            std::vector<std::string> Files, Next;
            std::vector<std::pair<std::string, std::string>> Kept;
            size_t Placed = 0, NotPlaced = 0;
        } ModTools;
        // where the time went (time_<phase>_ms, rate_<kind>..., slowest_<n>), as the run log sums it
        std::vector<std::pair<std::string, std::string>> Timing;
        void Fail(const std::string& Zone, Kind K, const std::string& Name, const std::string& Why);
        // "<zone>: <kind> <name> <why>": an asset the zone names whose file no archive or folder of
        // the install holds (the game ships without it). Reported, not a failure.
        std::vector<std::string> Absent;
        void Lacks(const std::string& Zone, Kind K, const std::string& Name, const std::string& Why);
        // "<zone>: <what>": written, but past what the target's tools take (a Radiant .map past
        // Black Ops III's compiler limits, a mode turned down for the map's size). Not a failure.
        std::vector<std::string> Warnings;
        std::vector<std::string> Forced;           // ForcedSettings' Report lines ("mod_tools_xmodel_format=xmodel_bin (added)")
        // models picked together written as one file too (Context::JoinPicked): its name, without _LOD0
        struct Joined
        {
            std::string Name, Folder, Body;
            std::vector<std::string> Pieces;
        };
        std::vector<Joined> Assembled;
        // the run's asset index: one row per file a data kind wrote (bundles, mapinfo, struct dumps,
        // mapents), written once after the run as <out>/asset_index.csv (Export)
        struct IndexRow
        {
            Kind K;
            std::string Id, Type, TypeName, Zone, Name, File;
        };
        std::vector<IndexRow> Indexed;
        void Index(Kind K, std::string Id, std::string Type, std::string TypeName, std::string Zone, std::string Name, std::string File)
        {
            Indexed.push_back({ K, std::move(Id), std::move(Type), std::move(TypeName), std::move(Zone), std::move(Name), std::move(File) });
        }
    };

    class IDiskZone
    {
    public:
        using Exporter = std::function<void(const Context&, Totals&)>;

        IDiskZone() = default;
        IDiskZone(const IDiskZone&) = delete;   // exporters hold this zone
        IDiskZone& operator=(const IDiskZone&) = delete;
        virtual ~IDiskZone() = default;
        virtual const std::string& Name() const = 0;
        virtual bool WalkedToEnd() const = 0;
        // why a zone not walked to its end stopped (its walk's words), else empty
        virtual std::string WalkStop() const { return {}; }
        // Opened whole for a few assets its resume index did not list (or one out of date), that
        // index written again meanwhile: the run opens it again, partially now. Whole, its zones
        // beside and materials elsewhere are read for every asset of the zone (a Black Ops 6
        // global_shared_mp model previewed: 50 s whole, 5 s partially)
        virtual bool OpensBetterAgain() const { return false; }
        // walked only the assets asked and what they reach (DiskGame::PartialScope): what it needs
        // may be its own assets, which a later open asking for them gives
        virtual bool OpenedPartially() const { return false; }
        // why it was read whole although a few assets were asked (PartialScope), empty otherwise
        virtual std::string ReadWholeWhy() const { return {}; }
        // of the assets Listed (the install index's), those it would be read whole for: its resume index does not find them
        virtual std::vector<AssetId> NotAlone(const std::vector<std::pair<AssetId, Weight>>& Listed) const { (void)Listed; return {}; }
        // read whole for them because that was as quick: no fallback
        virtual bool ReadWholeAsQuick() const { return false; }
        // opened partially, yet any sound of the zone may be asked of it: kept between previews for the next sound
        virtual bool HasEverySound() const { return false; }
        // Its file as decompressed, and its resume index, given away once the zone is done with (nothing when
        // it read neither): the next open of it takes them instead of reading them again (PartialScope)
        virtual std::unique_ptr<FileRead> TakeRead() { return nullptr; }
        // its bytes as decompressed from its file, unchanged by the session (nothing when the reader
        // keeps none, or made them from a resume index): what the install index hands the string
        // cipher's rebuild (CipherHarvest)
        virtual std::span<const uint8_t> Decoded() const { return {}; }
        // the reader's own measures for this zone (links resolved...), added to Totals::Counters
        virtual void Measures(Totals&) const {}
        // What the zone holds whole: every asset its exporters write under that name. The install
        // index is made of it; a reader that lists nothing has no dependency pulled.
        virtual void Defines(std::vector<AssetId>&) const {}
        // Defines' assets with what each weighs (unknown: Defines' with none)
        virtual void Weighs(std::vector<std::pair<AssetId, Weight>>& Out) const
        {
            std::vector<AssetId> Ids;
            Defines(Ids);
            Out.reserve(Out.size() + Ids.size());
            for (auto& A : Ids) Out.push_back({ std::move(A), Weight() });
        }
        // Its sounds with their shape as their headers in the zone (or its banks' entry tables) tell it,
        // named as the export writes them, no sound data read and no package opened: what the index keeps
        // of them for a game whose SoundsBesideIndex is true. False: the reader has none to tell this way.
        // At: where each one added to Out is in the zone, for its resume index (left empty: in no asset)
        virtual bool SoundHeaders(std::vector<std::pair<AssetId, Weight>>& Out, std::vector<int64_t>* At = nullptr) const { (void)Out, (void)At; return false; }
        // The parts it holds that other zones' assets name by hash, (asset type, hash): an
        // xmodelsurfs a model of another zone points at (Black Ops 6). Kept in the install index
        // beside Defines (ZoneIndex::PartIn), for a reader to load the zone holding a part.
        virtual void Parts(std::vector<std::pair<std::string, uint64_t>>&) const {}
        // The texts its assets are shown and searched by, which the game keeps in its language zones
        // (a camo's display name, its weapon's): each a localized string the install index looks up
        // once every zone is read (ZoneIndex::Label), in the language zones of Zones (file names
        // without extension or language, "global_shared_mp": fra_global_shared_mp for a French
        // install), the first of Keys found (as the zones' Strings name them), &&1, &&2... in its
        // text replaced by Args. Role "name": the asset's display name, searched and shown with it.
        // English: the English text after it when the install's language says another ("Materia
        // oscura / Dark Matter", Black Ops 4's camos)
        struct LabelAsk
        {
            AssetId Asset;
            std::string Role;
            std::vector<std::string> Keys, Zones, Args;
            bool English = false;
        };
        virtual void Labels(std::vector<LabelAsk>&) const {}
        // The models it holds that the install index lists without their being defined there (kept
        // beside it, ZoneIndex::ListedIn): a weapon part's transient zone (Modern Warfare II's and III's
        // mp_av_<part>_tr), which shows its models and exports them; a reference is never pulled from it
        virtual void Listed(std::vector<AssetId>&) const {}
        // Whether what the install index asked of it (its sounds' dry run) waited on a table the
        // build is still gathering from the zones it opens (IDiskGame::IndexRides): the zone is read
        // again once every zone is read
        virtual bool IndexAgain() const { return false; }
        // The localized strings it holds, (key, text) in zone order, the text in the game's own
        // encoding; an empty key is a reference to another zone's. What the localize kind writes,
        // and what level names are read from (LevelNames).
        virtual void Strings(std::vector<std::pair<std::string, std::string>>&) const {}
        // Its string tables (as CSV text, a line per row) and the text rawfiles its reader reads,
        // (name, text): where a game's level list is (LevelNaming::Lists).
        virtual void Documents(std::vector<std::pair<std::string, std::string>>&) const {}
        // The levels it holds when it holds several (a CoD1/CoD2 archive: its maps' file names
        // without extension), what LevelNaming::ByLevels names it by.
        virtual void HeldLevels(std::vector<std::string>&) const {}
        // What else makes an index of this reader's zones stale (its tables), and about how much
        // memory an open zone holds.
        virtual std::string IndexKey() const { return std::string(); }
        virtual uint64_t Footprint() const { return 0; }
        // How long opening it took, step by step ("load", "walk"...), in seconds: the run log's.
        virtual void OpenTimes(std::vector<std::pair<std::string, double>>&) const {}
        // The camos the model of that name can wear, for a preview to offer (Context::Camo takes a
        // Name): Moves when something of it moves on this model. Asked of a zone in use, read whole.
        struct CamoChoice
        {
            std::string Name, Display;
            bool Moves = false;
            bool Own = false;   // of the model's weapon alone
            // the order they are offered in: the weapon's own, then those with a display name, by it
            static bool Before(const CamoChoice& A, const CamoChoice& B);
        };
        virtual std::vector<CamoChoice> CamosOf(const std::string& Model) { (void)Model; return {}; }
        // Set aside, read but not in use, for a later round of dependencies to ask again without
        // reading it anew; Resume before its next Export. False when the reader cannot (the zone is
        // then closed). Only one zone is in use at a time.
        virtual bool Park() { return false; }
        virtual void Resume() {}
        // The images of every material it defines whole (and whether it is never drawn), by name, as its reader reads them; false
        // when its reader reads none (Context::MaterialsElsewhere)
        virtual bool MaterialImages(MaterialBook&) { return false; }
        // Its material books hold each material's technique set and shader constants too
        virtual bool BooksShading() const { return false; }
        // Whether its game keeps data in packages this export was not given (no --install): said once
        // by the run, with what is then missing
        virtual bool LacksPackages() const { return false; }

        // The one dispatch: K's exporter, false when this reader has none ("not supported").
        bool Export(Kind K, const Context& C, Totals& T) const;
        // the kinds it has an exporter for
        std::set<Kind> Supported() const;

    protected:
        // A reader supports K by giving its exporter; a later call replaces an earlier one.
        void Exports(Kind K, Exporter E) { Exporters[K] = std::move(E); }
        const Exporter* ExporterOf(Kind K) const;

    private:
        std::map<Kind, Exporter> Exporters;
    };

    // What the install index keeps of an open zone: IDiskZone::Weighs, then, with Sounds, its
    // sounds as its reader's headers tell them when it lists none (a dry run of its sound kind,
    // nothing written). Not while other zones are read beside it (IndexInParallel): a sound reader
    // shares the game's packages with their opening, which crashed Modern Warfare 2019's builds
    void WeighAll(const IDiskZone& Zone, std::vector<std::pair<AssetId, Weight>>& Out, bool Sounds = true);

    // Whether the install index lists the sounds of a game that exports them (true for one that exports
    // none): what the check of the games asks of each, so that a new reader cannot leave them out unseen
    bool ListsSounds(const IDiskGame& Game);

    // What an install index build's workers take one at a time: ResolveZones (it may extract a zone
    // from a package), a sound kind's dry run (its reader may extract its banks from the same
    // storage), and what a game's Open pulls from its packages itself while the index reads zones in
    // parallel (Black Ops 4's common zones)
    std::mutex& IndexPackageLock();
    // While an install index reads its zones from a hard disk: what a zone's load from its files
    // takes (ZonekitZone), so the disk reads one zone at a time while the others are walked and
    // weighed beside it; nullptr otherwise
    std::mutex* IndexDiskLock();

    // A Mac app's copy of an install's zones left out of Names (zones as ListZones names them): a
    // zone under <name>.app\Contents\<folder>\ whose path below that folder is also one of Names,
    // of the same size (Call of Duty 4's Steam install: "Call of Duty 4.app\Contents\Call of Duty 4
    // Data\zone\french\*.ff" beside "zone\french\*.ff", the same 72 files). One only the copy has
    // is kept.
    void LeaveOutMacCopies(const std::string& Install, std::vector<std::string>& Names);

    // Where a game's encrypted zone strings are: its string cipher's table published for the
    // install's exe, else rebuilt from the install's zones, when its profile has none of its own
    // (EnsureStringCipher)
    struct CipherSource
    {
        const char* Profile = nullptr;     // the zonekit profile the table stands for
        bool HashChecked = true;           // b1 is the text's hash (CipherFit.h); false: Cold War
        // the exe whose build names the published table (wolff::GetStringTable), relative to the
        // install (or to the folder above it: a zone folder given as the install)
        const char* Exe = nullptr;
        // false: no table is rebuilt from the zones (the published one only)
        bool Rebuilds = true;
        // whether a zone (as ListZones names it) is read; every one when empty
        std::function<bool(const std::string& Zone)> Reads;
        // a zone's encrypted strings: its script strings, and its localized texts when it is a zone
        // of the language read (Language)
        std::function<void(const std::string& Zone, std::span<const uint8_t> Bytes, bool Language, std::vector<std::string>& Script,
                           std::vector<std::string>& Localized)> Strings;
    };

    class IDiskGame
    {
    public:
        virtual ~IDiskGame() = default;
        virtual const char* Id() const = 0;       // "ghosts": the output folder and --game
        virtual const char* Title() const = 0;
        virtual const char* Engine() const = 0;   // GameModule engine ("IW6"), for detection
        // extra subcommand names, e.g. "ghosts-disk-export"
        virtual std::vector<std::string> Aliases() const { return {}; }
        // A game read and tested on part of it only (a beta, one mode's free install): what was
        // tested and what may be incomplete, one short line ("Tested on multiplayer and Warzone
        // only: campaign assets may be incomplete"). The Load Game panel shows it muted under the
        // game, the reports as partly_tested. nullptr: tested on a whole install.
        virtual const char* PartlyTested() const { return nullptr; }
        // The choices this game takes (none by default).
        virtual const std::vector<Setting>& Settings() const;
        // Its own settings, then the common ones concerning a kind it exports (what the CLI and
        // the panel offer).
        std::vector<const Setting*> AllSettings() const;
        // The kinds its readers export, read once off Unopened()'s Exports(): what the GUI offers
        // and what a run asks its zones for (the others are reported unsupported).
        std::set<Kind> Kinds() const;
        // A zone of this game's reader, constructed but not opened, for its exporters only: its
        // constructor registers them and touches nothing else (no shared state, no file).
        virtual std::unique_ptr<IDiskZone> Unopened() const = 0;

        // The zones an input names; by default a .ff, or every .ff under a folder.
        virtual bool Zones(const std::string& Input, const ExportOptions& Options,
                           std::vector<std::string>& Out, std::string& Error) const;
        // The zones an install holds, by name, without reading or extracting any (what a user picks
        // from); then the picked names as zones Open takes. By default every non-empty .ff under the
        // folder, named by its path relative to it, then those of an Xbox app game's DLC packages
        // (XboxPackages::Dlc), named "<package name>\<path in it>".
        virtual bool ListZones(const std::string& Install, const ExportOptions& Options,
                               std::vector<std::string>& Names, std::string& Error) const;
        virtual bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names,
                                  const ExportOptions& Options, std::vector<std::string>& Out, std::string& Error) const;
        // The zones the install index opens (ZoneIndex): every zone ListZones gives but a Mac app's
        // copy of them (LeaveOutMacCopies), unless a game names fewer (Modern Warfare 2019 leaves out
        // its 25 000 transient zones)
        virtual bool IndexedZones(const std::string& Install, const ExportOptions& Options,
                                  std::vector<std::string>& Names, std::string& Error) const;
        // The assets of the listed zones only the game's CDN holds (never indexed: reading one
        // downloads it), as their names tell, none opened (CdnAsset; ZoneIndex::OnCdn adds them to
        // the index's). Models: the lower-case model names known otherwise (the index's), which
        // complete a zone name cut short. None by default
        virtual std::vector<CdnAsset> AssetsOnCdn(const std::string& Install, const ExportOptions& Options,
                                                  const std::set<std::string>& Models) const;
        // Whether the install index may open several zones at once (ZoneIndex): what Open does
        // before a zone's session is safe on several threads (its decompression, its walk, its
        // ResolveZones once the index serializes it); a zonekit zone's session, handlers and
        // fixups hold the process-wide session lock. False until a game's hooks are checked.
        virtual bool IndexInParallel() const { return false; }
        // Whether the install index weighs a zone's sounds by a dry run of its sound kind when its
        // reader lists none with their shape (WeighAll): by default only when its zones are read one
        // at a time. True for a game read in parallel whose zones touch no package before their
        // session: the dry run holds the session lock and the package lock (ResolveZones'), so it
        // runs alone as in a serial build
        virtual bool IndexWeighsSounds() const { return !IndexInParallel() && !SoundsBesideIndex(); }
        // Whether the index lists its zones' sounds from IDiskZone::SoundHeaders, in a file of their own
        // beside it (<File>.side.snd): for a game whose indexes were made without them, caught up without
        // being made again. A game that exports sounds has this or IndexWeighsSounds (ListsSounds)
        virtual bool SoundsBesideIndex() const { return false; }
        // False: the game needs no Oodle and its install is never searched for one (Siren::NeverSearch),
        // so a DLL in it is never loaded, even for another game of the same process
        virtual bool OodleFromInstall() const { return true; }
        // Whether a zone (as ListZones names it) may define assets of K, a kind the install index
        // keeps beside its file (ZoneIndex: the camos, a kind added after indexes were made): an index
        // made before the kind (or before its version) reads those zones alone again, rather than
        // being made again whole. All of them by default; a game names the few that hold it.
        virtual bool IndexRereads(Kind K, const std::string& Zone) const { return true; }
        // The version of what the index keeps beside it of such a kind: another one has them read again
        // (camos 2: the labels of the language zones in a folder below the game's, a Steam MW2019's;
        // films 2: each film's size and place in its package)
        virtual int SideVersion(Kind K) const { (void)K; return 2; }
        // The zones whose models the index lists beside it (IDiskZone::Listed), and the version of
        // that list: another one has them read again; 0, none (no zone lists any)
        virtual bool IndexLists(const std::string& Zone) const { (void)Zone; return false; }
        virtual int ListedVersion() const { return 0; }
        // A zone's own asset list (its head, the decompressed zone not walked), counted by the kinds an
        // upgrade of the side file reads zones again for (the side kinds; Kind::Model: IndexLists' models):
        // an upgrade skips a zone where every kind it would read the zone for counts 0. False when the
        // game reads no head or it does not parse (the zone is walked). Called on the index's workers.
        virtual bool HeadCounts(const std::string& Path, std::map<Kind, size_t>& Out) const
        {
            (void)Path, (void)Out;
            return false;
        }
        // What an install index build gathers from the zones it opens besides their entries, so that
        // no reader opens them all again for it (Black Ops III's sound name tables): told each zone
        // the build has open (Opened, on its workers), then that every zone is read (Finished), before
        // the zones that waited on it (IDiskZone::IndexAgain) are read again. None by default.
        struct IndexRide
        {
            virtual ~IndexRide() = default;
            virtual void Opened(const IDiskZone& Zone) = 0;
            virtual void Finished() = 0;
        };
        virtual std::unique_ptr<IndexRide> IndexRides(const std::string& Install, const ExportOptions& Options) const { return nullptr; }
        // The install a zone sits in, when --install is not given: where its dependencies are
        // pulled from. By default the zone's folder; a game whose zones sit in a subfolder of the
        // install (Black Ops 6's cod24\, sp24\) names the install above it.
        virtual std::string InstallOfZone(const std::string& Zone) const;
        // The game whose build a zone is of: a title's other one for a zone of its folder (a campaign
        // zone given to its multiplayer's id, OfFolder). A run opens the zone with that game, pulls what
        // it needs from that game's index and reads its strings with that game's cipher. By default this one.
        virtual const IDiskGame& GameOfZone(const std::string&) const { return *this; }
        // The language a zone is of, a Languages code ("" for a zone of no language): by default
        // the language folder it is in or its name's first word (Languages::OfZone). A run whose
        // input names several zones (a folder, a pattern) leaves out those of the languages it
        // does not export (InLanguages); a zone named alone is exported whatever its language.
        virtual std::string LanguageOfZone(const std::string& Zone) const { return ::Languages::OfZone(Zone); }
        // The names an install index built with other name packages may hold an asset under: the
        // <prefix>_<hex> its reader gives a hash it cannot name (ZoneIndex::DefinedIn tries them when
        // the name is not there: the index is kept across package updates)
        virtual std::vector<std::string> IndexAliases(Kind, const std::string&) const { return {}; }        // A zone read and ready to export (nullptr and Error when it does not read).
        virtual std::unique_ptr<IDiskZone> Open(const std::string& Zone, const ExportOptions& Options,
                                                std::string& Error) const = 0;

        // Whether its readers honour Context::NameFilter; false for one that writes a kind whole.
        virtual bool FiltersByName() const { return true; }
        // Whether what its previews read of the install's camos is kept beside the index; KeepCamos keeps what is
        // missing (zones read whole, some seconds each: behind the GUI, else the first list of camos waits for them)
        virtual bool CamosKept(const ExportOptions& Options) const { (void)Options; return true; }
        virtual void KeepCamos(const ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const
        {
            (void)Options, (void)Step, (void)Cancel;
        }
        // Whether a model of that name may wear a camo, told without reading a zone: one whose camos a
        // preview offers (IDiskZone::CamosOf, the zone read then)
        virtual bool MayWearCamo(const std::string& Model) const { (void)Model; return false; }

        // The image format when --image-format is not given (nullptr: the saved setting).
        virtual const char* DefaultImageFormat() const { return nullptr; }
        // Whether its install holds only an image's low mips, the large ones on the game's CDN
        // (CdnObjects, the setting cdn_images): what game-info and the MCP server say of it
        virtual bool ImagesFromCdn() const { return false; }

        // Where its levels' display names are, in its own localized strings (LevelNames): the
        // zones holding them, and the keys a level zone's name is looked up with. Names are
        // file names without extension, case-insensitive, '*' and '?' wildcards.
        struct LevelNaming
        {
            // the zones whose strings are read, later ones taking precedence ("??_patch": fr_patch)
            std::vector<std::string> From;
            // per level zone pattern, the keys tried in order, {NAME} being the zone's name and
            // {REST} / {REST2} what the pattern's first / second '*' matched, upper-cased ("mp_*" ->
            // "MPUI_{REST}")
            std::vector<std::pair<std::string, std::vector<std::string>>> Keys;
            // the game's own level lists in those zones (IDiskZone::Documents), tried first: an
            // .arena rawfile (a map's longname, a key or the name itself) or a string table (a
            // map's row, the other cells the keys tried)
            std::vector<std::string> Lists = {};
            // the strings' code page when they are not UTF-8 (CODOL's GBK: 936), 0 for Windows-1252
            unsigned CodePage = 0;
            // how the zones name a key when the game keeps it hashed (BO4's localize_<hex>), each
            // key also looked up that way; nullptr when keys are kept as text
            std::string (*Hashed)(const std::string& Key) = nullptr;
            // a zone is a container of levels, named by those it holds (IDiskZone::HeldLevels): every
            // zone is opened once
            bool ByLevels = false;
            // levels no string names yet, named by their file names: a zone matching one of these
            // patterns, past a first word that is not (a language, "ww_", "techsets_"), is a part
            // of the shortest such zone its name begins with ("mp_x_entities", "fra_mp_x": mp_x)
            std::vector<std::string> ByFileName = {};
            // those parts alone: a level no string names, and its parts, keep no name
            bool PartsOnly = false;
            // zones read instead of From's when the install has one (the English texts of an install in several languages)
            std::vector<std::string> Before = {};
        };
        // none by default: the game's zones are shown by file name only
        virtual const LevelNaming* LevelNames() const { return nullptr; }

        // its zones' encrypted strings, for its string cipher (none by default: no cipher)
        virtual const CipherSource* CipherStrings() const { return nullptr; }

        // Which models the anims a run exported play on, as the game's own data says (AnimOwners.h):
        // the run writes <out>/<game>/anims/anim_owners.json from it, merged with an earlier run's.
        // A zone that wrote anims, its documents (IDiskZone::Documents) whose name fits one of
        // AnimOwnerDocuments' patterns ('*' any run, no case) kept while it was open.
        struct AnimZone
        {
            std::string Zone;                                              // as Open took it
            // as exported: the zone's own, then those it named that another zone defines (its
            // dependencies, pulled later: the facts of the zone naming an anim own it)
            std::vector<std::string> Anims;
            std::vector<std::pair<std::string, std::string>> Documents;    // (name, text)
        };
        // the documents AnimOwners reads; none by default (no zone's documents are listed)
        virtual std::vector<std::string> AnimOwnerDocuments() const { return {}; }
        // Called once per run that wrote anims, after its zones, none open (the game may Open others:
        // its shared zones). Out: owners and the run's anims they play (others, and a dependency
        // the run could not pull, are left out). Nothing
        // by default: the preview then guesses by bones.
        virtual void AnimOwners(const ExportOptions&, const std::vector<AnimZone>&, ::AnimOwners::Book&) const {}
    };

    struct Registration
    {
        explicit Registration(const IDiskGame& Game);
    };
    const std::vector<const IDiskGame*>& Games();
    const IDiskGame* Find(const std::string& IdOrAlias);
    // The game of the build whose folder Zone sits in ({"sp24", "bo6sp"}: a title's folders and their
    // games, lower case), Asked when it sits in none: what a title's GameOfZone answers
    const IDiskGame& OfFolder(const IDiskGame& Asked, const std::string& Zone, std::initializer_list<std::pair<const char*, const char*>> Builds);
    // The game a zone (or the first .ff under a folder) belongs to, by magic and version.
    const IDiskGame* Detect(const std::string& Input);

    // The languages of the install a run reads, as its launcher's files say (Languages::OfInstall):
    // Options.Install, else the install of Zone (IDiskGame::InstallOfZone)
    Languages::Detected InstallLanguages(const IDiskGame& Game, const ExportOptions& Options, const std::string& Zone);
    // Options.Languages resolved for that install; false and Error for a word naming no language
    bool RunLanguages(const IDiskGame& Game, const ExportOptions& Options, const std::string& Zone,
                      Languages::Choice& Out, std::string& Error);
    // Zones of the wanted languages or of none (IDiskGame::LanguageOfZone), in their order; all of
    // them when none would be left (the input named only zones of other languages)
    std::vector<std::string> InLanguages(const IDiskGame& Game, const std::vector<std::string>& Zones, const Languages::Choice& Wanted);

    // Where a run is, for a progress bar: zone Zone (0-based) of Zones, being read (no Current)
    // or exporting Current, Done of its Count assets (0 of 0 until its reader says); Running is
    // what the run did so far.
    // Asset is the one being exported, when its reader names it. The watchdog also calls the
    // callback, from its own thread, with only Stalled set (its warning, empty once the run moves
    // again) and FromWatchdog.
    struct Progress
    {
        size_t Zone = 0, Zones = 0;
        std::string ZoneName;
        std::optional<Kind> Current;
        size_t Done = 0, Count = 0;
        std::string Asset;
        const Totals* Running = nullptr;
        bool FromWatchdog = false;
        std::string Stalled;
        // Pulling a dependency after every zone, whose total is not known ahead of time: an ETA
        // (see Eta below) shows this as its own phase instead of a number it cannot back up.
        bool Dependencies = false;
        // Work within a zone that is not its assets (the install index made in the middle of a
        // zone's export): shown instead of the kind, with Done of Count; "" when none
        std::string Phase;
    };
    using ProgressFn = std::function<void(const Progress&)>;

    // A rough time-left estimate built from the Progress a run emits, nothing game-specific.
    // Per kind, since a sound decode and a PNG write cost nothing alike; "estimating..." until
    // enough of the run has been seen, and its own phase text while dependencies are pulling.
    class Eta
    {
    public:
        Eta() = default;
        explicit Eta(std::set<Kind> Wanted) : WantedKinds(std::move(Wanted)) {}
        void Reset(std::set<Kind> Wanted) { *this = Eta(std::move(Wanted)); }
        void Observe(const Progress& P);
        std::string Text() const;

    private:
        std::set<Kind> WantedKinds;
        std::map<Kind, double> KindSeconds;      // total measured time spent in a kind, per zone
        std::map<Kind, size_t> KindZonesSeen;     // zones that measurement covers
        size_t CurZone = static_cast<size_t>(-1);
        std::optional<Kind> CurKind;
        std::chrono::steady_clock::time_point KindStarted, LastTick;
        size_t LastDone = 0, LastCount = 0;
        double CurKindRate = 0.0;                 // assets/sec, smoothed
        size_t TotalZones = 0;
        bool InDeps = false;
        std::string DepZone;
        size_t DepDone = 0, DepCount = 0;
    };

    // Where what is kept for an install goes: <--cache>/index (or %TEMP%/greyhound_index),
    // <game>_<install hash><Extension>
    std::string KeptFile(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                         const char* Extension);
    // The install's zone files as they are now (each one's size and write time, its patches', a
    // CASC build's file): a key that changes when the game's files do
    std::string ZoneFilesStamp(const std::string& Install, const std::vector<std::string>& Names);
    // The same for every zone the install index opens (IDiskGame::IndexedZones), from the folders'
    // listings (fast: the image cache's stamp, ExportWriters::ImageCacheScope); "" when they are not listed
    std::string InstallFilesStamp(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install);

    // The string cipher's table of Game's profile, when the profile has none of its own (the
    // exe-made strings.cipher.txt, never shipped): rebuilt from the install's zones once
    // (CipherFit.h), kept beside the install index (<game>_<install hash>.cipher, keyed by the
    // zones' files), and given to StringCipher::Load. Once per process and install; a game without
    // a cipher, or GRAYWOLF_NO_ZONE_CIPHER=1, does nothing. Counters: what it did (cipher_*).
    // False only when cancelled or no table could be made (Error).
    struct CipherProgress
    {
        std::function<void(const std::string&)> Log;
        std::function<void(size_t Done, size_t Count)> Step;   // zones read, then the fit's stages
        const std::atomic<bool>* Cancel = nullptr;
    };
    bool EnsureStringCipher(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                            const CipherProgress& Progress, std::map<std::string, size_t>& Counters, std::string& Error);
    // Whether a run of these kinds reads the zones' encrypted strings (names of bones, notetracks,
    // localized texts, scripts...): not one of images or sounds alone, which never waits on a rebuild
    bool NeedsStringCipher(const std::set<Kind>& Kinds);

    // The string cipher's rebuild riding the install index's build (ZoneIndex::For): every zone the
    // index opens hands its decompressed bytes once (Add, on the index's workers), then Finish reads
    // the cipher's zones the index does not open (MWIII's localized, server and techsets zones),
    // fits and keeps the table. EnsureStringCipher is Begin then Finish: every zone read there.
    class CipherHarvest
    {
    public:
        // nullptr when there is nothing to rebuild (no cipher, the profile's own table, the table
        // kept for these files: then given to StringCipher::Load, counted cipher_rebuilt_kept)
        static std::unique_ptr<CipherHarvest> Begin(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                                                    std::map<std::string, size_t>* Counters = nullptr, const CipherProgress* Progress = nullptr);
        ~CipherHarvest();
        // a zone's strings (as ListZones names it; any other zone is passed over); thread-safe
        void Add(const std::string& Zone, std::span<const uint8_t> Bytes);
        // the zones not added read, the table fitted, kept and given to StringCipher::Load
        bool Finish(const IDiskGame& Game, const ExportOptions& Options, const CipherProgress& Progress,
                    std::map<std::string, size_t>& Counters, std::string& Error);

    private:
        CipherHarvest() = default;
        struct State;
        std::unique_ptr<State> S;
    };

    // The installs of Game an index was kept for (each one's folder is written beside it, <...>.install)
    std::vector<std::string> KeptInstalls(const IDiskGame& Game, const ExportOptions& Options);

    // Where each asset of an install is defined (IDiskZone::Defines of every zone ListZones
    // gives), built once and kept in a file keyed by the game, the install, the zone list and the
    // reader's IndexKey. What a run pulls dependencies from, and a zone's asset list for a picker.
    // A run that asks for some assets (Context::Only) opens each zone inside one: a zone that can
    // walk only what is asked (a zonekit zone and its resume index, ResumeIndex.h) asks Wanted(),
    // and reads itself whole when that is asked too much (ZonekitZone::Partially)
    class PartialScope
    {
    public:
        // Read, when given: what an open before this one read of the same zone, taken by this one
        explicit PartialScope(std::shared_ptr<const Selection> Only, std::unique_ptr<FileRead> Read = nullptr);
        ~PartialScope();
        PartialScope(const PartialScope&) = delete;
        PartialScope& operator=(const PartialScope&) = delete;
        // what the open running on this thread asks for; nullptr: the whole zone
        static const Selection* Wanted();
        static std::unique_ptr<FileRead> Read();

    private:
        std::shared_ptr<const Selection> Previous;
        std::unique_ptr<FileRead> PreviousRead;
    };

    // ZoneIndex::ReporterScope checked on an index made for nothing under Dir: failures, one per line
    std::string ReporterSelfTest(const std::string& Dir);

    struct SideShelf;   // a file kept beside the install index (DiskGame.Index.cpp)
    class ZoneIndex
    {
    public:
        // The cached index, or one built now (every zone opened in turn, Cancel checked between
        // zones). nullptr and Error when the install lists no zone or the build was cancelled.
        // AcceptUnweighed: one kept before the assets' weights (what an export asks of it) is read
        // as it is, not built again
        static std::unique_ptr<ZoneIndex> For(const IDiskGame& Game, const ExportOptions& Options,
                                              const std::string& Install, const std::string& ReaderKey,
                                              const std::function<void(size_t Done, size_t Count)>& Step,
                                              const std::atomic<bool>* Cancel, std::string& Error, bool AcceptUnweighed = true);
        // The index kept for this install whatever the reader's key (counts to show, possibly
        // from older tables), nullptr when none was built for its current zone list. Upgrade: one
        // kept before a side kind (the camos) gets it, the zones holding it read again (a caller
        // that may take that time: a command's, a worker's; not an export's zone), stepped by Step and
        // stopped by Cancel when given (else the run's Reporter's)
        static std::unique_ptr<ZoneIndex> Kept(const IDiskGame& Game, const ExportOptions& Options,
                                               const std::string& Install, bool Upgrade = false,
                                               const std::function<void(size_t Done, size_t Count)>& Step = nullptr,
                                               const std::atomic<bool>* Cancel = nullptr);
        // For, the reader's key taken from the first zone that opens (as Export does): the install
        // indexed (the Load Game panel's count, disk-index), one kept before weights built again
        static std::unique_ptr<ZoneIndex> Build(const IDiskGame& Game, const ExportOptions& Options,
                                                const std::string& Install,
                                                const std::function<void(size_t Done, size_t Count)>& Step,
                                                const std::atomic<bool>* Cancel, std::string& Error);
        // What a build tells the run it happens in when its caller gave no Step of its own (a
        // reader asking for the index in the middle of a zone's export): said in the run's log,
        // stepped on its progress, stopped by its cancel. Set by Export for its run, one at a time.
        // Who keeps it past the run calls nothing: the scope's end waits for the calls going on, and
        // the later ones do nothing (they refer to the run's own objects). Cancel is the run's
        // caller's, which outlives it.
        struct Reporter
        {
            std::function<void(const std::string&)> Log;
            std::function<void(size_t Done, size_t Count)> Step;
            std::function<void()> Finished;
            const std::atomic<bool>* Cancel = nullptr;
        };
        class ReporterScope
        {
        public:
            explicit ReporterScope(Reporter R);
            ~ReporterScope();
            ReporterScope(const ReporterScope&) = delete;
            ReporterScope& operator=(const ReporterScope&) = delete;

        private:
            struct Gate;
            std::shared_ptr<Gate> Told;
        };
        const std::vector<std::string>& Zones() const { return Ix.Zones(); }   // as ListZones names them
        uint64_t Footprint(size_t Zone) const { return Ix.Footprint(Zone); }
        const std::vector<AssetId>& Defined(size_t Zone) const;
        // what each of Defined(Zone) weighs, in its order (none known: an index of before weights)
        const std::vector<Weight>& Weights(size_t Zone) const;
        // the zones that define A, in ListZones order
        std::vector<size_t> DefinedIn(const AssetId& A) const;
        // the zones that list A without defining it (IDiskZone::Listed: never a dependency's); HeldIn:
        // DefinedIn, else those (where a picked or previewed asset is exported from)
        std::vector<size_t> ListedIn(const AssetId& A) const;
        std::vector<size_t> HeldIn(const AssetId& A) const;
        // the zones holding the part (IDiskZone::Parts), in ListZones order
        std::vector<size_t> PartIn(const std::string& Type, uint64_t Hash) const;
        // an asset's text for Role as the install's language says it (IDiskZone::Labels), "" for none;
        std::string Label(const AssetId& A, const std::string& Role = "name") const;
        // what an asset is shown with: its label, else the in-game name (InGameNames, by its
        // code name: not in the index), "" for neither; Shown: its name and that one,
        // "sat_camo_prestige_183 (Rosette)"
        std::string DisplayName(const AssetId& A) const;
        std::string Shown(const AssetId& A) const;
        bool Labelled() const { return !Labels.empty(); }
        // the in-game names of the index's game, its install's levels with them
        const InGameNames::Table& Names() const;
        // What the zones only the game's CDN hold define, as their names tell (IDiskGame::AssetsOnCdn,
        // a name cut short completed from this index's models when only one fits), but those this
        // index finds elsewhere; worked out once, kept with the index (not in its file)
        const std::vector<CdnAsset>& OnCdn(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install) const;
        std::string File;                  // where it is kept
        bool Built = false;                // built by this call, not read from File
        // built now: what the string cipher's rebuild riding the build did (cipher_*, CipherHarvest)
        std::map<std::string, size_t> CipherCounters;
        std::string CipherLog;   // its log lines
        // built now: where the build's time went, as report lines (index_* counters, "log" lines:
        // each stage summed over the zones, the workers' use, the slowest zones)
        std::string BuildTimes;
        bool Weighed = true;               // false: kept before the assets' weights (Weights empty)
        // built now: "<zone>: <kind> <its bytes> -> <name>", each name a reader gave that was not
        // text (control bytes, not UTF-8), kept under a fallback name (DiskGame.Index.cpp)
        std::vector<std::string> Renamed;
        double Seconds = 0;                // how long building or reading it took
        size_t Entries = 0;
        // whether what is kept beside it (the camos, films, listed models, labels) was read, made for
        // this file and the side kinds' versions; false: Kept's upgrade has to catch up
        bool SideKept() const { return SideRead; }
        // the same of its effects, kept in a file of their own (<File>.side.fx): they are in nearly every
        // zone, so an index of before them reads most of them again; true for a game without effects
        bool EffectsKept() const { return EffectsRead; }
        // the same of its sounds (<File>.side.snd); true for a game whose sounds are in the index itself
        bool SoundsKept() const { return SoundsRead; }

    private:
        // Wolff's index (wolff/InstallIndex.h), its types the kinds' names in Kinds' order (a type's
        // id is the kind's value, as the files keep it)
        static wolff::TypeList Types();
        friend struct CamoIndex;
        // what the file at File says, read in place, else the text index of before; the zones' lists
        // are read when asked
        void Took();
        bool TookShelf(const SideShelf& S);   // one of the files beside it; false: not made for it
        wolff::InstallIndex Ix{ Types() };
        mutable std::vector<std::vector<AssetId>> Assets;   // each zone's, read from Ix when asked
        mutable std::vector<std::vector<Weight>> AssetWeights;   // beside Assets, read with them
        // what is kept beside File (<File>.side, DiskGame.Index.cpp): the side kinds' assets (the
        // camos) and the listed ones (IDiskZone::Listed), each zone's and where each is, and the labels (IDiskZone::Labels): kind,
        // lower-case name -> role -> text
        std::vector<std::vector<AssetId>> SideAssets;
        std::vector<std::vector<Weight>> SideWeights;   // beside SideAssets (a film's size and place)
        std::map<std::pair<Kind, std::string>, std::vector<size_t>> SideWhere;
        std::map<std::pair<Kind, std::string>, std::map<std::string, std::string>> Labels;
        bool SideRead = false, EffectsRead = false, SoundsRead = false;
        std::shared_ptr<std::mutex> Lock = std::make_shared<std::mutex>();   // Defined's reads of Ix
        const IDiskGame* Owner = nullptr;   // its IndexAliases, for DefinedIn
        mutable std::shared_ptr<std::once_flag> CdnOnce = std::make_shared<std::once_flag>();
        mutable std::shared_ptr<std::once_flag> NamesOnce = std::make_shared<std::once_flag>();
        mutable std::shared_ptr<const InGameNames::Table> NamesRead;
        mutable std::vector<CdnAsset> Cdn;   // OnCdn's
    };

    // What an install's kept index says of its camos, for a preview's list of them: read once and held apart from the
    // index, whose file stays free to be made again
    struct CamoIndex
    {
        // null: no index is kept. Read again when its files change, and after five minutes (the install's zones listed).
        // Read: the index just read, when the caller has it
        static std::shared_ptr<const CamoIndex> Of(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const ZoneIndex* Read = nullptr);
        std::string Label(const std::string& Camo) const;   // ZoneIndex::Label's
        std::string File;                 // the index's
        std::vector<std::string> Zones;   // those defining a camo that IDiskGame::IndexRereads names
        std::unordered_map<std::string, std::string> Labels;   // by the camo's lower-case name
    };

    // The display names of an install's levels ("zm_highrise" -> "Die Rise"), read from the
    // game's own localized strings as its IDiskGame::LevelNames says, in the install's language.
    // Built once (the From zones opened in turn) and kept beside the install index, keyed by the
    // game, the install, its zone list and the naming rules.
    class LevelNames
    {
    public:
        // nullptr when the game names no level (Error empty) or its zones did not list (Error)
        static std::unique_ptr<LevelNames> For(const IDiskGame& Game, const ExportOptions& Options,
                                               const std::string& Install,
                                               const std::function<void(size_t Done, size_t Count)>& Step,
                                               std::string& Error);
        // Its kept file when it is of these zones and rules, no zone opened; nullptr when it is to be made (For)
        static std::unique_ptr<LevelNames> Current(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                                                   const std::vector<std::string>& Zones);
        // (zone, level name) as File (its KeptFile, ".names") holds them, without a zone opened: none when it is not made yet
        static std::vector<std::pair<std::string, std::string>> Kept(const std::string& File);
        // A zone's level name, as ListZones names the zone; "" for a zone that is not a level
        std::string Of(const std::string& Zone) const;
        size_t Named() const { return Names.size(); }
        bool Built = false;   // built by this call, not read from its file

        // The name rules give a zone (a file name without extension) from Strings, "" for none.
        // A zone's language prefix (fr_, fra_...), localized_ / patch_ prefix and _patch / _load
        // suffix are tried off when its own name finds nothing.
        // Listed: the level lists' maps and their keys.
        static std::string Lookup(const IDiskGame::LevelNaming& Rules, const std::string& Zone,
                                  const std::map<std::string, std::string>& Strings,
                                  const std::map<std::string, std::vector<std::string>>& Listed);

    private:
        static std::string Key(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install, const std::vector<std::string>& Zones);
        std::map<std::string, std::string> Names;   // ListZones name -> level name (UTF-8)
    };

    // The use case: Zones (as Zones/ResolveZones give them) exported for Game into C. What the
    // exported assets need from other zones is then exported from the zones that define them
    // (ZoneIndex), each such zone opened once, alone, dependencies of dependencies included.
    // Cancel is checked between zones and within kinds; a cancelled run returns what it did.
    // Every run appends to RunLogPath(C): its phases timed, its slowest assets, a watchdog's stall
    // warnings (GH_EXPORT_STALL_SECONDS, 30 by default; GH_EXPORT_STALLDUMP=<file> writes a
    // minidump on the first). ResolveSeconds: what naming or pulling the zones took the adapter.
    std::string RunLogPath(const Context& C);
    Totals Export(const IDiskGame& Game, const ExportOptions& Options, const std::vector<std::string>& Zones,
                  const Context& C, const ProgressFn& OnProgress = nullptr, const std::atomic<bool>* Cancel = nullptr);

    std::string Report(const Totals& T);
    // Failures' or Absent's lines ("<zone>: <kind> <name> <why>") by cause, "<kind>: <why>" its details
    // (numbers, a parenthesis) left out, the largest first: what a banner names
    std::vector<std::pair<size_t, std::string>> Causes(const std::vector<std::string>& Lines);
}
