#pragma once

#include "CamoDescription.h"
#include "Games/Treyarch/TreyarchCamos.h"
#include "Games/T8/Bo4Camos.h"

#include <functional>

struct XMaterial_t;

// A Black Ops 4 camo on a model (Materials::ICamo): the weapon_camo channels covering the model's
// materials, each camo material's look read through its technique set's row (CamoShaders.inc).
namespace Bo4Camos
{
    // What the camo material M (its images named as the files) looks like and how it moves, into Out: all
    // but its place on the base. False when no row describes its technique set (Out.Unread says so). Camo: the
    // camo's number, its lights as its first stage shows them (CamoStages.inc); null: every light whole
    bool DescribeLook(const Materials::Source& M, Materials::CamoMaterial& Out, const uint32_t* Camo = nullptr);
    // what a list of camos says of the camo material M (Treyarch::ICamoZone::Look), as Wear describes it
    Treyarch::CamoPart::Look Listed(const Treyarch::CamoPart::Material& M, uint32_t Camo);

    // the diamonds and crystals of a weapon's view model hang from bones named as their camo
    constexpr const char* PieceBones = "tag_camo_";
    // A weapon without a camo: those pieces shown by none
    class Bare final : public Materials::ICamo
    {
    public:
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>&) const override;
        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model, const std::vector<Materials::Source>&) const override;
    };

    class Wear final : public Materials::ICamo
    {
    public:
        // Sets: the camo's CamoMaterials over every weapon_camo; the one covering the most of a model's
        // materials dresses it. Material reads a camo material at its address
        Wear(uint32_t Number, std::string Name, std::string Display, std::vector<std::vector<Channel>> Sets, std::function<XMaterial_t(uint64_t)> Material);
        std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const override;
        std::shared_ptr<Materials::CamoSet> Describe(const std::vector<Materials::Source>& Model,
                                                     const std::vector<Materials::Source>& Camo) const override;

    private:
        // the channel dressing each of Bases (by its index), in their order
        std::vector<std::pair<size_t, const Channel*>> Dressed(const std::vector<std::string>& Bases) const;

        uint32_t Number;
        std::string Name, Display;
        std::vector<std::vector<Channel>> Sets;
        std::function<XMaterial_t(uint64_t)> Material;
    };
}
