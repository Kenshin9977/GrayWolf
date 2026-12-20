#pragma once

// What CoD1 and CoD2 do with an image beyond its file: the foliage whose alpha test keeps the low
// alphas, CoD1's sky (six images) as one cube, CoD1's lightmap pages as light.

#include "MapScene.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct XImageDDS;

namespace IW12
{
    // Every alpha of a DDS, all its mips, made 255 - alpha in place: DXT3, DXT5 (its blocks'
    // endpoints swapped and their indices renumbered, nothing encoded again) and 32-bit texels with
    // an alpha byte. False, the image untouched, for another format.
    bool InvertAlpha(XImageDDS& Dds);

    // CoD1's skyParms <box>: six square images (the largest's size kept: a _dn never seen is often 16 x 16), <box>_rt, _lf, _bk, _ft, _up, _dn, as
    // the DDS bytes of one cube, its faces as D3D looks them up by the view in game axes
    // (Maps::SkyMapping::Cube). Faces in SkyBoxFaces' order. False with Error when they do not fit.
    //
    // The arrangement is Quake 3's (tr_sky.c): right, left, back, front on +X, -X, +Y, -Y. The six
    // faces meet along their twelve edges that way on the install's 18 complete skies, worse with
    // the right and left ones swapped. The turn of the whole about Z, and
    // that it is not mirrored, are measured on the game's own pictures (levelshots/autosave/
    // autosave_<map>start.dds, taken from info_player_start): their clouds match the cube at the
    // player's yaw, within 7 degrees, on training, pegasusday, factory and tankdrivetown.
    inline constexpr std::array<const char*, 6> SkyBoxFaces = { "_rt", "_lf", "_bk", "_ft", "_up", "_dn" };
    bool SkyBoxCube(const std::array<const XImageDDS*, 6>& Faces, std::vector<uint8_t>& Dds, std::string& Error);

    // CoD1's lightmap pages (the .bsp's lump 1): LightmapSide x LightmapSide RGB bytes each
    constexpr uint32_t LightmapSide = 512;
    constexpr size_t LightmapBytes = (size_t)LightmapSide * LightmapSide * 3;

    // A CHOICE, not a value read in the game: what a lightmap byte of 255 multiplies the colour map
    // by, on screen. 2 is Quake 3's overbright with the one bit CoD1's configure.cfg sets
    // (r_overBrightBits "1"): the frame is drawn at half and the display's ramp doubles it. CoD1's
    // renderer is packed in CoDSP.exe / CoDMP.exe, so neither the ramp nor a shift of the pages as
    // they load has been read. The game's autosave pictures agree: screen over colour map times lightmap
    // is 1.4 to 3.0 (the medians of seven maps, 1.94 in the middle). 1: the pages as they are.
    constexpr float LightmapOverbright = 2.0f;

    // A page as linear light (RGB floats): CoD1 multiplies the stored bytes of the colour map and of
    // the lightmap (no linear light in its time), so the page is decoded by the display's power,
    // 2.2, as the colour maps are: (byte / 255 * LightmapOverbright) ^ 2.2
    std::vector<float> LightmapLight(const uint8_t* Page);

    // CoD2's lightmap pages (the .d3dbsp's lump 1): three LightmapSide squared images of four bytes (the
    // light of red, green, blue: its coefficients on four directions, the surface's normal then three
    // around it), then the sun's visibility, BasisSunSide squared, a byte a texel (the renderer copies
    // them as they are: gfx_d3d_mp_x86_s.dll 0x10002050; materials/shaders/lib/lightmap.hlsl reads them).
    constexpr uint32_t BasisSunSide = 1024;
    constexpr size_t BasisPageBytes = (size_t)LightmapSide * LightmapSide * 4 * 3 + (size_t)BasisSunSide * BasisSunSide;

    // Count pages side by side in one lightmap (Columns a row), and the sun's light over them (Sun: the
    // game's, added to a page's in the display's values); Out.Ambient is the light of a flat normal,
    // linear. At full scale, no overbright: the shader adds both and multiplies the colour map once, and
    // the fixed-function path halves both and doubles them back (materials_dx7/techniques/lightmap.tech).
    void BasisLightmap(const uint8_t* Pages, size_t Count, uint32_t Columns, const float Sun[3], Maps::Lightmap& Out);

    // The pages a row of that atlas holds
    uint32_t BasisColumns(size_t Count);

    // The linear light CoD2's sun adds to a surface facing it, where the pages' mean light (a flat
    // normal's) meets it: what a lamp gives the surfaces no page covers. The sum is the game's, the
    // mean is a choice: the display's values do not add up as light does.
    void BasisSunLamp(const Maps::Lightmap& From, const float Sun[3], float Light[3]);
}
