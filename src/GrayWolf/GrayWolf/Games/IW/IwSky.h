#pragma once

#include "Games/IW/IwLayerStack.h"
#include "MapLive.h"
#include "MapScene.h"

#include <algorithm>
#include <cstring>

// The sky of the modern Infinity Ward maps: a dome of the world whose material holds one image of every direction,
// an octahedron unfolded (Maps::SkyMapping::Octahedral), and how bright it is.
namespace IwSky
{
    // Vanguard's and Black Ops 6's to Modern Warfare 4's inset, in texels of the image (their sky shaders: 8 / width, 4 / height)
    inline constexpr float Texels[2] = { 8.0f, 4.0f };
    // Scene's sky from the material of its world holding an image at slot Image and the constant Look: float the
    // light its texels are times, u32 4 bit 0 the image holds the upper half alone, 8 the inset (two floats of 1;
    // Vanguard: InsetTexels, 8 x 4 texels). Its panorama then stands for the dome. False: no such material
    inline bool FromMaterial(Maps::MapScene& Scene, uint32_t Image, uint32_t Look, const float* InsetTexels = nullptr)
    {
        for (const auto& [Name, M] : Scene.Materials)
        {
            if (M.Constants.empty()) continue;
            const uint8_t* C = IwLayerStack::Rows{ M.Constants[0] }.Find(Look);
            const auto Tx = std::find_if(M.Textures.begin(), M.Textures.end(), [&](const Maps::Texture& T) { return T.Semantic == Image; });
            if (C == nullptr || Tx == M.Textures.end()) continue;
            float V[4];
            std::memcpy(V, C, sizeof(V));
            Maps::SkyLook& L = Scene.Sky.Look;
            L.Mapping = Maps::SkyMapping::Octahedral, L.Scale = V[0], L.Upper = (IwLayerStack::Word(C + 4) & 1) != 0, L.OfModel = true;
            if (InsetTexels != nullptr) std::copy_n(InsetTexels, 2, L.InsetTexels);
            else std::copy_n(V + 2, 2, L.Inset);
            Scene.Sky.Image = Tx->Image;
            Scene.SkyUnit = 1.0f;   // in the unit of the map's sun and lamps
            return true;
        }
        return false;
    }

    // The same, the sky's material on no surface of the map (Modern Warfare III to Modern Warfare 4 draw it behind
    // everything): then the zone's own, Each(Take) giving Take its materials until it says true
    template <class EachMaterial>
    bool OfZone(Maps::MapScene& Scene, uint32_t Image, uint32_t Look, const float* InsetTexels, const EachMaterial& Each)
    {
        if (FromMaterial(Scene, Image, Look, InsetTexels)) return true;
        Each([&](const XMaterial_t& M) {
            if (std::ranges::none_of(M.Images, [&](const auto& I) { return I.SemanticHash == Image; }) || IwLayerStack::Rows::Of(M).Find(Look) == nullptr) return false;
            Maps::AddMaterial(Scene, M);
            return true;
        });
        return FromMaterial(Scene, Image, Look, InsetTexels);
    }
}
