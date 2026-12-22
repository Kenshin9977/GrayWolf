#pragma once

#include "ByteView.h"
#include "MapSplines.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

// The spline models of the Infinity Ward engine (GfxWorldDpvsStatic), from Modern Warfare (2019) to
// Modern Warfare 4: an instance record names a run of curve segments; floats in the first two titles,
// packed bits over a table of ranges since. Read from each title's vertex shader
// (graywolf-tools docs/maps-export/splines.md).
namespace IwSplines
{
    // A field of a record: its u32 word, first bit, bit count (Width 0: none)
    struct Bits
    {
        uint8_t Word = 0, Shift = 0, Width = 0;
    };

    // How a title packs them. The table of ranges: five tables of floats an instance's fields index, then
    // (bias, scale) pairs from Ranges on, in the order of Segment's fields (Read)
    struct Packing
    {
        int64_t InstanceSize = 0, SegmentSize = 0, TableSize = 0;
        int64_t Along = 0, Scale = 0, Up = 0, Left = 0, Angles = 0, AngleSize = 16, Ranges = 0;
        struct { Bits Axis, Scale, Left, Up, Along, Stretch, Start, First, Count, Fixed, Angles, Table; } Instance;
        struct
        {
            Bits Start, Length, Curve[12], Tangent[9], Bank[4];
            uint8_t Aligned = 0, Turn[2] = {};   // quaternions' words (the first's third component in word 0's low half)
        } Segment;
    };

    // Where a title's GfxWorldDpvsStatic keeps them, from its start (a pointer each but Counts)
    struct Layout
    {
        const Packing* Packed = nullptr;       // nullptr: floats (Maps::SplineBuffers)
        int64_t FloatInstanceSize = 0, FloatSegmentSize = 0;
        int64_t InstanceCount = 0, SegmentCount = 0, Instances = 0, Segments = 0, Bounds = 0, Table = 0;
        bool TableInline = false;              // the table itself at Table, no pointer
        // each placement's instance number (0: none): a record a placement, the number's u32 in it and its mask
        int64_t Placed = 0, PlacedSize = 0, PlacedAt = 0;
        uint32_t PlacedMask = 0;
    };

    const Layout& ModernWarfare2019();
    const Layout& Vanguard();
    const Layout& ModernWarfareII();
    const Layout& ModernWarfareIII();
    const Layout& BlackOps6();
    const Layout& BlackOps6Campaign();
    const Layout& BlackOps7();
    const Layout& ModernWarfare4();

    // A zone's spline models
    class Reader
    {
    public:
        // Dpvs: GfxWorldDpvsStatic's offset in Image; Follow: the offset a pointer field's value leads to, below 0: none
        // Shift: how much later a build has everything but the counts
        Reader(ByteView Image, int64_t Dpvs, const Layout& L, const std::function<int64_t(int64_t)>& Follow, int64_t Shift = 0);
        // the instance of a placement (0: not a spline model)
        uint32_t InstanceOf(uint32_t Placement) const;
        // how instance N is bent; nullptr when its records do not read
        std::shared_ptr<const Maps::SplineBend> Bend(uint32_t N) const;
        // a placement added to the scene: bent (Scene.SplinedInstances) when it has an instance
        void Add(Maps::MapScene& Scene, Maps::Instance In, uint32_t Placement) const;

    private:
        std::shared_ptr<Maps::SplineBend> Unpacked(uint32_t N) const;
        bool ReadSegment(uint32_t N, Maps::SplineSegment& Out) const;
        ByteView Img;
        const Layout& L;
        uint32_t Instances = 0, SegmentCount = 0;
        int64_t InstanceAt = -1, SegmentAt = -1, BoundsAt = -1, TableAt = -1, PlacedAt = -1;
    };
}
