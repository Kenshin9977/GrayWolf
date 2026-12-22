#pragma once

#include "Games/Treyarch/CompositeLayers.h"
#include "Games/T6/Water.h"
#include "MaterialDescription.h"

#include <string>

// What the lit shaders of World at War, Black Ops and Black Ops II do alike with a technique set of the
// token form ("wc_l_sm_r0c0d0n0s0", "mlv_lit_sm_b0c0n0v0"), read in their pixel shaders (2026-12-22:
// graywolf-tools docs/games/T4.md, T5.md, T6.md, "Lit shaders"; how: scripts/shadergap_t4t6).
namespace LitSets
{
    inline bool Canopy(const std::string& Techset) { return Techset.find("treecanopy") != std::string::npos; }

    // a material's constant by its whole name (its record keeps twelve letters: two of a canopy's are alike)
    inline bool Constant(const Materials::Source& M, const char* Name, float Out[4]) { return T6Water::Constant(M.Constants, Name, Out); }

    // the base layer's token of a lit set ("r0c0d0n0s0"), "" for the others
    inline std::string Base(const std::string& Techset)
    {
        const bool Lit = Techset.find("_l_") != std::string::npos || Techset.rfind("l_", 0) == 0 || Techset.find("lit_") != std::string::npos || Techset.find("_ambient_") != std::string::npos;
        return Lit && Techset.find("unlit") == std::string::npos ? Composites::Token(Techset, 0) : std::string();
    }

    // whether a material's constants are read for it (the readers read none by default)
    inline bool NeedsConstants(const std::string& Techset)
    {
        const std::string Own = Base(Techset);
        return Canopy(Techset) || Composites::Samples(Own, 'd') || Composites::Samples(Own, 'v');
    }

    // (colour map x the vertices' colour), then the square: every such set but the composites, whose colours are weights
    inline void VertexColor(const Materials::Source& M, Materials::Description& D)
    {
        if (!Base(M.Techset).empty() && Composites::Token(M.Techset, 1).empty() && M.Techset.find("dfoliage") == std::string::npos && !D.Unlit && !D.Multiply && !D.Additive) D.LitVertexColor = true;
    }

    // World at War's and Black Ops' sets without a specular map ("s0", or a layer's) sample no probe and draw no
    // highlight: every one of their lit shaders (r0c0n0, r0c0x0, t0c0...)
    inline void Reflection(const Materials::Source& M, Materials::Description& D)
    {
        const std::string Own = Base(M.Techset);
        if (Own.empty() || D.Unlit) return;
        for (int K = 0; K <= 3; K++)
            if (Composites::Samples(Composites::Token(M.Techset, K), 's')) return;
        D.Matte = true;
    }

    // "d0": detailMap, a normal map, at the UVs x detailScale.xy, its slopes x .z added to the normal map's
    inline void Detail(const Materials::Source& M, Materials::Description& D)
    {
        constexpr uint32_t DetailMap = 0xEB529B4D;
        float V[4];
        if (!Composites::Samples(Base(M.Techset), 'd') || !Constant(M, "detailScale", V)) return;
        const auto* I = M.BySemantic(DetailMap);
        if (!I || I->Path.empty()) return;
        D.DetailNormal = { I->Path, 0, false };
        D.DetailNormal.UVScale[0] = V[0], D.DetailNormal.UVScale[1] = V[1];
        D.DetailNormalStrength = V[2];
    }

    // Black Ops and II's "b0": a = the colour map's alpha x the vertices', the light x a and then its square root
    // written with sqrt(a), blended ONE, INVSRCALPHA: sqrt(a) of the way on the frame, itself a square root.
    // "v0": a is the colour map's alpha revealed by the vertices' (alphaRevealParms), as a composite's layer's
    inline void Fade(const Materials::Source& M, Materials::Description& D)
    {
        const std::string Own = Base(M.Techset);
        if (Own.empty() || Own[0] != 'b' || D.Albedo.Empty() || !Composites::Token(M.Techset, 1).empty()) return;
        D.Alpha = Materials::AlphaMode::Blend, D.AlphaPower = 0.5f;
        float V[4];
        if (Composites::Samples(Own, 'v') && Constant(M, "alphaRevealParms", V))
        {
            D.AlphaMap.Image = { D.Albedo.Path, 3, false };
            D.AlphaMap.Fades = true, D.AlphaMap.Soft = V[0], D.AlphaMap.Ramp = V[1];
        }
        else D.VertexAlpha = true;
    }

    // a colour x colorTint before the square
    inline void Tint(const Materials::Source& M, Materials::Description& D)
    {
        float V[4];
        if (!Constant(M, "colorTint", V) || (V[0] == 1 && V[1] == 1 && V[2] == 1)) return;
        D.Color.Whole = true;
        for (int K = 0; K < 3; K++) D.Color.Color[K] = V[K] * V[K];
    }
}
