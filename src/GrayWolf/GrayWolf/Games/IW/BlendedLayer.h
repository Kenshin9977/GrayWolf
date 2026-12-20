#pragma once

#include "MaterialDescription.h"

#include <sstream>
#include <string>

// What an Infinity Ward technique set's name says of a blended layer's opacity.
namespace IwBlended
{
    // Whether a blended layer (b0c0...) fades by its vertices' alpha: opacity = the colour map's alpha times
    // theirs. So do all of the b0 pixel shaders of CoD4, World at War, MW2 and MW3 that take a vertex colour
    // (1 - a v.w is what they write) and Modern Warfare Remastered's of one layer. Not those without one (_nc) or with light in its place
    // (_vl), a composite's (b0..._b1..., the vertex colour its weights), Remastered's reveal maps
    // (b0c0v0: a saturate(k (2 v.w^2 - map.g)), not drawn) and blood pools (the two alphas added)
    inline bool FadesByVertex(const std::string& Techset)
    {
        if (Techset.find("blood_pool") != std::string::npos) return false;
        bool Blended = false;
        std::istringstream Tokens(Techset);
        for (std::string T; std::getline(Tokens, T, '_');)
        {
            if (T == "nc" || T == "vl") return false;
            if (T.size() > 1 && T[0] == 'b' && T[1] > '0' && T[1] <= '9') return false;
            if (T.rfind("b0", 0) != 0) continue;
            if (T.find("v0") != std::string::npos || T.find("b1") != std::string::npos) return false;
            Blended = true;
        }
        return Blended;
    }
    // ... said in the description of a material drawn over what lies behind it
    inline void Fade(const Materials::Source& M, Materials::Description& D)
    {
        if (D.Alpha == Materials::AlphaMode::Blend && !D.Additive && !D.Multiply && FadesByVertex(M.Techset)) D.VertexAlpha = true;
    }
    int SelfTest(std::string& Failures);   // BlendedLayer.Tests.cpp
}
