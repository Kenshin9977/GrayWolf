#include "stdafx.h"

#include "ExportWriters.h"

#include "DiskGame.h"

#include "AnimOwners.h"
#include "CdnObjects.h"
#include "CoDPackageCache.h"
#include "DiskGame.Materials.h"
#include "DiskGame.Monitor.h"
#include "ExportNaming.h"
#include "FastFile.h"
#include "FiniteNumber.h"
#include "GameInstalls.h"
#include "Games/GameModule.h"
#include "MaterialDescription.h"
#include "MaterialGdt.h"
#include "CastMaterials.h"
#include "MaterialSplit.h"
#include "ModelAssembly.h"
#include "ModelImages.h"
#include "MemoryBudget.h"
#include "ModToolsTree.h"
#include "XAnimGdt.h"
#include "ModToolsUsermap.h"
#include "PackedZones.h"
#include "SettingsManager.h"
#include "StageClock.h"
#include "Siren.h"
#include "WmaSounds.h"
#include "XboxPackages.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <format>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_set>

namespace fs = std::filesystem;

namespace DiskGame
{
namespace
{
    // A zone file: a .ff that holds something (a Game Pass package keeps an empty .ff for each zone
    // of the game it does not ship, those of DLC not installed among them)
    bool IsZoneFile(const fs::directory_entry& E)
    {
        std::error_code Ec;
        return ExportNaming::Lower(E.path().extension().string()) == ".ff" && E.is_regular_file(Ec) && E.file_size(Ec) > 0;
    }

