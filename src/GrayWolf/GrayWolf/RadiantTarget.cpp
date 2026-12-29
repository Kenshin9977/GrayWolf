#include "stdafx.h"

#include "RadiantTarget.h"

#include "ExportNaming.h"
#include "MaterialGdt.h"
#include "ModToolsTree.h"

#include <cmath>
#include <limits>
#include <set>

namespace Maps
{
namespace
{
    bool Starts(const std::string& S, const char* Prefix) { return S.rfind(Prefix, 0) == 0; }

    // cod2map64.exe's own checks on brushes and collision (the constants it compares with,
    // graywolf-tools/docs/bo3-modtools-limits.md): MAX_MAP_PLANES_COMPILE 0xa0000 slots,
    // MAX_MAP_BRUSHES (the linker's 65535), MAX_MAP_BRUSHSIDES 0xa0000, MAX_MAP_COLLISIONTRIS 0x80000,
    // MAX_MAP_COLLISIONVERTS 0x40000, non-dynamic brush models 0x400, MAX_MAP_ENTITIES 0x20000,
    // "Exceeded %d static map models" 0x10000, MAX_MAP_MATERIALS 0x2e00, MAX_MAP_TRIANGLES
    // 0x2ee000; Radiant's 256 exploders
    IRadiantTarget::Limits CompilerLimits()
    {
        IRadiantTarget::Limits L;
        L.Entities = 0x20000, L.StaticModels = 0x10000, L.Materials = 0x2e00, L.WorldTriangles = 0x2ee000;
        // brushes: cod2map's MAX_MAP_BRUSHES is 0x20000, but the linker keeps them in 16 bits
        // (CMod_LoadBrushes, 65535); assets: the linker's fast file ("More than %i assets")
        L.PlaneSlots = 0xa0000, L.Brushes = 0xffff, L.BrushSides = 0xa0000, L.Assets = 0x10000;
        L.CollisionTriangles = 0x80000, L.CollisionVertices = 0x40000;
        L.Exploders = 0x100, L.BrushModels = 0x400;
        // MAX_MAP_DRAW_SURFS; "Temp vertex limit (524288) exceeded for layered geometry", its caulk
        L.DrawSurfaces = 0x60000, L.CaulkVertices = 0x80000;
        return L;
    }
    // the game's map as it has it (a .map beside the export, for Black Ops III's Radiant or an older
    // game's): its models, names and logic; told what Black Ops III's cod2map would refuse of it
    class Plain final : public IRadiantTarget
    {
    public:
        explicit Plain(std::string Stem) : Map(std::move(Stem)) {}
        const std::string& MapName() const override { return Map; }
        const std::string& NamePrefix() const override { return None; }
        bool Admit(Entity&, const MapScene&, RadiantStats&) const override { return true; }
        // (a "*<n>", the compiler's own model of prefabs Black Ops III bakes together, would name a brush model)
        std::string ModelName(const std::string& Model) const override { return Model.starts_with('*') ? Map + "_baked_" + Model.substr(1) : Model; }
        const char* ModelExtension() const override { return ".XMODEL_EXPORT"; }
        double WorldLimit() const override { return std::numeric_limits<double>::infinity(); }
        bool PlacesUnwrittenModels() const override { return true; }
        double ModelTriangleSpan() const override { return std::numeric_limits<double>::infinity(); }
        // every one, BO1's of a negative scale too
        float MinModelScale() const override { return -std::numeric_limits<float>::infinity(); }
        // as the clip map has them: coplanar (about 0.08 degrees)
        Merge CollisionMerge() const override { return { 0.01, 1.0 - 1e-6 }; }
        // prisms while Black Ops III's cod2map takes them with room to spare: BO2's zm_transit's
        // 22078 prisms (about 509000 slots with the clip map's brushes) stopped a user's build on
        // MAX_MAP_PLANES_COMPILE, and ours, brushes alone, on MAX_MAP_NODES; as patches it builds
        double CollisionPlaneBudget() const override { return 0xa0000 * 0.5; }
        size_t MaxModelSurfaces() const override { return std::numeric_limits<size_t>::max(); }
        size_t MaxMaterialVertices() const override { return std::numeric_limits<size_t>::max(); }
        double MinPatchTriangleArea() const override { return 0.0; }
        size_t MaxBrushSides() const override { return std::numeric_limits<size_t>::max(); }
        Margin PlayMargin() const override { return { 0.0, 0.0 }; }
        Limits HardLimits() const override { return CompilerLimits(); }
        bool Fits() const override { return false; }

