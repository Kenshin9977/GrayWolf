#include "stdafx.h"

// IwLitSets' checks (run by `self-test`): the tokens of technique sets of the games, the hashes, and what a composite and a
// reveal decal are described as.

#include "Games/IW/IwLitSets.h"

#include <cstring>
#include <format>

namespace
{
    void AddConstant(Materials::Source& M, const char* Name, float X, float Y)
    {
        std::vector<uint8_t> Def(0x20, 0);
        const uint32_t H = IwLit::Hash(Name);
        const float V[2] = { X, Y };
        std::memcpy(Def.data(), &H, 4);
        std::memcpy(Def.data() + 0x10, V, 8);
        if (M.Constants.empty()) M.Constants.resize(1);
        M.Constants[0].insert(M.Constants[0].end(), Def.begin(), Def.end());
    }
    void AddImage(Materials::Source& M, const char* Slot) { M.Images.push_back({ std::string(Slot) + ".dds", Materials::Role::Unknown, IwLit::Hash(Slot) }); }
}

int IwLit::SelfTest(std::string& Failures)
{
    int Failed = 0;
    const auto Check = [&](bool Good, const char* What) {
        if (!Good) Failed++, Failures += std::format("IwLitSets: {}\n", What);
    };
    Check(Hash("colorMap") == 0xA0AB1041 && Hash("colorMap1") == 0xB60D1850 && Hash("revealMap2") == 0xCFE18447, "hashes");
    const char* Aw = "l_sm_lmpb_r0c0nl0sld0oml0_b1c1vl1nl1sl1oml1_b2c2nl2sl2_nfwpf";
    Check(TokenOf(Aw, 0).Op == 'r' && TokenOf(Aw, 1).Op == 'b' && TokenOf(Aw, 1).Has("vl") && !TokenOf(Aw, 2).Kind('v') && TokenOf(Aw, 3).Op == 0, "Advanced Warfare's tokens");
    Check(TokenOf("l_sm_r0hb0c0z0nl0sl0l0_b1c1vl1z1nl1sl1l1_nfwpf", 0).Op == 'r', "a displaced base");
    Check(TokenOf("mo_l_sm_lmpb_dc1dn1ds1dg1dna1_r0c0q0n0s0sk0_nfwpf", 1).Op == 0, "a camo's detail maps are no layer");
    Check(TakesVertexColor("wc_l_sm_r0c0") && TakesVertexColor("mcopw_l_sm_replace_i0c0") && !TakesVertexColor("w_l_sm_r0c0") && !TakesVertexColor("mopw_l"), "vertex colours");

    Materials::Source M;
    M.Techset = Aw;
    for (const char* S : { "colorMap", "colorMap1", "colorMap2", "normalMap1", "specularMap1", "revealMap1", "occlusionMap1" }) AddImage(M, S);
    AddConstant(M, "revealParams1", 4.0f, 0.0f);
    Materials::Description D;
    D.Albedo = { "colorMap.dds", 0, false };
    Lit(M, D, Title{ 1 });
    Check(D.Layers.size() == 3 && D.Layers[1].RevealSharp == 4.0f && D.Layers[1].RevealMap.Channel == 1 && D.Layers[1].UVSet == 1 && D.Layers[2].RevealMap.Empty(),
          "a composite's layers");

    Materials::Source P;
    P.Techset = "wc_l_sm_ndw_blend_i0c0s0n0v0p0";
    for (const char* S : { "colorMap", "specOcclusionMap" }) AddImage(P, S);
    AddConstant(P, "revealParams", 0.25f, 1.0f);
    Materials::Description E;
    E.Albedo = { "colorMap.dds", 0, false };
    E.Alpha = Materials::AlphaMode::Blend;
    Lit(P, E, Title{ 0, true, true });
    Check(E.AlphaMap.Fades && E.AlphaMap.Soft == 0.25f && E.AlphaMap.Ramp == 0.5f && E.AlphaMap.Image.Channel == 1 && E.AlphaMap.Times.Channel == 0 && E.LitVertexColor && !E.VertexAlpha,
          "Infinite Warfare's reveal decal");
    return Failed;
}