    std::vector<const IDiskGame*>& Registry()
    {
        static std::vector<const IDiskGame*> List;
        return List;
    }
}

const std::vector<Kind>& AllKinds()
{
    static const std::vector<Kind> All = [] {
        std::vector<Kind> V;
        for (const KindInfo& I : Kinds) V.push_back(I.Id);
        return V;
    }();
    return All;
}

const KindInfo& Info(Kind K)
{
    return Kinds[static_cast<size_t>(K)];
}

bool ParseKinds(const std::string& Text, std::set<Kind>& Out, std::string& Error)
{
    std::stringstream Ss(ExportNaming::Lower(Text));
    std::string Item;
    while (std::getline(Ss, Item, ','))
    {
        Item.erase(0, Item.find_first_not_of(" 	"));
        Item.erase(Item.find_last_not_of(" 	") + 1);
        if (Item.empty()) continue;
        const KindInfo* Found = nullptr;
        for (const KindInfo& I : Kinds)
            if (Item == I.Name || Item == I.Folder) Found = &I;
        if (Found == nullptr)
        {
            std::string Names;
            for (const KindInfo& I : Kinds) Names += std::string(Names.empty() ? "" : ", ") + I.Name;
            Error = "unknown --type " + Item + " (" + Names + ")";
            return false;
        }
        Out.insert(Found->Id);
    }
    if (Out.empty())
        for (const KindInfo& I : Kinds)
            if (I.ByDefault) Out.insert(I.Id);
    return true;
}

std::string Setting::Of(const ExportOptions& O) const
{
    return Of(O.Settings);
}

std::string Setting::Of(const std::map<std::string, std::string>& Values) const
{
    const auto It = Values.find(Key);
    return It == Values.end() || It->second.empty() ? Default : It->second;
}

const Setting MapPng{ "map_png", "Map textures", { { "off", "Blender (DDS)" }, { "on", "+ PNG for glTF tools" } },
                      "off", { Kind::Map } };

const Setting MapTextures{ "map_textures", "Map texture size", { { "full", "Full" }, { "2k", "2K" }, { "1k", "1K" }, { "none", "None (geometry only)" } },
                           "full", { Kind::Map } };

const Setting MapTexturesEncoder{ "map_textures_encoder", "2K/1K texture copies", { { "best", "Best quality" }, { "fast", "Fast (a little less exact)" } },
                                  "best", { Kind::Map } };

const Setting MapCast{ "map_cast", "Map scene", { { "off", ".glb (Blender)" }, { "on", "+ Cast (Maya, Cast plugins)" } },
                       "off", { Kind::Map } };

const Setting MapRadiant{ "map_radiant", "Map source", { { "off", "None" }, { "on", "+ Radiant .map (mod tools)" } },
                          "off", { Kind::Map } };

const Setting MapSurfaces{ "map_surfaces", "Radiant surfaces", { { "models", "As models (fast in Radiant)" }, { "patches", "As brushes and patches (BO3; others: small maps)" } },
                           "models", { Kind::Map } };
const Setting MapProps{ "map_props", "Radiant placements",
                        { { "all", "All" }, { "no_foliage", "All but foliage" }, { "large", "No foliage, no small props" } }, "all", { Kind::Map } };
const Setting MapFit{ "map_fit", "Radiant fitting (mod tools)",
                      { { "fit", "Fit BO3's limits (85 %)" }, { "strict", "Fit with more room (70 %)" }, { "off", "Off (only told)" } }, "fit", { Kind::Map } };
const Setting GdtMaterials{ "material_gdt", "Mod tools materials", { { "auto", "Auto (with XMODEL_BIN)" }, { "off", "None" }, { "on", "+ BO3 material GDT" } },
                            "auto", { Kind::Model, Kind::Map } };
const Setting SoundAliases{ "sound_aliases", "Sound aliases", { { "off", "None" }, { "on", "+ alias CSV (BO3 mod tools)" } },
                            "off", { Kind::Sound } };
const Setting ModToolsOutput{ "mod_tools", "Mod tools files", { { "auto", "Auto (auto GDT: export folder)" }, { "off", "In the export folder" }, { "on", "Into the BO3 Mod Tools" } },
                              "auto", { Kind::Model, Kind::Map, Kind::Sound } };
const Setting Bo3Usermap{ "bo3_usermap", "BO3 usermap", { { "off", "None" }, { "create", "Create zm_<map>" }, { "build", "Create, compile, light, link" } },
                          "off", { Kind::Map } };
const Setting Bo3UsermapDebug{ "bo3_usermap_debug", "BO3 usermap diagnostic", { { "off", "None" }, { "prone", "Prone test (+ zm_graywolf_ref)" },
                                                                                 { "cull", "Culling test (+ zm_graywolf_ref)" }, { "both", "Prone and culling tests" } },
                               "off", { Kind::Map } };
const Setting MapCollision{ "map_collision", "Map collision", { { "off", "None" }, { "on", "+ collision .json (clip map)" } },
                            "off", { Kind::Map } };
const Setting MapNavmesh{ "map_navmesh", "Map navmesh", { { "off", "None" }, { "on", "+ navmesh .json (AI navigation)" } },
                          "off", { Kind::Map } };

const Setting VideoMp4{ "video_mp4", "Video files", { { "off", "Bink 2 (as stored)" }, { "on", "+ MP4 (H.264)" } }, "off", { Kind::Video } };
const Setting VideoHdr{ "video_hdr", "HDR films", { { "sdr", "SDR (the game's SDR version, else mapped)" }, { "hdr", "HDR (as stored; MP4 in HDR10)" } },
                        "sdr", { Kind::Video } };

const Setting MapLighting{ "map_lighting", "Map baked lighting",
                           { { "off", "None" }, { "on", "+ baked light (vertices, models)" }, { "raw", "+ baked light and the game's volumes (DDS)" } },
                           "on", { Kind::Map } };
const Setting MapLightingState{ "map_lighting_state", "Map lighting state",
                                { { "0", "State 0 (as the level loads)" }, { "1", "State 1" }, { "2", "State 2" }, { "3", "State 3" },
                                  { "all", "Each state with data (<map>_state<n>)" } },
                                "0", { Kind::Map } };

const Setting MapEffects{ "map_effects", "Map effects",
                          { { "off", "None" }, { "on", "+ placed effects' lights" }, { "scripted", "+ lights and the scripted state (screens)" } },
                          "on", { Kind::Map } };

const Setting MapContent{ "map_content", "Map content", { { "all", "Everything" }, { "terrain", "Terrain only" }, { "materials", "Materials again (of an earlier export)" } },
                          "all", { Kind::Map } };

const Setting ScriptDecompile{ "decompile", "Compiled scripts and Lua", { { "off", "Bytecode" }, { "on", "Decompiled" } },
                               "off", { Kind::Script, Kind::Rawfile } };

const Setting SplitMaps{ "split_maps", "Packed maps",
                         { { "auto", "+ split for Cast files" }, { "off", "As stored" }, { "on", "+ split (normal, roughness, AO...)" } },
                         "auto", { Kind::Model, Kind::Map } };

namespace
{
    bool SplitsFor(const Context& C, Kind K, bool Cast)
    {
        const std::string V = SplitMaps.Of(C.Settings);
        return C.Kinds.count(K) && (V == "on" || (V == "auto" && Cast));
    }
}
bool SplitsModelMaps(const Context& C)
{
    return SplitsFor(C, Kind::Model, SettingsManager::GetSetting("export_castmdl") == "true");
}
bool SplitsMapMaps(const Context& C)
{
    return SplitsFor(C, Kind::Map, MapCast.Of(C.Settings) == "on");
}

const Setting ModelImagesFolder{ "model_images", "Model textures",
                                 { { "off", "In images/ (shared)" }, { "on", "+ each model's images/" },
                                   { "material", "+ each model's images/<material>/" } },
                                 "on", { Kind::Model } };
const Setting CharacterHeads{ "char_heads", "Character heads",
                              { { "off", "Body and head apart" }, { "first", "+ body with its head" }, { "all", "+ body with each head" } },
                              "first", { Kind::Model } };
const Setting CharacterPieces{ "char_pieces", "Characters in pieces",
                               { { "off", "Body and pieces apart" }, { "on", "+ the whole character (_COMPLETE files)" } },
                               "on", { Kind::Model } };
const Setting ModelHitboxes{ "model_hitboxes", "Hitboxes",
                             { { "off", "No" }, { "on", "+ each model's hitboxes (_HITBOX files)" } },
                             "off", { Kind::Model } };

const Setting Bo3Axes{ "bo3_skeleton", "Skeleton",
                       { { "off", "The game's" }, { "on", "Black Ops III's bone axes" } },
                       "off", { Kind::Model } };

const std::vector<Setting>& CommonSettings()
{
    static const std::vector<Setting> All = { MapPng, MapTextures, MapTexturesEncoder, MapCast, MapRadiant, MapSurfaces, MapProps, MapFit, GdtMaterials, SoundAliases, ModToolsOutput, Bo3Usermap, Bo3UsermapDebug, MapCollision, MapNavmesh, MapContent, ScriptDecompile, SplitMaps, ModelImagesFolder, Bo3Axes, VideoMp4 };
    return All;
}

bool Setting::Parse(const std::string& Text, std::string& Value) const
{
    const std::string Want = ExportNaming::Lower(Text);
    for (const auto& [V, Label] : Values)
        if (Want == ExportNaming::Lower(V) || Want == ExportNaming::Lower(Label))
        {
            Value = V;
            return true;
        }
    return false;
}

const std::vector<Target>& Targets()
{
    static const std::vector<Target> All = {
        { "blender", "Blender (.glb + import script)",
          "The map as a .glb with its Blender import script and its entities (.map_ents); a Cast scene, PNG copies, "
          "collision or navmesh by the settings below",
          { { &MapRadiant, "off" }, { &GdtMaterials, "auto" }, { &ModToolsOutput, "off" }, { &Bo3Usermap, "off" } } },
        { "radiant", "Radiant (.map + XMODEL_EXPORT, GDT)",
          "Also the map as a Radiant source (<map>.map: brushes, entities, model placements), its models as XMODEL_EXPORT "
          "and its material GDT, in the export folder: the source a game's map compiler builds a .d3dbsp from",
          { { &MapRadiant, "on" }, { &GdtMaterials, "on" }, { &ModToolsOutput, "off" }, { &Bo3Usermap, "off" } } },
        { "bo3-modtools", "Black Ops III Mod Tools (.map, .gdt into the tree)",
          "The Radiant source, its GDT and the sound aliases written into the Black Ops III Mod Tools (map_source\\graywolf...)",
          { { &MapRadiant, "on" }, { &GdtMaterials, "on" }, { &ModToolsOutput, "on" }, { &Bo3Usermap, "off" } }, true },
        { "bo3-usermap", "Black Ops III usermap (zm_<map>, built)",
          "As Mod Tools, then a zombies usermap zm_<map> around the map, compiled, lit and linked (minutes)",
          { { &MapRadiant, "on" }, { &GdtMaterials, "on" }, { &ModToolsOutput, "on" }, { &Bo3Usermap, "build" } }, true },
    };
    return All;
}

const Target* FindTarget(const std::string& Text)
{
    // a label's words before " (" too: "Radiant", "Black Ops III usermap", and the earlier labels
    // ("Radiant (.map + GDT)", "Black Ops III usermap (build)")
    const auto Head = [](const std::string& S) { return S.substr(0, S.find(" (")); };
    const std::string Want = ExportNaming::Lower(Text);
    for (const Target& T : Targets())
        if (Want == T.Name || Want == ExportNaming::Lower(T.Label) || Head(Want) == Head(ExportNaming::Lower(T.Label))) return &T;
    return nullptr;
}

std::vector<std::pair<std::string, std::string>> TargetValues(const Target& T, const IDiskGame& Game)
{
    const std::vector<const Setting*> Taken = Game.AllSettings();
    // by key: AllSettings lists CommonSettings' copies
    const auto Takes = [&](const Setting& S) {
        return std::any_of(Taken.begin(), Taken.end(), [&](const Setting* Each) { return std::string(Each->Key) == S.Key; });
    };
    std::vector<std::pair<std::string, std::string>> Out;
    for (const auto& [S, V] : T.Values)
        if (Takes(*S)) Out.emplace_back(S->Key, V);
    if (T.SoundAliases && Takes(SoundAliases)) Out.emplace_back(SoundAliases.Key, "on");
    return Out;
}

bool PlacesInModTools(const std::map<std::string, std::string>& Values)
{
    const std::string V = ModToolsOutput.Of(Values);
    return V == "on" || (V == "auto" && (MapRadiant.Of(Values) == "on" || GdtMaterials.Of(Values) == "on" || SoundAliases.Of(Values) == "on"));
}

ModelGdt ModelGdtOf(const std::map<std::string, std::string>& Values)
{
    const std::string V = GdtMaterials.Of(Values);
    if (V == "on") return ModelGdt::Written;
    const auto On = [](const char* Key) { return SettingsManager::GetSetting(Key) == "true"; };
    if (V != "auto" || (!On("export_xmexport") && !On("export_xmbin"))) return ModelGdt::None;
    return On("exportmodelimg") ? ModelGdt::Written : ModelGdt::NoImages;
}

namespace
{
    // Values as they take effect, for the settings a target drives
    std::map<std::string, std::string> Effective(const std::map<std::string, std::string>& Values)
    {
        std::map<std::string, std::string> E;
        for (const Setting* S : { &MapRadiant, &GdtMaterials, &ModToolsOutput, &Bo3Usermap }) E[S->Key] = S->Of(Values);
        // a map has no GDT of its own with auto (the models' alone)
        if (E[GdtMaterials.Key] == "auto") E[GdtMaterials.Key] = "off";
        E[ModToolsOutput.Key] = PlacesInModTools(Values) ? "on" : "off";
        if (E[MapRadiant.Key] == "off") E[Bo3Usermap.Key] = "off";
        if (E[MapRadiant.Key] == "off" && E[GdtMaterials.Key] == "off" && SoundAliases.Of(Values) == "off") E[ModToolsOutput.Key] = "off";
        return E;
    }
}

bool ModelsNeedXmodel(const std::map<std::string, std::string>& Values)
{
    return GdtMaterials.Of(Values) == "on";
}

std::vector<Forced> ForcedSettings(const ExportOptions& Options, const std::set<Kind>& Kinds)
{
    std::vector<Forced> Out;
    const auto On = [](const char* Key) { return SettingsManager::GetSetting(Key) == "true"; };
    if (Kinds.count(Kind::Model) && ModelsNeedXmodel(Options.Settings))
    {
        if (!On("export_xmexport") && !On("export_xmbin"))
            Out.push_back({ "export_xmbin", "true",
                            "The material GDT's xmodel entries name each model's XMODEL_BIN or XMODEL_EXPORT: with neither ticked, "
                            "XMODEL_BIN is written (material_gdt on).",
                            "mod_tools_xmodel_format=xmodel_bin (added)" });
        if (!On("exportmodelimg"))
            Out.push_back({ "exportmodelimg", "true",
                            "The material GDT's materials name the models' images: they are written with the models (material_gdt on).",
                            "material_gdt_model_images=on (added)" });
    }
    if (Kinds.count(Kind::Sound) && SoundAliases.Of(Options.Settings) == "on")
    {
        const std::string Format = ExportNaming::Lower(Options.AudioFormat.empty() ? ExportWriters::SoundFormatSetting() : Options.AudioFormat);
        if (Format == "opus")
            Out.push_back({ "exportsnd", "WAV",
                            "The alias CSV names the sounds for the Black Ops III Mod Tools, which read WAV and FLAC, not Opus: "
                            "WAV is written (sound_aliases on).",
                            "sound_aliases_audio_format=wav (was opus)" });
    }
    return Out;
}

const Target* TargetOf(const std::map<std::string, std::string>& Values)
{
    const std::map<std::string, std::string> E = Effective(Values);
    for (const Target& T : Targets())
    {
        bool Match = true;
        for (const auto& [S, V] : T.Values) Match = Match && E.at(S->Key) == (V == "auto" ? "off" : V);
        if (Match) return &T;
    }
    return nullptr;
}

bool Advanced(const Setting& S)
{
    for (const Setting* A : { &MapSurfaces, &MapProps, &MapFit, &MapContent, &MapCollision, &MapNavmesh, &MapRadiant, &GdtMaterials, &ModToolsOutput, &Bo3Usermap })
        if (std::string(A->Key) == S.Key) return true;   // by key: AllSettings lists CommonSettings' copies
    return false;
}

bool Hidden(const Setting& S)
{
    // map_lighting: always on in the GUI (its default), off and raw only on the command line; its
    // map_lighting_state too (state 0 in the GUI)
    return std::string(S.Key) == Bo3UsermapDebug.Key || std::string(S.Key) == MapLighting.Key || std::string(S.Key) == MapLightingState.Key;
}

std::string Inconsistent(const std::map<std::string, std::string>& Values)
{
    const std::string Usermap = Bo3Usermap.Of(Values);
    if (Usermap == "off") return std::string();
    std::string Off;
    if (MapRadiant.Of(Values) != "on") Off = "map_radiant";
    if (ModToolsOutput.Of(Values) == "off") Off += (Off.empty() ? "" : " and ") + std::string("mod_tools");
    if (Off.empty()) return std::string();
    return "bo3_usermap " + Usermap + " asked with " + Off + " off: no usermap is made (it needs the map's Radiant source in a "
           "Black Ops III Mod Tools tree; --target bo3-usermap, or \"Map format: Black Ops III usermap\", sets them together)";
}

bool IDiskZone::CamoChoice::Before(const CamoChoice& A, const CamoChoice& B)
{
    if (A.Own != B.Own) return A.Own;
    if (A.Display.empty() != B.Display.empty()) return B.Display.empty();
    const std::string X = ExportNaming::Lower(A.Display.empty() ? A.Name : A.Display), Y = ExportNaming::Lower(B.Display.empty() ? B.Name : B.Display);
    return X != Y ? X < Y : A.Name < B.Name;
}

bool IDiskZone::Export(Kind K, const Context& C, Totals& T) const
{
    const Exporter* E = ExporterOf(K);
    if (E == nullptr) return false;
    (*E)(C, T);
    return true;
}

const IDiskZone::Exporter* IDiskZone::ExporterOf(Kind K) const
{
    const auto It = Exporters.find(K);
    return It == Exporters.end() ? nullptr : &It->second;
}

std::set<Kind> IDiskZone::Supported() const
{
    std::set<Kind> Out;
    for (const auto& [K, E] : Exporters) Out.insert(K);
    return Out;
}

const std::vector<Setting>& IDiskGame::Settings() const
{
    static const std::vector<Setting> None;
    return None;
}

std::vector<const Setting*> IDiskGame::AllSettings() const
{
    std::vector<const Setting*> Out;
    for (const Setting& S : Settings()) Out.push_back(&S);
    const std::set<Kind> Exported = Kinds();
    for (const Setting& S : CommonSettings())
        for (Kind K : S.Concerns)
            if (Exported.count(K))
            {
                Out.push_back(&S);
                break;
            }
    return Out;
}

std::set<Kind> IDiskGame::Kinds() const
{
    static std::mutex Lock;
    static std::map<const IDiskGame*, std::set<Kind>> Known;
    std::lock_guard<std::mutex> Guard(Lock);
    const auto It = Known.find(this);
    if (It != Known.end()) return It->second;
    const auto Zone = Unopened();
    return Known[this] = Zone ? Zone->Supported() : std::set<Kind>();
}

bool AssetId::operator<(const AssetId& O) const
{
    if (K != O.K) return K < O.K;
    return _stricmp(Name.c_str(), O.Name.c_str()) < 0;
}

uint64_t Context::HeldForPreviews()
{
    return std::clamp<uint64_t>(MemoryBudget::Available() / 3, 1, 4ull << 30);
}

std::string SoundNameKey(std::string Name)
{
    Name = ExportNaming::Lower(Name);
    std::replace(Name.begin(), Name.end(), '\\', '/');
    for (const std::string_view E : { ".wav", ".flac", ".mp3", ".ogg", ".opus" })
        if (Name.size() > E.size() && Name.ends_with(E)) Name.resize(Name.size() - E.size());
    size_t From = 0;
    while (Name.compare(From, 1, "/") == 0 || Name.compare(From, 3, "../") == 0) From += Name[From] == '/' ? 1 : 3;
    for (const std::string_view Root : { "raw/", "devraw/" })
        if (Name.compare(From, Root.size(), Root) == 0)
        {
            From += Root.size();
            break;
        }
    return Name.substr(From);
}

struct Context::Limited
{
    std::mutex Lock;
    std::map<Kind, Selection> Names;
};

bool Context::Wants(Kind K, const std::string& Name) const
{
    bool Yes = false;
    if (Only)
    {
        Yes = Only->count({ K, Name }) != 0;
        if (!Yes && K == Kind::Sound)
        {
            // the picks' keys, made once per selection and thread, not per asset
            thread_local std::shared_ptr<const Selection> Of;
            thread_local std::unordered_set<std::string> Keys;
            if (Of != Only)
            {
                Of = Only;
                Keys.clear();
                for (const AssetId& A : *Only)
                    if (A.K == Kind::Sound) Keys.insert(SoundNameKey(A.Name));
            }
            // or by its file's name: written, and listed, without what follows the last dot (.snd)
            const std::string Key = Keys.empty() ? std::string() : SoundNameKey(Name);
            const size_t Dot = Key.rfind('.');
            Yes = !Key.empty() && (Keys.count(Key) != 0 || (Dot != std::string::npos && Key.find('/', Dot) == std::string::npos && Keys.count(Key.substr(0, Dot)) != 0));
        }
        // a name cut short, "<its first characters>*" (CdnAsset): looked up by each of Name's
        // prefixes, those long enough to be one (a cut name keeps 40 characters and more)
        for (size_t L = Name.size(); !Yes && L >= CutNameAtLeast; L--) Yes = Only->count({ K, Name.substr(0, L) + "*" }) != 0;
    }
    else if (NameFilter.empty()) Yes = true;
    else
    {
        // parsed once per filter text, not per asset
        thread_local std::string Text;
        thread_local ExportNaming::NameFilter Filter;
        if (Text != NameFilter) Filter = ExportNaming::NameFilter(Text = NameFilter);
        Yes = Filter.Matches(Name);
    }
    if (Yes && !Only && Limit > 0 && LimitSeen)
    {
        // the same asset asked again (a reader's second pass) is still wanted
        std::lock_guard<std::mutex> G(LimitSeen->Lock);
        auto& Names = LimitSeen->Names[K];
        if (Names.size() >= Limit && !Names.count({ K, Name })) Yes = false;
        else Names.insert({ K, Name });
    }
    if (Yes && OnWanted) OnWanted({ K, Name });
    return Yes;
}

std::string Context::KindDir(Kind K) const
{
    const fs::path Dir = fs::path(OutRoot) / KindFolder(K);
    ExportWriters::MakeDirs(Dir);
    return Dir.string();
}

void Totals::Fail(const std::string& Zone, Kind K, const std::string& Name, const std::string& Why)
{
    Failures.push_back(Zone + ": " + KindName(K) + " " + Name + (Why.empty() ? "" : " " + Why));
}

void Totals::Lacks(const std::string& Zone, Kind K, const std::string& Name, const std::string& Why)
{
    Absent.push_back(Zone + ": " + KindName(K) + " " + Name + (Why.empty() ? "" : " " + Why));
}

bool IDiskGame::Zones(const std::string& Input, const ExportOptions& Options, std::vector<std::string>& Out, std::string& Error) const
{
    const fs::path In(Input);
    std::error_code Ec;
    if (fs::is_directory(In, Ec))
    {
        for (const auto& E : fs::recursive_directory_iterator(In, Ec))
            if (IsZoneFile(E)) Out.push_back(E.path().string());
        std::sort(Out.begin(), Out.end());
    }
    else if (ExportNaming::Lower(In.extension().string()) == ".txt")
    {
        // a list: one zone path per line (a long run cut in parts, or several runs side by side); a
        // casc:<pattern> line goes through the game's own Zones, as on the command line
        std::ifstream List(In);
        for (std::string Line; std::getline(List, Line);)
        {
            while (!Line.empty() && (Line.back() == '\r' || Line.back() == ' ')) Line.pop_back();
            if (Line.rfind("casc:", 0) == 0)
            {
                std::vector<std::string> One;
                if (!Zones(Line, Options, One, Error)) return false;
                Out.insert(Out.end(), One.begin(), One.end());
            }
            else if (!Line.empty() && fs::exists(fs::path(Line), Ec)) Out.push_back(Line);
        }
    }
    else if (fs::exists(In, Ec))
        Out.push_back(In.string());
    if (Out.empty()) Error = "no zone in " + Input;
    return !Out.empty();
}

namespace
{
    // The zones of an install whose folders are slow to walk, as listed last: a Black Ops III with its Mod Tools holds
    // hundreds of thousands of source files, 9 to 17 s of a walk the install index asked twice for each model previewed.
    // Given to the index alone (ListingKept), while every folder holding a zone, and those above it, is as it was (a zone
    // added or removed changes its folder's time), and for ten minutes at most: a zone in a folder new to the list. A few
    // tens of KB, one install.
    struct KeptListing
    {
        std::mutex Lock;
        std::string Install;
        std::vector<std::string> Names;
        std::vector<std::pair<fs::path, fs::file_time_type>> Folders;
        std::chrono::steady_clock::time_point When;
    };
    KeptListing& LastListing()
    {
        static KeptListing L;
        return L;
    }
    thread_local bool ListingKept = false;

    bool TakeListing(const std::string& Install, std::vector<std::string>& Names)
    {
        KeptListing& L = LastListing();
        const std::lock_guard<std::mutex> G(L.Lock);
        if (L.Names.empty() || L.Install != Install || std::chrono::steady_clock::now() - L.When > std::chrono::minutes(10)) return false;
        for (const auto& [Folder, Time] : L.Folders)
        {
            std::error_code Ec;
            if (fs::last_write_time(Folder, Ec) != Time || Ec) return false;
        }
        Names = L.Names;
        return true;
    }

