#pragma once

// Black Ops 4's effect names that no name index holds. An effect is stored by the 60-bit FNV-1a of
// its name (fire/fx_fire_..., the folders kept); these names were found offline by hashing
// candidates against the hashes of the effects of the local zones: Black Ops III's effect names
// (a --type fx export of its install) and their basenames in each known folder, as fx_, fx7_ and
// fx8_, with or without a common suffix (_os, _zmb...). Each one hashes to an effect a zone holds:
// a match at 60 bits, not a guess.

#include <cstdint>

namespace Bo4EffectNames
{
    // The name of the effect with this 60-bit hash, nullptr when unknown
    const char* Find(uint64_t Hash);
}
