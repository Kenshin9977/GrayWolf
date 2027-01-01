#pragma once

// The level names of the games from Modern Warfare (2019) on (IDiskGame::LevelNames): each level's presence string,
// PRESENCE/<ZONE>, in its language's code_post_gfx zone ("mp_sat_roji": PRESENCE/MP_SAT_ROJI, "Toshin"). The key is
// kept as text up to Modern Warfare II and Vanguard, as the 63 bits of its asset hash by Black Ops 6 and 7, 60 by
// Modern Warfare III (localize_<hex>, or the key itself once the names package knows it: both are looked up).

#include "DiskGame.h"
#include "Games/IW/IwctxReaders.h"

#include <format>

namespace IwLevelNames
{
    // English when the install has it (a game's English zones are eng_, or ens_ from Black Ops 6), else the install's
    // language; a level's transient, entity and server zones take its name
    template <uint64_t Mask = 0x7FFFFFFFFFFFFFFFull>
    const DiskGame::IDiskGame::LevelNaming* Presence()
    {
        static const DiskGame::IDiskGame::LevelNaming Naming = [] {
            DiskGame::IDiskGame::LevelNaming N;
            N.From = { "???_code_post_gfx" };
            N.Before = { "eng_code_post_gfx", "ens_code_post_gfx" };
            N.Keys = { { "*", { "PRESENCE/{NAME}" } } };
            N.Hashed = [](const std::string& Key) { return std::format("localize_{:x}", IwctxReaders::AssetHash(Key) & Mask); };
            N.ByFileName = { "mp_*", "zm_*", "cp_*", "sp_*", "wz_*" };
            N.PartsOnly = true;
            return N;
        }();
        return &Naming;
    }
}
