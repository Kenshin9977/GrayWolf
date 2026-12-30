#pragma once

// A modern IW zone's own asset list (XAssetList, the decompressed zone's first bytes): its assets'
// types, read without the walk (IDiskGame::HeadCounts). The list names each asset by its type and an
// inline marker only, no name: it says how many assets of a type the zone holds, not which.

#include "DiskGame.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace IwHeadList
{
    // The zone at Path decompressed (its update patch applied, as the walk reads it) and its list read
    // with Profile's zone format: the count of each kind of Types (the profile's type name each kind's
    // assets come from), 0 for one it holds none of. False when it does not decompress or parse.
    bool Counts(const char* Profile, const std::string& Path, const std::vector<std::pair<DiskGame::Kind, const char*>>& Types,
                std::map<DiskGame::Kind, size_t>& Out);
    // The types of the side kinds and the listed models in these games' profiles (camo, movie, xmodel,
    // sndasset, and Effect the game's effects')
    std::vector<std::pair<DiskGame::Kind, const char*>> SideTypes(const char* Effect);
}
