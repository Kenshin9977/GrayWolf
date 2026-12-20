#pragma once

// World at War's fog and vision set, from a map's art script (maps/createart/<map>_art.gsc, or
// maps/mp/createart/) and vision/<name>.vision.

#include "MapScene.h"

#include <functional>
#include <string>

namespace WawLook
{
    // Scene's fog and film: Rawfile gives a rawfile's text ("" when absent)
    void Read(Maps::MapScene& Scene, const std::function<std::string(const std::string&)>& Rawfile);
}
