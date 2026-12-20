#pragma once

// The water of Call of Duty 4 and Modern Warfare 2 (wc_water): materials holding waterColor. Their colour map
// is a placeholder no water shader binds (case64blue: five CoD4 and three MW2 zones), their normal map a
// water_t, a spectrum made into waves at run time: no image.
// From water_l_sun (mp_shipment, ps_3_0 at 0xc0f8f3), display values: lerp(waterColor n.z, the reflection
// probe, saturate(lerp(envMapParms.x, .y, (1 - |n.v|)^.z))), opacity the vertex alpha.
// The probe's texel is saturate(4 rgb a), sampled toward (r.x, r.y, |r.z|). Call of Duty 4's maps give it
// (Environment, the display value: Games/IW3/DiskGame.cpp); without it (Modern Warfare 2) the map's sky takes
// its place, Blender's reflection of F0 envMapParms.x. Ours, a choice: no waves.
// Not drawn: the sun's glint.

#include "MaterialDescription.h"

#include <algorithm>

namespace Iw3Water
{
    // the panorama of the reflection probe, as one more texture of a map's material (no game's semantic)
    constexpr uint32_t Environment = 0x57415452;   // "WATR"

    inline bool Reflects(const std::string& Techset) { return Techset.find("water") != std::string::npos; }

    inline void Describe(const Materials::Source& M, Materials::Description& D)
    {
        float Color[4], Env[4];
        if (!Reflects(M.Techset) || !Materials::IwConstant(M, "waterColor", Color) || !Materials::IwConstant(M, "envMapParms", Env)) return;
        Materials::WaterSurface& W = D.Water;
        W.On = W.Unlit = W.VertexAlpha = true;
        D.Albedo = D.Normal = D.Specular = D.Emissive = D.Occlusion = D.Roughness = {};
        D.LegacySpecular = false, D.SpecularScale = 1.0f;
        D.GlossRange[0] = D.GlossRange[1] = -1.0f, D.GlossBias = 2.0f;
        D.Alpha = Materials::AlphaMode::Blend, D.Decal = false;
        D.RoughnessValue = 0.1f;
        for (int K = 0; K < 3; K++) W.Color[K] = W.Facing[K] = Materials::FromDisplay(Color[K]), W.Falloff[K] = Env[K];
        W.FalloffKind = 2;
        W.F0 = std::clamp(Env[0], 0.0f, 0.95f);
        if (const auto* E = M.BySemantic(Environment)) W.Environment = { E->Path, 0, false };
    }

    class Adapter final : public Materials::IAdapter
    {
    public:
        explicit Adapter(const Materials::IAdapter& Inner) : Inner(Inner) {}
        const char* Name() const override { return Inner.Name(); }
        Materials::Description Describe(const Materials::Source& M) const override
        {
            Materials::Description D = Inner.Describe(M);
            Iw3Water::Describe(M, D);
            return D;
        }
    private:
        const Materials::IAdapter& Inner;
    };
}
