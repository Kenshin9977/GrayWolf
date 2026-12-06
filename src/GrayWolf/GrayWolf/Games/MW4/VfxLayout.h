#pragma once

#include "Games/IW/Vfx.h"

namespace MW4
{
    // Modern Warfare 4's particlesystem (0x80): Black Ops 7's, two modules' data larger, and since
    // the 2026-12-04 update a module more at type 73 and the material's atlas 8 bytes earlier
    const Vfx::Layout& VfxLayout();
    // the campaign's (its own exe, as November's multiplayer): no Volumetric module
    const Vfx::Layout& CampaignVfxLayout();
}
