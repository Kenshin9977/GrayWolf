#pragma once

// An Infinity Ward level's look as its files give it, Modern Warfare 2 to Infinite Warfare: the vision set
// (vision/<map>.vision, one dvar a line: r_filmContrast "1.45"), the light set its exposure is in from Advanced
// Warfare on (maps/createart/<map>_lightsets_hdr.csv, a column a set; Infinite Warfare's own is in its vision
// file), read into Maps::Vision::Dvars, then made into what the games' passes compute of it.
// The dvars are looked up without their case and their r_: the later titles' readers (their names hashed) may
// fill Dvars as they find them.

#include "MapScene.h"

#include <functional>
#include <string>
#include <vector>

namespace IwLook
{
    // every dvar of a .vision file's text into Vision.Dvars
    void ParseVision(const std::string& Text, Maps::Vision& Vision);
    // the tonemap* values of the set named Map (else the first) of a light set table (its first row the names)
    // into Vision.Dvars; false when it holds none
    bool AddLightSet(uint32_t Columns, uint32_t Rows, const std::vector<std::string>& Cells, const std::string& Map, Maps::Vision& Vision);

    // a dvar's text, "" when absent; its number, or its first Count numbers (false: Out kept)
    std::string Dvar(const Maps::Vision& Vision, const std::string& Name);
    float Number(const Maps::Vision& Vision, const std::string& Name, float Else);
    bool Numbers(const Maps::Vision& Vision, const std::string& Name, float* Out, int Count);

    // Vision.Film's metering and tone curve from the tonemap* dvars, as Advanced Warfare's exe and its compute
    // shader logaccumfinish make them (MWR, WWII and Infinite Warfare hold the same shader); false without them.
    // Unit: Post::Unit
    bool Exposure(Maps::Vision& Vision, float Unit = 0);
    // Vision.Film's film from the r_film* dvars, as Modern Warfare 3's exe makes its constants (0x1401ff4d0) and
    // the pixel shader postfx_color2 reads them; without r_filmEnable, no film
    void Film(Maps::Vision& Vision);

    // The fog. setExpFog(start, half distance, r, g, b, opacity, ...) of Modern Warfare 2's art script
    bool ExpFog(const std::string& Script, Maps::Fog& Fog);
    // the fog of the vision set Name in a _fog.gsc script (create_vision_set_fog("<name>"), then its ent.<field> =
    // <value> lines, Modern Warfare 3 on), the one its HDROverride names in place of it. Atmospheric: its atmosFog is
    // on (Advanced Warfare on), another formula, not read: false
    bool VisionFog(const std::string& Script, const std::string& Name, Maps::Fog& Fog, bool& Atmospheric);
    // Infinite Warfare's, in its vision file (fogDensity, a half distance, fogStartDist...)
    bool DvarFog(const Maps::Vision& Vision, Maps::Fog& Fog);
}
