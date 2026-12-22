#pragma once

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwLayerRow.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "MaterialDescription.h"

#include <filesystem>

// The materials of Modern Warfare II (2022) and Modern Warfare III (2023): a slot's semantic, one per
// layer (docs/games/MWIII.md): 0-3 colour, 4-7 "nog", 8-11 emissive, 12-15 opacity, 16-19 reveal. The
// first layer described: the colour (its alpha the packed "_s", not an opacity), the nog as Black Ops
// 6's (gloss r, normal octahedral in g and a, occlusion b: "oct"), the emissive, the opacity map as a
// cutout; each layer's paint (its mask: 30-33). Without these slots: the names and the readers' hints.
// What each was measured on: the titles' MaterialAdapter.cpp.
namespace MWIIIMaterials
{
    inline constexpr uint32_t Color = 0, Nog = 4, Emissive = 8, OpacityMap = 12;

    // an engine placeholder ("$white"): no opacity
    inline bool Placeholder(const std::string& Path)
    {
        const std::string Stem = std::filesystem::path(Path).stem().string();
        return !Stem.empty() && Stem[0] == '$';
    }

    // every layer's slots, one apart, and its record at the title's places
    template <const IwLayerRow::Places& P>
    constexpr IwLayerStack::Table Stack{ .Color = Color, .Nog = Nog, .Opacity = OpacityMap, .Reveal = 16, .PaintMask = 30, .MaxLayers = 4, .OwnUvs = true,
                                         .Read = &IwLayerRow::Reader<P> };

    class Adapter final : public Materials::SemanticAdapter
    {
    public:
        // Name: the title's, as a description names its game; its layers' table and places
        Adapter(const char* Name, const IwLayerStack::Table& Layers, const IwLayerRow::Places& Rows)
            : SemanticAdapter(Name, {
                  { Color, Materials::Role::Albedo },
                  { Nog, Materials::Role::Normal },
                  { Nog, Materials::Role::Gloss, 0 },
                  { Nog, Materials::Role::Occlusion, 2 },
                  { Emissive, Materials::Role::Emissive },
              }, Unmatched::Names), Layers(Layers), Rows(Rows) {}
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
            if (!D.Emissive.Empty() && Placeholder(D.Emissive.Path)) D.Emissive = {};   // "$black": none
            const auto* Op = M.BySemantic(OpacityMap);
            if (Op && Placeholder(Op->Path)) Op = nullptr;
            // by its sort key (glass, decals: blended); not known (a campaign's, a header's): by its opacity map
            if (!IwMaterialAlpha::Apply(M, Op, D))
            {
                if (Op) D.AlphaMap.Image = { Op->Path, 0, false };
                D.Alpha = Op ? Materials::AlphaMode::Cutout : Materials::AlphaMode::Opaque;
            }
            IwMaterialAlpha::ColourReflectance(D);
            // a map's composite: its layers' colour k and nog 4 + k (Games/IW/IwBlendLayers.h)
            IwBlendLayers::Describe(M, D, [&](uint32_t K, bool N) { return M.BySemantic((N ? Nog : Color) + K); });
            IwLayerRow::Describe(M, D, Layers, Rows);
        }

    private:
        const IwLayerStack::Table& Layers;
        const IwLayerRow::Places& Rows;
    };
}
