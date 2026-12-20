#include "stdafx.h"

#include "Games/Treyarch/CompositeLayers.h"
#include "Games/T6/Water.h"
#include "MapRadiantLayers.h"

#include <algorithm>
#include <vector>

namespace
{
    using Blend = Materials::Layer::Blend;

    Blend Over(char Op)
    {
        return Op == 'b' ? Blend::Alpha : Op == 'm' ? Blend::Multiply : Op == 't' ? Blend::Test : Op == 'a' ? Blend::Add : Blend::Lerp;
    }
}

namespace Composites
{
// Layer K's token: "b1c1n1s1v1"; "" when the technique set draws no such layer
std::string Token(const std::string& Techset, int K)
{
    const std::string Colour = { 'c', (char)('0' + K) };
    for (size_t At = 0; At < Techset.size();)
    {
        const size_t End = (std::min)(Techset.find('_', At), Techset.size());
        if (End - At >= 4 && Techset[At + 1] == Colour[1] && Techset.compare(At + 2, 2, Colour) == 0) return Techset.substr(At, End - At);
        At = End + 1;
    }
    return {};
}

std::string Base(const std::string& Techset)
{
    const size_t Lit = Techset.find("lit_");
    return Lit == std::string::npos || (Lit > 0 && Techset[Lit - 1] != '_') ? std::string() : Token(Techset, 0);
}

bool Samples(const std::string& Token, char Map)
{
    for (size_t I = 2; I + 1 < Token.size(); I += 2)
        if (Token[I] == Map) return true;
    return false;
}

// The shaders sample colorMap<k> at the layer's UV set and weigh it by the vertex's layer weight w
// (G, B, A: k 1..3), before squaring the colour: Materials::Layer::Blend's formulas. The normal and
// specular maps cover the base's by the same cover. Read 2026-12-18 in zombie_theater
// (pimp_shader_layer_lmap_*) and 2026-12-19 in Black Ops II's mp_raid (lit_sm_*_{b,m,t,a}1c1*).
void Layers(const Materials::Source& M, Materials::Description& D, Shaders Game)
{
    constexpr uint32_t LayerColor[3] = { 0xB60D1850, 0xB60D1853, 0xB60D1852 };      // colorMap1..3
    constexpr uint32_t LayerNormal[3] = { 0x9434AEDE, 0x9434AEDD, 0x9434AEDC };     // normalMap1..3
    constexpr uint32_t LayerSpecular[3] = { 0xD2866322, 0xD2866321, 0xD2866320 };   // specularMap1..3
    const bool Two = Game == Shaders::BlackOps2;
    std::vector<Materials::Layer> Upper;
    for (int K = 1; K <= 3; K++)
    {
        const Materials::Source::Image* Color = M.BySemantic(LayerColor[K - 1]);
        if (!Color || Color->Path.empty()) continue;
        const std::string Own = Token(M.Techset, K);
        Materials::Layer L;
        L.Over = Over(Maps::LayerOp(M.Techset, K + 1));
        if (L.Over == Blend::Lerp) continue;   // an op not read
        L.Albedo = { Color->Path, 0, false };
        if (const auto* N = M.BySemantic(LayerNormal[K - 1]); N && !N->Path.empty() && (!Two || Samples(Own, 'n'))) L.Normal = { N->Path, 0, false };
        if (const auto* S = M.BySemantic(LayerSpecular[K - 1]); S && !S->Path.empty() && (!Two || Samples(Own, 's')))
        {
            L.Specular = { S->Path, 0, false };
            // Black Ops' "s<k>x<k>": it packs an occlusion (g) as the base's x0 does. Any other layer covers
            // the base's by 1: lrp(cover, envMapParms1 = 1, base.g) (theater's 0x271b757)
            if (!Two && M.Techset.find("s" + std::to_string(K) + "x" + std::to_string(K)) != std::string::npos) L.Occlusion = { S->Path, 1, false };
        }
        if (Two && L.Over == Blend::Alpha)
        {
            // Black Ops II's "x<k>": the colour map's alpha is the layer's gloss, its cover the weight alone
            if (Samples(Own, 'x')) L.Over = Blend::Cover;
            float V[4];
            if (Samples(Own, 'v') && T6Water::Constant(M.Constants, ("alphaRevealParms" + std::to_string(K)).c_str(), V)) L.Reveal[0] = V[0], L.Reveal[1] = V[1];
        }
        L.UVSet = K, L.Weight = K;
        Upper.push_back(L);
    }
    if (Upper.empty() || D.Albedo.Empty()) return;
    Materials::Layer First;
    First.Albedo = D.Albedo;
    D.Layers = { First };
    D.Layers.insert(D.Layers.end(), Upper.begin(), Upper.end());
}

bool Reveals(const std::string& Techset)
{
    for (int K = 1; K <= 3; K++)
        if (Samples(Token(Techset, K), 'v')) return true;
    return false;
}
}
