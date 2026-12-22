#pragma once

// What a 64-bit Infinity Ward Material says besides its images (Ghosts, Advanced Warfare, WWII, Infinite
// Warfare, both Remastered): its technique set's name, its sort key, its state (how its colour pass meets
// what is drawn already, whether the game draws it at all) and its named constants; in place, or as the
// zone defining a name-only header has them (Elsewhere, the material books: IWMaterialBooks.h).

#include "CoDAssetType.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace IwMaterial
{
    // A material's state, a set of these: the game draws it nowhere but into shadow maps; its colour pass
    // multiplies the target, adds to it, mixes with it; it lies on other surfaces
    enum State : uint8_t { NoDraw = 1, Multiplies = 2, Adds = 4, Blends = 8, Layer = 16 };

    // Where a title's Material keeps them
    struct Layout
    {
        // each technique's state number (u8, 0xff none) from Techniques on: the unlit pass is technique Unlit, the
        // lit ones Lit to LitEnd - 1 (what comes after draws instances, wires, heat)
        int64_t Techniques = 0, Unlit = 0, Lit = 0, LitEnd = 0;
        // its state count (u8), the states' pointer, a state's size and where its blend factors are in it
        int64_t StateCount = 0, States = 0, StateSize = 0, StateWord = 0;
        int64_t Region = 0;                      // its camera region (u8)
        uint8_t ShadowOnly = 0, OnOthers = 0;    // the region of a material drawn into shadow maps only, of a decal
        int64_t SortKey = -1;                    // u8; -1: not read
        int64_t Techset = 0;                     // the technique set's pointer, its name first
        int64_t ConstantCount = 0, Constants = 0;   // MaterialConstantDef (0x20: name hash, char[12] name, float4)
    };
    extern const Layout Ghosts, AdvancedWarfare, WorldWar2, Remastered, CampaignRemastered, InfiniteWarfare;

    // Byte(at): a byte of the Material; Word(k): the blend word of its state k
    uint8_t StateOf(const Layout& L, const std::function<uint8_t(int64_t At)>& Byte, const std::function<uint32_t(int K)>& Word);

    // what a material book keeps of a material (IWMaterialBooks::Extra)
    struct Details
    {
        std::string Techset;
        int SortKey = -1;
        uint8_t State = 0;
        std::vector<uint8_t> Constants;
    };
    // a material another zone defines, by its name without the leading ',': set by a disk game
    extern thread_local std::function<bool(const std::string& Name, Details& Out)> Elsewhere;

    // M, the material at Pointer (its images and names read already; RawName its name as stored), given what L
    // says of it. Header: it has no image, another zone defines it
    void Fill(XMaterial_t& M, uint64_t Pointer, const Layout& L, const std::string& RawName, bool Header);
}