    private:
        std::string Map, None;
    };
    // In a mod tools tree: the map named after its game too (CoD4's and MWR's mp_shipment never
    // share a .map, a usermap or an asset name there), every asset name the map's own, so two maps
    // or BO3's stock assets (lambert1) never define one twice; XMODEL_BIN, the linker refusing
    // XMODEL_EXPORT version 6.
    class Bo3ModTools final : public IRadiantTarget
    {
    public:
        Bo3ModTools(const std::string& Game, const std::string& Stem, std::unordered_map<std::string, std::string> StockAssets,
                    const std::string& Root)
            : Map(Game.empty() ? Stem : Game + "_" + Stem), Prefix(MaterialGdt::AssetName(Map) + "_"), Own(std::move(StockAssets)), Tree(Root) {}
        const std::string& MapName() const override { return Map; }
        const std::string& NamePrefix() const override { return Prefix; }
        std::string ModelName(const std::string& Model) const override
        {
            if (Model.starts_with('*')) return Prefix + "baked_" + Model.substr(1);
            return Stock(Model, "xmodel.gdf") ? Model : MaterialGdt::PrefixedName(Prefix, Model);
        }
        // a name the asset keeps as it is (no character an asset name loses) that the tree's own
        // GDTs define with that GDF
        bool Stock(const std::string& Name, const char* Gdf) const override
        {
            if (Own.empty() || MaterialGdt::AssetName(Name) != Name) return false;
            const auto It = Own.find(Name);
            return It != Own.end() && It->second == Gdf;
        }
        const char* ModelExtension() const override { return ".XMODEL_BIN"; }
        // the engine's world ends at 131072 units (2^17) on each axis: beyond, the linker asserts
        // on a static model's box (MWR's mp_shipment keeps scenery out there); a tile inside it,
        // the sky box 1088 units out still in
        double WorldLimit() const override { return 131072.0 - 2048.0; }
        bool PlacesUnwrittenModels() const override { return false; }
        // a model holding a triangle tens of thousands of units long (a vista's ground: MW2's
        // trainer, MWR's mp_shipment) gets a box the linker cannot sort ("boxside of 0 in a
        // static model"): a tile's size at most, the rest patches of the world
        double ModelTriangleSpan() const override { return 2048.0; }
        // a placement scaled to nothing (BO1 hides some so): the linker ends on "has scale of 0.0"
        float MinModelScale() const override { return 1e-3f; }
        // as the clip map has them (coplanar): merged half a unit and 2 degrees apart, then made
        // prisms 2 units deep, they stood the player up to 8 units above BO1's mp_firingrange's
        // obstacles (measured on the compiled port, against BO1's clip map)
        Merge CollisionMerge() const override { return { 0.01, 1.0 - 1e-6 }; }
        // every collision triangle a patch of its own, at its exact height, which takes no plane
        // (cod2map's MAX_MAP_PLANES, 131072, ended Ghosts' and AW's prisms): no prism at all
        double CollisionPlaneBudget() const override { return 0.0; }
        // the linker keeps a model's surface count in a byte (255; it errs past 256): Ghosts' dense
        // tiles had 256 and more ("(SMallType) 0x0 == (BigType) 0x100")
        size_t MaxModelSurfaces() const override { return 200; }
        // the linker makes one draw surface of a model's surfaces of one material: 65533 vertices at
        // most (">= 0xfffe": Cold War's p9_wz_silo_panel_metal) and 32768 triangles ("tris * 3 >
        // 0x18000"); 60000 corners keep both (20000 triangles)
        size_t MaxMaterialVertices() const override { return 60000; }
        // cod2map asserts on a collision patch whose triangle it drops ("tot_faces == triCount",
        // AW): slivers of under a square unit left out
        double MinPatchTriangleArea() const override { return 1.0; }
        // a prop of the tools' own (map_source/_props/<model>.prop: the model with its physics), else the model as
        // dynamic when the tools know it; any other stays still
        std::string DynamicModel(const std::string& Model, std::string& Class) const override
        {
            const std::string Prop = "_props/" + Model + ".prop";
            std::error_code Ec;
            if (!Tree.empty() && MaterialGdt::AssetName(Model) == Model && std::filesystem::is_regular_file(std::filesystem::path(Tree) / "map_source" / Prop, Ec))
            {
                Class = "misc_prop";
                return Prop;
            }
            Class = Stock(Model, "xmodel.gdf") ? "dyn_model" : "misc_model";
            return ModelName(Model);
        }
        // "Winding point limit (64) exceeded on brush face" (BO4's mp_frenetic: a cylinder's)
        size_t MaxBrushSides() const override { return 60; }
        Margin PlayMargin() const override { return { 4096.0, 2048.0 }; }
        // the linker's byte of surfaces (0x100 asserts) and 16-bit indices (64 * 1024 - 2),
        // cod2map's asset names (64); cod2map64.exe's own checks (CompilerLimits)
        bool Fits() const override { return true; }
        Limits HardLimits() const override
        {
            Limits L = CompilerLimits();
            L.ModelSurfaces = 255, L.MaterialVertices = 64 * 1024 - 2, L.NameLength = 64;
            return L;
        }
        // static: in the baked shadows and probes. ("vertexbake", written before, is a worldspawn key
        // of old prefabs that neither Radiant, cod2map nor the linker reads; cod2map's "bake" of a
        // misc_model into the level, TryBakeMiscModel at 0x1400be270, is code nothing calls.)
        std::vector<std::pair<std::string, std::string>> WorldModelKeys() const override { return { { "static", "1" } }; }
        // the floors patches, lit by the bake's lightmaps as Treyarch's ground is (brushes and
        // terrain patches): as the world's static models, BO1's mp_nuked's road, pavements and
        // lawns came out black in game where its walls, models of the same tiles, were lit
        bool FloorsAsPatches() const override { return true; }
        // caulk (brushes): cod2map makes a patch an Umbra target only, a caulk one too (its Umbra
        // scene in C:\UmbraDebug: no occluder from patches), and a caulk brush side an occluder.
        // Without it Umbra had no ground under those floors: with the camera low in mp_nuked's
        // yards every model vanished (zm_nk_tiles, floors in the models, fine but black)
        std::string FloorOccluder() const override { return "caulk"; }

