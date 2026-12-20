#pragma once

#include "MaterialDescription.h"

#include <string>

// The layers of a Black Ops or Black Ops II world composite (the map compiler's blend of decals and
// terrain), from its technique set's name: "lit_sm_r0c0n0x0_b1c1n1s1v1_m2c2" is the base's token then
// one per layer k, "<op><k>" and the maps it samples, each with k.
namespace Composites
{
    enum class Shaders { BlackOps, BlackOps2 };
    // D's layers: the material's own colour first, then each one its technique set draws over it
    void Layers(const Materials::Source& M, Materials::Description& D, Shaders Game);
    // the base's token of a Black Ops II lit set ("r0c0n0x0"; "" for another family), and whether a
    // token, the base's or a layer's, samples a map ('s', 'x', 'n')
    std::string Base(const std::string& Techset);
    std::string Token(const std::string& Techset, int K);
    bool Samples(const std::string& Token, char Map);
    // whether a layer has a reveal ("v<k>": its constants alphaRevealParms<k> are needed)
    bool Reveals(const std::string& Techset);
}
