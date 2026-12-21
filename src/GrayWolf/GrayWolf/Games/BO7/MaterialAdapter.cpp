#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "MaterialDescription.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "Games/IW/IwTerrain.h"

// Black Ops 7 materials: a slot's semantic is a byte. The global slots are below 0x47 (TechsetFormat);
// the layers' slots from 0x47, 16 per layer (colour 0x47, 0x57, 0x67...: the layered materials of the
// M15's parts and viewhands). Slot 0 the colour (sRGB), slot 1 the "nog" as Black Ops 6's (gloss in r,
// the normal octahedral in g and a, occlusion in b: its fill-in for an empty slot is (0, 127, 255, 128)).
// Slot 3 of a layer (0x4a) the opacity map, as Black Ops 6's (the leaves' and needles' of a map; its
// fill-in $white); the alpha mode from the sort key (Games/IW/IwMaterialAlpha.h), never the colour
// map's alpha. Only the first layer is described: 0x61 and 0x71 say where a weapon takes its camo's
// layers (Games/IW/IwCamoLook.h), what the others' slots do is not established. The terrain's material layers
// added (Games/IW/IwTerrain).
namespace
{
    constexpr uint32_t Color = 0x47, Nog = 0x48, OpacityMap = 0x4a;

    using Materials::Role;
    class BlackOps7Materials final : public Materials::SemanticAdapter
    {
    public:
        // a material without these slots (no semantics, a map's): the names and the readers' hints
        BlackOps7Materials()
            : SemanticAdapter("bo7", {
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
    const BlackOps7Materials Adapter;
    const Materials::AdapterRegistration Registered("BO7", Adapter);
}
