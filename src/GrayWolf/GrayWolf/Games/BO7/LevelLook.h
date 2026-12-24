#pragma once

// A Black Ops 7 map's light and post as its zones store them (MapScene::Look): its vision file (a visionset asset) with
// the exe's defaults for what it does not say, its lightstate's sun, its colour table (gradingclut), its reflection
// probes (Games/Common/IwProbes.h), its fog volumes and wind. Facts: graywolf-tools docs/games/BO7/maps.md.

#include "Games/Common/IwProbes.h"
#include "MapScene.h"

#include <functional>
#include <string>
#include <vector>

namespace BO7Look
{
    struct Asset
    {
        std::string Type;
        uint64_t Address = 0;
    };
    struct Source
    {
        std::vector<std::string> Names;    // the map's, the first its zone's
        std::vector<Asset> Assets;         // the Types of the map's zones, the map's own zone first
        IwProbes::Locate At;
        IwProbes::Object Fetch;            // empty: no install, no probe image
        uint64_t World = 0;                // GfxWorld
        std::vector<uint64_t> ProbeZones;  // each transient zone's probe record
    };
    bool Wanted(const std::string& Type);

    using Counters = std::function<size_t&(const std::string&)>;

    // Scene.Vision: the map's own vision file, else (its scripts may set one) the first the zone holds, else none; the
    // exposure values it does not say are the exe's, as the game fills them. Look.Exposure: them, whichever
    void Vision(Maps::MapScene& Scene, const Source& In, const Counters& Count);
    // The rest of Scene.Look
    void Read(Maps::MapScene& Scene, const Source& In, const Counters& Count);
}
