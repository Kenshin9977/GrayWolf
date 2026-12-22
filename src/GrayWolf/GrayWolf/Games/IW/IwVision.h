#pragma once

// A level's vision set as the Infinity Ward engine keeps it from Modern Warfare 2019 on: lines of a dvar's hash and a
// quoted value, in a rawfile vision/<map>.vision or a visionset asset. The names are Infinite Warfare's (its exe holds
// them) without r_; the fog's scattering ones were found by their hash.

#include "MapScene.h"

#include <functional>
#include <string>

namespace IwVision
{
    // Text's lines into Out.Dvars by name (0x<hash>, or Modern Warfare 2019's letters, for one unnamed). From Vanguard
    // on a key is #x0<FNV-1a 64 of the name>; Modern Warfare 2019's is a u32 of an unknown hash written with K to T for
    // 0 to 9: named by its place, the file's order being Vanguard's and Modern Warfare III's
    void Parse(const std::string& Text, Maps::Vision& Out);

    // Scene.Vision's dvars made into the game's own metering (IwLook::Exposure) and fog (IwLook::DvarFog, when the
    // vision has no fogatmosphericscattering: that formula is not read, counted map_fog_atmospheric). A baked light of 1
    // is 1 000 cd/m^2, or 1 on a map whose median light, on an albedo of 0.3, falls in its range as that alone
    // (mp_bio_lab; inferred). False: the vision gives no range
    bool Look(Maps::MapScene& Scene, const std::function<size_t&(const std::string&)>& Count);
}
