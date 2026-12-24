#pragma once

// The baked lighting of Black Ops III, Black Ops 4 and Cold War (no lightmaps): a level's lighting volumes, each with
// four lighting states, light it by probes, a box of the level each. A probe has a volume of texels read as an ambient
// cube (three 3D BC6H textures: the light along X, Y, Z), its exposure, the boxes it fades out over, and in Black Ops
// III and 4 its reflection cube, whose level 6 multiplies the light. With it the state's exposure (its EV limits, each
// probe's exposure) and its sun. The formulas are the lit shaders'. The records are the three games' own, one after the
// other: Layout says where each keeps them. graywolf-tools docs/games/T7/baked-lighting.md, T8/baked-lighting.md,
// T9/baked-lighting.md.

#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class CoDPackageCache;

namespace Treyarch::ProbeLight
{
    // Where a game keeps it. A lighting volume (Size bytes): state S's SSI fields at field + S * SsiStride, its probes'
    // block at Probes + S * ProbesStride, its exposure grids at Grids + S * GridsStride.
    struct Layout
    {
        const char* Source = "";    // what the .glb says of it
        const char* Format = "";    // the raw probes.json's
        // the volumes: their count and pointer from the record Read is given; their planes (Planes >= 0: a pointer
        // there; a volume's first and count at 0 and 4), else the first volume with data lights the whole level
        int64_t Count = 0, Volumes = 0, Size = 0, Planes = -1;
        int64_t SsiStride = 0, EvCmp = 0, SunPitch = 0, SunYaw = 0, SunColor = 0, SunIntensity = 0;
        int64_t Probes = 0, ProbesStride = 0, Records = 0, Boxes = 0, ProbeCount = 0, BoxCount = 0;
        int64_t Grids = 0, GridsStride = 0;
        // a probe's record: its exposure at 0; its place in the texture (scale, offset; Cold War three of each, one a
        // resolution), its boxes (first u16, count u16), then where it was captured, its
        // axes, its reach to the low and the high sides and its box's middle in a row, its texels
        int64_t ProbeSize = 0, Scale = 0, Offset = 0, ProbeBoxes = 0, Origin = 0, Texels = 0;
        int64_t Override = -1, Disabled = -1;   // u8: it goes before the others; it is off (-1: not read)
        // a box's own planes (their count at 0x60) and whether it is taken away (0x258) are followed
        bool Shapes = false;
        int64_t Cuts = -1;   // in a probe's record: the count of the planes its reflections meet, then at most 6 (normal, distance)
        // its images: one named object for the level (Black Ops III: a cube array and the X, Y, Z volumes), one keyed
        // object and a cube image a probe (Black Ops 4), three images a probe (Cold War: X, Y and Z side by side)
        enum class Images { Named, Keyed, PerProbe } Kind = Images::Named;
        int64_t VolumeImages = 0, VolumeImagesStride = 0;
    };
    extern const Layout BlackOps3, BlackOps4, ColdWar;

    struct Source
    {
        ByteView Img;
        std::function<int64_t(int64_t Field)> Follow;   // the position the pointer field at Field names, -1 none
        // an object of the packages, by its name (Named) or its key: its Bytes bytes, or null and Why
        std::function<std::unique_ptr<uint8_t[]>(const std::string& Name, uint64_t Key, uint64_t Bytes, std::string& Why)> Fetch;
    };

    // Source::Fetch from a game's packages (null: no install given), by key
    std::unique_ptr<uint8_t[]> Packaged(CoDPackageCache* Packages, uint64_t Key, uint64_t Bytes, std::string& Why);

    // The lighting of the level whose lighting record (Black Ops III: its GfxWorld) is at Record, the texels read on
    // Load, its first state with data selected (BakedLight::Select). MapEnts: the map's entity string (its
    // volume_exposure entities). Null when it has no probe.
    std::shared_ptr<Maps::BakedLight> Read(const Layout& L, Source Src, int64_t Record, const std::string& MapEnts);

    // The level's sun as its first lighting volume holds it for a lighting state (the SSI the map runs, the runtime
    // override when it has one): Sky.Sun (toward the sun), Sky.SunColor (linear, its hue) and Sky.SunBrightness (its
    // intensity). False, Sky.Sun untouched, when the level has no volume or its sun is off (no intensity).
    bool Sun(const Layout& L, const Source& Src, int64_t Record, int State, Maps::Sky& Sky);
}
