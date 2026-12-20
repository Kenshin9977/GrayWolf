#pragma once

// Black Ops' water technique sets, shared by its map reader (which gives them what they reflect) and
// its material adapter (which describes them).

#include <cstdint>
#include <string>

namespace T5Water
{
    // The semantic of the panorama the map reader adds to a water material's textures (ours, no hash
    // of the game's): the cube it reflects, its texels as stored (the shaders square them)
    constexpr uint32_t Environment = 0x57415452;        // "WATR"
    constexpr uint32_t CustomReflection = 0xF9732228;   // customReflectionMap (wc_cod7water_cp)

    inline bool Has(const std::string& Techset, const char* Part) { return Techset.find(Part) != std::string::npos; }
    inline bool Cod7(const std::string& T) { return Has(T, "cod7water"); }
    inline bool Flow(const std::string& T) { return Has(T, "sw_waterflow"); }
    inline bool Stagnant(const std::string& T) { return Has(T, "sw_water_stagnant"); }
    inline bool Ledge(const std::string& T) { return Has(T, "sw_rainfall_ledge"); }
    inline bool Old(const std::string& T) { return T == "wc_water" || T == "mc_water"; }
    inline bool Caustics(const std::string& T) { return Has(T, "caustics_above_animated"); }
    inline bool Reflects(const std::string& T) { return Cod7(T) || Flow(T) || Stagnant(T) || Ledge(T) || Old(T); }
}
