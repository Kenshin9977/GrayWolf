#pragma once

// Black Ops III's baked lighting (no lightmaps): the world is lit by probe volumes, three 3D BC6H
// textures (an atlas of every reflection probe's volume) read as an ambient cube, times the
// reflection probe's cube at mip 6, times its exposure (the deferred lighting pixel shader's
// formula). Read from the GfxWorld's first lighting volume, one of its four states (state 0 by
// default; most maps have only that one, zm_factory a second), and the zone's packages; with the
// state's exposure data (its EV limits, each probe's exposure) and the map's volume_exposure
// entities. See graywolf-tools/docs/games/T7/baked-lighting.md.

#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class XPAKCache;

namespace Bo3BakedLight
{
    // The lighting of the GfxWorld at World in the relocated zone Img (Off: an address to its
    // position), its volumes read on Load from Packages (the zone's, ZoneStem its file stem), state
    // 0 selected (BakedLight::Select). MapEnts: the map's entity string (its volume_exposure
    // entities). Null when the world names none (no probe volume).
    std::shared_ptr<Maps::BakedLight> Read(ByteView Img, int64_t World, const std::function<int64_t(uint64_t)>& Off,
                                           std::shared_ptr<XPAKCache> Packages, const std::string& ZoneStem,
                                           const std::string& MapEnts);

    // The level's sun as its first lighting volume holds it for a lighting state (the SSI the map runs, the runtime
    // override when it has one): Sky.Sun (toward the sun) and Sky.SunColor (linear, its hue).
    // False, Sky untouched, when the world has no volume or its sun is off (no intensity).
    bool Sun(ByteView Img, int64_t World, const std::function<int64_t(uint64_t)>& Off, int State, Maps::Sky& Sky);
}