    void KeepListing(const std::string& Install, const std::vector<std::string>& Names, std::chrono::steady_clock::time_point Start)
    {
        KeptListing& L = LastListing();
        const std::lock_guard<std::mutex> G(L.Lock);
        const auto Now = std::chrono::steady_clock::now();
        if (Now - Start < std::chrono::milliseconds(300))
        {
            if (L.Install == Install) L.Names.clear();
            return;
        }
        std::set<fs::path> Folders{ fs::path() };
        for (const std::string& N : Names)
            for (fs::path P = fs::path(N).parent_path(); !P.empty() && Folders.insert(P).second;) P = P.parent_path();
        L.Install = Install, L.Names = Names, L.When = Now;
        L.Folders.clear();
        for (const fs::path& P : Folders)
        {
            std::error_code Ec;
            const fs::path Folder = P.empty() ? fs::path(Install) : fs::path(Install) / P;
            const auto Time = fs::last_write_time(Folder, Ec);
            if (!Ec) L.Folders.emplace_back(Folder, Time);
        }
    }
}

bool IDiskGame::ListZones(const std::string& Install, const ExportOptions&, std::vector<std::string>& Names, std::string& Error) const
{
    if (ListingKept && Names.empty() && TakeListing(Install, Names)) return true;
    const auto Start = std::chrono::steady_clock::now();
    std::error_code Ec;
    // (the iterator's paths begin with Install: relative to it as written, no file system call
    // per zone, which fs::relative's canonical paths make: seconds over 14 000 zones)
    for (const auto& E : fs::recursive_directory_iterator(Install, fs::directory_options::skip_permission_denied, Ec))
        if (IsZoneFile(E))
            Names.push_back(E.path().lexically_relative(Install).string());
    std::sort(Names.begin(), Names.end());
    // an Xbox app game's DLC, each its own package beside the game's: its zones as
    // "<package name>\<path in it>" (ResolveZones maps them back)
    for (const auto& D : XboxPackages::Dlc(Install))
    {
        const size_t First = Names.size();
        for (const auto& E : fs::recursive_directory_iterator(D.Root, fs::directory_options::skip_permission_denied, Ec))
            if (IsZoneFile(E))
                Names.push_back((fs::path(D.Name) / E.path().lexically_relative(D.Root)).string());
        std::sort(Names.begin() + (std::ptrdiff_t)First, Names.end());
    }
    KeepListing(Install, Names, Start);
    if (Names.empty()) Error = "no zone in " + Install;
    return !Names.empty();
}

void LeaveOutMacCopies(const std::string& Install, std::vector<std::string>& Names)
{
    const auto Key = [](const std::string& N) {
        std::string K = ExportNaming::Lower(N);
        std::replace(K.begin(), K.end(), '/', '\\');
        return K;
    };
    // the path below <name>.app\Contents\<folder>\, empty for a zone outside a Mac app
    const auto Below = [](const std::string& K) {
        for (size_t App = K.find(".app\\contents\\"); App != std::string::npos; App = K.find(".app\\contents\\", App + 1))
        {
            const size_t Folder = App + std::strlen(".app\\contents\\");
            const size_t Rest = K.find('\\', Folder);
            if ((App == 0 || K[App - 1] != '\\') && Rest != std::string::npos && Rest + 1 < K.size()) return K.substr(Rest + 1);
        }
        return std::string();
    };
    std::set<std::string> Zones;
    for (const auto& N : Names) Zones.insert(Key(N));
    std::error_code Ec;
    std::erase_if(Names, [&](const std::string& N) {
        const std::string Rest = Below(Key(N));
        if (Rest.empty() || !Zones.count(Rest)) return false;
        const auto Size = fs::file_size(fs::path(Install) / N, Ec);
        const bool Read = !Ec;
        const auto Other = fs::file_size(fs::path(Install) / Rest, Ec);
        return Read && !Ec && Size == Other;
    });
}

bool IDiskGame::IndexedZones(const std::string& Install, const ExportOptions& Options, std::vector<std::string>& Names, std::string& Error) const
{
    ListingKept = true;
    const bool Listed = ListZones(Install, Options, Names, Error);
    ListingKept = false;
    if (!Listed) return false;
    LeaveOutMacCopies(Install, Names);
    return true;
}

std::vector<CdnAsset> IDiskGame::AssetsOnCdn(const std::string&, const ExportOptions&, const std::set<std::string>&) const
{
    return {};
}

bool IDiskGame::ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const ExportOptions&,
                             std::vector<std::string>& Out, std::string& Error) const
{
    const auto Dlc = XboxPackages::Dlc(Install);
    for (const auto& N : Names)
    {
        fs::path Path = fs::path(Install) / N;
        for (const auto& D : Dlc)
        {
            const std::string Prefix = ExportNaming::Lower(D.Name) + "\\";
            if (ExportNaming::Lower(N).rfind(Prefix, 0) == 0) Path = fs::path(D.Root) / N.substr(Prefix.size());
        }
        Out.push_back(Path.string());
    }
    if (Out.empty()) Error = "no zone picked";
    return !Out.empty();
}

std::string IDiskGame::InstallOfZone(const std::string& Zone) const
{
    return fs::path(Zone).parent_path().string();
}

Languages::Detected InstallLanguages(const IDiskGame& Game, const ExportOptions& Options, const std::string& Zone)
{
    if (!Options.Install.empty()) return Languages::OfInstall(Options.Install);
    return Zone.empty() ? Languages::Detected() : Languages::OfInstall(Game.InstallOfZone(Zone));
}

bool RunLanguages(const IDiskGame& Game, const ExportOptions& Options, const std::string& Zone, Languages::Choice& Out,
                  std::string& Error)
{
    // the install's launcher files read only when "auto" asks
    const std::string Option = Options.Languages.empty() ? std::string(Languages::CliDefault) : Options.Languages;
    const bool Auto = ExportNaming::Lower(Option).find("auto") != std::string::npos;
    return Languages::Resolve(Option, Auto ? InstallLanguages(Game, Options, Zone) : Languages::Detected(), Out, Error);
}

std::vector<std::string> InLanguages(const IDiskGame& Game, const std::vector<std::string>& Zones, const Languages::Choice& Wanted)
{
    if (Wanted.Every) return Zones;
    std::vector<std::string> Out;
    for (const auto& Z : Zones)
        if (Wanted.Wants(Game.LanguageOfZone(Z))) Out.push_back(Z);
    return Out.empty() ? Zones : Out;
}

Registration::Registration(const IDiskGame& Game)
{
    Registry().push_back(&Game);
}

const std::vector<const IDiskGame*>& Games()
{
    return Registry();
}

const IDiskGame* Find(const std::string& IdOrAlias)
{
    const std::string Want = ExportNaming::Lower(IdOrAlias);
    // Warzone: the game whose packages hold it this season (GameInstalls::WarzoneDiskId)
    if (Want == GameInstalls::WarzoneId) return Find(GameInstalls::WarzoneDiskId);
    for (const IDiskGame* G : Registry())
    {
        if (ExportNaming::Lower(G->Id()) == Want) return G;
        for (const auto& A : G->Aliases())
            if (ExportNaming::Lower(A) == Want) return G;
    }
    return nullptr;
}

const IDiskGame* Detect(const std::string& Input)
{
    std::string First = Input;
    std::error_code Ec;
    if (fs::is_directory(Input, Ec))
    {
        First.clear();
        for (const auto& E : fs::recursive_directory_iterator(Input, Ec))
            if (IsZoneFile(E)) { First = E.path().string(); break; }
    }
    if (First.empty()) return nullptr;
    const auto Info = FastFile::Identify(First);
    const GameModule* Module = FindGameModule(Info.Magic, Info.Version, First);
    if (Module == nullptr) return nullptr;
    for (const IDiskGame* G : Registry())
        if (std::string(G->Engine()) == Module->Engine) return G;
    return nullptr;
}

std::vector<std::pair<size_t, std::string>> Causes(const std::vector<std::string>& Lines)
{
    std::map<std::string, size_t> By;
    for (const std::string& Line : Lines)
    {
        const size_t Colon = Line.find(": ");
        const std::string Rest = Colon == std::string::npos ? Line : Line.substr(Colon + 2);
        const size_t K = Rest.find(' '), N = K == std::string::npos ? K : Rest.find(' ', K + 1);
        std::string Why = N == std::string::npos ? std::string() : Rest.substr(N + 1), Cause;
        int Depth = 0;
        for (size_t I = 0; I < Why.size(); I++)
        {
            const char Ch = Why[I];
            if (Ch == '(') Depth++;
            else if (Ch == ')') Depth = Depth > 0 ? Depth - 1 : 0;
            else if (Depth == 0 && std::isdigit((unsigned char)Ch))
            {
                if (Cause.empty() || Cause.back() != 'N') Cause += 'N';
            }
            else if (Depth == 0) Cause += Ch;
        }
        while (!Cause.empty() && Cause.back() == ' ') Cause.pop_back();
        By[Rest.substr(0, K) + (Cause.empty() ? std::string() : ": " + Cause)]++;
    }
    std::vector<std::pair<size_t, std::string>> Out;
    for (const auto& [C, Count] : By) Out.emplace_back(Count, C);
    std::stable_sort(Out.begin(), Out.end(), [](const auto& A, const auto& B) { return A.first > B.first; });
    return Out;
}

std::string Report(const Totals& T)
{
    std::ostringstream Os;
    Os << "zones=" << T.Zones << "\nzones_walked_to_end=" << T.ZonesWalked << "\nzones_failed=" << T.ZonesFailed << "\n";
    for (const auto& [K, V] : T.Kinds)
    {
        const std::string N = KindFolder(K);
        Os << N << "=" << V.Seen << "\n" << N << "_written=" << V.Written << "\n";
        if (V.Known) Os << N << "_known=" << V.Known << "\n";
        if (V.Linked) Os << N << "_linked=" << V.Linked << "\n";
        if (V.References) Os << N << "_references=" << V.References << "\n";
    }
    for (const auto& [K, N] : T.Pulled)
    {
        const auto From = T.PulledFrom.find(K);
        Os << "deps_" << KindFolder(K) << "=" << N << " from " << (From == T.PulledFrom.end() ? 0 : From->second.size())
           << " zones\n";
    }
    for (Kind K : T.Unsupported) Os << "unsupported=" << KindFolder(K) << "\n";
    for (const auto& [Name, N] : T.Counters) Os << Name << "=" << N << "\n";
    if (const auto It = T.Counters.find(WmaSounds::NoFfmpegCounter); It != T.Counters.end()) Os << "warning " << WmaSounds::NoFfmpegMessage(It->second) << "\n";
    // downloads left out, or not kept, because their folder cannot be written
    if (const std::string Problem = CdnObjects::DirHindered(); !Problem.empty()) Os << "cdn_dir_problem=" << Problem << "\nwarning " << Problem << "\n";
    // the image mips only the game's CDN holds, not fetched (CdnObjects)
    if (const size_t Skipped = CdnObjects::Skipped())
        Os << "cdn_images_skipped=" << Skipped << "\nwarning " << Skipped
           << " image mips are only on the game's CDN: " << CdnObjects::HowToDownload() << "\n";
    // the films only the game's CDN holds, not fetched (ZonekitZone::ExportsMovies)
    if (const size_t Films = CdnObjects::FilmsSkipped())
        Os << "films_not_downloaded=" << Films << "\nwarning " << Films << (Films == 1 ? " film is" : " films are")
           << " only on the game's CDN and need a download: " << CdnObjects::HowToDownload() << "\n";
    // the zones only the game's CDN holds, not fetched (PackedZones: Warzone's cosmetic zones)
    if (const size_t Zones = PackedZones::NotDownloaded())
        Os << "zones_not_downloaded=" << Zones << "\nwarning " << Zones << (Zones == 1 ? " zone is" : " zones are")
           << " only on the game's CDN and need a download: " << CdnObjects::HowToDownload() << "\n";
    if (const std::string Packages = CoDPackageCache::LastOpened(); !Packages.empty()) Os << "packages=" << Packages << "\n";
    Os << "failures=" << T.Failures.size() << "\n";
    for (const auto& F : T.Failures) Os << "failure " << F << "\n";
    if (!T.Absent.empty()) Os << "absent_from_install=" << T.Absent.size() << "\n";
    for (const auto& A : T.Absent) Os << "absent " << A << "\n";
    for (const auto& W : T.Warnings) Os << "warning " << W << "\n";
    if (!T.Unresolved.empty()) Os << "deps_unresolved=" << T.Unresolved.size() << "\n";
    for (const auto& U : T.Unresolved) Os << "unresolved " << U << "\n";
    if (!T.IndexRenamed.empty()) Os << "index_renamed=" << T.IndexRenamed.size() << "\n";
    for (const auto& R : T.IndexRenamed) Os << "index_renamed " << R << "\n";
    if (T.Cancelled) Os << "cancelled=1\n";
    if (!T.ModTools.Error.empty()) Os << "mod_tools_error=" << T.ModTools.Error << "\n";
    for (const auto& F : T.Forced) Os << F << "\n";
    if (!T.ModTools.Root.empty())
    {
        Os << "mod_tools_root=" << T.ModTools.Root << "\nmod_tools_files_placed=" << T.ModTools.Placed << "\n";
        if (T.ModTools.NotPlaced) Os << "mod_tools_files_not_placed=" << T.ModTools.NotPlaced << "\n";
        for (const auto& F : T.ModTools.Files) Os << "mod_tools_file " << F << "\n";
        for (const auto& [Was, Aside] : T.ModTools.Kept) Os << "mod_tools_kept " << Was << " -> " << Aside << "\n";
        for (const auto& N : T.ModTools.Next) Os << "mod_tools_next " << N << "\n";
    }
    for (const auto& E : T.ZoneErrors) Os << "zone_error " << E << "\n";
    for (const auto& [K, V] : T.Timing) Os << K << "=" << V << "\n";
    return Os.str();
}

namespace
{
    // the "zone" the run's last passes (model images, GDT, split maps) are said to be in
    const std::string AfterZones = "after the zones";

    // What a zone kept from one run to the next was opened with (Context::HeldZone): another choice opens it again
    std::string HeldWith(const ExportOptions& O)
    {
        std::string Out = O.Install + '|' + O.Cache + '|' + O.Profile + '|' + O.AudioFormat + '|' + O.GameExe + '|' + O.Languages;
        for (const auto& [Key, Value] : O.Settings) Out += '|' + Key + '=' + Value;
        return Out;
    }

