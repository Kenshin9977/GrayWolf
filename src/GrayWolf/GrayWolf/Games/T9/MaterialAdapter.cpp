#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/Treyarch/TreyarchMaterials.h"

#include <format>
#include <string>

// Black Ops Cold War materials: Treyarch's semantics (Games/Treyarch/TreyarchMaterials.h); a material
// they do not match is read by its names. The colour tint, the emission's colour, the layers, the
// roughness map's range and the blending as the technique set's shaders and render state have them:
// the t9 profile's shading.txt, the constant blob (Constants[0]) and the instance data (Constants[1]).
namespace
{
    // E9817F0D is the hash of perceptualRoughnessMap: a roughness, not a gloss (the gbuffer shader adds
    // the normal's variance to it and writes it as it is). Effects name their colour map Color_Map.
    std::vector<Materials::SemanticRole> ColdWarTable()
    {
        std::vector<Materials::SemanticRole> Rows = TreyarchMaterials::Table();
        for (auto& R : Rows)
            if (R.Semantic == TreyarchMaterials::ColdWarRoughnessMap) R.Use = Materials::Role::Roughness;
        Rows.push_back({ 0xB607C0FE, Materials::Role::Albedo });
        return Rows;
    }

    class ColdWarMaterials final : public Materials::SemanticAdapter
    {
    public:
        ColdWarMaterials() : SemanticAdapter("coldwar", ColdWarTable(), Unmatched::Names) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool) const override
        {
            if (M.LiesOnOthers) D.Decal = true;     // by its draw region, whatever its name says
            static const std::string Prefix = "xtechset_";
            if (M.Techset.rfind(Prefix, 0) != 0) return;
            // (the name's hash, 60 of its bits)
            const uint64_t Techset = std::stoull(M.Techset.substr(Prefix.size()), nullptr, 16) & 0x0FFFFFFFFFFFFFFFull;
            const Materials::Recipe* Surface = Materials::SurfaceRecipe("t9", std::format("{:#x}", Techset));
            const auto AddSurface = [&] {
                if (M.Constants.size() > 1) TreyarchMaterials::DescribeSurface(Surface, { M.Constants[1], M.Constants[0] }, M, D);
            };
            const Materials::Recipe* R = Materials::ShadingRecipe("t9", std::format("{:#x}", Techset));
            if (R == nullptr) return AddSurface();
            if (!M.Constants.empty() && TreyarchMaterials::DescribeWater(*R, M.Constants[0], M, D)) return;
            const Materials::AlphaMode Alpha = D.Alpha;
            if (M.Constants.size() > 1)
            {
                // the gbuffer shader's constants are in the instance data
                TreyarchMaterials::DescribeLayers(*R, M.Constants[1], M, D);
                TreyarchMaterials::DescribeRoughness(*R, M.Constants[1], D);
                if (!D.Layers.empty()) D.Alpha = Alpha;   // the state's
            }
            if (!M.Constants.empty() && !M.Constants[0].empty())
            {
                if (D.Layers.empty()) TreyarchMaterials::DescribeColorTint(*R, M.Constants[0], M, D, false);   // the layers carry their own tints
                TreyarchMaterials::DescribeEmission(*R, M.Constants[0], M, D);
            }
            TreyarchMaterials::DescribeState(*R, D, &M);
            if (M.Constants.empty()) return AddSurface();
            TreyarchMaterials::DescribeDarkening(*R, M.Constants[0], M, D);
            TreyarchMaterials::DescribeGlass(*R, M.Constants[0], M, D);
            const auto Pass = R->find("scatter_technique");
            const size_t Block = Pass != R->end() && Pass->second == "13" ? 1 : 0;   // the gbuffer shader's: the instance data
            if (Block < M.Constants.size()) TreyarchMaterials::DescribeThrough(*R, M.Constants[Block], M, D);
            AddSurface();
        }
    };
    const ColdWarMaterials Adapter;
    const Materials::AdapterRegistration Registered("T9", Adapter);
}
