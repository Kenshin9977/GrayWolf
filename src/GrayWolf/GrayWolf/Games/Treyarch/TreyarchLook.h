#pragma once

// A Treyarch level's look as its scripts and vision files give it (World at War's lineage: Black Ops):
// maps/createart/<map>_art.gsc (maps/mp/createart/ for a multiplayer map) sets the height fog
// (setVolFog, from the variables assigned before its first call) and names the vision set
// (VisionSetNaked); vision/<name>.vision, when the map's zone holds it, the post's dvars, one per
// line (r_filmSaturation "0.6737 0.7509 0.6105").

#include "MapScene.h"

#include <functional>
#include <string>

namespace TreyarchLook
{
    // a script's text without its /* */ and // comments
    std::string Uncommented(const std::string& Text);
    // RawFile (0xc: name -1, len 4, buffer -1 at 8) streamed with the name after it, then len bytes of
    // text, in a whole zone's bytes ("" when absent; a compressed one is given as it is)
    std::string StreamedRawfile(const uint8_t* Zone, size_t Size, const std::string& Want);
    // the fog and the vision set's name an art script sets ("" when it names none)
    bool ParseArtScript(const std::string& Text, Maps::Fog& Fog, std::string& VisionName);
    // the vision set that stands once a zombies client script (clientscripts/<map>.csc) has run: of those
    // it applies (zombie_vision_set_apply(name, priority)) and never removes, the one of the highest
    // priority, in lower case; "" when it applies none
    std::string StandingVision(const std::string& ClientScript);
    // the fog a client script sets outside any condition (an if's else counts: zombie_coast's blizzard over)
    bool StandingFog(const std::string& ClientScript, Maps::Fog& Fog);
    // the renderer dvars an art script's main() sets that the level's light reads
    struct Tweaks
    {
        float SkyKelvin = 6500;   // r_skyColorTemp: the sky's colour temperature
        bool Grid = false;        // r_lightGridEnableTweaks: the light grid's next two
        float GridIntensity = 1, GridContrast = 0;
        float SunLight = -1;      // r_lightTweakSunLight: the sun's strength in place of worldspawn's (below 0: not set)
    };
    Tweaks ParseTweaks(const std::string& Text);
    // the exe's colour temperature matrix (from 6500 K; a colour is a row): the film's and the sky's
    void ColorTemperature(float Kelvin, float Out[9]);
    // the r_film* and r_sCurve* dvars of a .vision file
    void ParseVision(const std::string& Text, Maps::Vision& Vision);
    // Scene's fog and vision from its rawfiles: Rawfile(name, text) gives one ("" when absent); the
    // art script's tweaks returned
    Tweaks Read(Maps::MapScene& Scene, const std::function<std::string(const std::string&)>& Rawfile);
    // Vision.Film from its dvars as Black Ops' exe makes its post (read 2026-12-18 off BlackOps.exe
    // and code_post_gfx's pixel shaders): the S-curve pass (white point 8) then the film LUT (three
    // colour matrices: colour temperature, hue, saturation, tint and contrast per zone)
    void BlackOpsPost(Maps::Vision& Vision);
}
