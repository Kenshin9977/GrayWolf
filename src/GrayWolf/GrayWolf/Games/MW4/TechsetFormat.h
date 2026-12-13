#pragma once

// Modern Warfare 4's techsets for the techsets kind: Black Ops 7's reading with its smaller records
// (TechsetFormat.cpp)

#include "Techsets.h"

#include <memory>

namespace MW4
{
    std::shared_ptr<const Techsets::Format> TechsetFormat();
}
