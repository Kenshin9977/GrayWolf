#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "MaterialDescription.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "Games/IW/IwTerrain.h"

// Modern Warfare 4 materials: Black Ops 7's material struct (0x78, the same {semantic, image} slots),
// described as Black Ops 7's (Games/BO7/MaterialAdapter.cpp): the first layer's colour 0x47 (sRGB)
// and "nog" 0x48 (gloss r, the normal octahedral in g and a, occlusion b), its opacity map 0x4a, the alpha mode
// from the sort key, the terrain's material layers (Games/IW/IwTerrain), an opaque colour's alpha as
// its reflectance (IwMaterialAlpha::ColourReflectance; ww_global's colour alphas: a basketball's
// 4..11/255, the dielectric band, a gold nugget's 255 on gold rgb). Not yet checked against Modern
// Warfare 4's shaders.
namespace
{
    constexpr uint32_t Color = 0x47, Nog = 0x48, OpacityMap = 0x4a;

    using Materials::Role;
    class ModernWarfare4Materials final : public Materials::SemanticAdapter
    {
    public:
        ModernWarfare4Materials()
            : SemanticAdapter("mw4", {
                  { Color, Role::Albedo },
                  { Nog, Role::Normal },
                  { Nog, Role::Gloss, 0 },
                  { Nog, Role::Occlusion, 2 },
              }, Unmatched::Names) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool BySemantic) const override
        {
            if (BySemantic && !D.Normal.Empty()) D.NormalEnc = Materials::NormalEncoding::Oct;
            IwMaterialAlpha::Apply(M, M.BySemantic(OpacityMap), D);
            IwTerrain::DescribeLayers(M, D);
            if (BySemantic) IwMaterialAlpha::ColourReflectance(D);
            // a map's composite: layer k's colour 0x47 + 16 k and nog 0x48 + 16 k (Games/IW/IwBlendLayers.h)
            if (BySemantic) IwBlendLayers::Describe(M, D, [&](uint32_t K, bool N) { return M.BySemantic((N ? Nog : Color) + 16 * K); });
        }
    };
    const ModernWarfare4Materials Adapter;
    const Materials::AdapterRegistration Registered("MW4", Adapter);
    const Materials::AdapterRegistration RegisteredCampaign("MW4SP", Adapter);   // the campaign's: the same material struct
}
