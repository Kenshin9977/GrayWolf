#pragma once

#include "Games/IW/Vfx.h"

namespace IW9
{
    // Modern Warfare II's ParticleSystemDef (vfx, 0x80) and its 72 module types; Campaign: the
    // campaign build's (sp22-cod.exe, the iw9_sp tables)
    const Vfx::Layout& VfxLayout(bool Campaign = false);
}
