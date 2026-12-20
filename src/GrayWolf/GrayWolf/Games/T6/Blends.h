#pragma once

#include "Games/T6/Water.h"
#include "MaterialDescription.h"

// Black Ops II's lit materials made of two pictures (Blends.cpp): rocks of two tiles, wet ground,
// burning embers, vehicles' paint, water running over walls. Their images bear names of their own, so the general table took a wrong one.
namespace T6Blends
{
    constexpr uint32_t PaintGradient = 0x12522638;   // PaintGradientMap: a two-tone paint's colour by n.v
    inline bool Painted(const std::string& Techset) { return Techset.find("vehicle_paint") != std::string::npos; }
    // A two-tone paint's one colour out of its gradient, for the adapter ("graywolfPaint"): the mean over
    // a sphere seen from afar, a choice (the game's turns with the view)
    void PaintColor(T6Water::Blocks& Constants, const T6Water::Texels& Gradient);
    void Describe(const Materials::Source& M, Materials::Description& D);
}
