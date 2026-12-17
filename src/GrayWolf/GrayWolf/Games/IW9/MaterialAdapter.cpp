#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "MaterialDescription.h"

#include <filesystem>

// Modern Warfare II (2022) materials: a slot's semantic is a u32 numbered as Modern Warfare III's
// bytes (Games/MWIII/MaterialAdapter.cpp), one per layer: 0-3 colour, 4-7 "nog" (gloss r, the normal
// octahedral in g and a, occlusion b), 8-11 emissive, 12-15 opacity. Seen on mp_shipment_iw9's 416
// models (2026-12-16): 0 and 4 in nearly every material, 1 / 5 / 2 / 6 the further layers. Without
// these slots: the names and the readers' hints.
namespace
{
    constexpr uint32_t Color = 0, Nog = 4, Emissive = 8, OpacityMap = 12;

    // an engine placeholder ("$white"): no opacity
    bool Placeholder(const std::string& Path)
    {
        const std::string Stem = std::filesystem::path(Path).stem().string();
        return !Stem.empty() && Stem[0] == '$';
    }

    using Materials::Role;
    class ModernWarfare2Materials final : public Materials::SemanticAdapter
    {
    public:
        ModernWarfare2Materials()
            : SemanticAdapter("mwii", {
                  { Color, Role::Albedo },
                  { Nog, Role::Normal },
                  { Nog, Role::Gloss, 0 },
                  { Nog, Role::Occlusion, 2 },
                  { Emissive, Role::Emissive },
              }, Unmatched::Names) {}
    protected:
        // the colour's semantic is 0, also the one an image without a semantic has: a material
        // whose images all have 0 is read by its names
        std::vector<Materials::SemanticRole> TableFor(const Materials::Source& M) const override
        {
            for (const auto& I : M.Images)
                if (I.Semantic != 0) return SemanticAdapter::TableFor(M);
            return {};
        }
        void Refine(const Materials::Source& M, Materials::Description& D, bool BySemantic) const override
        {
            if (!D.Normal.Empty()) D.NormalEnc = Materials::NormalEncoding::Oct;
            if (!BySemantic) return;
            if (!D.Emissive.Empty() && Placeholder(D.Emissive.Path)) D.Emissive = {};
            const auto* Op = M.BySemantic(OpacityMap);
            if (Op && !Placeholder(Op->Path))
            {
                D.AlphaMap.Image = { Op->Path, 0, false };
                D.Alpha = Materials::AlphaMode::Cutout;
            }
            else
                D.Alpha = Materials::AlphaMode::Opaque;
            IwMaterialAlpha::ColourReflectance(D);
            // a map's composite: its layers' colour k and nog 4 + k (Games/IW/IwBlendLayers.h)
            IwBlendLayers::Describe(M, D, [&](uint32_t K, bool N) { return M.BySemantic((N ? Nog : Color) + K); });
        }
    };
    const ModernWarfare2Materials Adapter;
    const Materials::AdapterRegistration Registered("IW9", Adapter);
}