        // Left out: the source's single-player logic (LeftOut), the misc_model entities its
        // placements stand for (CoD1 and CoD2 keep their placed models so; the copy would name
        // "xmodel/<name>", no asset), a script_model whose model no file of the export holds (no
        // such xmodel in BO3: the compiler refuses it, and one without a model too). A
        // script_origin as a script_struct: the point for scripts, which takes none of the
        // game's limited entities.
        bool Admit(Entity& E, const MapScene& Scene, RadiantStats& Stats) const override
        {
            if (VehicleAsModel(E, Scene)) Stats.VehiclesAsModels++;
            const auto Class = E.find("classname");
            const std::string C = Class == E.end() ? std::string() : Class->second;
            // another game's breakable glass names a glass type BO3 does not have ("glass_dec_glass02":
            // the linker warns "is not a valid glass"), and the level then fails to load
            const bool OtherGlass = C == "glass" && Scene.Game != "bo3";
            // a multiplayer mode's own (script_gameobjectname: its bomb zones, HQs, the cover BO1's
            // mp_nuked adds across doorways), which that game's scripts delete in every other
            // mode: kept in a zombies level, its collision stands as invisible walls
            // a destructible already placed as a model (Black Ops II's): BO3 has not its definition
            if (Scene.Game != "bo3" && E.count("destructibledef") && Placed(E, Scene, "destructible_"))
            {
                Stats.EntitiesLeftOut++;
                return false;
            }
            if (LeftOut(C) || OtherGlass || C == "misc_model" || E.count("weaponinfo") || E.count("script_gameobjectname"))
            {
                Stats.EntitiesLeftOut++;
                return false;
            }
            if (const auto M = E.find("model"); M != E.end() && !M->second.empty() && M->second[0] != '*' && M->second[0] != '?' && M->second[0] != '!' &&
                                                !Scene.Models.count(M->second) && !Stock(M->second, "xmodel.gdf"))
            {
                Stats.ModelsLeftOut++;
                if (C == "script_model")
                {
                    Stats.EntitiesLeftOut++;
                    return false;
                }
                E.erase(M);
            }
            if (C == "script_origin")
            {
                E["classname"] = "script_struct";
                Stats.OriginsAsStructs++;
            }
            // an effect the tree does not have (Zombies Chronicles' DLC effects: the linker's "Effect
            // ... not found", one per placement): left out, it would not play. The colour grading of
            // a post-process box (its .lvi) likewise: its use turned off ("could not open
            // 'grades/<name>.lvi'"), the box's other settings kept. Judged only in a tree holding
            // such files at all.
            if (const auto Fx = E.find("fxdef"); C == "fx" && Fx != E.end() && !Fx->second.empty() && Judges("fx") && !Holds("fx", Fx->second, ".efx"))
            {
                Stats.EffectsMissing++;
                Stats.EntitiesLeftOut++;
                return false;
            }
            if (C == "pbg_box" && Judges("grades"))
                for (const auto& [Lvi, Use] : { std::pair<const char*, const char*>{ "color_lvi", "USE_COLOR" }, { "bloom_lvi", "USE_BLOOM" } })
                    if (const auto L = E.find(Lvi); L != E.end() && !L->second.empty() && E[Use] != "0" && !Holds("grades", L->second, ".lvi"))
                    {
                        E[Use] = "0";
                        Stats.GradesMissing++;
                    }
            return true;
        }

