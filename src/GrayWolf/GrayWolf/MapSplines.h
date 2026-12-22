#pragma once

#include "ByteView.h"
#include "MapScene.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Models laid along a curve (roads, kerbs, cables, fences, trims): the engine places them with the
// identity and bends their vertices in the vertex shader (SplinedModel_DeformVertexPos in Modern
// Warfare II's). A game's reader fills these from its own records; the bending is one for all.
namespace Maps
{
    // A cubic piece of a curve, in a frame of its own (ToWorld)
    struct SplineSegment
    {
        float Start = 0, Length = 1;                         // where it starts along the curve, how long it is
        float Curve[4][3] = {};                              // the point at t (0 to 1): the constant first, t^3 last
        float Tangent[3][3] = {};                            // the direction at t: t^2 first, the constant last
        float Bank[4] = {};                                  // the roll about the direction (radians): the constant first
        float ToAligned[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };  // directions into the frame: row k scaled by the direction's component k
        float ToWorld[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };    // the frame's axes in world space, as rows
        float Origin[3] = { 0, 0, 0 };
        float Turn[2][4] = { { 0, 0, 0, 1 }, { 0, 0, 0, 1 } };   // the quaternions at its ends (Up::Turned)
    };

    // How one placed model is bent
    struct SplineBend
    {
        enum class Up { World, Turned, Fixed };   // what is up along the curve: Z, the segments' quaternions, Angles
        std::vector<SplineSegment> Segments;
        int Number = 0;            // the game's number of it
        int Axis = 0;              // which of the model's axes lies along the curve: 1 -X, 2 Y, 3 -Y, 4 Z, 5 -Z, else X
        float Scale = 1;
        float Offset[3] = { 0, 0, 0 };   // added once scaled (along, left, up)
        float Stretch = 1;         // along the curve, after Offset
        float Start = 0;           // where the model starts along the curve
        Up UpFrom = Up::World;
        float Angles[3] = { 0, 0, 0 };   // pitch, yaw, roll in degrees (Up::Fixed)
        bool Prefab = false;       // the model placed in a prefab before it is bent (Cold War)
        float PrefabScale = 1, PrefabAxis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, PrefabOrigin[3] = { 0, 0, 0 };
        float Centre[3] = { 0, 0, 0 }, Half[3] = { -1, -1, -1 };   // the game's own bounds of the bent model, Half < 0: unknown

        // Pos and Normal (model space) as the game draws them, in world space
        void Bend(const float Pos[3], const float Normal[3], float OutPos[3], float OutNormal[3]) const;
    };

    // The spline buffers as the vertex shaders read them, floats throughout (GpuSplinedModelInstance and
    // GpuSplineSegment: Black Ops 4, Cold War, Modern Warfare (2019), Vanguard); a title's sizes tell its
    // additions. Record 0 stands for none
    struct SplineBuffers
    {
        // 48; 64 in Vanguard: angles 0x34 (when 0x30 is above 0); 100 in Cold War: the prefab's scale 0x30, origin 0x34, axes 0x40
        int64_t InstanceSize = 48;
        int64_t SegmentSize = 192;   // 224 in Vanguard: its ends' quaternions at 0xc0
        ByteView Image;
        int64_t Instances = -1, Segments = -1;   // offsets in Image
        uint32_t InstanceCount = 0, SegmentCount = 0;
        // how instance N is bent (no bounds); nullptr when its records do not read
        std::shared_ptr<SplineBend> Bend(uint32_t N) const;
    };

    // The scene's bent instances (Instance::Bend) put in place, their models read: one the curve only
    // moves, turns and scales evenly keeps its model; the others get a bent copy of their own
    // (<model>_spline_<n>). One no record says how to bend goes under a hidden group.
    // Counted: map_splines_*; map_splines_off_bounds: a bent model outside the bounds the game keeps for it (sharp
    // bends: the game's are rough there). Returns how many went under the hidden group
    size_t BendSplines(MapScene& Scene, std::map<std::string, size_t>& Counters);
}
