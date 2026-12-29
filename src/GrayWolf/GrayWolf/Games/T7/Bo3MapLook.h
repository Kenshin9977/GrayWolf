#pragma once

// What a Black Ops III map stores of its light and post, for <map>_look.json (Maps::Look) and the fog the import script
// draws: its GfxWorld's lighting states (the Mod Tools' SSI records), fog volumes (FSI records, their banks), lit fog
// volumes and colour table, and the entities that name them. Offsets and formulas: graywolf-tools docs/games/T7.

#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Bo3MapLook
{
    struct Source
    {
        ByteView Img;
        std::function<int64_t(int64_t Field)> Follow;   // the position the pointer field at Field names, -1 none
        // the texels of the colour table of the material the pointer field at Field names (RGB10A2, rows from the top),
        // with its material's and image's names; false when they are not in reach
        std::function<bool(int64_t Field, std::string& Material, std::string& Image, uint32_t& Width, uint32_t& Height, std::vector<uint32_t>& Texels)> Table;
    };

    // The Mod Tools' GDT entries of the fogs (fog.gdf, their colours sRGB) and suns (ssi.gdf) the entities' volumes name, from
    // the values the zone keeps of them: what an unticked box hid is not kept, and is the tools' default
    std::vector<Maps::MapSource::Asset> GdtEntries(ByteView Img, const std::function<int64_t(int64_t Field)>& Follow, int64_t World,
                                                   const std::vector<std::map<std::string, std::string>>& Ents);

    // Scene.Look (all but the probes) and Scene.Fog for lighting state State of the GfxWorld at World. Scene has its
    // entities and placed models. Images: the colour table's texels too.
    void Read(const Source& Src, int64_t World, int State, Maps::MapScene& Scene, bool Images);
}
