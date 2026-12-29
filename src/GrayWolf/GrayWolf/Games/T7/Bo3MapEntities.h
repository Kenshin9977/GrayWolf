#pragma once

// What a Black Ops III map's Radiant source held and its compiler moved out of the entity string, read back from the
// zone for a Radiant .map (Maps::MapSource): lights with every key of their record, exploders, reflection probes with
// their blend volumes, volume decals, the volumes' brushes, the static models' posed bones and siege anims. Offsets,
// checked against Treyarch's own zm_giant.map: graywolf-tools docs/games/T7.

#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Bo3MapEntities
{
    struct Source
    {
        ByteView Img;
        std::function<int64_t(int64_t Field)> Follow;        // the position the pointer field at Field names, -1 none
        std::function<std::string(int64_t Field)> Material;  // the name of the material the pointer field at Field names
        const std::vector<std::string>* Strings = nullptr;   // the zone's script strings, by slot (bones' names)
    };

    // World, Com, Clip: the positions of the zone's GfxWorld, ComWorld and clipMap (-1: none)
    std::shared_ptr<const Maps::MapSource> Read(const Source& Src, int64_t World, int64_t Com, int64_t Clip, const std::string& MapEnts);
}
