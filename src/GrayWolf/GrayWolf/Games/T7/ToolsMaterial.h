#pragma once

// A Black Ops III material as its Mod Tools hold one (Materials::ToolsMaterial): the technique set's name is the
// tools' materialType (402 of the 403 materials of zm_genesis their stock GDTs define too), its images go to the
// slots that type gives their shader textures, its other fields are read back from the material's constants.
// ToolsTypes.inc says both for each type: generated from the tools' techsetdefs and the game's shaders.

#include "MaterialDescription.h"

namespace T7
{
    // D.Tools of M; left empty for a technique set the Mod Tools have no type for
    void DescribeTools(const Materials::Source& M, Materials::Description& D);
}
