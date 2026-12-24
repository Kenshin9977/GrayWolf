#pragma once

#include "ByteView.h"
#include "CoDAssetType.h"
#include "MapScene.h"

#include <functional>
#include <map>

// What stands around a level of Black Ops 4 and Cold War, off the first state of its lighting asset (the
// skies, the height fog, the sea's water), and the decals the level projects on its world (Black Ops III
// too, off its GfxWorld).
namespace Treyarch
{
    // Places in a lighting state. SunYaw: the sun's, degrees. Skies: four entries of 0x28 bytes, an XModel*, at +8
    // where the sun is in its panorama (degrees): the sky is turned by the sun's yaw less it (inferred, by the
    // brightest texels: mp_frenetic's at 14.4, 35 degrees up as its sun, its entry 13.5).
    // Fog: eleven floats {start, base height, half distance, half height, A, the sky's half height, B, colour in the
    // unit of the sun's light, C}. With FogLeast (Black Ops 4, read in its exe and shaders: 0x34a1d51, 0x34a4739, every
    // forward pixel shader) A and B are the least the fog lets through, of the world and of the sky, C is not the fog's.
    // Without (Cold War, inferred from the values): A the sky's most opacity, B unread, C the world's.
    // Sea: what the water scatters, per inch (rgb), its height, what it absorbs (rgb).
    struct AirFields
    {
        int64_t SunYaw, Skies, Fog, Sea;
        bool FogLeast = false;
    };
    // the sky's turn (Scene.Sky.Look.Turn: the entry of the model named), the fog and the sea
    void AirOf(ByteView Image, int64_t State, const AirFields& F, int SkyEntry, Maps::MapScene& Scene);

    // The sky model's panorama, which its shader reads toward the view and never by the model's UVs (the shading
    // table's "sky_" fields, Row its technique set's row): the scene's sky image, as Black Ops III's
    void SkyOfModel(Maps::MapScene& Scene, const std::function<const std::map<std::string, std::string>*(const std::string& Techset)>& Row);

    // A GfxWorld's projected decals: Count records of Size bytes from List. Axis: three unit rows, then the origin
    // (nine and three floats); Half: the half sizes; Feather, Reveal (offset and size of its tile in the
    // painted atlas), Uv: the corners (eight floats: Maps::DecalBox's U and V) or, Placed, offset and size;
    // Facing: the least cosine (-1: 0.5). Paint: the atlas image, one channel, its pixels' pointer and its width
    // (u16, the height after it) in the image. All read off the decals' own pixel shaders (Cold War's names:
    // volDecalInstanceBuffer, volDecalRevealTexture)
    struct DecalFields
    {
        int64_t Count, List, Size, Axis, Half, Feather, Reveal, Uv;
        bool Placed;
        int64_t Facing, Material, Paint, PaintPixels, PaintWidth;
    };
    // a projected decal's material, under a name of its own: the same one may exist for a mesh ("mc/", "vd/")
    std::string DecalMaterial(Maps::MapScene& Scene, XMaterial_t M);
    // into Scene.Decals (Maps::ProjectDecals makes them meshes); MaterialAt gives a material pointer's name
    void Decals(ByteView Image, int64_t World, const DecalFields& F, const std::function<uint64_t(int64_t)>& PointerAt,
                const std::function<int64_t(uint64_t)>& Off, const std::function<std::string(uint64_t)>& MaterialAt, Maps::MapScene& Scene);
}
