#pragma once

#include "CamoDescription.h"

#include <nlohmann/json.hpp>

#include <memory>
#include <string>
#include <vector>

// A camo of Black Ops 7's engine and its neighbours on a model (Materials::ICamo), from what the camo kind
// writes of it (IwCamoLayers::Describe): its layers stacked in the surface of each material that takes camos,
// moved by its tracks. How a layer is laid: Black Ops 7's weapon shaders (IwCamoLayers.h).
namespace IwCamoLook
{
    using Json = nlohmann::ordered_json;

    // Where a weapon's material says it takes a camo, by slot semantic: the red of Cover + Step (k - 1) is how much of
    // the material's layer k the camo covers (measured on weapons of Black Ops 6 and 7 and Modern Warfare 4: the layers' masks complete each
    // other); Worn's red, the material's own mask, what some camo layers are kept to (not traced to the shader: by
    // what it shows, white where a finish goes, black on grips and inner parts)
    struct Slots
    {
        uint32_t Cover = 0x61, Step = 16, Worn = 0x0a;
        int Layers = 2;
        // the layers' flags from 0x4000 on one bit further (Modern Warfare 4, whose 0x4000 is its own: the edge glow
        // by the layers' normals, taken here by the base's)
        bool FlagsMoved = false;
    };

    class Wear final : public Materials::ICamo
    {
    public:
        // Camo: its JSON; Display: its display name ("" none)
        Wear(std::shared_ptr<const Json> Camo, std::string Display, const Slots& S) : Camo(std::move(Camo)), Display(std::move(Display)), Where(S) {}
        // one a layer of the camo, its images by their use; their pixels wherever the install holds them
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const override;
        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model,
                                                     const std::vector<Materials::Source>& Camo) const override;

    private:
        std::shared_ptr<const Json> Camo;
        std::string Display;
        Slots Where;
    };
}
