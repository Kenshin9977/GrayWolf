#pragma once

// Black Ops 7's techsets for the techsets kind (Techsets.h): TechsetFormat.cpp. Modern Warfare 4
// shares the engine with smaller records (Games/MW4/TechsetFormat.cpp): the offsets that moved.

#include "Techsets.h"

#include <memory>

namespace BO7
{
    struct TechsetOffsets
    {
        int64_t TechsetMaskWords = 5, TechsetTechniques = 0x40;
        std::vector<std::pair<int64_t, int64_t>> TechsetRaw = { { 0x8, 0x10 }, { 0x48, 8 } };
        // technique: argument count u8, its group counts (u8 each: the stable constants at ArgGroups,
        // then the resources and the last group; the perPrim and perObject constants at ArgGroups - 2
        // and - 1), the 0x8 / 0x60 records' count u8, the base slot u8 (-1: none known), the raw span
        // after the arguments
        int64_t ArgCount = 0xbe, ArgGroups = 0xbb, RecordCount = 0xc0, BaseSlot = 0xa8;
        std::vector<std::pair<int64_t, int64_t>> TechniqueRaw = { { 0x88, 0x40 } };
        std::vector<std::pair<int64_t, int64_t>> ShaderRaw = { { 0x30, 0x40 } };
        // material: every field this many bytes before Black Ops 7's
        int64_t MaterialShift = 0;
    };
    std::shared_ptr<const Techsets::Format> TechsetFormat();
    std::shared_ptr<const Techsets::Format> TechsetFormat(const TechsetOffsets& O);
}
