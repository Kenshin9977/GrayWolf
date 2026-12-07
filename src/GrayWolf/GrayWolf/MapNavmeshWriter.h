#pragma once

// A level's AI navigation (MapScene::Navigation: Black Ops 4's Havok navmesh and nav volumes) as
// JSON, for tools working on where the AI can go (top-down plans, zone maps):
// <map>_navmesh.json beside the .glb with map_navmesh on. Format "graywolf-navmesh", described in
// doc/maps.md. The Havok tagfiles are read by their own type information (HavokTagfile.h).

#include "MapScene.h"

#include <map>
#include <string>

namespace Maps
{
    // Counters: what was written (faces, edges, volumes...)
    bool WriteNavmeshJson(const MapScene& Scene, const std::string& Path, std::map<std::string, size_t>& Counters, std::string& Error);
}