    // A zone opened for the assets Asked (all of it when none): walked only for them where its
    // resume index can, and once more when it opened whole and wrote that index again meanwhile
    // (IDiskZone::OpensBetterAgain), what it took then in FirstS
    std::unique_ptr<IDiskZone> OpenZone(const IDiskGame& Game, const std::string& Path, const ExportOptions& Options,
                                        std::shared_ptr<const Selection> Asked, std::string& Error, double& FirstS,
                                        std::unique_ptr<FileRead> Read = nullptr)
    {
        FirstS = 0;
        const PartialScope Partial(Asked, std::move(Read));
        const auto Start = std::chrono::steady_clock::now();
        auto Zone = Game.Open(Path, Options, Error);
        if (!Zone || !Zone->OpensBetterAgain()) return Zone;
        Read = Zone->TakeRead();
        Zone.reset();
        FirstS = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        const PartialScope Again(std::move(Asked), std::move(Read));
        return Game.Open(Path, Options, Error);
    }

    std::string Stem(const std::string& Zone)
    {
        return ExportNaming::Lower(fs::path(Zone).stem().string());
    }

    // What a zone's exports met and needed, settled once the zone is done: an asset met and not
    // needed was exported; one needed and not exported yet is a dependency.
    struct Ledger
    {
        Selection Exported;
        Selection Met, Asked;
        Selection Brought;   // Context::Brings', not looked at yet (ExportBrought)
        void Wire(Context& C)
        {
            C.OnWanted = [this](const AssetId& A) { Met.insert(A); };
            C.OnNeeds = [this](const AssetId& A) { Asked.insert(A); };
            C.OnBrings = [this](const AssetId& A) { Brought.insert(A); };
        }
        Selection Settle()
        {
            for (const auto& A : Met)
                if (!Asked.count(A)) Exported.insert(A);
            Selection Needs;
            for (const auto& A : Asked)
                if (!Exported.count(A)) Needs.insert(A);
            Met.clear();
            Asked.clear();
            return Needs;
        }
    };

    // What the assets Zone just exported go with (Context::Brings): those it defines exported from it, and
    // what these bring in turn; those it does not told as needed (Ledger::Asked), another zone's then
    void ExportBrought(const IDiskZone& Zone, const std::string& ZoneName, const std::set<Kind>& Declared, const Context& Run, Ledger& L, Totals& T,
                       const std::function<bool()>& Cancelled, RunMonitor& Mon)
    {
        Selection Here, Tried;
        bool Read = false;
        while (!L.Brought.empty() && !Cancelled())
        {
            std::map<Kind, std::shared_ptr<Selection>> From;
            for (const AssetId& A : std::exchange(L.Brought, {}))
            {
                if (!Declared.count(A.K) || L.Exported.count(A) || L.Met.count(A) || !Tried.insert(A).second) continue;
                if (!Read)
                {
                    std::vector<AssetId> Defined;
                    Zone.Defines(Defined);
                    Here = Selection(std::make_move_iterator(Defined.begin()), std::make_move_iterator(Defined.end()));
                    Read = true;
                }
                if (!Here.count(A))
                {
                    L.Asked.insert(A);
                    continue;
                }
                auto& Only = From[A.K];
                if (!Only) Only = std::make_shared<Selection>();
                Only->insert(A);
            }
            for (auto& [K, Only] : From)
            {
                if (Cancelled()) break;
                Context With = Run;
                With.Only = std::move(Only);
                With.NameFilter.clear();
                With.Kinds = { K };
                Mon.Where(ZoneName, std::string("what the effects bring: ") + KindName(K));
                const KindMeter Meter(T, K);
                Zone.Export(K, With, T);
                Mon.EndAsset();
                const KindSample S = Meter.Stop(T);
                Mon.AddKind(std::string("brought ") + KindName(K), S);
                Mon.Log("  " + ZoneName + " " + KindName(K) + " brought: " + S.Describe());
            }
        }
        L.Brought.clear();
    }

    double Seconds(std::chrono::steady_clock::time_point Since)
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - Since).count();
    }

    std::string Ms(double Seconds)
    {
        return std::to_string((long long)(Seconds * 1000)) + " ms";
    }

    // "opened in N ms (load a, walk b...)", each of the reader's steps added to the run's phases
    std::string Opened(const IDiskZone& Zone, double Took, RunMonitor& Mon, const std::string& Phase)
    {
        std::vector<std::pair<std::string, double>> Steps;
        Zone.OpenTimes(Steps);
        std::string Text = "opened in " + Ms(Took) + (Zone.WalkedToEnd() ? "" : " (not walked to its end)");
        for (size_t I = 0; I < Steps.size(); I++)
        {
            Text += (I ? ", " : " (") + Steps[I].first + " " + Ms(Steps[I].second) + (I + 1 == Steps.size() ? ")" : "");
            Mon.AddTime(Phase + Steps[I].first, Steps[I].second);
        }
        return Text;
    }

    // a dependency -> the zones it may not come from (those that needed it, or failed to give it)
    using Wanted = std::map<AssetId, std::set<std::string>>;

    std::string Describe(const AssetId& A, const std::string& Why)
    {
        return std::string(KindName(A.K)) + " " + A.Name + ": " + Why;
    }

    // Each round groups the pending dependencies by a zone that defines them (the one giving the
    // most first) and opens each such zone once, alone; what those exports need in turn is the
    // next round. An asset is asked of a zone at most once: no cycle, nothing written twice.
    void PullDependencies(const IDiskGame& Game, const ExportOptions& Options, const std::string& Install,
                          const std::string& ReaderKey, Wanted Pending, Context& Run, Ledger& L, Totals& T,
                          Progress& P, const ProgressFn& OnProgress, const std::function<bool()>& Cancelled, RunMonitor& Mon)
    {
        // --keep-images: an image whose file an earlier run wrote is not pulled (its zone not opened)
        if (ExportWriters::KeepPreviousImages())
        {
            const std::filesystem::path Dir = Run.KindDir(Kind::Image);
            const std::string Ext = ExportWriters::ImageExtension(ExportWriters::ImageFormatSetting());
            size_t Kept = 0;
            for (auto It = Pending.begin(); It != Pending.end();)
                if (It->first.K == Kind::Image && ExportWriters::HasFile(Dir / (ExportNaming::SafeFileName(It->first.Name) + Ext)))
                    It = Pending.erase(It), Kept++;
                else
                    ++It;
            if (Kept) Mon.Log(std::to_string(Kept) + " image dependencies already written, kept (--keep-images)");
            if (Pending.empty()) return;
        }
        P.ZoneName = "indexing the install";
        P.Current.reset();
        P.Dependencies = true;
        Mon.Where("the install", "indexing");
        Mon.Log(std::to_string(Pending.size()) + " dependencies to pull: reading the install index");
        std::string Error;
        // (an effect among them: the index's list of effects, added to one kept before it)
        ExportOptions Indexed = Options;
        Indexed.EffectsIndexed = std::any_of(Pending.begin(), Pending.end(), [](const auto& W) { return W.first.K == Kind::Fx; });
        Indexed.SoundsIndexed = std::any_of(Pending.begin(), Pending.end(), [](const auto& W) { return W.first.K == Kind::Sound; });
        const auto Index = ZoneIndex::For(Game, Indexed, Install, ReaderKey, [&](size_t Done, size_t Count) {
            Mon.Touch();
            P.Done = Done;
            P.Count = Count;
            if (OnProgress) OnProgress(P);
        }, Run.Cancel, Error);
        if (!Index)
        {
            Mon.Log("no index of " + Install + ": " + Error);
            for (const auto& [A, Not] : Pending) T.Unresolved.push_back(Describe(A, "no index of " + Install + ": " + Error));
            return;
        }
        Mon.AddTime(Index->Built ? "index_build" : "index_read", Index->Seconds);
        Mon.Log(std::string(Index->Built ? "index built" : "index read") + " in " + Ms(Index->Seconds) + ": " +
                std::to_string(Index->Zones().size()) + " zones, " + std::to_string(Index->Entries) + " assets (" + Index->File + ")");
        T.Counters[Index->Built ? "index_built_ms" : "index_read_ms"] += (size_t)(Index->Seconds * 1000);
        T.Counters["index_zones"] = Index->Zones().size();
        T.Counters["index_assets"] = Index->Entries;
        for (const auto& R : Index->Renamed) Mon.Log("index: a name that is not text: " + R);
        T.IndexRenamed.insert(T.IndexRenamed.end(), Index->Renamed.begin(), Index->Renamed.end());

        const std::set<Kind> Declared = Game.Kinds();
        Totals Deps;                               // the dependency exports: Written is what was pulled
        std::map<AssetId, std::string> LastWhy;    // why the last zone asked did not give it
        Selection GivenUp;                         // reported unresolved, once
        // A zone read in one round and kept, parked, for the next, which may ask it again (what a
        // zone of the same round needed from it): read once, not twice.
        std::map<size_t, std::unique_ptr<IDiskZone>> Parked;
        for (int Round = 1; !Pending.empty() && !Cancelled(); Round++)
        {
            std::map<AssetId, std::vector<size_t>> Candidates;
            for (const auto& [A, Not] : Pending)
            {
                if (GivenUp.count(A)) continue;
                std::vector<size_t> Zs;
                for (size_t Z : Index->DefinedIn(A))
                    if (!Not.count(Stem(Index->Zones()[Z]))) Zs.push_back(Z);
                // the zones of the run's languages or of none, as for a folder's zones; all of them
                // when none is (the dependency is pulled whatever its language)
                if (!Run.Languages.Every)
                {
                    std::vector<size_t> Spoken;
                    for (size_t Z : Zs)
                        if (Run.Languages.Wants(Game.LanguageOfZone(Index->Zones()[Z]))) Spoken.push_back(Z);
                    if (!Spoken.empty()) Zs = std::move(Spoken);
                }
                if (!Zs.empty())
                {
                    Candidates[A] = std::move(Zs);
                    continue;
                }
                GivenUp.insert(A);
                T.Unresolved.push_back(Describe(A, LastWhy.count(A) ? LastWhy[A]
                                                   : Index->DefinedIn(A).empty() ? "no zone of the install holds it whole (or its reader cannot write it)"
                                                                                 : "defined only in the zone that needs it"));
            }
            std::vector<std::pair<size_t, Selection>> Plan;
            while (!Candidates.empty())
            {
                std::map<size_t, size_t> Gives;
                for (const auto& [A, Zs] : Candidates)
                    for (size_t Z : Zs) Gives[Z]++;
                const size_t Best = std::max_element(Gives.begin(), Gives.end(),
                    [](const auto& X, const auto& Y) { return X.second < Y.second; })->first;
                Selection Take;
                for (auto It = Candidates.begin(); It != Candidates.end();)
                {
                    const bool Here = std::find(It->second.begin(), It->second.end(), Best) != It->second.end();
                    if (Here) Take.insert(It->first);
                    It = Here ? Candidates.erase(It) : std::next(It);
                }
                Plan.emplace_back(Best, std::move(Take));
            }
            Mon.Log("dependencies round " + std::to_string(Round) + ": " + std::to_string(Pending.size()) + " pending, from " +
                    std::to_string(Plan.size()) + " zones");
            for (auto It = Parked.begin(); It != Parked.end();)
            {
                const size_t Kept = It->first;
                const bool Asked = std::any_of(Plan.begin(), Plan.end(), [&](const auto& P) { return P.first == Kept; });
                It = Asked ? std::next(It) : Parked.erase(It);
            }

            Wanted Next;
            for (const auto& [Z, Take] : Plan)
            {
                const std::string& ZoneName = Index->Zones()[Z];
                const std::string From = Stem(ZoneName);
                // not given here: the next round asks another zone that defines it
                const auto Elsewhere = [&](const AssetId& A, const std::string& Why) {
                    auto& Not = Next[A];
                    Not.insert(Pending[A].begin(), Pending[A].end());
                    Not.insert(From);
                    LastWhy[A] = Why;
                };
                if (Cancelled()) break;
                std::string Why;
                std::unique_ptr<IDiskZone> Zone;
                if (const auto Kept = Parked.find(Z); Kept != Parked.end())
                {
                    Zone = std::move(Kept->second);
                    Parked.erase(Kept);
                }
                else
                {
                    Why = MemoryBudget::CheckFits(Index->Footprint(Z), ZoneName);
                    // the zones kept for a later round give their memory back before one is refused
                    if (!Why.empty() && !Parked.empty())
                    {
                        Parked.clear();
                        Why = MemoryBudget::CheckFits(Index->Footprint(Z), ZoneName);
                    }
                    // counted in the report: what the zone would have given is missing from the export
                    if (!Why.empty()) T.Counters["deps_refused_memory"]++;
                }
                if (Why.empty())
                {
                    P.ZoneName = From + " (dependencies)";
                    P.Current.reset();
                    P.Done = P.Count = 0;
                    if (OnProgress) OnProgress(P);
                    std::map<Kind, size_t> Asked;
                    for (const auto& A : Take) Asked[A.K]++;
                    std::string What;
                    for (const auto& [K, N] : Asked) What += (What.empty() ? "" : ", ") + std::to_string(N) + " " + KindFolder(K);
                    Mon.Log("dependencies zone " + From + ": " + What);
                    auto Start = std::chrono::steady_clock::now();
                    if (Zone)
                    {
                        Mon.Where(From, "dependencies: resuming");
                        Zone->Resume();
                        const double ResumeS = Seconds(Start);
                        Mon.AddTime("deps_resume", ResumeS);
                        Mon.Log("  " + From + ": kept from the last round, resumed in " + Ms(ResumeS));
                    }
                    else
                    {
                        Mon.Where(From, "dependencies: resolving");
                        std::vector<std::string> Paths;
                        const bool Resolved = Game.ResolveZones(Install, { ZoneName }, Options, Paths, Error) && !Paths.empty();
                        const double ResolveS = Seconds(Start);
                        Mon.AddTime("deps_resolve", ResolveS);
                        if (Resolved)
                        {
                            Mon.Where(From, "dependencies: opening");
                            Start = std::chrono::steady_clock::now();
                            double FirstS = 0;
                            {
                                // only the dependencies taken from it, where the zone can
                                auto Asked = std::make_shared<Selection>();
                                for (const auto& A : Take) Asked->insert(A);
                                Zone = OpenZone(Game, Paths.front(), Options, std::move(Asked), Error, FirstS);
                            }
                            const double OpenS = Seconds(Start);
                            Mon.AddTime("deps_open", OpenS);
                            if (FirstS > 0) Mon.Log("  " + From + ": opened whole in " + Ms(FirstS) + " (its resume index written again), then again for what is asked");
                            if (Zone) Mon.Log("  " + From + ": resolved in " + Ms(ResolveS) + ", " + Opened(*Zone, OpenS - FirstS, Mon, "deps_open_"));
                        }
                        if (!Zone) Why = ZoneName + " did not open: " + Error;
                    }
                }
                if (!Zone)
                {
                    Mon.Log("  dependencies zone " + From + " not read: " + Why);
                    for (const auto& A : Take) Elsewhere(A, Why);
                    continue;
                }
                for (Kind K : AllKinds())
                {
                    auto Only = std::make_shared<Selection>();
                    for (const auto& A : Take)
                        if (A.K == K) Only->insert(A);
                    if (Only->empty() || Cancelled()) continue;
                    Context Dep = Run;
                    Dep.Only = std::move(Only);
                    Dep.NameFilter.clear();
                    Dep.Kinds = { K };
                    P.Current = K;
                    P.Done = P.Count = 0;
                    if (OnProgress) OnProgress(P);
                    const size_t Before = Deps.Kinds[K].Written;
                    Mon.Where(From, std::string("dependencies: ") + KindName(K));
                    const KindMeter Meter(Deps, K);
                    if (Zone->Export(K, Dep, Deps) && Deps.Kinds[K].Written > Before) T.PulledFrom[K].insert(From);
                    Mon.EndAsset();
                    const KindSample S = Meter.Stop(Deps);
                    Mon.AddKind(std::string("deps ") + KindName(K), S);
                    Mon.Log("  " + From + " " + KindName(K) + ": " + S.Describe());
                }
                {
                    std::map<Kind, size_t> Before;
                    for (const auto& [K, V] : Deps.Kinds) Before[K] = V.Written;
                    ExportBrought(*Zone, From, Declared, Run, L, Deps, Cancelled, Mon);
                    for (const auto& [K, V] : Deps.Kinds)
                        if (V.Written > Before[K]) T.PulledFrom[K].insert(From);
                }
                // kept while memory allows twice its size: the next round may ask it again (a partial
                // open is not: what it is asked next is what it did not walk, opened afresh)
                const bool AskAgain = Zone->OpenedPartially();
                if (!AskAgain && MemoryBudget::Available() >= 2 * Zone->Footprint() && Zone->Park()) Parked[Z] = std::move(Zone);
                Zone.reset();
                for (const auto& A : L.Settle())
                {
                    auto& Not = Next[A];
                    if (!AskAgain) Not.insert(From);
                }
                for (const auto& A : Take)
                    if (!L.Exported.count(A)) Elsewhere(A, "not exported from " + From);
            }
            for (auto It = Next.begin(); It != Next.end();)
                It = L.Exported.count(It->first) ? Next.erase(It) : std::next(It);
            if (Cancelled())
                for (const auto& [A, Not] : Pending)
                    if (!L.Exported.count(A)) Next[A];
            Pending.swap(Next);
        }
        Parked.clear();
        for (const auto& [A, Not] : Pending) T.Unresolved.push_back(Describe(A, "cancelled"));
        if (!T.Unresolved.empty()) Mon.Log(std::to_string(T.Unresolved.size()) + " dependencies unresolved (see the report)");
        if (const auto It = T.Counters.find("deps_refused_memory"); It != T.Counters.end())
            T.Warnings.push_back("the export is incomplete: not enough free memory to open a zone its dependencies are in (" +
                                 std::to_string(It->second) + " times, " + std::to_string(T.Unresolved.size()) +
                                 " dependencies missing); close other programs and export again");
        for (const auto& [K, V] : Deps.Kinds)
            if (V.Written) T.Pulled[K] += V.Written;
        T.Failures.insert(T.Failures.end(), Deps.Failures.begin(), Deps.Failures.end());
        T.Absent.insert(T.Absent.end(), Deps.Absent.begin(), Deps.Absent.end());
    }

    // "~3 min left" - rounded, never claiming more precision than a rough estimate has.
    std::string FormatEtaDuration(double Sec)
    {
        if (Sec < 45) return "under a minute left";
        if (Sec < 3600)
        {
            long long Min = (long long)((Sec + 30) / 60);
            if (Min < 1) Min = 1;
            return "~" + std::to_string(Min) + " min left";
        }
        const long long Hr = (long long)((Sec + 1800) / 3600);
        return "~" + std::to_string(Hr) + " h left";
    }
}

