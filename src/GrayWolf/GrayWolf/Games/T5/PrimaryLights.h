#pragma once

// Black Ops' primary lights on the lightmapped world: each world surface names one (GfxSurface +
// 0x36) that the game draws over its lightmap at run time, masked by the lightmap's primary image
// (baked visibility, green). The constants follow R_SetShadowableLight (KisakBlack); the formulas
// and their proof: graywolf-tools docs/games/T5/maps-and-bo3-port.md, "Primary lights".

#include <cstdint>
#include <functional>
#include <vector>

namespace T5PrimaryLights
{
    // ComPrimaryLight (0xdc): the fields the world's shaders read
    struct Light
    {
        uint8_t Type = 0;   // 1 sun, 2 spot, 3 omni
        float Dir[3] = {}, Origin[3] = {}, CosOuter = 0;
        float Diffuse[3] = {}, Atten[4] = {}, Falloff[4] = {}, Angle[4] = {}, AAbB[4] = {};
    };

    struct Vertex
    {
        float Pos[3] = {}, Normal[3] = {}, Uv[2] = {};
    };

    // a lightmapped world triangle and its surface's primary light
    struct Triangle
    {
        Vertex V[3];
        uint32_t Light = 0;
    };

    // The sun's shadow: the casting world triangles (their vertices' Pos) binned across its direction,
    // every ray towards it being parallel. The game's near shadow map blocks what the baked
    // visibility lets through (Kino's hall, lit by it under a whole roof)
    class SunShadow
    {
    public:
        SunShadow(const float Dir[3], const std::vector<Triangle>& Casters);
        // whether a caster stands between P (moved off its surface along N) and the sun
        bool Blocks(const float P[3], const float N[3]) const;

    private:
        struct Flat
        {
            float X[3], Y[3], Depth[3];   // across the sun's direction, and along it
        };
        float D[3] = {}, A[3] = {}, B[3] = {}, MinX = 0, MinY = 0;
        uint32_t Columns = 0, Rows = 0;
        std::vector<Flat> Tris;
        std::vector<std::vector<uint32_t>> Cells;
    };

    // the light's reach at P (normal N): fades, cone, attenuation, sat(n.l) (the sun's: sat(n.l)
    // alone); 0 for a point outside the light. The sun's pass takes a shadow map near the camera and
    // fades to the same baked visibility beyond it (the sun-lit pixel shaders)
    float Reach(const Light& L, const float P[3], const float N[3]);

    // A Width x Height page (linear RGB, the lightmap's rows) of each texel's primary light: its
    // diffuse x Reach x the visibility (Vis: VisW x VisH RGBA floats, green, averaged over the
    // texel); the sun's
    // where Shadow (may be null) blocks it: 0; uncovered texels take their covered neighbours' mean (two rings). Lit: texels lit.
    // A light's colour at a place P of normal N, before the visibility: false for none
    using Shade = std::function<bool(uint32_t Light, const float P[3], const float N[3], float Out[3])>;
    // The same page of any lights (Shade; Vis's green the visibility)
    std::vector<float> BakeWith(const Shade& Of, const std::vector<Triangle>& Tris, uint32_t Width, uint32_t Height,
                                const std::vector<float>& Vis, uint32_t VisW, uint32_t VisH, size_t& Lit);
    std::vector<float> Bake(const std::vector<Light>& Lights, const std::vector<Triangle>& Tris, uint32_t Width, uint32_t Height,
                            const std::vector<float>& Vis, uint32_t VisW, uint32_t VisH, const SunShadow* Shadow, size_t& Lit);
}
