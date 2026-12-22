#include "stdafx.h"

#include "MapMaterials.h"

#include <algorithm>

namespace fs = std::filesystem;

namespace Maps
{
std::string RelativeTo(const std::string& File, const fs::path& Dir)
{
    std::error_code Ec;
    const fs::path R = fs::relative(File, Dir, Ec);
    return (Ec || R.empty() ? fs::path(File) : R).generic_string();
}

std::pair<Materials::Source, Materials::Description> DescribeMaterial(const MapScene& Scene, const std::string& Name,
                                                                      const Materials::IAdapter& Adapter, const fs::path& Dir)
{
    const auto It = Scene.Materials.find(Name);
    Material M = It != Scene.Materials.end() ? It->second : Material();
    M.Name = Name;
    return DescribeMaterial(Scene, M, Adapter, Dir);
}

std::pair<Materials::Source, Materials::Description> DescribeMaterial(const MapScene& Scene, const Material& M,
                                                                      const Materials::IAdapter& Adapter, const fs::path& Dir)
{
    Materials::Source Src;
    Src.Name = M.Name;
    Src.Techset = M.Techset;
    Src.Constants = M.Constants;
    Src.SortKey = M.SortKey;
    Src.MultipliesTarget = M.MultipliesTarget;
    Src.AlphaTested = M.AlphaTested;
    Src.AddsTarget = M.AddsTarget;
    Src.BlendsTarget = M.BlendsTarget;
    Src.LiesOnOthers = M.LiesOnOthers;
    for (const Texture& T : M.Textures)
    {
        const auto Img = Scene.Images.find(T.Image);
        if (Img == Scene.Images.end() || Img->second.File.empty()) continue;   // embedded: no file
        Materials::Source::Image SI;
        SI.Path = RelativeTo(Img->second.File, Dir);
        SI.Semantic = T.Semantic;
        SI.Hint = T.Image == M.ColorMap ? Materials::Role::Albedo : Materials::Role::Unknown;
        Src.Images.push_back(std::move(SI));
    }
    Materials::Description D = Adapter.Describe(Src);
    for (size_t K = 0; K < M.Ground.size() && K < 8; K++)
    {
        const GroundLayer& G = M.Ground[K];
        const auto Of = Scene.Materials.find(G.Material);
        if (Of == Scene.Materials.end() || !Of->second.Ground.empty()) continue;
        const Materials::Description Own = DescribeMaterial(Scene, Of->second, Adapter, Dir).second;
        Materials::Layer L;
        if (!Own.Layers.empty()) L = Own.Layers.front();
        else L.Albedo = Own.Albedo, L.Roughness = Own.Roughness, std::copy_n(Own.RoughnessRange, 2, L.RoughnessRange), L.Normal = Own.Normal;
        if (L.Albedo.Empty()) continue;
        if (L.Roughness.Empty()) L.RoughnessValue = Own.RoughnessValue;
        L.UVScale[0] = L.UVScale[1] = G.Scale, L.UVRotation = G.Turn, L.UVSet = 1;
        L.Color = {};
        std::copy_n(G.Tint, 3, L.Tint);
        if (G.Whole)
        {
            L.Color.Whole = true;
            std::copy_n(G.Tint, 3, L.Color.Color), std::fill_n(L.Tint, 3, 1.0f);
        }
        if (!D.Layers.empty()) L.Weight = (int)K;
        L.Mask = {};
        D.Layers.push_back(std::move(L));
    }
    if (M.Projected)
    {
        // over what it lies on, times the fade and the paint its box put in the vertices (a reveal map takes
        // them itself)
        D.Decal = true;
        if (!D.Multiply && !D.Additive) D.Alpha = Materials::AlphaMode::Blend;   // (a cut-out is a guess of its name)
        if (!D.AlphaMap.Fades) D.VertexAlpha = true;
        // (a normal map in the colour's slot: a set that writes the normals and the gloss alone, a puddle's)
        // (by the images' names: their files are not there yet when the decals are laid)
        if (!M.ColorMap.empty() && std::count_if(M.Textures.begin(), M.Textures.end(), [&](const Texture& T) { return T.Image == M.ColorMap; }) > 1) D.NormalOnly = true;
    }
    return { std::move(Src), std::move(D) };
}
}
