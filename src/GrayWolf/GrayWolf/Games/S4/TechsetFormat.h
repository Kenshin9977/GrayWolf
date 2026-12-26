#pragma once

// Vanguard's techsets (Techsets.h, Games/S4/TechsetFormat.cpp)

#include "Techsets.h"

#include <memory>

namespace S4
{
    std::shared_ptr<const Techsets::Format> TechsetFormat();
}
