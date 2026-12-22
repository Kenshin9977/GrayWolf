#pragma once

// Vanguard's live readers (LiveGame.cpp) as its disk game reaches them: the material reader (a
// model's, a map's) and the lookup a name-only material header's images come from.

#include "GameReaders.h"
#include "Games/IW/IwLayerStack.h"

namespace S4Readers
{
    // the images the techsets_ zones' books give a material this zone names only (",name"):
    // set by the disk game while its zone is served
    extern thread_local GameReaders::ImagesElsewhereFn ImagesElsewhere;
    // ... and its technique set, sort key, flags and constants
    extern thread_local IwLayerStack::ElsewhereFn RecordsElsewhere;
    const XMaterial_t ReadXMaterial(uint64_t MaterialPointer);
}