void Eta::Observe(const Progress& P)
{
    // a phase's Done of Count (the install index, a map's Radiant source) is not the kind's
    if (P.FromWatchdog || !P.Phase.empty()) return;
    TotalZones = P.Zones;
    if (P.Dependencies)
    {
        InDeps = true;
        DepZone = P.ZoneName;
        DepDone = P.Done;
        DepCount = P.Count;
        return;
    }
    InDeps = false;

    // A new zone or kind: bank the one that just ended (if its Count was ever known) before
    // starting the clock over for what's now running.
    const auto Now = std::chrono::steady_clock::now();
    if (P.Zone != CurZone || P.Current != CurKind)
    {
        if (CurKind && LastCount > 0)
        {
            KindSeconds[*CurKind] += std::chrono::duration<double>(Now - KindStarted).count();
            KindZonesSeen[*CurKind]++;
        }
        KindStarted = Now;
        CurZone = P.Zone;
        CurKind = P.Current;
        CurKindRate = 0.0;
        LastDone = 0;
    }
    if (P.Done > LastDone)
    {
        const double Dt = std::chrono::duration<double>(Now - LastTick).count();
        if (Dt > 0.0)
        {
            const double Rate = (double)(P.Done - LastDone) / Dt;
            CurKindRate = (CurKindRate <= 0.0) ? Rate : (CurKindRate * 0.7 + Rate * 0.3);
        }
        LastDone = P.Done;
    }
    LastTick = Now;
    LastCount = P.Count;
}

std::string Eta::Text() const
{
    if (InDeps)
    {
        std::string S = "pulling dependencies: " + DepZone;
        if (DepCount) S += ", " + std::to_string(DepDone) + "/" + std::to_string(DepCount);
        return S;
    }
    if (TotalZones == 0 || !CurKind) return "estimating...";

    // The current kind's remainder needs either a live rate (a couple of real seconds of it, not
    // the first jumpy tick) or an earlier zone's measured average for the same kind; with neither,
    // there is nothing yet to estimate from.
    const double KindElapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - KindStarted).count();
    const bool LiveRateReady = CurKindRate > 0.0 && KindElapsed >= 2.0;
    const bool HistoryReady = KindZonesSeen.count(*CurKind) != 0;
    if (!LiveRateReady && !HistoryReady) return "estimating...";

    // The rest of the kind in progress (its own live rate, falling back to its own average),
    // then a projected full pass of every wanted kind for the kinds still to come this zone and
    // for every zone after it - each kind's own average, not one blended zone-wide number.
    double Remaining = 0.0;
    if (LastCount > LastDone)
    {
        if (LiveRateReady) Remaining += (double)(LastCount - LastDone) / CurKindRate;
        else Remaining += KindSeconds.at(*CurKind) / (double)KindZonesSeen.at(*CurKind);
    }
    bool Past = false;
    for (Kind K : AllKinds())
    {
        if (K == *CurKind) { Past = true; continue; }
        if (!Past || !WantedKinds.count(K)) continue;
        if (KindZonesSeen.count(K)) Remaining += KindSeconds.at(K) / (double)KindZonesSeen.at(K);
    }
    const size_t ZonesLeft = (TotalZones > CurZone + 1) ? TotalZones - CurZone - 1 : 0;
    double PerZone = 0.0;
    for (Kind K : WantedKinds)
        if (KindZonesSeen.count(K)) PerZone += KindSeconds.at(K) / (double)KindZonesSeen.at(K);
    Remaining += PerZone * (double)ZonesLeft;

    if (Remaining <= 1.0) return "estimating...";
    return FormatEtaDuration(Remaining);
}

std::string RunLogPath(const Context& C)
{
    return (fs::path(C.OutRoot) / "export.log").string();
}

namespace
{
    // the run's header line: what it was asked to do
    std::string Header(const IDiskGame& Game, const ExportOptions& Options, const std::vector<std::string>& Zones, const Context& C)
    {
        std::string Kinds, Names;
        for (Kind K : C.Kinds) Kinds += (Kinds.empty() ? "" : ",") + std::string(KindName(K));
        for (size_t I = 0; I < Zones.size() && I < 8; I++) Names += (I ? ", " : "") + fs::path(Zones[I]).stem().string();
        if (Zones.size() > 8) Names += ", ...";
        std::string Text = std::string("=== export start: game ") + Game.Id() + ", " + std::to_string(Zones.size()) + " zone(s): " + Names +
                           "; kinds " + Kinds + "; out " + C.OutRoot;
        if (!C.NameFilter.empty()) Text += "; names " + C.NameFilter;
        if (C.Only) Text += "; " + std::to_string(C.Only->size()) + " picked assets";
        if (!Options.Install.empty()) Text += "; install " + Options.Install;
        if (!Options.Cache.empty()) Text += "; cache " + Options.Cache;
        if (!Options.Profile.empty()) Text += "; profile " + Options.Profile;
        for (const auto& [K, V] : Options.Settings) Text += "; " + K + "=" + V;
        return Text;
    }

    // the asset index (Totals::Index), <out>/asset_index.csv: kind,id,type,type_name,zone,name,file
    // (the file under the output root), sorted; a field holding a comma, a quote or a line break
    // quoted. The rows an earlier run wrote there stay, but for the kinds and zones this run wrote
    // (runs of one zone each build the index of them all)
    bool WriteIndex(const std::string& Root, const std::vector<Totals::IndexRow>& Rows)
    {
        using Fields = std::vector<std::string>;
        // a CSV line's fields (as ExportWriters::CsvField writes them)
        const auto Split = [](const std::string& Line) {
            Fields Out(1);
            bool InQuotes = false;
            for (size_t K = 0; K < Line.size(); K++)
            {
                const char Ch = Line[K];
                if (InQuotes && Ch == '"' && K + 1 < Line.size() && Line[K + 1] == '"') Out.back() += '"', K++;
                else if (Ch == '"') InQuotes = !InQuotes;
                else if (Ch == ',' && !InQuotes) Out.emplace_back();
                else Out.back() += Ch;
            }
            return Out;
        };
        const fs::path File = fs::path(Root) / "asset_index.csv";
        std::vector<Fields> All;
        std::set<std::pair<std::string, std::string>> Written;   // (kind, zone) of this run
        for (const auto& R : Rows)
        {
            const fs::path Rel = fs::path(R.File).lexically_relative(Root);
            All.push_back({ KindName(R.K), R.Id, R.Type, R.TypeName, R.Zone, R.Name, Rel.empty() ? R.File : Rel.generic_string() });
            Written.emplace(KindName(R.K), R.Zone);
        }
        if (std::ifstream In(File, std::ios::binary); In)
        {
            std::string Line;
            for (bool First = true; std::getline(In, Line); First = false)
            {
                if (!Line.empty() && Line.back() == '\r') Line.pop_back();
                if (First || Line.empty()) continue;
                Fields F = Split(Line);
                if (F.size() == 7 && !Written.count({ F[0], F[4] })) All.push_back(std::move(F));
            }
        }
        // by kind, zone, type name, type, name, file
        std::sort(All.begin(), All.end(), [](const Fields& A, const Fields& B) {
            return std::tie(A[0], A[4], A[3], A[2], A[5], A[6]) < std::tie(B[0], B[4], B[3], B[2], B[5], B[6]);
        });
        std::string Out = "kind,id,type,type_name,zone,name,file\n";
        for (const auto& F : All)
        {
            for (size_t K = 0; K < F.size(); K++) Out += (K ? "," : "") + ExportWriters::CsvField(F[K]);
            Out += "\n";
        }
        return ExportWriters::WriteBytes(File, (const uint8_t*)Out.data(), Out.size());
    }

    // Name fits Pattern, '*' any run of characters, without case
    bool Fits(const char* Name, const char* Pattern)
    {
        if (*Pattern == 0) return *Name == 0;
        if (*Pattern == '*') return Fits(Name, Pattern + 1) || (*Name && Fits(Name + 1, Pattern));
        return *Name && tolower((unsigned char)*Name) == tolower((unsigned char)*Pattern) && Fits(Name + 1, Pattern + 1);
    }

