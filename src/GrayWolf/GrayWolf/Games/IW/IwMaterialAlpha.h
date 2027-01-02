#pragma once

// The alpha mode of a Black Ops 6 / Black Ops 7 material, from its sort key (BO6 u8 0x19, BO7 u8
// 0x67; Modern Warfare II and III u8 0x15, the same values: mp_jup_hydro 10 decals and tape, 11 to 17 stains, 25
// glass, 30 lenses and lamps' glass) and its opacity map. Their colour map's alpha is not an opacity: on the M15's parts it
// marks the worn metal (mean 39/255, 88% of the texels under 128 on the receiver), and the depth
// and shadow passes of the weapons' techset sample no texture at all. The sort keys measured
// (BO7 global + mp_sat_homestead, BO6 global_stream_mp; the byte before them 0 / 1 / 2 with them):
//   2            opaque: every lit material with depth and shadow techniques, foliage and hair
//                among them (their cutout is the opacity map, BO6's slot 85, BO7's 0x4a)
//   3 .. 0x11    decals
//   0x12 .. 0x22 translucent: glass, lenses, refraction plastic, the HUD's icons
//   0x23 ..      effects (particles, distortion)

#include "MaterialDescription.h"

namespace IwMaterialAlpha
{
    // an eye: its infrared image is the one every eye shares (by name, or by its id when no name is known). Its opacity
    // slot is the map of its veins, no shape: eyes with and without it have the same technique set (Black Ops 6's
    // head_sc_m_tanner_eyes and head_sc_f_stokes_eyes); taken for a cutout it removed 81 % of the eye
    inline bool IsEye(const Materials::Source& M)
    {
        for (const auto& I : M.Images)
            if (I.Path.find("base_eye_infrared") != std::string::npos || I.Path.find("ximage_4ce9ccdb14b08173") != std::string::npos) return true;
        return false;
    }

    // false when the sort key is unknown (D left as it is)
    inline bool Apply(const Materials::Source& M, const Materials::Source::Image* OpacityMap, Materials::Description& D)
    {
        if (M.SortKey < 0) return false;
        if (M.SortKey <= 2 && OpacityMap && IsEye(M)) OpacityMap = nullptr;
        if (OpacityMap) D.AlphaMap.Image = { OpacityMap->Path, 0, false };
        if (M.SortKey > 2) D.Alpha = Materials::AlphaMode::Blend;
        else D.Alpha = OpacityMap ? Materials::AlphaMode::Cutout : Materials::AlphaMode::Opaque;
        return true;
    }

    // An opaque material's colour alpha as its reflectance (Infinite Warfare's "cs" colour map,
    // Drobot 2017 slides 109-111: v <= 0.1 a non-metal's F0, above it the metal fraction (v - 0.1)
    // / 0.9; measured on weapons to Black Ops 7: dielectric 8-12/255, metal ~250): the metalness
    // read from the colour's alpha, MetalEncoding::ReflectanceLinear. Not with layers, a cutout or
    // a blend (their alpha may be an opacity), nor a placeholder colour ($white). A colour map whose
    // format holds no alpha (BC1 cloth and lenses: alpha 255, full metal) loses it when the sidecar
    // is written, its image's format known then (Materials::WithColourAlpha)
    inline void ColourReflectance(Materials::Description& D)
    {
        if (D.Albedo.Empty() || D.Albedo.Path.find('$') != std::string::npos || !D.Metalness.Empty() || !D.Specular.Empty() ||
            !D.Layers.empty() || D.Alpha != Materials::AlphaMode::Opaque || !D.AlphaMap.Image.Empty())
            return;
        D.Metalness = { D.Albedo.Path, 3, false };
        D.MetalEnc = Materials::Description::MetalEncoding::ReflectanceLinear;
    }
}
