#pragma once

// The fx kind for the Infinity Ward engine's 64-bit FxEffectDef (Ghosts, Advanced Warfare, Modern
// Warfare Remastered): an effect read from the relocated zone into the JSON the Treyarch reader
// writes (TreyarchEffects.h) - its element counts and lifetime, then each element (looping,
// one-shot, emission) with its type, flags, spawn and life timings, ranges, atlas, velocity and
// visual state samples, what it draws or plays by name (materials, models, effects, sounds, light
// definitions) and its trail, spark fountain or spot light definition. Values are the stored ones
// (angles in radians, times in milliseconds, ranges as base and amplitude), a colour scaled to
// 0..255 as the others write theirs. The layouts are x64-zt's structs (zonetool's IW6, S1 and H1
// structs.hpp), every offset a pointer or a count sits at checked against the game's zonekit
// table (Layout).

#include "Games/Treyarch/TreyarchEffects.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace IwEffects
{
    struct Layout
    {
        const char* Game = "";
        int64_t Elements = 0x38;                // FxEffectDef: the element array (counts at 0x14, 0x18, 0x1c)
        int64_t ElemSize = 0;                   // FxElemDef
        int64_t Inserted = 0;                   // bytes before the atlas (WWII 8: a range), moving the rest
        // bytes the title adds inside the element's head, each at an offset of MWR's head ({offset,
        // count}; MW2 Campaign Remastered: 4 at the offset radius, 8 at the spawn angles), and how
        // far they move the fields after the head (its pointers, aligned: -1 as Inserted)
        std::vector<std::pair<int64_t, int64_t>> HeadGaps;
        int64_t TailShift = -1;
        // the order of the effect's three counts (0x14..0x1c) and of their elements
        std::vector<const char*> Groups = { "looping", "oneShot", "emission" };
        int64_t VelSample = 0x60, VelFirst = 0; // FxElemVelStateSample, where its local and world frames start
        int64_t VisState = 0;                   // one FxElemVisualState (a sample is two: base, amplitude)
        bool EmissiveRgb = false;               // the state's colour followed by emissiveScale[3] and a pivot (S1, H1), else by unlitHDRScale
        int64_t DecalStride = 0, DecalMaterials = 0;   // a decal's mark visuals (materials per record)
        int64_t TrailVertCount = 0x14;          // FxTrailDef's vertCount (the fields before it are its floats)
        // its verts pointer, indCount and inds pointer (-1: 4, 0xc and 0x14 after vertCount), and
        // whether the two floats before vertCount are the head and tail fading factors
        int64_t TrailVerts = -1, TrailIndCount = -1, TrailInds = -1;
        bool TrailFading = true;
        std::vector<const char*> Types;         // the game's element types by number, the names the preview reads
        struct Bit { uint32_t Mask; const char* Name; };
        std::vector<Bit> Flags;
        uint32_t RunMask = 0x1c0;               // flags' run-relative field, from bit 6
        // the VectorField asset: 0, Ghosts' (0x50: name, data 8, min 0x10, max 0x1c, cell size
        // 0x28, numEntries 0x34, flags 0x40, type 0x44); else its sub fields' size (AW, MWR 0x50,
        // WWII 0x40: data 0, min 8, max 0x14, cell size 0x20, numEntries 0x2c, flags 0x38, type
        // 0x3c) under a 0x30 head (name, sub fields 8, bounds 0x10, count 0x28)
        int64_t VectorSub = 0x50;
    };

    // Where a zone's vector field assets are (their zone offset by name): the vector field
    // elements name theirs, which the zone (most often) holds
    using FieldIndex = std::map<std::string, int64_t>;

    const Layout& Ghosts();
    const Layout& AdvancedWarfare();
    const Layout& ModernWarfareRemastered();
    const Layout& WorldWar2();
    const Layout& ModernWarfare2CampaignRemastered();

    // The FxEffectDef at Pos as JSON text (Name its name); false when its elements are not in the
    // zone. Fields: the zone's vector fields, written with the elements naming them.
    bool ReadEffect(const Treyarch::EffectZone& Z, const Layout& L, int64_t Pos, const std::string& Name, std::string& Json,
                    const FieldIndex* Fields = nullptr);
    // The VectorField at Pos as JSON text ({"vectorField": Name, "vectorFieldDef": ...}, what an
    // element's visual carries): written beside the effects, for those of other zones naming it
    bool ReadVectorField(const Treyarch::EffectZone& Z, const Layout& L, int64_t Pos, const std::string& Name, std::string& Json);
}
