#pragma once

// A Treyarch level's placed effects (Black Ops' lineage) as lights and quads for the map export:
// where its createfx client script places each (clientscripts/createfx/<map>_fx.csc: origin,
// angles, fxid), which effect an fxid loads (clientscripts/<map>_fx.csc: level._effect[id] =
// loadfx(path)), and from an effect's JSON (TreyarchEffects.h' ReadEffect) its omni lights (a
// point light: colour, radius) and, for a scripted placement, its oriented sprites (a quad facing
// the effect's forward axis, half sizes as the game's sprite size). graywolf-tools docs/games/T5.md.

#include "MapScene.h"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace TreyarchMapEffects
{
    struct Placement
    {
        std::string Id, Fx;       // the fxid, the effect it loads
        std::string State;        // "" placed at load; else what starts it ("scripted: sip")
        float Origin[3] = { 0, 0, 0 };
        float Angles[3] = { 0, 0, 0 };   // pitch, yaw, roll (degrees)
    };
    struct Quad
    {
        std::string Material;
        float Offset[3] = { 0, 0, 0 };   // in the effect's axes (forward, left, up)
        float Half[2] = { 0, 0 };        // along left, up
        float Color[4] = { 1, 1, 1, 1 };
        float Uv[4] = { 0, 0, 1, 1 };    // u0, v0, u1, v1: its atlas' first frame (the element's start index)
    };
    struct Parts
    {
        std::vector<Maps::Light> Lights;   // in the effect's axes (Origin an offset)
        std::vector<Quad> Quads;
    };

    // level._effect ids to effect paths
    std::map<std::string, std::string> EffectIds(const std::string& FxScript);
    // the createfx placements (fxid resolved through Ids; one unknown kept with an empty Fx)
    std::vector<Placement> CreateFx(const std::string& CreateFxScript, const std::map<std::string, std::string>& Ids);
    // a script_struct's origin and angles from the entity string, by targetname
    bool Struct(const std::string& MapEnts, const std::string& TargetName, float Origin[3], float Angles[3]);
    // an effect's lights and (Quads) oriented sprites from its JSON; an effect with no light but
    // looping glows (billboard sprites of a gfx_fxt_light_* material: a lamp's halo) its brightest one as a point light (Def "glow":
    // a stand-in, the game lights nothing there)
    Parts Read(const std::string& EffectJson, bool Quads);
    // the effect's axes (rows forward, left, up) from its angles, as the game's AnglesToAxis
    void Axis(const float Angles[3], float Axis[9]);
}