    private:
        std::string Map, Prefix;
        std::unordered_map<std::string, std::string> Own;   // the tree's own assets (a map of BO3's): name -> GDF
        std::string Tree;                                   // the mod tools tree, "" none

        // Whether the tree has share/raw/<Folder>/ to judge by (a tree without it: nothing judged)
        bool Judges(const char* Folder) const
        {
            std::error_code Ec;
            return !Tree.empty() && std::filesystem::is_directory(std::filesystem::path(Tree) / "share" / "raw" / Folder, Ec);
        }
        // Whether the tree holds share/raw/<Folder>/<Name><Ext> (an effect, a colour grading)
        bool Holds(const char* Folder, const std::string& Name, const char* Ext) const
        {
            std::error_code Ec;
            return std::filesystem::is_regular_file(std::filesystem::path(Tree) / "share" / "raw" / Folder / (Name + Ext), Ec);
        }

        // Whether a placement stands where E does: of its model, or by the start of its name when given
        static bool Placed(const Entity& E, const MapScene& Scene, const char* Named = nullptr)
        {
            const auto M = E.find("model");
            if (M == E.end()) return false;
            float Origin[3] = { 0, 0, 0 };
            EntityFloats(E, "origin", Origin, 3);
            for (const auto* List : { &Scene.StaticInstances, &Scene.DynamicInstances })
                for (const Instance& I : *List)
                    if ((Named ? Starts(I.Name, Named) : I.Model == M->second) && std::fabs(I.Origin[0] - Origin[0]) < 1.0f &&
                        std::fabs(I.Origin[1] - Origin[1]) < 1.0f && std::fabs(I.Origin[2] - Origin[2]) < 1.0f)
                        return true;
            return false;
        }

        // A vehicle (script_vehicle*) whose model the export holds, as a script_model of that model
        // where it stands: BO3 has none of the source's vehicle types (the linker refuses them), and
        // left out it went missing from the port (BO2 zm_transit's bus). Not when a placement already
        // stands for it (the IW readers place their vehicles' models): that one draws it. Its keys
        // but the placement's and its names left out (a vehicle's spawnflags mean other things on a
        // script_model). Whether E was turned.
        bool VehicleAsModel(Entity& E, const MapScene& Scene) const
        {
            const auto Class = E.find("classname");
            if (Class == E.end() || !Starts(Class->second, "script_vehicle")) return false;
            const auto M = E.find("model");
            if (M == E.end() || M->second.empty() || M->second[0] == '*' || M->second[0] == '?') return false;
            if (!Scene.Models.count(M->second) && !Stock(M->second, "xmodel.gdf")) return false;
            if (Placed(E, Scene)) return false;
            Entity Kept;
            for (const char* Key : { "origin", "angles", "model", "modelscale", "targetname", "script_noteworthy" })
                if (const auto K = E.find(Key); K != E.end()) Kept[Key] = K->second;
            Kept["classname"] = "script_model";
            E = std::move(Kept);
            return true;
        }

