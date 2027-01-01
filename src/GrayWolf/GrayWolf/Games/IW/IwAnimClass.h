#pragma once

// The animclass assets of Ghosts, Advanced Warfare and WWII: an AI's anim state
// machine, each of its states (what a script asks: "t7_attack_sprint_berserker") with the anims that answer
// it, and the sounds its anims' notes play. One JSON per asset (Kind::AnimClasses).

#include "DiskGame.h"
#include "Games/IW/IwZoneAnimOwners.h"

// Not read yet: Infinite Warfare (its anims are no script strings) and the Remastered titles (Advanced
// Warfare's layout by their tables, no zone with one met).

namespace IwAnimClass
{
    // Where the game's profile (### animclass, its state's function) has a state's fields: one state's size, its
    // count of anims (u8) and their list (8 bytes each, the anim's script string at 4), the floats after its two
    // names (WWII has two, the older games one)
    struct Layout
    {
        int64_t StateSize = 0x28, AnimCount = 0xd, Anims = 0x18;
        int Blends = 1;
    };

    void Export(const Layout& L, const IwZoneAnimOwners::ZoneView& V, const std::string& Zone, const DiskGame::Context& C, DiskGame::Totals& T);
}
