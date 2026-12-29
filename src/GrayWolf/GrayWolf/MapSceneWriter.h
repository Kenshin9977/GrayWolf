#pragma once

// Port: a MapScene written in one format. The map exporter (Maps::WriteMapFiles) asks each
// enabled writer in turn - the .glb always, the Cast scene with map_cast, the Radiant source with
// map_radiant, the lights as JSON always - with one failure and counter handling; another format is
// one more implementation of this.

#include "MapScene.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Materials { class IAdapter; }

namespace Maps
{
    struct SceneWriteResult
    {
        std::vector<std::pair<std::string, size_t>> Counters;   // report counters, by name
        // work deferred until the run's dependencies are written (the .glb's auto alpha): it adds
        // its result to the counter LaterCounter
        std::function<size_t()> Later;
        std::string LaterCounter;
        // the same, for work that measures several things: it adds them to the counters it is given
        std::function<void(std::map<std::string, size_t>& Counters)> LaterCounters;
        std::string LaterWhat;   // what the work later does, for the progress and the log ("" : "once the dependencies are written")
        // written, but past what the target's tools take (DiskGame::Totals::Warnings)
        std::vector<std::string> Warnings;
    };

    // What a writer tells of its work as it goes: a stage ("texturing brushes"), Done of Count (0
    // of 0: no count), from the writer's own thread. False once the run is cancelled: the writer
    // stops there and fails ("cancelled"). Unset: nothing told, never cancelled.
    using WriteProgress = std::function<bool(const std::string& Stage, size_t Done, size_t Count)>;
    inline bool Tell(const WriteProgress& Progress, const std::string& Stage, size_t Done = 0, size_t Count = 0)
    {
        return !Progress || Progress(Stage, Done, Count);
    }

    class ISceneWriter
    {
    public:
        virtual ~ISceneWriter() = default;
        virtual const char* Extension() const = 0;   // ".glb"
        virtual bool Write(const MapScene& Scene, const std::string& Path, const Materials::IAdapter& Adapter,
                           SceneWriteResult& Result, std::string& Error, const WriteProgress& Progress) const = 0;
    };

    const ISceneWriter& GlbWriter();    // MapGlbWriter.cpp: the Blender scene, with its import script
    const ISceneWriter& CastWriter();   // MapCastWriter.cpp: the Cast scene (Maya, the Cast plugins)
    // MapRadiantWriter.cpp: the Radiant source (the mod tools); Materials: with the material GDT
    // entries of its models' materials (the material_gdt setting); Tree: written into a Black Ops III
    // Mod Tools tree (the mod_tools setting, ModToolsTree.h), "" beside the map; Patches: the drawn
    // world as a patch per triangle rather than models (the map_surfaces setting); Game: the source
    // game's id; Props: the placements kept (the map_props setting: "all", "no_foliage", "large"); Fit:
    // the fitting of a mod tools level to BO3's tools' limits (the map_fit setting: "fit", "strict", "off")
    std::unique_ptr<ISceneWriter> RadiantWriter(bool Materials, const std::string& Tree, bool Patches, const std::string& Game,
                                                const std::string& Props = "all", const std::string& Fit = "fit");
    // The material GDT of an earlier Radiant export of the map (the same Tree and Game; MapPath: <map>.map beside
    // which it went without Tree) written again from the scene's materials: its models and its materials' names and
    // decal layers are the earlier GDT's, no geometry is read. False: no earlier export, or it does not read (Error)
    bool RadiantMaterials(const MapScene& Scene, const std::string& MapPath, const std::string& Tree, const std::string& Game,
                          const Materials::IAdapter& Adapter, SceneWriteResult& Result, std::string& Error);
    const ISceneWriter& CollisionWriter();   // MapCollisionWriter.cpp: the clip map's collision as JSON
    const ISceneWriter& NavmeshWriter();     // MapNavmeshWriter.cpp: the AI navigation mesh as JSON
    const ISceneWriter& LightsWriter();      // MapLightsWriter.cpp: the primary lights as JSON (<map>_lights.json)
    const ISceneWriter& LookWriter();        // MapLookWriter.cpp: the light and post as the game stores them (<map>_look.json)
}
