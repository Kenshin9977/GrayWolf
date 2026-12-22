#include "stdafx.h"

#include "MaterialDescription.h"
#include "Games/IW/IwLitSets.h"

// Modern Warfare 2 Campaign Remastered materials (MaterialDescription.h), as its lit pixel shaders
// read them (techsets_ending, opl_lprobe_rim_..._sm_ld0; graywolf-tools docs/games/H2.md): colour,
// specular and occlusion sampled from UNORM images and squared; F0 = specular^2, the diffuse times
// 1 - F0; GGX alpha^2 = 2 / (exp2(16 g) + 2), g the specular map's alpha. A techset holding "os0"
// packs that map instead: F0 = r^2 (grey), g its green, the occlusion its blue squared. A "dc1"
// techset (a weapon camo) lays a detail colour over the colour: lerp(colour, detail, mask.r *
// detail.a), the detail at uv * detailScale.xy + detailScale.zw.
namespace
{
    constexpr uint32_t DetailColor = 0x27568B1F, DetailMask = 0xBAE31156;

    std::vector<Materials::SemanticRole> Table()
    {
        std::vector<Materials::SemanticRole> R = Materials::SpecularGlossTable();
        R.push_back({ 0x6001F931, Materials::Role::Occlusion, 0 });
        return R;
    }
    // a named MaterialConstantDef (0x20: hash, char[12] name, float4) of the material's constants
    bool Constant(const Materials::Source& M, const char* Name, float Out[4])
    {
        if (M.Constants.empty()) return false;
        const std::vector<uint8_t>& B = M.Constants[0];
        for (size_t At = 0; At + 0x20 <= B.size(); At += 0x20)
            if (std::strncmp((const char*)B.data() + At + 4, Name, 12) == 0)
            {
                std::memcpy(Out, B.data() + At + 0x10, 16);
                return true;
            }
        return false;
    }
    bool HasToken(const std::string& Techset, const char* Token)
    {
        const std::string T = "_" + Techset + "_", K = std::string("_") + Token + "_";
        return T.find(K) != std::string::npos;
    }
    class CampaignRemasteredMaterials final : public Materials::SemanticAdapter
    {
    public:
        CampaignRemasteredMaterials() : SemanticAdapter("mw2cr", Table()) {}
    protected:
        void Refine(const Materials::Source& M, Materials::Description& D, bool) const override
        {
            // its technique set's letter, as the older games' (the state bits of estate's material books:
            // 1 797 r0 without an alpha test, 184 t0 with one, 589 b0 blended, no exception)
            Materials::AlphaFromTechset(M.Techset, D);
            if (!D.Specular.Empty() && M.Techset.find("os0") != std::string::npos)
            {
                const std::string Packed = D.Specular.Path;
                D.Specular = { Packed, 0, false };
                D.SpecularMask = true;
                D.Roughness = { Packed, 1, true };
                if (D.Occlusion.Empty()) D.Occlusion = { Packed, 2, false };
            }
            const auto* Detail = M.BySemantic(DetailColor);
            const auto* Mask = M.BySemantic(DetailMask);
            if (HasToken(M.Techset, "dc1") && Detail && Mask && !D.Albedo.Empty())
            {
                Materials::Layer Base, Camo;
                Base.Albedo = D.Albedo;
                Camo.Albedo = { Detail->Path, 0, false };
                Camo.Mask = { Mask->Path, 0, false };
                if (float S[4]; Constant(M, "detailScale", S) && S[0] > 0.0f && S[1] > 0.0f)
                    Camo.UVScale[0] = S[0], Camo.UVScale[1] = S[1];
                D.Layers = { Base, Camo };
            }
            if (!D.Albedo.Empty()) D.AlbedoGamma = 2.0f;
            IwLit::State(M, D);
            // Advanced Warfare's shaders, the reveal maps' red
            IwLit::Title Reads{ 0 };
            Reads.Linear = true;
            if (D.Layers.empty()) IwLit::Lit(M, D, Reads);
            if (!D.Occlusion.Empty()) D.OcclusionReflections = true, D.OcclusionGamma = 2.0f;
            if (!D.Specular.Empty()) D.SpecularGamma = 2.0f;
            if (!D.Roughness.Empty() && D.Roughness.Invert) D.GlossRange[0] = 0.0f, D.GlossRange[1] = 16.0f;
        }
    };
    const CampaignRemasteredMaterials Adapter;
    const Materials::AdapterRegistration Registered("H2", Adapter);
}
