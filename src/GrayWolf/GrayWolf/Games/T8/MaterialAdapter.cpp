#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/Treyarch/TreyarchMaterials.h"

#include <algorithm>
#include <string>

// Black Ops 4 materials: Treyarch's semantics (Games/Treyarch/TreyarchMaterials.h).
// Hair: the tint gradient (1C3FEDDD); a colour mixed in by a mask (a white colour map's whole
// colour), two or three colour maps laid over one another, the emission's colour, as the technique
// set's shader reads them: the bo4 profile's shading.txt and the constant blob. How it blends: the
// same file, off the technique set's render state.
// The gloss map's range and the specular mask's tint (the "surface" recipe), as Black Ops III's:
// the gbuffer shader spans the gloss map over a range of the material's constants on the 0..17
// scale and lerps F0 from 0.04 to a constant colour by the specular map (a mask).
namespace
{
    constexpr uint32_t TintGradient = 0x1C3FEDDD;

    using TreyarchMaterials::ChannelOf;

    void DescribeTint(const Materials::Source& M, Materials::Description& D)
    {
        if (M.Techset.empty() || M.Constants.empty()) return;
        const Materials::Recipe* R = Materials::ShadingRecipe("bo4", "0x" + M.Techset);
        if (R == nullptr || !R->count("slots")) return;   // a blending alone
        const std::vector<uint8_t>& Blob = M.Constants[0];
        const auto Field = [&](const char* K) { const auto It = R->find(K); return It == R->end() ? std::string() : It->second; };
        // a colour mixed in by a mask (color), then the gradient (tint)
        TreyarchMaterials::DescribeLayers(*R, Blob, M, D);
        if (D.Layers.empty()) TreyarchMaterials::DescribeColorTint(*R, Blob, M, D, true);   // the layers carry their own tints
        TreyarchMaterials::DescribeEmission(*R, Blob, M, D);
        const Materials::Source::Image* Gradient = M.BySemantic(TintGradient);
        if (Gradient == nullptr || Field("scale").empty()) return;
        auto& T = D.Tint;
        T.Image.Path = Gradient->Path;
        T.Rgb = Field("channel") == "rgb";
        T.Image.Channel = T.Rgb ? 0 : ChannelOf(Field("channel"));
        T.U = 0.5f;
        const std::string OffsetMap = Field("offset_map");
        if (const Materials::Source::Image* Offset = OffsetMap.empty() ? nullptr : M.BySemantic((uint32_t)std::stoul(OffsetMap, nullptr, 16)))
        {
            T.Offset = { Offset->Path, ChannelOf(Field("offset_channel")), false };
            T.OffsetScale = Materials::RecipeFloat(*R, "scale", Blob, 0, 0.0f);
        }
        if (!T.Rgb)
            for (int c = 0; c < 3; c++) T.Color[c] = Materials::RecipeFloat(*R, "color", Blob, c, 1.0f);
    }

    // The gloss map's range and the specular mask (the "surface" recipe): kept only where the
    // material's images are the maps the shader reads (a recipe's semantics against the material's)
    void DescribeSurface(const Materials::Source& M, Materials::Description& D)
    {
        if (M.Techset.empty() || M.Constants.empty()) return;
        const Materials::Recipe* R = Materials::ShadingRecipe("bo4", "0x" + M.Techset);
        if (R == nullptr || !R->count("gloss_range")) return;
        const std::vector<uint8_t>& Blob = M.Constants[0];
        const auto Field = [&](const char* K) { const auto It = R->find(K); return It == R->end() ? std::string() : It->second; };
        const auto Image = [&](const char* K) { const std::string S = Field(K); return S.empty() ? nullptr : M.BySemantic((uint32_t)std::stoul(S, nullptr, 16)); };
        if (const Materials::Source::Image* Gloss = Image("gloss_map"); Gloss && D.Roughness.Path == Gloss->Path && D.Roughness.Invert)
        {
            const float Lo = Materials::RecipeFloat(*R, "gloss_range", Blob, 0, -1.0f), Hi = Materials::RecipeFloat(*R, "gloss_range", Blob, 1, -1.0f);
            if (Lo >= 0.0f && Hi >= Lo && Hi <= 17.0f)
            {
                D.GlossRange[0] = Lo, D.GlossRange[1] = Hi;
                D.Roughness.Channel = ChannelOf(Field("gloss_channel"));
            }
        }
        if (const Materials::Source::Image* Mask = Image("spec_mask"))
        {
            D.Specular = { Mask->Path, ChannelOf(Field("spec_channel")), false };
            D.SpecularMask = true;
            for (int c = 0; c < 3; c++) D.SpecularTint[c] = std::clamp(Materials::RecipeFloat(*R, "spec_tint", Blob, c, 1.0f), 0.0f, 1.0f);
        }
    }

    class T8Materials final : public Materials::SemanticAdapter
    {
    public:
        T8Materials() : SemanticAdapter("bo4", TreyarchMaterials::Table()) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool) const override
        {
            if (M.LiesOnOthers) D.Decal = true;     // by its draw region, whatever its name says
            const Materials::Recipe* R = M.Techset.empty() ? nullptr : Materials::ShadingRecipe("bo4", "0x" + M.Techset);
            if (R != nullptr && !M.Constants.empty() && TreyarchMaterials::DescribeWater(*R, M.Constants[0], M, D)) return;
            DescribeTint(M, D);
            DescribeSurface(M, D);
            if (R != nullptr)
            {
                TreyarchMaterials::DescribeState(*R, D, &M);
                if (M.Constants.empty()) return;
                TreyarchMaterials::DescribeDarkening(*R, M.Constants[0], M, D);
                TreyarchMaterials::DescribeGlass(*R, M.Constants[0], M, D);
                TreyarchMaterials::DescribeThrough(*R, M.Constants[0], M, D);
            }
            if (!M.Techset.empty() && !M.Constants.empty())
                TreyarchMaterials::DescribeSurface(Materials::SurfaceRecipe("bo4", "0x" + M.Techset), { M.Constants[0], {} }, M, D);
        }
    };
    const T8Materials Adapter;
    const Materials::AdapterRegistration Registered("T8", Adapter);
}
