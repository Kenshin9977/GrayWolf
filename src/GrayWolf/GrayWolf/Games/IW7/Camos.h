#pragma once

#include "ByteView.h"
#include "DiskGame.h"
#include "Games/IW/IwCamoBook.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// Infinite Warfare's weapon camos: materials named camo_NN (techsets_global_mp, 133), each the second layer of the
// weapons' own "..._camo" materials. A weapon wears one on its "..._camo" model: its material's "...Map1" images give
// way to the camo's. What moves them is the game's: a scriptable (common_core_mp's, its parts named after the camos)
// whose states set the cell of the camo's sheet and how much light it gives.
namespace IW7Camos
{
    using Json = IwCamoLook::Json;

    bool IsCamo(const std::string& Material);   // camo_NN
    bool Takes(const std::string& Model);       // a weapon's or an attachment's "..._camo" model

    // What the install's tables say of its camos, by name
    struct Facts
    {
        std::map<std::string, Json> Rows;     // mp/camotable.csv's: "item", "columns", "rows"
        std::map<std::string, Json> Moves;    // the scriptable's: "frame", "light", each {"period", "keys": [[seconds, value]..]}
        std::map<std::string, size_t> Counts;
    };
    // read the first time from the zones of Folder (common_core_mp) and of its language's (code_post_gfx)
    const Facts& Read(const std::string& Folder);

    Json Describe(const XMaterial_t& Camo, const Facts& F);
    // its display name's key, for the install index
    void Asks(const std::string& Camo, std::vector<DiskGame::IDiskZone::LabelAsk>& Out);

    // How a weapon's material lays the camo, as a text: "tile tile scroll scroll angle rate centre centre emission";
    // "" when it takes none (IWMaterialBooks::Layout::Note)
    std::string Places(const ByteView& Zone, int64_t Material, const std::function<int64_t(int64_t Field)>& At);
    IwCamoBook::Maker Wears(std::function<std::string(const std::string& Material)> Places);
}
