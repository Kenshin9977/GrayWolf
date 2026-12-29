#pragma once

// A Radiant .map's text against what Black Ops III's cod2map refuses (its messages and the constants
// beside them, read from cod2map64.exe: graywolf-tools/docs/bo3-modtools-limits.md), without compiling.

#include <string>
#include <unordered_set>
#include <vector>

namespace Maps
{
    struct MapCheck
    {
        enum class Level { Ok, Warning, Error };
        std::string Name;      // draw_surfaces, patch_collision_vertices...
        size_t Count = 0, Limit = 0;
        Level State = Level::Ok;
        std::string Message;   // the compiler's own, or what it does; empty: fine
        std::string Where;     // the first one's place in the text, when it is one thing's fault
    };
    std::vector<MapCheck> CheckMap(const std::string& MapText);
    // models_missing: the models the map places (misc_model, script_model, dyn_model) that the Mod
    // Tools do not have (Known: lower-case names, ModToolsTree::DefinedAssets and SharedModels). The
    // map compiles; the linker says each is missing and the level goes without it.
    MapCheck CheckModels(const std::string& MapText, const std::unordered_set<std::string>& Known);
}
