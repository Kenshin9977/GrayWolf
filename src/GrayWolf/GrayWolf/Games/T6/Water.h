#pragma once

// Black Ops II's water technique sets, shared by its map reader (which makes the images a water shows
// and reflects) and its material adapter (which describes it): the pools (wpc_cod7water_*, Black Ops'
// shader with another reflection) and the shore seas (wpc_cod7watershore_*, a shader of their own).
// Read off mp_castaway's pixel and vertex shaders, 2026-12-19: wpc_cod7water_we876z2f,
// wpc_cod7watershore_wj386f8u (the sea) and _zj16z637 (its far sheet).

#include "Games/T5/Water.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Maps { struct MapScene; struct Material; }

namespace T6Water
{
    using Blocks = std::vector<std::vector<uint8_t>>;   // a material's constants (Maps::Material::Constants)

    // The semantics of the images the map reader makes (ours, no hash of the game's): what the water
    // reflects, and a shore sea's colour and where it shows over its foam (Bake)
    constexpr uint32_t Environment = T5Water::Environment;
    constexpr uint32_t Body = 0x424F4459;    // "BODY"
    constexpr uint32_t Cover = 0x434F5652;   // "COVR"
    constexpr uint32_t BodyFacing = 0x46434E47;   // "FCNG": Body seen straight down (Body: at a grazing view)
    // The game's
    constexpr uint32_t PoolWaves = 0x1ACA8A8F;    // normalMap00
    constexpr uint32_t ShoreWaves = 0x1ACA7F0E;   // normalMapHi
    constexpr uint32_t Control = 0x67098A9B;      // controlMap: g the depth, a the water over the foam
    constexpr uint32_t Foam = 0xB1E021DF;         // shoreMap
    constexpr uint32_t CustomReflection = T5Water::CustomReflection;
    constexpr uint32_t FlowReflection = 0x0512ED3B;   // reflectionMap, a cube

    inline bool Shore(const std::string& Techset) { return T5Water::Has(Techset, "cod7watershore"); }
    inline bool Flow(const std::string& Techset) { return T5Water::Has(Techset, "cod7waterflow"); }
    inline bool Pool(const std::string& Techset) { return T5Water::Has(Techset, "cod7water") && !Shore(Techset) && !Flow(Techset); }

    // A constant by its whole name. The table keeps twelve characters of it, the same for several
    // (waterColorShallow and waterColorShallowScatter), and its hash: h = h * 33 ^ (c | 0x20) from 0
    // (customReflectionMap F9732228; waterControlVar0, controlVar1 and the other names the shaders give)
    bool Constant(const Blocks& Constants, const char* Name, float Out[4]);
    // One of the map reader's own, for the adapter: "graywolfReflect" (what the panorama's squared
    // texels are times), "graywolfColor", "graywolfFacing" (a shore sea's two colours, without a Body)
    void SetConstant(Blocks& Constants, const char* Name, const float Value[3]);

    // An image's texels as stored, from 0 to 1 (RGBA)
    struct Texels
    {
        uint32_t W = 0, H = 0;
        std::vector<float> Rgba;
        bool Empty() const { return Rgba.empty(); }
    };

    // A shore sea's colour, into Material: two constants, or with its maps read and its UVs laid flat on
    // the world (mp_castaway's: 10 036 inches a repeat, to 7 inches) a Body and a Cover image of the
    // Scene. Sun: the sun's light (linear, the lightmaps' unit), Up: how much of it a level surface gets
    // A flowing water's (wpc_cod7waterflowreflect_*, mp_concert's pixel shader): the colour under the
    // lightmap, lerp(Scatter, Shallow, F) at the depth its Control map has in the mean, F = Shallow.w +
    // DeepDelta.w (1 - n.v)^5, seen grazing ("graywolfColor") and facing ("graywolfFacing")
    void FlowColor(Blocks& Constants, const Texels& Control);
    // Muddy water (cod7debrisflow): its map lies by the world, not by the mesh's UVs; "graywolfTile" is how
    // many times it repeats over one of their units, by least squares (its turn left out)
    void DebrisTile(const Maps::MapScene& Scene, Maps::Material& Material);
    void ShoreColor(Maps::MapScene& Scene, Maps::Material& Material, const Texels& Control, const Texels& Foam, const float Sun[3], float Up);
}
