#pragma once

#include <memory>
#include <vector>

#include "../../MapScene.h"
#include "IwBsp.h"

namespace IW12
{
// The light of Call of Duty 2's placed models: the level's light grid and, where a point of it sees
// the sun, the sun (toward it, its colour in display values). Null without a grid
std::shared_ptr<Maps::BakedLight> GridModelLight(const BspFile& Bsp, const float SunDir[3], const float Sun[3]);

// Call of Duty's: its lights (lump 30) where the world does not hide them, over the level's least light
// (display values); Sky is the part of the sun the bake gives to the open sky. Null without lights
std::shared_ptr<Maps::BakedLight> LumpModelLight(const BspFile& Bsp, const float Ambient[3], const float Sky[3]);
}
