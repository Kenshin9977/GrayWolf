#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwLayerRow.h"
#include "MaterialDescription.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "Games/IW/IwTerrain.h"

// Black Ops 7 materials: a slot's semantic is a byte. The global slots are below 0x47 (TechsetFormat);
// the layers' slots from 0x47, 16 per layer (colour 0x47, 0x57, 0x67...: the layered materials of the
// M15's parts and viewhands). Slot 0 the colour (sRGB), slot 1 the "nog" as Black Ops 6's (gloss in r,
// the normal octahedral in g and a, occlusion in b: its fill-in for an empty slot is (0, 127, 255, 128)).
// Slot 3 of a layer (0x4a) the opacity map, as Black Ops 6's (the leaves' and needles' of a map; its
// fill-in $white); the alpha mode from the sort key (Games/IW/IwMaterialAlpha.h), never the colour
// map's alpha; 4 of a layer its reveal map, 5 its paint's mask, 10 its own cover (0x51, 0x61, 0x71: also where a weapon
// takes its camo's layers, Games/IW/IwCamoLook.h). The description's own fields hold the first layer, its stack
// every one. The terrain's material layers added (Games/IW/IwTerrain).
namespace
{
    constexpr uint32_t Color = 0x47, Nog = 0x48, Emissive = 0x49, OpacityMap = 0x4a;

    // every layer's slots, 16 apart, and its record (Games/IW/IwLayerRow.h)
    constexpr IwLayerStack::Table Stack{ .Color = Color, .Nog = Nog, .Opacity = OpacityMap, .Reveal = 0x4b, .PaintMask = 0x4c, .OwnMask = 0x51, .MaxLayers = 4, .Stride = 16, .OwnUvs = true,
                                         .Read = &IwLayerRow::Reader<IwLayerRow::BlackOps7> };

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
                  { Emissive, Role::Emissive },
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
            if (BySemantic) IwLayerRow::Describe(M, D, Stack, IwLayerRow::BlackOps7);
            if (D.Stack.Layers.empty()) D.Emissive = {};   // (its flag and colour are the record's)
        }
    };
    const BlackOps7Materials Adapter;
    const Materials::AdapterRegistration Registered("BO7", Adapter);
}
