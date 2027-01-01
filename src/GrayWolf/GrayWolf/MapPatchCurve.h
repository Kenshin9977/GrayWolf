#pragma once

// A patch grid that is a divided curve, given back its control points. Black Ops III's map compiler
// divides a "curve" patch into a grid of triangles; a grid is taken for one only where dividing the
// control points found gives every one of its points again, its UVs with them, and where it is known to be one
// (PatchGrid::Divided): a source has round meshes too, which stay meshes.

#include "MapRadiantJoin.h"

#include <vector>

namespace Maps
{
    // Sets G.Curve (and its size and smoothness) where G is a divided curve. Whether it is one.
    bool FindCurve(PatchGrid& G);
}
