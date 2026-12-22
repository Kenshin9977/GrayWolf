#pragma once

// What the 64-bit Infinity Ward titles' lit shaders do beside their base maps (Ghosts, Advanced Warfare, WWII,
// Infinite Warfare, both Remastered), told by the technique set's name, whose tokens name what each layer
// samples ("l_sm_r0c0nl0sld0_b1c1vl1nl1sl1oml1_nfwpf": the base, then one token a layer): the layers of the
// world composites, a decal's reveal, the tints, what an unlit or an additive pass shows. Every formula read in
// the titles' pixel shaders on 2026-12-22 (graywolf-tools docs, each title's page).

#include "MaterialDescription.h"

#include <string>
#include <vector>

namespace IwLit
{
    // One token of a technique set's name: its op ('r' replaces, 't' tests, 'b' blends, 'm' multiplies, 'a' adds,
    // 'i' Infinite Warfare's base) and the maps it samples ("c", "vl", "nl", "sl", "oml"...), all of one layer
    struct Token
    {
        char Op = 0;
        int Layer = -1;
        std::vector<std::string> Maps;
        bool Has(const char* Map) const;
        // a map of that kind: its letter first, as "n", "nl", "nal" for 'n'
        bool Kind(char First) const;
    };
    // Layer's token; Op 0 when the name has none
    Token TokenOf(const std::string& Techset, int Layer);
    // the shaders take a vertex colour: the prefix says so ("wc_", "mco_", "mcopw_"; "w_", "m_" do not)
    bool TakesVertexColor(const std::string& Techset);

    // How a title reads what its sets name
    struct Title
    {
        int RevealChannel = 0;           // of the reveal maps
        bool RevealCurve = false;        // the reveal is Black Ops II's curve with [k, e] (Ghosts, Infinite Warfare), not
                                         // saturate((2 w^2 - reveal) k)
        bool Packed = false;             // Infinite Warfare's packing: a reflectance in the colour's alpha, the gloss, the
                                         // normal and the occlusion in the normal map, the opacity (r) and the reveal (g) in
                                         // specOcclusionMap; the curve's e is 0.5
        bool SpecularReflectance = false;   // WWII's specular map: the reflectance in r, the gloss in b
        bool LayersTinted = false;       // a composite's base takes the constant colorTint too (Ghosts)
        bool Linear = false;             // its description's colours have a gamma: the layers are mixed after it
    };

    // All of it for a lit set: the layers, else the opacity and the vertices' colour (over what State said)
    void Lit(const Materials::Source& M, Materials::Description& D, const Title& T);
    // D's layers after the first, of a world composite: false when M is none
    bool Layers(const Materials::Source& M, Materials::Description& D, const Title& T);
    // A blended surface's opacity: its reveal, its opacity map, the vertices' alpha
    void Opacity(const Materials::Source& M, Materials::Description& D, const Title& T);
    // "q0": the slopes of a normal map tiled by detailScale.xy, added to the normal map's
    void DetailNormal(const Materials::Source& M, Materials::Description& D);
    // The light a leaf, a cloth or an ice wall lets through
    void Through(const Materials::Source& M, Materials::Description& D);
    // The emission's light, in the unit of the sun
    void Glow(const Materials::Source& M, Materials::Description& D);
    // A sea (wc_ocean_*): false when M is none
    bool Ocean(const Materials::Source& M, Materials::Description& D);
    // What the state of its colour pass says (XMaterial_t): a decal, a multiply, an additive or a blended pass, an unlit one
    void State(const Materials::Source& M, Materials::Description& D);

    // A material's constant by its whole name (its MaterialConstantDef's hash: revealParams1, colorTint2, which
    // its 12 characters of name do not tell apart)
    bool Constant(const Materials::Source& M, const char* Name, float Out[4]);
    bool Constant(const Materials::Source& M, uint32_t NameHash, float Out[4]);
    // a texture's semantic or a constant's name hash
    constexpr uint32_t Hash(const char* Name)
    {
        uint32_t H = 0;
        for (; *Name; Name++) H = H * 33 ^ (uint32_t)(*Name >= 'A' && *Name <= 'Z' ? *Name + 32 : *Name);
        return H;
    }
    int SelfTest(std::string& Failures);   // IwLitSets.Tests.cpp
}
