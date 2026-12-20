#pragma once

#include "Games/T6/Water.h"
#include "MaterialDescription.h"

// Black Ops II's materials that take no light (Unlit.cpp): lamps, signs, skylines, screens, glows,
// and the stains that darken what is under them.
namespace T6Unlit
{
    // mp_magma's lava (cod7emissiveflow), whose shader looks its light up in a gradient by three maps: LavaImage
    // bakes it at time 0 into two images of the Scene, its crust (LavaCold) and its flow (Lava), for Describe
    constexpr uint32_t Lava = 0x4C617661, LavaCold = 0x4C617663, LavaHi = 0xD1BF3646, LavaLo = 0xD1BF35C4, LavaNoise = 0x73502222, LavaGradient = 0xD0F61C30;
    inline bool Molten(const std::string& Techset) { return Techset.find("cod7emissiveflow") != std::string::npos; }
    bool LavaImage(Maps::MapScene& Scene, Maps::Material& Material, const T6Water::Texels& Hi, const T6Water::Texels& Lo,
        const T6Water::Texels& Noise, const T6Water::Texels& Gradient);
    void Describe(const Materials::Source& M, Materials::Description& D);
}
