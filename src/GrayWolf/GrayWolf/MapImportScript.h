#pragma once

// <map>_import.py, the Blender script written beside every map .glb: it reads the .glb itself
// (not through Blender's glTF importer) so that a model placed many times becomes one collection
// placed by Geometry Nodes instances (or collection instances, a setting in the script). Its body
// is tools/mapimport/map_import.py, embedded by tools/mapimport/embed.py; this fills its parameters.

#include <string>

namespace Maps
{
    struct ImportScriptParams
    {
        std::string Glb;         // the .glb's file name, beside the script
        std::string Materials;   // the materials sidecar's file name ("" when none)
        std::string Sky;         // the sky panorama (MapSky.h) relative to the script ("" when none)
        std::string SkyImage;    // the sky's image as the game keeps it: the background when Sky is not there
        bool SkyHidesModel = false;   // Sky is what the sky model draws (Black Ops): the model is hidden under it
        const float* Sun = nullptr;   // unit vector toward the sun, game space (null: unknown)
        bool Atmosphere = false;      // the sky is the game's atmosphere: a physical sky in Blender
        const float* SunColor = nullptr;   // the sun's hue, linear RGB (null: white)
    };

    std::string ImportScript(const ImportScriptParams& P);
}
