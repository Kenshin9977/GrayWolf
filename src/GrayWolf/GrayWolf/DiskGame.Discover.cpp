#include "stdafx.h"
#include "DiskGame.h"
#include "ExportNaming.h"

#include <algorithm>
#include <sstream>

// What a map export writes and the settings search (DiskGame.h, MapOutputs, SearchText): the GUI
// reads them, so its "Writes:" line, its "Also available" line and doc/maps.md say the same files.

namespace DiskGame
{
namespace
{
    using Values = std::map<std::string, std::string>;

    bool Always(const Values&) { return true; }
    // the map's Radiant source in a Black Ops III Mod Tools tree (mod_tools on beside it)
    bool InTree(const Values& V) { return MapRadiant.Of(V) == "on" && ModToolsOutput.Of(V) != "off"; }

    bool TakesSetting(const IDiskGame& Game, const Setting& S)
    {
        // by key: AllSettings lists CommonSettings' copies
        const std::vector<const Setting*> Taken = Game.AllSettings();
        return std::any_of(Taken.begin(), Taken.end(), [&](const Setting* Each) { return std::string(Each->Key) == S.Key; });
    }

    std::vector<std::string> Words(const std::string& Text)
    {
        std::vector<std::string> Out;
        std::istringstream In(ExportNaming::Lower(Text));
        for (std::string W; In >> W;) Out.push_back(W);
        return Out;
    }
}

const std::vector<MapOutput>& MapOutputs()
{
    static const std::vector<MapOutput> All = {
        { "Blender scene", "<map>.glb, <map>_import.py", nullptr, Always, "map_format", "", "" },
        { "materials", "<map>.materials.json", &MapTextures, [](const Values& V) { return MapTextures.Of(V) != "none"; }, "map_textures", "", "" },
        { "entities", "<map>.map_ents", nullptr, Always, "map_format", "", "" },
        { "smaller textures", "textures/ (2K or 1K copies)", &MapTextures,
          [](const Values& V) { return MapTextures.Of(V) == "2k" || MapTextures.Of(V) == "1k"; }, "map_textures", "", "" },
        { "PNG textures", "textures/<image>.png", &MapPng, [](const Values& V) { return MapPng.Of(V) == "on"; }, "map_png", "", "" },
        { "Cast scene", "<map>.cast, models/<model>.cast", &MapCast, [](const Values& V) { return MapCast.Of(V) == "on"; }, "map_cast", "", "on" },
        { "Radiant .map", "<map>.map, <map>_radiant/ (XMODEL_EXPORT, GDT)", &MapRadiant,
          [](const Values& V) { return MapRadiant.Of(V) == "on" && !InTree(V); }, "map_format", "Map format: Radiant", "on" },
        { "Radiant .map in the Mod Tools",
          "Mod Tools: map_source/graywolf/<map>.map, model_export/graywolf/<map>/, source_data/graywolf_<map>.gdt", &ModToolsOutput,
          InTree, "map_format", "Map format: Black Ops III Mod Tools", "" },
        { "BO3 usermap", "Mod Tools: usermaps/zm_<map>/, map_source/zm/zm_<map>.map", &Bo3Usermap,
          [](const Values& V) { return InTree(V) && Bo3Usermap.Of(V) != "off"; }, "map_format", "Map format: Black Ops III usermap", "" },
        { "collision", "<map>_collision.json", &MapCollision, [](const Values& V) { return MapCollision.Of(V) == "on"; }, "map_collision", "", "on" },
        { "navmesh", "<map>_navmesh.json", &MapNavmesh, [](const Values& V) { return MapNavmesh.Of(V) == "on"; }, "map_navmesh", "", "on" },
        { "baked lighting volumes", "<map>_lighting/ (probe volumes, probes.json)", &MapLighting,
          [](const Values& V) { return MapLighting.Of(V) == "raw"; }, "map_lighting", "--map-lighting raw (command line)", "" },
    };
    return All;
}

std::vector<const MapOutput*> MapOutputsOf(const Values& V, const IDiskGame* Game, bool Written)
{
    std::vector<const MapOutput*> Out;
    for (const MapOutput& O : MapOutputs())
    {
        if (Game != nullptr && O.By != nullptr && !TakesSetting(*Game, *O.By)) continue;
        if (O.Written(V) == Written) Out.push_back(&O);
    }
    return Out;
}

std::string MapFiles(const Values& V, const IDiskGame* Game)
{
    std::string Out;
    for (const MapOutput* O : MapOutputsOf(V, Game, true)) Out += (Out.empty() ? "" : ", ") + std::string(O->Files);
    return Out;
}

std::string MapAlsoAvailable(const Values& V, const IDiskGame* Game)
{
    std::string Out;
    for (const MapOutput* O : MapOutputsOf(V, Game, false))
    {
        if (O->Offer[0] == 0) continue;
        const std::string Pick = O->Pick[0] != 0 ? std::string(O->Pick)
                                                 : std::string(Advanced(*O->By) ? "Advanced > " : "") + O->By->Label;
        Out += (Out.empty() ? "" : ", ") + std::string(O->What) + " (" + Pick + ")";
    }
    return Out;
}

const std::vector<SearchSynonym>& SearchSynonyms()
{
    static const std::vector<SearchSynonym> All = {
        { "d3dbsp bsp compiled compile fastfile .ff", { "map_format" },
          "Compiled maps (.d3dbsp, a level's fast file) are not written: Map format > Radiant writes the .map source "
          "a game's map compiler builds them from." },
        { ".map radiant source prefab editor level", { "map_format", "map_radiant", "map_surfaces", "map_props", "map_fit" }, "" },
        { "entities entity ents map_ents spawns spawn triggers", { "map_format", "kind:mapents" },
          "A map's entities are always written as <map>.map_ents beside its .glb (the game's entity string); "
          "Map format > Radiant also writes them as the .map's entities." },
        { "lightmap lightmaps baked lighting light probes sun", { "map_lighting" },
          "Baked lighting is always on in the GUI (Black Ops II's lightmaps, Black Ops III's probes, in the .glb): "
          "--map-lighting off|raw on the command line." },
        { "collision clip clipmap brushes physics", { "map_collision" }, "" },
        { "navmesh navigation pathfinding ai nav", { "map_navmesh" }, "" },
        { "gdt asset database", { "material_gdt", "map_format" }, "" },
        { "mod tools modtools bo3 black ops iii ape", { "map_format", "mod_tools", "material_gdt", "sound_aliases" }, "" },
        { "usermap zombies zm custom", { "map_format", "bo3_usermap" }, "" },
        { "cast maya", { "map_cast", "model_format", "anim_format" }, "" },
        { "semodel seanim setools", { "model_format", "anim_format" }, "" },
        { "xmodel xmodel_export xmodel_bin xanim xanim_export xanim_bin", { "model_format", "anim_format" }, "" },
        { "gltf glb blender", { "model_format", "map_format" }, "" },
        { "audio opus wav flac", { "sound_format", "sound_aliases" }, "" },
        { "texture textures png dds tga image", { "image_format", "map_png", "map_textures", "map_textures_encoder", "model_images" }, "" },
        { "geometry only untextured size resolution 2k 1k", { "map_textures" }, "" },
        { "decompile decompiler gsc csc lua scripts", { "decompile" }, "" },
        { "language languages voices subtitles localized", { "languages" }, "" },
        { "alias aliases csv", { "sound_aliases" }, "" },
        { "normal roughness gloss specular occlusion nog packed", { "split_maps" }, "" },
        { "terrain", { "map_content" }, "" },
        { "materials only again refresh gdt", { "map_content" }, "" },
        { "foliage grass props", { "map_props" }, "" },
        { "limits fit", { "map_fit" }, "" },
        { "head heads body", { "char_heads" }, "" },
        { "armor armour pieces helmet assembled whole complete character boss", { "char_pieces" }, "" },
        { "hitbox hitboxes hit box collision bounds", { "model_hitboxes" }, "" },
        { "filter names", { "name_filter" }, "" },
    };
    return All;
}

bool SearchMatches(const std::string& Query, const std::string& Text)
{
    const std::string In = ExportNaming::Lower(Text);
    for (const std::string& W : Words(Query))
        if (In.find(W) == std::string::npos) return false;
    return true;
}

std::string SearchText(const std::string& Row, const std::string& Label, const std::string& Extra)
{
    std::string Out = Row + " " + Label + " " + Extra;
    for (const SearchSynonym& S : SearchSynonyms())
        if (std::any_of(S.Rows.begin(), S.Rows.end(), [&](const char* R) { return Row == R; })) Out += std::string(" ") + S.Words;
    for (const MapOutput& O : MapOutputs())
        if (Row == O.Row || (O.By != nullptr && Row == O.By->Key)) Out += std::string(" ") + O.What + " " + O.Files;
    return Out;
}

std::string SearchText(const Setting& S)
{
    std::string Extra;
    for (const auto& [V, L] : S.Values) Extra += " " + V + " " + L;
    return SearchText(S.Key, S.Label, Extra);
}

std::vector<std::string> SearchNotes(const std::string& Query)
{
    std::vector<std::string> Out;
    if (Words(Query).empty()) return Out;
    for (const SearchSynonym& S : SearchSynonyms())
        if (S.Note[0] != 0 && SearchMatches(Query, S.Words)) Out.push_back(S.Note);
    return Out;
}

std::string DiscoverySelfTest()
{
    std::string Failures;
    const auto Check = [&](bool Ok, const std::string& What, const std::string& Got) {
        if (!Ok) Failures += "FAIL " + What + " (got '" + Got + "')\n";
    };
    const auto Has = [](const std::string& Text, const char* Part) { return Text.find(Part) != std::string::npos; };
    // each target's settings: the files they write, and what is left to offer
    const auto With = [](const char* Name) {
        Values V;
        for (const auto& [S, Value] : FindTarget(Name)->Values) V[S->Key] = Value;
        return V;
    };
    for (const Target& T : Targets()) Check(FindTarget(T.Name) == &T && FindTarget(T.Label) == &T, std::string("FindTarget ") + T.Name, T.Label);
    Check(FindTarget("Radiant (.map + GDT)") == FindTarget("radiant"), "FindTarget an earlier label", "");
    Check(FindTarget("Black Ops III usermap") == FindTarget("bo3-usermap"), "FindTarget a label's head", "");
    Check(FindTarget("radiantx") == nullptr, "FindTarget unknown", "");

    const std::string Blender = MapFiles(With("blender"), nullptr);
    Check(Blender == "<map>.glb, <map>_import.py, <map>.materials.json, <map>.map_ents", "MapFiles blender", Blender);
    const std::string BlenderAlso = MapAlsoAvailable(With("blender"), nullptr);
    Check(Has(BlenderAlso, "Radiant .map (Map format: Radiant)") && Has(BlenderAlso, "Cast scene (Map scene)") &&
              Has(BlenderAlso, "collision (Advanced > Map collision)") && Has(BlenderAlso, "navmesh (Advanced > Map navmesh)"),
          "MapAlsoAvailable blender", BlenderAlso);
    const std::string Radiant = MapFiles(With("radiant"), nullptr);
    Check(Has(Radiant, "<map>.map, <map>_radiant/") && !Has(Radiant, "map_source"), "MapFiles radiant", Radiant);
    Check(!Has(MapAlsoAvailable(With("radiant"), nullptr), "Radiant"), "MapAlsoAvailable radiant", MapAlsoAvailable(With("radiant"), nullptr));
    const std::string Tree = MapFiles(With("bo3-modtools"), nullptr);
    Check(Has(Tree, "map_source/graywolf/<map>.map") && !Has(Tree, "_radiant/") && !Has(Tree, "usermaps"), "MapFiles bo3-modtools", Tree);
    Check(Has(MapFiles(With("bo3-usermap"), nullptr), "usermaps/zm_<map>/"), "MapFiles bo3-usermap", MapFiles(With("bo3-usermap"), nullptr));
    Values Lots = With("blender");
    Lots["map_cast"] = Lots["map_collision"] = Lots["map_navmesh"] = Lots["map_png"] = "on";
    Lots["map_textures"] = "none";
    Lots["map_lighting"] = "raw";
    const std::string LotsFiles = MapFiles(Lots, nullptr);
    Check(Has(LotsFiles, "<map>.cast") && Has(LotsFiles, "_collision.json") && Has(LotsFiles, "_navmesh.json") &&
              Has(LotsFiles, "_lighting/") && !Has(LotsFiles, "materials.json"),
          "MapFiles every option", LotsFiles);
    Check(MapAlsoAvailable(Lots, nullptr) == "Radiant .map (Map format: Radiant)", "MapAlsoAvailable every option", MapAlsoAvailable(Lots, nullptr));

    // auto: a target still recognised, nothing into the Mod Tools for the automatic GDT alone
    const Values None, Chosen{ { "mod_tools", "on" } }, Asked{ { "material_gdt", "on" } }, Kept{ { "material_gdt", "on" }, { "mod_tools", "off" } };
    Check(TargetOf(None) == FindTarget("blender") && TargetOf({ { "material_gdt", "off" } }) == FindTarget("blender"), "TargetOf the defaults", "");
    Check(TargetOf({ { "map_radiant", "on" }, { "material_gdt", "on" } }) == FindTarget("bo3-modtools"), "TargetOf radiant, mod_tools auto", "");
    Check(!PlacesInModTools(None) && PlacesInModTools(Chosen) && PlacesInModTools(Asked) && !PlacesInModTools(Kept), "PlacesInModTools", "");

    // the search: a row by its label, key, values, files and synonyms
    const auto Finds = [&](const char* Query, const std::string& Text) { return SearchMatches(Query, Text); };
    const std::string Format = SearchText("map_format", "Map format");
    for (const char* Q : { "d3dbsp", ".map", "radiant", "entities", "ents", "map_ents", "usermap", "mod tools", ".glb", "_import.py", "MAP FORMAT" })
        Check(Finds(Q, Format), std::string("search map format by ") + Q, Format);
    Check(!Finds("navmesh", Format), "search map format not by navmesh", Format);
    Check(Finds("navmesh", SearchText(MapNavmesh)) && Finds(".json", SearchText(MapNavmesh)), "search map_navmesh", SearchText(MapNavmesh));
    Check(Finds("clip", SearchText(MapCollision)), "search map_collision by a synonym", SearchText(MapCollision));
    Check(Finds("cast", SearchText(MapCast)) && Finds("maya", SearchText(MapCast)), "search map_cast", SearchText(MapCast));
    Check(Finds("png", SearchText(MapPng)) && Finds("geometry", SearchText(MapTextures)), "search map textures", SearchText(MapTextures));
    Check(Finds("opus", SearchText("sound_format", "Sound format")) && Finds("wav", SearchText("sound_format", "Sound format")),
          "search sound format", "");
    Check(Finds("semodel", SearchText("model_format", "Model format")), "search model format", "");
    Check(Finds("", Format) && !Finds("zzz", Format), "search empty and unknown", "");
    Check(SearchNotes("d3dbsp").size() == 1 && Has(SearchNotes("d3dbsp")[0], ".d3dbsp"), "search note d3dbsp", "");
    Check(SearchNotes("lightmap").size() == 1 && Has(SearchNotes("lightmap")[0], "--map-lighting"), "search note lightmap", "");
    Check(!SearchNotes("entities").empty() && SearchNotes("").empty() && SearchNotes("navmesh").empty(), "search notes", "");
    return Failures;
}
}
