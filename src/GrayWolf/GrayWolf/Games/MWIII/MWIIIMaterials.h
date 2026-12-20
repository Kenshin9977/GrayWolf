#pragma once

#include "Games/IW/IwBlendLayers.h"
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

    class Adapter final : public Materials::SemanticAdapter
    {
    public:
        // Name: the title's, as a description names its game
        explicit Adapter(const char* Name)
            : SemanticAdapter(Name, {
                  { Color, Materials::Role::Albedo },
                  { Nog, Materials::Role::Normal },
                  { Nog, Materials::Role::Gloss, 0 },
                  { Nog, Materials::Role::Occlusion, 2 },
                  { Emissive, Materials::Role::Emissive },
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
            if (!D.Emissive.Empty() && Placeholder(D.Emissive.Path)) D.Emissive = {};   // "$black": none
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
            // each layer's paint: a composite's layer drawn on UV set k is the material's layer k
            if (D.Layers.empty()) D.Color = Paint(M, 0);
            else
                for (auto& L : D.Layers) L.Color = Paint(M, (uint32_t)L.UVSet);
        }

    private:
        // layer K's paint (LayerPaint.h), none when its mask is not there
        static Materials::ColorTint Paint(const Materials::Source& M, uint32_t K)
        {
            Materials::ColorTint T;
            if (K >= M.Paints.size()) return T;
            const LayerPaint& P = M.Paints[K];
            if (P.How == LayerPaint::Mode::Whole) T.Whole = true;
            else if (P.How == LayerPaint::Mode::Masked)
            {
                const auto* Mask = M.BySemantic(P.MaskSemantic);
                if (Mask == nullptr) return T;
                if (!Placeholder(Mask->Path)) T.Mask = { Mask->Path, 0, false };
                else T.Whole = std::filesystem::path(Mask->Path).stem().string() == "$white";   // ("$black": nowhere)
            }
            for (int I = 0; I < 3 && !T.Empty(); I++) T.Color[I] = P.Color[I];
            return T;
        }
    };
}