    // What a zone that wrote anims gives the game's AnimOwners hook (IDiskGame::AnimZone), taken
    // while it is open: the anims it exported (met, not asked of it as a dependency), then those it
    // asked for (another zone's, pulled later: BO3's mp_common names 4 000 of core_common's, its robots
    // and weapons own them), its documents the game reads
    void NoteAnimZone(const IDiskGame& Game, IDiskZone& Zone, const std::string& Path, const Selection& Met,
                      const Selection& Asked, std::vector<IDiskGame::AnimZone>& Out)
    {
        IDiskGame::AnimZone Az;
        Az.Zone = Path;
        for (const auto& A : Met)
            if (A.K == Kind::Anim && !Asked.count(A)) Az.Anims.push_back(A.Name);
        for (const auto& A : Asked)
            if (A.K == Kind::Anim) Az.Anims.push_back(A.Name);
        if (Az.Anims.empty()) return;
        if (const auto Patterns = Game.AnimOwnerDocuments(); !Patterns.empty())
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Zone.Documents(Docs);
            for (auto& D : Docs)
                for (const auto& P : Patterns)
                    if (Fits(D.first.c_str(), P.c_str()))
                    {
                        Az.Documents.push_back(std::move(D));
                        break;
                    }
        }
        Out.push_back(std::move(Az));
    }

    // The game's anim owners for the run's anims (its zones' and the dependencies it pulled), merged
    // into <out>/<game>/anims/anim_owners.json
    void WriteAnimOwners(const IDiskGame& Game, const ExportOptions& Options, const std::vector<IDiskGame::AnimZone>& Zones,
                         const Selection& Written, const Context& C, Totals& T, RunMonitor& Mon)
    {
        AnimOwners::Book Book;
        Game.AnimOwners(Options, Zones, Book);
        std::vector<std::string> Exported;
        for (const auto& A : Written)
            if (A.K == Kind::Anim) Exported.push_back(A.Name);
        Book.KeepOnly(Exported);
        if (Book.Empty()) return;
        std::string Why;
        if (!AnimOwners::Merge(C.KindDir(Kind::Anim), Game.Id(), Book, &Why))
        {
            T.Fail("", Kind::Anim, "anim_owners.json", Why);
            return;
        }
        T.Counters["anim_owners"] += Book.Anims.size();
        Mon.Log("anim owners: " + std::to_string(Book.Anims.size()) + " of " + std::to_string(Exported.size()) + " anims, " +
                std::to_string(Book.Owners.size()) + " owners (anim_owners.json)");
    }
}

namespace
{
    thread_local std::shared_ptr<const Selection> PartialWanted;
    thread_local std::unique_ptr<FileRead> PartialRead;
}

PartialScope::PartialScope(std::shared_ptr<const Selection> Only, std::unique_ptr<FileRead> Read)
    : Previous(PartialWanted), PreviousRead(std::exchange(PartialRead, std::move(Read)))
{
    PartialWanted = Only && !Only->empty() ? std::move(Only) : nullptr;
}

PartialScope::~PartialScope()
{
    PartialWanted = Previous;
    PartialRead = std::move(PreviousRead);
}

std::unique_ptr<FileRead> PartialScope::Read() { return std::move(PartialRead); }

const Selection* PartialScope::Wanted() { return PartialWanted.get(); }

const IDiskGame& OfFolder(const IDiskGame& Asked, const std::string& Zone, std::initializer_list<std::pair<const char*, const char*>> Builds)
{
    const std::string Folder = ExportNaming::Lower(fs::path(Zone).parent_path().filename().string());
    for (const auto& [Its, Id] : Builds)
        if (Folder == Its)
            if (const IDiskGame* G = Find(Id)) return *G;
    return Asked;
}

namespace
{
    // A build the run's zones are of (IDiskGame::GameOfZone): its tables, its first zone (whose install
    // is its own), its install index's materials and what its zones need of it
    struct Build
    {
        const IDiskGame* Game = nullptr;
        std::string First;
        std::set<Kind> Declared;
        std::string ReaderKey;
        std::optional<MaterialLookup> Materials;
        Wanted Pending;
    };
    std::vector<Build> BuildsOf(const IDiskGame& Asked, const std::vector<std::string>& Zones)
    {
        std::vector<Build> Out;
        const auto Add = [&Out](const IDiskGame& G, const std::string& Zone) {
            if (std::none_of(Out.begin(), Out.end(), [&](const Build& B) { return B.Game == &G; })) Out.push_back({ &G, Zone, G.Kinds(), {}, {}, {} });
        };
        for (const auto& Z : Zones) Add(Asked.GameOfZone(Z), Z);
        if (Out.empty()) Add(Asked, {});
        return Out;
    }
}

