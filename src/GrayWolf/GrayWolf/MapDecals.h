#pragma once

#include "MapScene.h"

#include <functional>

// The decals a game projects on its world as it draws (Treyarch's volume decals since Black Ops III: dirt,
// stains, cracks, painted lines): a box with a material, no mesh. Here they become meshes: what of the world
// and of the placed models lies in each box, cut out of their triangles, on the box's own UVs.
namespace Maps
{

    // Scene.Decals cut out of the world and the placed static models into world meshes ("decals_<n>"), their fade
    // and their paint in the vertices' alpha. Takes: whether a decal shows on a material (not on water or glass:
    // the game draws them over its depth). Returns how many show somewhere
    size_t ProjectDecals(MapScene& Scene, const std::function<bool(const std::string& Material)>& Takes);
}
