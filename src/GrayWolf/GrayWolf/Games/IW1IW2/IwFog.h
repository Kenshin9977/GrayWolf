#pragma once

// The fog a CoD1 or CoD2 map stands in, read from its script's source (maps/<map>.gsc):
// setExpFog(density, r, g, b, time) and setCullFog(start, end, r, g, b, time).

#include "MapScene.h"

#include <string>

namespace IW12
{
    // The fog main() sets: its last setExpFog, else its first setCullFog (where a script has both,
    // the cull one is for slow machines: demolition, duhoc_assault, tankhunt). A main() without one:
    // the first set at once (time 0) by a function it starts, in its order (hill400_assault's fog()).
    // False: none (an event's fog, set elsewhere, is never taken).
    bool StandingFog(const std::string& Script, Maps::Fog& Out);
}