Totals Export(const IDiskGame& AskedGame, const ExportOptions& Asked, const std::vector<std::string>& Zones,
              const Context& C, const ProgressFn& OnProgress, const std::atomic<bool>* Cancel)
{
    // zones all of one build are read as its game whichever was asked (a campaign's zone given to the
    // multiplayer's id: its own index names what the zone leaves to others); the output folder stays
    // the asked game's. Of several builds: each zone, and what it needs, by its own
    std::vector<Build> Builds = BuildsOf(AskedGame, Zones);
    const IDiskGame& Game = Builds.size() == 1 ? *Builds.front().Game : AskedGame;
    // picked assets (a preview): where their time goes, stage by stage, in the log and the report
    const bool Timed = C.Only != nullptr && !StageClock::Current();
    const StageClock::On Clock(Timed ? std::make_shared<StageClock>() : StageClock::Current());
    const auto Stage = [](const std::string& Name) {
        if (const auto& Now = StageClock::Current()) Now->Lap(Name);
    };
    ExportOptions Options = Asked;   // ForcedSettings may change the sounds' format
    Totals T;
    Progress P;
    P.Zones = Zones.size();
    P.Running = &T;
    // the game's own Oodle, when none is beside the exe
    {
        const std::string Install = !Options.Install.empty() ? Options.Install : !Zones.empty() ? Game.InstallOfZone(Zones.front()) : std::string();
        if (!Install.empty())
            Game.OodleFromInstall() ? Siren::AddSearchDir(fs::path(Install).wstring()) : Siren::NeverSearch(fs::path(Install).wstring());
    }
    // the image cache (--image-cache): what besides an image's content key decides its file, so
    // that an entry is never served to a run that would write other bytes: the game, its install's
    // files (an update), this exe; the reader's tables added once a zone opened (Build::ReaderKey)
    std::optional<ExportWriters::ImageCacheScope> ImageCache;
    if (!ExportWriters::ImageCacheDir().empty())
    {
        const std::string Install = !Options.Install.empty() ? Options.Install : !Zones.empty() ? Game.InstallOfZone(Zones.front()) : std::string();
        std::string Files = InstallFilesStamp(Game, Options, Install);
        // no install listed: the exported zones' own files (a re-export of the same zones alone)
        if (Files.empty()) Files = "zones " + ZoneFilesStamp(std::string(), Zones);
        ImageCache.emplace(std::string(Game.Id()) + "\n" + ExportNaming::Lower(Install.empty() ? std::string() : fs::absolute(Install).string()) +
                           "\n" + Files + "\nexe " + ExportWriters::ExeStamp());
    }
    const auto SoundsBefore = ExportWriters::SoundCounters();   // the sound writer's, this run's share added at the end
    const size_t FaultsBefore = CoDPackageCache::Faults();
    ExportWriters::ForgetDirs();   // a folder deleted since the last run is made again
    ExportWriters::MakeDirs(C.OutRoot);
    RunMonitor Mon(RunLogPath(C), [&](const std::string& Stalled) {
        if (!OnProgress) return;
        Progress W;
        W.FromWatchdog = true;
        W.Stalled = Stalled;
        OnProgress(W);
    });
    // the languages exported, "auto" read from the install's launcher files once; a word naming no
    // language (the adapters check it first) exports every one
    Languages::Choice Spoken;
    {
        const std::string Option = Options.Languages.empty() ? std::string(Languages::CliDefault) : Options.Languages;
        const bool Auto = ExportNaming::Lower(Option).find("auto") != std::string::npos;
        const Languages::Detected Found = Auto ? InstallLanguages(Game, Options, Zones.empty() ? std::string() : Zones.front())
                                               : Languages::Detected();
        std::string Why;
        if (!Languages::Resolve(Option, Found, Spoken, Why)) Spoken = Languages::Choice();
        Mon.Log(Header(Game, Options, Zones, C) + "; languages " + Spoken.Text() + " (" + Option +
                (Auto ? ", install: " + Languages::Describe(Found) : std::string()) + (Why.empty() ? std::string() : ", " + Why) + ")");
    }
    const Languages::Scope SpokenScope(Spoken);
    if (C.ResolveSeconds > 0)
    {
        Mon.Prior("resolve", C.ResolveSeconds);
        Mon.Log("zones named and pulled in " + Ms(C.ResolveSeconds));
    }
    const auto Notify = [&](std::optional<Kind> K) {
        P.Current = K;
        P.Done = P.Count = 0;
        P.Asset.clear();
        if (OnProgress) OnProgress(P);
    };
    // every asset timed; the progress callback within a kind at most every 100 ms, and its last asset
    Context Run = C;
    // an in-game name in the filter (a weapon's, an operator's, a level's as the install's kept names say) keeps the
    // assets of its code names too
    if (!C.NameFilter.empty())
        Run.NameFilter = InGameNames::With(Game.Id(), LevelNames::Kept(KeptFile(Game, Options, Options.Install, ".names"))).Expanded(C.NameFilter);
    if (Run.Limit > 0) Run.LimitSeen = std::make_shared<Context::Limited>();
    if (Cancel != nullptr) Run.Cancel = Cancel;
    // the install index made in the middle of a zone's export (a reader asking for it, its caller
    // stepping nothing): said in the log, its own phase on the progress, stopped by the run's cancel.
    // The zone's thread waits on the build meanwhile: P is not moving under the workers' steps.
    std::mutex IndexStepLock;
    const ZoneIndex::ReporterScope IndexReporter({
        [&](const std::string& Line) { Mon.Log(Line); },
        [&](size_t Done, size_t Count) {
            const std::lock_guard<std::mutex> G(IndexStepLock);
            Mon.Touch();
            if (!OnProgress) return;
            Progress Q = P;
            Q.Phase = "making the install index (once)";
            Q.Done = Done;
            Q.Count = Count;
            Q.Asset.clear();
            OnProgress(Q);
        },
        [&] {
            if (OnProgress) OnProgress(P);
        },
        Run.Cancel });
    Run.Settings = Options.Settings;
    Run.Languages = Spoken;
    // the models' .cast files name the split files the run writes for their packed maps
    const Materials::CastSplitScope CastSplit(SplitsModelMaps(Run) || SplitsMapMaps(Run));
    if (!Options.ActsExe.empty()) Run.Settings["acts_exe"] = Options.ActsExe;
    if (!Options.GscToolExe.empty()) Run.Settings["gsc_tool_exe"] = Options.GscToolExe;
    if (!Options.GameExe.empty()) Run.Settings["game_exe"] = Options.GameExe;
    // a decompiler not given: graywolf.json's, else on PATH
    for (const char* Tool : { "acts_exe", "gsc_tool_exe", "cod_luajit_decompiler_exe", "cod_lua_decompiler_exe" })
        if (Run.Settings[Tool].empty()) Run.Settings[Tool] = SettingsManager::GetSetting(Tool, "");
    // mod_tools: the tree the mod tools files go into, found once (the CLI names it beforehand, and
    // fails there when --mod-tools on finds none). With no tree on this machine, the files stay in the
    // export folder, as with it off; so too auto with nothing asked for that goes there.
    if (!PlacesInModTools(Run.Settings))
        Run.Settings["mod_tools"] = "off";
    else
    {
        std::string Why;
        const std::string Tree = ModToolsTree::Resolve(Run.Setting("mod_tools_root"), Why);
        if (Tree.empty())
        {
            Run.Settings["mod_tools"] = "off";
            Mon.Log("mod tools: " + Why + "; the files stay in the export folder");
        }
        else
        {
            Run.Settings["mod_tools_root"] = Tree;
            Mon.Log("mod tools files into " + Tree);
        }
    }
    // a usermap asked of a map the run does not put in a Mod Tools tree: said, not mended (turning
    // on map_radiant or mod_tools would write what was not asked, into a game install)
    if (C.Kinds.count(Kind::Map))
        if (const std::string Why = Inconsistent(Run.Settings); !Why.empty()) T.Warnings.push_back(Why);   // logged with the others at the end
    // XANIM_BIN asked without the skeleton it is posed on (a file only the user can name): said, the
    // anims' other formats written
    if (C.Kinds.count(Kind::Anim) && SettingsManager::GetSetting("export_xanimbin") == "true")
    {
        const std::string Rig = SettingsManager::GetSetting("xanim_bin_rig", "");
        std::error_code Ec;
        if (Rig.empty() || !fs::is_regular_file(fs::path(Rig), Ec))
            T.Warnings.push_back("XANIM_BIN asked without its skeleton (" + (Rig.empty() ? std::string("--xanim-rig not given") : "no file " + Rig) +
                                 "): no XANIM_BIN is written");
    }
    // what the run needs for what else is on (ForcedSettings): run settings, the saved values back
    // at the run's end
    struct RunForced
    {
        std::vector<std::string> Keys;
        ~RunForced()
        {
            for (const auto& K : Keys) SettingsManager::ClearRunSetting(K);
        }
    } Forcing;
    for (const Forced& F : ForcedSettings(Options, C.Kinds))
    {
        SettingsManager::SetRunSetting(F.Key, F.Value);
        if (F.Key == "exportsnd") Options.AudioFormat = F.Value;   // the readers given a format (BO3) too
        Forcing.Keys.push_back(F.Key);
        T.Forced.push_back(F.Report);
        Mon.Log(F.Report + ": " + F.Why + " This run only, not saved.");
    }
    if (ModelHitboxes.Of(Options.Settings) == "on")   // read by LiveExport::ExportModel
    {
        SettingsManager::SetRunSetting("exporthitbox", "true");
        Forcing.Keys.push_back("exporthitbox");
    }
    if (Bo3Axes.Of(Options.Settings) == "on")   // read by LiveExport::WriteModelFiles
    {
        SettingsManager::SetRunSetting("bo3_skeleton", "true");
        Forcing.Keys.push_back("bo3_skeleton");
    }
    ModToolsTree::Begin(ModToolsTree::RootOf(Run));
    std::unique_ptr<ModelAssembly::Kept> Keep;
    if (C.JoinPicked && C.Only) Keep = std::make_unique<ModelAssembly::Kept>(C);
    struct Keeping
    {
        explicit Keeping(ModelAssembly::Kept* K) { LiveExport::KeepModels(K); }
        ~Keeping() { LiveExport::KeepModels(nullptr); }
    } const KeepingModels(Keep.get());
    XAnimGdt::Clear();
    const ModelGdt Gdt = ModelGdtOf(Run.Settings);
    const bool AutoGdt = GdtMaterials.Of(Run.Settings) == "auto";
    const bool MaterialGdts = Gdt == ModelGdt::Written && (!AutoGdt || C.Kinds.count(Kind::Model));
    if (Gdt == ModelGdt::NoImages && C.Kinds.count(Kind::Model))
    {
        T.Counters["material_gdt_skipped_no_images"] = 1;
        Mon.Log("no mod tools .gdt: the models' textures are off (exportmodelimg), its materials would name none (material_gdt on writes both)");
    }
    const MaterialGdt::AssetNamesInModelFiles ModToolsNames(MaterialGdts);
    auto Last = std::chrono::steady_clock::now();
    Run.Step = [&](size_t Done, size_t Count, const std::string* Asset) {
        Mon.Step(Done, Count, Asset);
        if (!OnProgress) return;
        const auto Now = std::chrono::steady_clock::now();
        if (Done < Count && Now - Last < std::chrono::milliseconds(100)) return;
        Last = Now;
        P.Done = Done;
        P.Count = Count;
        P.Asset = Mon.Asset();
        OnProgress(P);
    };
    // a kind's work past its assets (Context::Working): each phase's time in the log, the phase
    // on the progress (at most every 100 ms within it), what a stall names
    struct
    {
        std::mutex Lock;
        std::string Name;
        std::chrono::steady_clock::time_point Since, Shown;
    } Phasing;
    Run.OnPhase = [&](const std::string& Phase, size_t Done, size_t Count) {
        const std::lock_guard<std::mutex> G(Phasing.Lock);
        const auto Now = std::chrono::steady_clock::now();
        const bool New = Phase != Phasing.Name;
        if (New)
        {
            if (!Phasing.Name.empty()) Mon.Log("  " + P.ZoneName + " " + Phasing.Name + ": " + Ms(Seconds(Phasing.Since)));
            Phasing.Name = Phase;
            Phasing.Since = Now;
            const std::string Of = P.Current ? KindName(*P.Current) : std::string("reading");
            // (a pass over the whole run, past the zones: its own name, not the last kind's)
            Mon.Where(P.ZoneName, Phase.empty() ? Of : P.Current || P.ZoneName != AfterZones ? Of + ": " + Phase : Phase);
        }
        else
            Mon.Touch();
        if (!OnProgress) return;
        if (!New && Done < Count && Now - Phasing.Shown < std::chrono::milliseconds(100)) return;
        Phasing.Shown = Now;
        if (Phase.empty())
        {
            OnProgress(P);
            return;
        }
        Progress Q = P;
        Q.Phase = Phase;
        Q.Done = Done;
        Q.Count = Count;
        Q.Asset.clear();
        OnProgress(Q);
    };
    Ledger L;
    L.Wire(Run);
    std::vector<std::pair<std::function<void()>, std::string>> Later;   // Context::After: the work, what it does
    Run.OnAfter = [&Later](std::function<void()> Work, const std::string& What) { Later.emplace_back(std::move(Work), What); };
    // a model's name-only material headers, from the zones that define them (DiskGame.Materials.h);
    // the install index the first lookup builds (minutes, the first time) reported as it goes, not a
    // stall of the asset asking
    if (C.PullDependencies && !Zones.empty())
        for (Build& B : Builds)
            B.Materials.emplace(*B.Game, Options, !Options.Install.empty() ? Options.Install : B.Game->InstallOfZone(B.First),
                                B.ReaderKey, T, [&](size_t Done, size_t Count) {
                                    Mon.Touch();
                                    if (!OnProgress) return;
                                    Progress I = P;
                                    I.Asset = "indexing the install, for materials other zones define: zone " +
                                              std::to_string(std::min(Done + 1, Count)) + "/" + std::to_string(Count);
                                    OnProgress(I);
                                });
    // the run's zones look elsewhere in their own build's install from here on
    const auto LookIn = [&Run](const Build& B) {
        if (!B.Materials) return;
        Run.MaterialsElsewhere = *B.Materials;
        Run.ReadElsewhere = [Lookup = *B.Materials, &Run](const IDiskZone& Asking, const Selection& Wanted, const Context::ZoneReader& Read) { Lookup.Read(Asking, Wanted, Read, Run); };
    };
    LookIn(Builds.front());
    // the string cipher's table rebuilt from the install's zones when the game's profile has none
    // and neither the install index's build nor an earlier run kept one (about a minute, once per
    // install), its own phase on the progress, stopped by the run's cancel; only for a run of kinds
    // that read the zones' strings (images or sounds alone never wait on it)
    // Each build the run's zones are of has its own table (GameOfZone), with a zone of it
    std::vector<std::pair<const IDiskGame*, std::string>> Ciphered;
    if (NeedsStringCipher(C.Kinds))
        for (const auto& Z : Zones)
            if (const IDiskGame& G = AskedGame.GameOfZone(Z);
                G.CipherStrings() != nullptr && std::none_of(Ciphered.begin(), Ciphered.end(), [&](const auto& B) { return B.first == &G; }))
                Ciphered.emplace_back(&G, Z);
    if (!Ciphered.empty())
    {
        CipherProgress CP;
        CP.Log = [&](const std::string& Line) { Mon.Log(Line); };
        CP.Step = [&](size_t Done, size_t Count) {
            Mon.Touch();
            if (!OnProgress) return;
            Progress Q = P;
            Q.Phase = "rebuilding the string cipher from the zones (once)";
            Q.Done = Done;
            Q.Count = Count;
            Q.Asset.clear();
            OnProgress(Q);
        };
        CP.Cancel = Run.Cancel;
        for (const auto& [G, Z] : Ciphered)
            if (std::string Why; !EnsureStringCipher(*G, Options, !Options.Install.empty() ? Options.Install : G->InstallOfZone(Z), CP, T.Counters, Why))
                Mon.Log("string cipher not rebuilt: " + Why + "; encrypted strings are left out");
        if (OnProgress) OnProgress(P);
    }
    // what the game's readers do not export is reported unsupported; with nothing left, no zone opens
    std::set<Kind> Declared;
    for (const Build& B : Builds) Declared.insert(B.Declared.begin(), B.Declared.end());
    bool Any = false;
    for (Kind K : C.Kinds)
        if (Declared.count(K)) Any = true;
        else T.Unsupported.insert(K);
    const auto Cancelled = [&] { return T.Cancelled = T.Cancelled || Run.Cancelled(); };
    // the zones that wrote anims, for the game's anim owners (IDiskGame::AnimOwners)
    const bool OwnAnims = C.Kinds.count(Kind::Anim) && Declared.count(Kind::Anim);
    std::vector<IDiskGame::AnimZone> AnimZones;
    // the zones whose walk stopped short (their assets past the stop not exported): said once
    size_t Stopped = 0;
    std::string FirstStop;
    bool ToldNoPackages = false;
    static const std::set<Kind> StreamedKinds{ Kind::Model, Kind::Anim, Kind::Image, Kind::Sound, Kind::Map, Kind::Video };
    for (size_t I = 0; Any && I < Zones.size() && !Cancelled(); I++)
    {
        const auto& Path = Zones[I];
        const IDiskGame& Its = AskedGame.GameOfZone(Path);
        Build& Own = *std::find_if(Builds.begin(), Builds.end(), [&](const Build& B) { return B.Game == &Its; });
        if (Builds.size() > 1) LookIn(Own);
        P.Zone = I;
        P.ZoneName = fs::path(Path).stem().string();
        Notify(std::nullopt);
        T.Zones++;
        Mon.Where(P.ZoneName, "opening");
        std::string Error;
        Stage("run set-up");
        const auto Start = std::chrono::steady_clock::now();
        // a run asking for a few assets walks only them where the zone can (its resume index)
        double FirstS = 0;
        const bool Hold = I == 0 && C.Held != nullptr;
        std::unique_ptr<IDiskZone> Zone;
        // the camos come from the install's book of them (IwCamoBook, Treyarch::CamoBook), not from the zone the
        // model is in; without an install, from that zone, read whole
        const auto Asked = !C.Camo.empty() && C.Camo != "none" && Options.Install.empty() ? nullptr : C.Only;
        const std::string With = Hold ? HeldWith(Options) : std::string();
        if (Hold && C.Held->Zone && C.Held->Path == Path && C.Held->Options == With &&
            (!C.Held->Sounds || (Asked && std::all_of(Asked->begin(), Asked->end(), [](const AssetId& A) { return A.K == Kind::Sound; }))) &&
            (!C.Held->Only || (Asked && std::includes(C.Held->Only->begin(), C.Held->Only->end(), Asked->begin(), Asked->end()))))
        {
            Zone = std::move(C.Held->Zone);
            Zone->Resume();
        }
        else
        {
            std::unique_ptr<FileRead> Read;
            if (Hold)
            {
                C.Held->Zone.reset();
                if (C.Held->Path == Path && C.Held->Options == With) Read = std::move(C.Held->Read);
                C.Held->Read.reset();
            }
            Zone = OpenZone(Its, Path, Options, Asked, Error, FirstS, std::move(Read));
        }
        if (FirstS > 0)
        {
            Mon.Log("zone " + P.ZoneName + " opened whole in " + Ms(FirstS) + " (its resume index written again), then again for the assets asked");
            Mon.AddTime("open_whole_first", FirstS);
        }
        const double OpenS = Seconds(Start);
        Mon.AddTime("open", OpenS);
        Stage("open: the rest");
        if (!Zone)
        {
            Mon.Log("zone " + P.ZoneName + " (" + std::to_string(I + 1) + "/" + std::to_string(Zones.size()) + ") did not open after " +
                    Ms(OpenS) + ": " + Error);
            T.ZonesFailed++;
            T.ZoneErrors.push_back(fs::path(Path).filename().string() + ": " + Error);
            continue;
        }
        Mon.Log("zone " + P.ZoneName + " (" + std::to_string(I + 1) + "/" + std::to_string(Zones.size()) + ") " + Opened(*Zone, OpenS, Mon, "open_"));
        if (const std::string Why = Zone->ReadWholeWhy(); !Why.empty() && Asked)
        {
            Mon.Log("zone " + P.ZoneName + " read whole for the " + std::to_string(Asked->size()) + " asset(s) asked: " + Why);
            T.Counters["zones_read_whole_for_few"]++;
        }
        if (Zone->WalkedToEnd()) T.ZonesWalked++;
        else if (const std::string Why = Zone->WalkStop(); !Why.empty())
        {
            if (Stopped++ == 0) FirstStop = P.ZoneName + " (" + Why + ")";
        }
        if (Own.ReaderKey.empty()) Own.ReaderKey = Zone->IndexKey();
        if (ImageCache) ExportWriters::ImageCacheScope::More("reader " + Own.ReaderKey);
        for (Kind K : AllKinds())
        {
            if (!C.Kinds.count(K) || !Own.Declared.count(K) || Cancelled()) continue;
            // a run asking for a few assets: only the kinds it asks (as the dependencies' rounds do);
            // a map's or a sound bank's reader would write its whole kind
            if (C.Only && std::none_of(C.Only->begin(), C.Only->end(), [K](const AssetId& A) { return A.K == K; })) continue;
            Notify(K);
            T.Kinds[K];
            Mon.Where(P.ZoneName, KindName(K));
            const KindMeter Meter(T, K);
            const bool Supported = [&] {
                const StageClock::Stage Timed(std::string(KindName(K)) + ": its list and the rest");
                return Zone->Export(K, Run, T);
            }();
            Mon.EndAsset();
            if (!Supported)
            {
                // declared by the game, yet this zone's reader has no exporter for it
                T.Fail(P.ZoneName, K, "", "the game declares this kind but its reader has no exporter");
                continue;
            }
            // once a run: the data left out, and how to have it
            if (!ToldNoPackages && Zone->LacksPackages() && StreamedKinds.count(K))
            {
                ToldNoPackages = true;
                T.Warnings.push_back("no --install: the meshes, textures, animations and sounds the game keeps in its packages are left out; "
                                     "add --install <the game's folder>");
            }
            const KindSample S = Meter.Stop(T);
            Mon.AddKind(KindName(K), S);
            Mon.Log("  " + P.ZoneName + " " + KindName(K) + ": " + S.Describe());
        }
        ExportBrought(*Zone, P.ZoneName, Own.Declared, Run, L, T, Cancelled, Mon);
        Zone->Measures(T);   // after the exports, which measure too
        if (OwnAnims && !T.Cancelled) NoteAnimZone(Its, *Zone, Path, L.Met, L.Asked, AnimZones);
        const auto Closing = std::chrono::steady_clock::now();
        // a partial open's needs may be its own assets it did not walk: it may be asked them
        const bool AskAgain = Zone->OpenedPartially();
        const bool EverySound = AskAgain && C.Held && C.Held->AtMost != 0 && Zone->HasEverySound();
        if (Hold && (C.Held->AtMost == 0 || ((!AskAgain || EverySound) && Zone->Footprint() <= C.Held->AtMost)) && Zone->Park())
        {
            C.Held->Sounds = EverySound;
            C.Held->Path = Path, C.Held->Only = AskAgain && !EverySound ? C.Only : nullptr;
            C.Held->Options = With;
            C.Held->Zone = std::move(Zone);
        }
        else if (Hold && C.Held->AtMost != 0)
        {
            C.Held->Path = Path, C.Held->Options = With;
            C.Held->Read = Zone->TakeRead();
            if (C.Held->Read && C.Held->Read->Footprint() > C.Held->AtMost) C.Held->Read.reset();
        }
        Zone.reset();        // one zone open at a time
        Mon.AddTime("close", Seconds(Closing));
        Stage("close");
        for (const auto& A : L.Settle())
        {
            auto& Not = Own.Pending[A];
            if (!AskAgain) Not.insert(Stem(Path));
        }
    }
    // a kind no zone could export is reported as unsupported, not as zero
    for (Kind K : T.Unsupported)
        if (T.Kinds.count(K) && T.Kinds[K].Seen == 0) T.Kinds.erase(K);
    // a walk stopping short is the zone's format moving under the tables (a game update, most
    // often): an export of nothing must not pass for one of an empty zone
    if (Stopped)
        T.Warnings.push_back(std::to_string(Stopped) + " of " + std::to_string(T.Zones) +
                             (Stopped == 1 ? " zone" : " zones") + " read only up to where the walk stopped, first " + FirstStop +
                             ": the game's files may be newer than GrayWolf's tables for it (a game update)");

    // what a later zone exported is no dependency; the rest comes from the install
    for (Build& B : Builds)
    {
        std::erase_if(B.Pending, [&](const auto& W) { return L.Exported.count(W.first) != 0; });
        if (!C.PullDependencies || B.Pending.empty() || Cancelled()) continue;
        const std::string Install = !Options.Install.empty() ? Options.Install : B.Game->InstallOfZone(B.First);
        if (Builds.size() > 1) LookIn(B);
        P.Zone = Zones.size() - 1;
        const auto Start = std::chrono::steady_clock::now();
        PullDependencies(*B.Game, Options, Install, B.ReaderKey, std::move(B.Pending), Run, L, T, P, OnProgress, Cancelled, Mon);
        Mon.AddTime("deps_total", Seconds(Start));
        Stage("other zones");
    }
    if (!Later.empty())
    {
        const auto Start = std::chrono::steady_clock::now();
        for (size_t K = 0; K < Later.size(); K++)
        {
            auto [Work, What] = std::move(Later[K]);   // Work may queue more
            // said on the progress and to the watchdog (the map's texture copies, its GDT), not
            // the last asset's name; its time in the log
            const std::string Doing = "finishing: " + (What.empty() ? std::string("the work left for after the zones") : What);
            Mon.Where(P.ZoneName, Doing);
            if (OnProgress)
            {
                Progress Q = P;
                Q.Phase = Doing;
                Q.Done = K;
                Q.Count = Later.size();
                Q.Asset.clear();
                OnProgress(Q);
            }
            const auto Began = std::chrono::steady_clock::now();
            // what it writes counts for its kind (the weapon stats table, built once every zone's
            // facts are in): metered like a zone's exporter, logged when it changed a kind's count
            std::vector<std::pair<Kind, KindMeter>> Meters;
            for (const auto& [Which, V] : T.Kinds) Meters.emplace_back(Which, KindMeter(T, Which));
            Work();
            Mon.Log("  " + Doing + ": " + Ms(Seconds(Began)));
            for (const auto& [Which, Meter] : Meters)
            {
                const KindSample S = Meter.Stop(T);
                if (S.Seen == 0 && S.Written == 0) continue;
                Mon.AddKind(KindName(Which), S);
                Mon.Log("  after " + std::string(KindName(Which)) + ": " + S.Describe());
            }
        }
        Mon.AddTime("after", Seconds(Start));
    }
    // which models the anims play on, as the game says, once per run (no zone open)
    if (!AnimZones.empty() && !T.Cancelled)
    {
        const auto Start = std::chrono::steady_clock::now();
        WriteAnimOwners(Game, Options, AnimZones, L.Exported, Run, T, Mon);
        Mon.AddTime("anim_owners", Seconds(Start));
    }
    // assets asked by name of a kind that met none and wrote nothing: said, an export of nothing must not pass for done
    if (C.Only && !T.Cancelled && T.ZonesFailed == 0 && T.Failures.empty() && T.Unresolved.empty())
        for (const auto& [K, V] : T.Kinds)
        {
            if (V.Seen + V.Written + V.Known != 0 || T.Unsupported.count(K)) continue;
            for (const auto& A : *C.Only)
            {
                if (A.K != K || L.Exported.count(A)) continue;
                T.NotFound++;
                T.Fail(Zones.size() == 1 ? Stem(Zones.front()) : std::string(), K, A.Name,
                       std::string("not found under that name in the zone") + (Zones.size() == 1 ? "" : "s read"));
            }
        }
    // the asset index, once per run, of what the data kinds wrote
    if (!T.Indexed.empty() && !WriteIndex(C.OutRoot, T.Indexed)) T.Fail("", T.Indexed.front().K, "asset_index.csv", "write failed");
    // the passes below are the run's, no zone's or kind's (what the progress and a stall name)
    P.Current.reset();
    P.ZoneName = AfterZones;
    // the sidecars written before their colour maps (the image kind writes the models' textures
    // last): a colour without alpha read as no reflectance, before any pass below reads them
    if (!T.Cancelled) Materials::SettleSidecars();
    if (Keep)
    {
        LiveExport::KeepModels(nullptr);
        if (!T.Cancelled) ModelAssembly::WriteForRun(T, *Keep);
        for (const auto& J : T.Assembled) Mon.Log("the picked models as one file: " + J.Name + " (" + J.Body + " + " + std::to_string(J.Pieces.size()) + ")");
    }
    // the models' material GDT, once their sidecars and textures are all written
    if (MaterialGdts && C.Kinds.count(Kind::Model) && !T.Cancelled)
    {
        const auto Start = std::chrono::steady_clock::now();
        MaterialGdt::WriteForModels(Run, T);
        Mon.AddTime("material_gdt", Seconds(Start));
    }
    // the XANIM_BIN anims' entries, beside the models' (material_gdt off: none)
    if (GdtMaterials.Of(Run.Settings) != "off" && C.Kinds.count(Kind::Anim) && !T.Cancelled) XAnimGdt::WriteForAnims(Run, T);
    // the packed maps split into standard files, once the sidecars and textures are all written
    if ((SplitsModelMaps(Run) || SplitsMapMaps(Run)) && !T.Cancelled)
    {
        const auto Start = std::chrono::steady_clock::now();
        MaterialSplit::WriteForRun(Run, T);
        Mon.AddTime("split_maps", Seconds(Start));
    }
    // each model's textures linked into its own images/ folder, once every image (the split ones
    // too) is written; its materials' <material>_images.txt (exportimgnames)
    if ((ModelImages::On(Run) || ModelImages::Lists()) && C.Kinds.count(Kind::Model) && !T.Cancelled)
    {
        const auto Start = std::chrono::steady_clock::now();
        ModelImages::LinkForRun(Run, T);
        Mon.AddTime("model_images", Seconds(Start));
    }
    // the game's packages that did not read: their images, meshes and sounds are missing or smaller
    std::vector<std::string> FaultExamples;
    if (const size_t Faults = CoDPackageCache::Faults(&FaultExamples) - FaultsBefore; Faults != 0)
    {
        T.Counters["package_faults"] = Faults;
        std::string First;
        for (const auto& E : FaultExamples) First += (First.empty() ? "" : "; ") + E;
        T.Warnings.push_back("the export is incomplete: " + std::to_string(Faults) + " reads of the game's packages failed: " + First);
    }
    if (const uint64_t N = FiniteNumber::Replaced.exchange(0); N != 0)
    {
        T.Counters["numbers_not_finite"] = N;
        Mon.Log(std::to_string(N) + " numbers of the materials were not finite: written as 0 or as not known");
    }
    for (const auto& [Name, N] : ExportWriters::SoundCounters())
    {
        const auto Was = SoundsBefore.find(Name);
        const size_t Here = N - (Was == SoundsBefore.end() ? 0 : Was->second);
        if (Here) T.Counters[Name] += Here;
    }
    if (const auto It = T.Counters.find(WmaSounds::NoFfmpegCounter); It != T.Counters.end()) Mon.Log(WmaSounds::NoFfmpegMessage(It->second));
    {
        ModToolsTree::Record R = ModToolsTree::Take();
        T.ModTools.Next = ModToolsTree::NextSteps(R);
        // bo3_usermap: a ZM usermap around each map the run put in the tree, then built when asked
        const std::string Usermap = Bo3Usermap.Of(Run.Settings), Debug = Bo3UsermapDebug.Of(Run.Settings);
        // usermap Name's diagnostic (bo3_usermap_debug) put in or taken out, then built when asked
        const auto Finish = [&](const std::string& Name, const std::string& Prefab, bool Made) {
            std::string Error;
            if (ModToolsUsermap::SetDebug(R.Root, Name, Prefab, Debug, Error)) Mon.Log("usermap " + Name + ": diagnostic " + Debug);
            if (!Error.empty()) Mon.Log("usermap " + Name + ": diagnostic not set: " + Error);
            if (Usermap != "build")
            {
                T.ModTools.Next.push_back("Build " + Name + " in the Mod Tools launcher (Compile, Light, Link), then Run it");
                return;
            }
            // the reference level only when made, or its diagnostic changed (or never linked)
            std::error_code Ec;
            if (!Made && Name == ModToolsUsermap::ReferenceName && fs::exists(fs::path(R.Root) / "usermaps" / Name / "zone" / (Name + ".ff"), Ec)) return;
            Mon.Where(Name, "building");
            const auto Steps = ModToolsUsermap::Build(R.Root, Name, [&](const std::string& L) { Mon.Log("usermap " + Name + " " + L); },
                                                      [&] { Mon.Touch(); return !Run.Cancelled(); });
            const bool Built = !Steps.empty() && Steps.size() == 4 && Steps.back().Exit == 0;
            for (const auto& S : Steps) T.Counters["bo3_usermap_" + S.Label + "_errors"] += S.Errors;
            T.ModTools.Next.push_back(Built ? "Run " + Name + " from the Mod Tools launcher (built: compiled, lit, linked)"
                                            : Name + " did not build: see usermaps\\" + Name + "\\graywolf_" +
                                                  (Steps.empty() ? std::string("gdtdb") : Steps.back().Label) + ".log");
        };
        bool Any = false;
        if (!R.Root.empty() && Usermap != "off" && !T.Cancelled)
            for (const std::string& F : R.Files)
            {
                const fs::path P(F);
                if (ExportNaming::Lower(P.extension().string()) != ".map" || P.parent_path().filename() != "graywolf") continue;
                const std::string Map = P.stem().string();
                const ModToolsUsermap::Made M = ModToolsUsermap::Create(R.Root, Map, "graywolf/" + P.filename().string());
                if (!M.Error.empty())
                {
                    Mon.Log("usermap " + M.Name + ": " + M.Error);
                    T.ModTools.Next.push_back("Usermap " + M.Name + " not made: " + M.Error);
                    continue;
                }
                Mon.Log("usermap " + M.Name + (M.Created ? ": made from the ZM Mod Level template" : ": already there, kept as it is"));
                Finish(M.Name, "graywolf/" + P.filename().string(), M.Created);
                Any = true;
            }
        // the diagnostic's reference: the template's own room, where prone works
        if (Any && Debug != "off" && !T.Cancelled)
        {
            const ModToolsUsermap::Made M = ModToolsUsermap::Reference(R.Root);
            if (!M.Error.empty())
                Mon.Log("usermap " + M.Name + ": " + M.Error);
            else
            {
                std::string Error;
                const bool Changed = ModToolsUsermap::SetDebug(R.Root, M.Name, "zm/" + M.Name + ".map", Debug, Error);
                Finish(M.Name, "zm/" + M.Name + ".map", M.Created || Changed);
            }
        }
        T.ModTools.Root = std::move(R.Root);
        T.ModTools.Files = std::move(R.Files);
        T.ModTools.Kept = std::move(R.Kept);
        T.ModTools.Placed = R.Placed;
        T.ModTools.NotPlaced = R.NotPlaced;
        if (!T.ModTools.Root.empty())
            Mon.Log("mod tools: " + std::to_string(T.ModTools.Files.size()) + " files to open, " + std::to_string(T.ModTools.Placed) +
                    " files placed, " + std::to_string(T.ModTools.Kept.size()) + " earlier ones set aside, in " + T.ModTools.Root);
    }
    if (T.Cancelled) Mon.Log("cancelled after " + Ms(Mon.Elapsed()));
    size_t Written = 0;
    for (const auto& [K, V] : T.Kinds) Written += V.Written;
    Mon.Log("=== export end: " + std::to_string(T.ZonesWalked) + "/" + std::to_string(T.Zones) + " zones read to their end, " +
            std::to_string(Written) + " files written, " + std::to_string(T.Failures.size()) + " failures" +
            (T.Cancelled ? ", cancelled" : ""));
    // what did not go, by zone, kind and reason with a first name, in the log the GUI points to;
    // every line in failures.txt beside it ("<zone>: <kind> <name> <why>", Fail's and Lacks')
    if (!T.Failures.empty() || !T.Absent.empty())
    {
        std::map<std::string, std::pair<size_t, std::string>> Groups;
        const auto Group = [&](const char* What, const std::string& Line) {
            const size_t Colon = Line.find(": ");
            const std::string Zone = Line.substr(0, Colon), Rest = Colon == std::string::npos ? Line : Line.substr(Colon + 2);
            const size_t K = Rest.find(' '), N = K == std::string::npos ? K : Rest.find(' ', K + 1);
            const std::string Why = N == std::string::npos ? std::string() : Rest.substr(N + 1);
            auto& G = Groups[std::string(What) + " " + Zone + ": " + Rest.substr(0, K) + (Why.empty() ? "" : ", " + Why)];
            if (G.first++ == 0) G.second = K == std::string::npos ? Rest : Rest.substr(K + 1, N - K - 1);
        };
        for (const auto& F : T.Failures) Group("failed", F);
        for (const auto& A : T.Absent) Group("not installed", A);
        for (const auto& [G, V] : Groups) Mon.Log("  " + std::to_string(V.first) + " " + G + " (e.g. " + V.second + ")");
        const fs::path List = fs::path(RunLogPath(C)).parent_path() / "failures.txt";
        if (std::ofstream Out(List, std::ios::binary); Out)
        {
            for (const auto& F : T.Failures) Out << "failed " << F << "\n";
            for (const auto& A : T.Absent) Out << "not installed " << A << "\n";
            Mon.Log("  each one: " + List.string());
        }
    }
    for (const auto& W : T.Warnings) Mon.Log("  warning " + W);
    Mon.Summarize(T);
    Stage("run end");
    if (Timed)
    {
        Mon.Log("stages: " + StageClock::Current()->Text());
        for (const StageClock::Row& R : StageClock::Current()->Rows())
            T.Timing.emplace_back(std::string(R.Aside ? "stage_beside_" : "stage_") + R.Name + "_ms", std::format("{:.1f}", R.Seconds * 1000));
    }
    return T;
}
}
