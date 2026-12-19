#pragma once

// A game's material description (MaterialDescription.h) as Cast's material slots, so a .cast file
// names every texture the game's adapter found, not only a colour, normal and specular map.

#include "MaterialDescription.h"

#include <vector>

struct CastMaterialSlots;
class Cast;

namespace Materials
{
    // Slots as Cast's importers wire them: a slot's whole image is what the slot means (Cast's
    // Blender add-on reads Color only). A packed channel, a reflectance, a normal without its z:
    // extra0, extra1... with the maps Cast has no slot for. In a CastSplitScope, a packed
    // image's role names its MaterialSplit file. Detail: graywolf-tools docs material-description.
    CastMaterialSlots CastSlots(const Description& D);
    std::vector<CastMaterialSlots> CastSlots(const std::vector<Description>& Materials);

    // While one is alive with On, CastSlots names the split files (an export run that splits)
    class CastSplitScope
    {
    public:
        explicit CastSplitScope(bool On);
        ~CastSplitScope();
        CastSplitScope(const CastSplitScope&) = delete;
        CastSplitScope& operator=(const CastSplitScope&) = delete;
    private:
        bool On;
    };
}
