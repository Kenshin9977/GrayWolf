#include "stdafx.h"

#include "MaterialDescription.h"

// Modern Warfare 2 Campaign Remastered materials (MaterialDescription.h): MWR's engine, its
// semantics as MWR's (colour, normal, the specular map with the gloss in alpha, the occlusion map),
// the gloss range as MWR's.
namespace
{
    std::vector<Materials::SemanticRole> Table()
    {
        std::vector<Materials::SemanticRole> R = Materials::SpecularGlossTable();
        R.push_back({ 0x6001F931, Materials::Role::Occlusion, 0 });
        return R;
    }
    class CampaignRemasteredMaterials final : public Materials::SemanticAdapter
    {
    public:
        CampaignRemasteredMaterials() : SemanticAdapter("mw2cr", Table()) {}
    protected:
        void Refine(const Materials::Source&, Materials::Description& D, bool) const override
        {
            if (!D.Roughness.Empty() && D.Roughness.Invert) D.GlossRange[0] = 0.0f, D.GlossRange[1] = 16.0f;
        }
    };
    const CampaignRemasteredMaterials Adapter;
    const Materials::AdapterRegistration Registered("H2", Adapter);
}
