#pragma once

#include "ByteView.h"
#include "Games/IW/IwCamoBook.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// How a camo of Modern Warfare III (2023) is laid on a weapon, read in the weapons' pixel shaders (the record they take
// of the worn camo, ByteAddressBuffer t62 space1, 324 bytes: 728 shaders of techsets_global_stream_mp, one code): up to
// three layers over the weapon material's own, each kept to a channel of the material's camo mask. Modern Warfare II's
// (2022: t58, 368 shaders) do the same with the same asset and record.
namespace MWIIICamo
{
    // The material's side: a word of one of its constants, its bits that tell how it takes a camo kept in a byte
    // (XMaterial_t::TakesCamo), and its camo mask's image slot ("<material>_cm")
    inline constexpr uint32_t MaskSlot = 0x32;
    enum : uint8_t
    {
        Masked = 1,          // 0x80: it has a camo mask
        Replaces = 2,        // 0x100 << k: the camo's layer k starts the surface in place of its own first layer
        Layer = 0x10,        // 0x4000 << k: it takes the camo's layer k
        SecondUv = 0x80,     // 0x20000: the camo is laid by its second UV set
    };
    constexpr uint8_t Takes(uint32_t Word) { return (uint8_t)((Word >> 7 & 0x0f) | (Word >> 10 & 0xf0)); }
    // where a game keeps that word: the constant's semantic, its component, and the byte of it. Modern Warfare II's has
    // the same bits six places lower
    struct Place
    {
        uint32_t Semantic = 0, Component = 0;
        uint8_t (*Takes)(uint32_t Word) = nullptr;
    };
    inline constexpr Place ModernWarfareIII{ 0x24, 0, [](uint32_t W) { return Takes(W); } };
    inline constexpr Place ModernWarfareII{ 0x1c, 1, [](uint32_t W) { return Takes(W << 6); } };

    // The grid of each array image of a camo (a flipbook's) into the camo's JSON: "grid" [columns, rows]. Slices: an image
    // slot's record in the zone, -1 for none
    void Grids(const ByteView& Image, int64_t Camo, const std::function<int64_t(int64_t Field)>& At, IwCamoLook::Json& Out);

    // The name of a camo by its asset hash (60 bits), among the numbered families its named ones show (jup_camo_08a,
    // jup_camo_ob_comp_04, jup_camo_specialh): "" when none has it. 79 of those the name database lacks, the masteries
    // Gilded, Forged and Borealis with them
    std::string NameOf(uint64_t Hash);

    // The localize keys a camo without a camo item may be named by, and the zones of the language's that hold them
    std::vector<std::string> NameKeys(const std::string& Camo);
    const std::vector<std::string>& NameZones();

    // What wears such a camo, for IwCamoBook
    IwCamoBook::Maker Wears();
}
