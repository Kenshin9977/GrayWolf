#pragma once

#include "CamoDescription.h"
#include "Games/Treyarch/TreyarchCamos.h"

#include <functional>

struct XMaterial_t;

// A Black Ops Cold War camo on a model (Materials::ICamo): the records of the weaponcamo families over the
// model's materials, each camo material's look read by the names its technique set's shader gives its constants
// (CamoShaders.inc).
namespace ColdWarCamos
{
    // a weaponcamo record: the camo material over one base material of a weapon
    struct Channel
    {
        std::string Base, Mask;         // the base material as the model names it; the mask's image, "" the base's own
        uint64_t MaterialAddress = 0, MaskAddress = 0;
        float Translation[2]{}, Scale[2]{}, Rotation = 0, NormalBlend = 0, GlossBlend = 0;
    };

    // What the camo material M (its images named as the files) looks like and how it moves, into Out: all but
    // its place on the base. False when no row describes its technique set (Out.Unread says so)
    bool DescribeLook(const Materials::Source& M, Materials::CamoMaterial& Out);
    // what a list of camos says of the camo material M (Treyarch::ICamoZone::Look), as Wear describes it
    Treyarch::CamoPart::Look Listed(const Treyarch::CamoPart::Material& M);

    // whether this semantic is one of a camo's light maps
    bool IsLightMap(uint32_t Semantic);

    class Wear final : public Materials::ICamo
    {
    public:
        // Sets: the camo's records, one set per weapon family; the one covering the most of a model's materials
        // dresses it. Material reads a camo material at its address; Opaque: the image of this semantic there has no
        // transparent pixel
        Wear(std::string Name, std::string Display, std::vector<std::vector<Channel>> Sets, std::function<XMaterial_t(uint64_t)> Material,
             std::function<bool(uint64_t Material, uint32_t Semantic)> Opaque);
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const override;
        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model,
                                                     const std::vector<Materials::Source>& Camo) const override;

    private:
        // the record dressing each of Bases (by its index), in their order
        std::vector<std::pair<size_t, const Channel*>> Dressed(const std::vector<std::string>& Bases) const;

        std::string Name, Display;
        std::vector<std::vector<Channel>> Sets;
        std::function<XMaterial_t(uint64_t)> Material;
        std::function<bool(uint64_t, uint32_t)> Opaque;
    };
}
