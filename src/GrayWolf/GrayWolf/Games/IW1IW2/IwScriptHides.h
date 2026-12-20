#pragma once

// What a CoD1 or CoD2 map's own script (maps/<map>.gsc) hides as the level starts: the broken
// state of a wall, a game mode's objects, a scripted building's falling parts.

#include <set>
#include <string>

namespace IW12
{
    // The targetnames (lower case) the script hides in a function before anything that waits there:
    //   getent ("demo_1","targetname") hide();      demolition
    //   wall = getentarray ("wallexploder_after","targetname"); ... wall[i] hide();      berlin
    //   array_thread (getentarray ("demo_back","targetname"), ::hider);   hider() { self hide(); }
    // After a wait it is an event's hide (the whole wall as it breaks), not taken. Inferred: that the
    // function runs at the start is not checked.
    std::set<std::string> HiddenByScript(const std::string& Script);
}