        // What a level Black Ops III builds has no use for, of an older game's entities: its AI
        // spawners and vehicles (BO3 has no such aitype or vehicle; the linker refuses them), path
        // and cover nodes (BO3's AI walk the navmesh its compiler makes), weapons lying about and
        // turrets (the source game's weapons; any entity with a "weaponinfo", CoD2's misc_mg42 too),
        // the multiplayer helicopters' ceiling (a zombies level crashes spawning heli_height_lock:
        // strtol on a null key, BO1's mp_firingrange), the old compilers' visibility hint boxes
        // (occlusion_override: no game reads it; BO3's cod2map takes its caulk brushes for Umbra
        // occluders, five boxes over BO1's mp_nuked's yards hid the hedges, fences and lamp posts
        // standing in or behind them as the player moved)
        static bool LeftOut(const std::string& Class)
        {
            for (const char* Start : { "actor_", "script_vehicle", "info_vehicle_node", "node_", "weapon_", "misc_turret", "misc_mg42",
                                       "heli_height_lock", "occlusion_override" })
                if (Starts(Class, Start)) return true;
            return false;
        }
    };
}

std::string IRadiantTarget::MaterialName(const std::string& Material) const
{
    return Stock(Material, "material.gdf") ? Material : MaterialGdt::PrefixedName(NamePrefix(), Material);
}

std::unique_ptr<IRadiantTarget> PlainTarget(const std::string& Stem)
{
    return std::make_unique<Plain>(Stem);
}

std::unique_ptr<IRadiantTarget> Bo3ModToolsTarget(const std::string& Game, const std::string& Stem,
                                                  std::unordered_map<std::string, std::string> Stock, const std::string& Tree)
{
    return std::make_unique<Bo3ModTools>(Game, Stem, std::move(Stock), Tree);
}

std::unordered_map<std::string, std::string> Bo3StockAssets(const MapScene& Scene, const std::string& Tree)
{
    if (Tree.empty() || Scene.Game != "bo3") return {};
    return ModToolsTree::DefinedTypes(Tree, std::filesystem::path(), true);
}

std::string Bo3ToolName(const std::string& Material)
{
    static const std::set<std::string> Bo3 = {
        "caulk", "clip", "clip_full", "clip_player", "clip_ai", "clip_missile", "clip_weapon", "clip_vehicle", "clip_physics",
        "clip_nosight", "clip_player_vehicle", "clip_player_playervehicle", "clip_playervehicle_only", "clip_stairs", "clip_utility", "clip_carver",
        "clip_navmesh_carver", "clip_navvolume_carver", "clip_ai_wallrun", "clip_ai_wallrun_nomesh", "clip_weap_glass",
        "clip_weapon_noimpact", "clip_missile_no_player", "clip_out_of_bounds", "clip_water_shallow", "clip_slick", "sky", "hint", "portal",
        "portal_nodraw", "nodraw_notsolid", "mantle_on", "mantle_over", "nosight_noclip", "trigger", "volume" };
    // the older games' names: a name, or a name's start (Whole false), and BO3's. CoD4: sky_<map>
    // the sky, clip_weap clip_weapon, clip_nosight_<surface> clip_nosight, clip_<surface> clip
    // (the surface being only the impact sound).
    struct Rule
    {
        const char* Source;
        bool Whole;
        const char* Bo3;
    };
    static const Rule Rules[] = {
        { "sky", false, "sky" },
        { "clip_weap", true, "clip_weapon" },
        { "clip_nosight_", false, "clip_nosight" },
        { "clip_foliage", true, "clip" }, { "clip_snow", true, "clip" }, { "clip_water", true, "clip" },
        { "clip_metal", true, "clip" }, { "clip_wood", true, "clip" }, { "clip_rock", true, "clip" },
        { "clip_dirt", true, "clip" }, { "clip_grass", true, "clip" }, { "clip_glass", true, "clip" },
        { "clip_concrete", true, "clip" },
    };
    if (Bo3.count(Material)) return Material;
    for (const Rule& R : Rules)
        if (R.Whole ? Material == R.Source : Starts(Material, R.Source)) return R.Bo3;
    return std::string();
}
}
