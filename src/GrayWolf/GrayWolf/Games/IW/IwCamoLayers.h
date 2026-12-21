#pragma once

// The layers of a camo of Black Ops 6 and 7, Modern Warfare 4 and III, and what moves in them, into
// the camo's JSON (ZonekitZone::CamoLayout's Extra): what each image is ("usage", "layer" in its
// slot), "layers" (how each is laid: UV scale, offset, rotation, tint, mask) and "animation" (the
// tracks the weapon's shader computes from time, and those its materialanimation drives).
//
// The asset holds its fields as arrays, one value a layer. Their reading: the weapon techsets'
// pixel shaders of Black Ops 7 (StructuredBuffer<GfxCamoLayerData>, t76 space1), each field then
// held against every camo of the game (graywolf-tools docs/games/BO7, "Camos"); the materialanimation's, the
// exe's functions that run it.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>

#include "ByteView.h"

namespace IwCamoLayers
{
    using Json = nlohmann::ordered_json;

    struct Layout
    {
        int Layers = 7, Kinds = 5;   // its images: Kinds arrays of Layers pointers from Images
        int64_t Images = 8;
        int64_t Distortion = 0x120;       // image*: the UV distortion map, one for the camo
        int64_t MaterialLayer = 0x148;    // u32: the weapon material's layer it covers, from 1 (0: no such layer); -1: not held
        int64_t Flags = 0x164;            // u32; -1: not held by layer (CamoFlags alone)
        int64_t CamoFlags = 0x144;        // u32, the camo's
        int64_t Tint = 0x180;             // u8[4]
        int64_t Placement = 0x19c;        // f32[4]: UV scale, offset
        int64_t Rotation = 0x20c;         // f32, radians
        int64_t CentredScale = 0x298;     // f32[2]: scale about the UV (0.5, 0.5)
        int64_t TurnTime = 0x2d0;         // f32: ms a turn, 0 none
        int64_t ScrollTime = 0x2ec;       // f32[2]: ms a UV unit, 0 none
        int64_t FlipbookTime = 0x324;     // f32: ms the whole sheet
        int64_t Columns = 0x340, Rows = 0x347;   // u8: the sheet's
        int64_t MaskEdge = 0x36c;         // f32[2]: the mask's {edge width, -}, or its wave's {amplitude, base}
        int64_t Emission = 0x3a4;         // f32[3]: the emissive image's colour
        int64_t DistortionScroll = 0x3fc, DistortionScale = 0x404;   // f32[2], the camo's: UV a second, UV scale
        int64_t DistortionAmount = 0x40c; // f32: how far the distortion map moves the layer's UV
        int64_t Depth = 0x428;            // f32: the layer's depth under the surface (its UV moves with the view)
        int64_t FresnelPower = 0x444, FresnelScale = 0x460;   // f32; -1: not held
        int64_t SecondaryEmission = 0x47c;   // f32: the fifth image's, as emission; -1: not held
        int64_t SecondaryRange = 0x498;      // f32[2]: the fifth image's blue, {scale, base}; -1: not held
        // the Flags' bits past the images' (0-4) named: read in the weapon shaders of Black Ops 7, 6 and Modern Warfare 4;
        // elsewhere the flags are written as they are
        bool NamedFlags = true;
        int64_t Animation = 0x128;        // materialanimation*
        int64_t ParamsList = 8, ParamsCount = 0x10;   // materialanimationparams: {its records, their u32 count}
        bool ReadsAnimation = true;       // the materialanimation's own layout is this one (0x88 records)
        int64_t RecordBytes = 0, RecordScale = 0x78;   // a record's bytes from 0x71 on, moved; its emission scale
    };
    const Layout& BlackOps7();
    const Layout& BlackOps6();
    const Layout& ModernWarfare4();
    const Layout& ModernWarfareIII();

    // Camo at Pos of the zone Image; At: a pointer field's target in the zone, -1 for none or
    // another zone's
    void Describe(const ByteView& Image, int64_t Pos, const Layout& L, const std::function<int64_t(int64_t Field)>& At, Json& Out);
}
