#pragma once

// A map's sky image made into what Blender's world background reads: an equirectangular panorama
// (a Radiance .hdr, linear), in the game's axes (Z up, the panorama's centre toward +X, +Y a
// quarter to its left: Blender's environment texture's mapping), so the import script puts it as
// it is. The image kind writes the sky as the user's image format asks (a PNG of a cube holds one
// face), so the panorama is made from its pixels as an image sink writes them (WatchSky), or from
// the DDS file already there.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Maps
{
    struct MapScene;

    // How the game's sky shader reads the image toward a view direction D (game axes)
    enum class SkyMapping
    {
        // a cube sampled with D as it is (D3D's cube lookup): CoD2's sky.hlsl, texCUBE(colorMap,
        // position - eye), and the IW engine after it (CoD4 to MW2 Campaign Remastered); Black Ops
        // II's mc_skycubemaphdr in its box model's space
        Cube,
        // a 2D image holding the upper hemisphere (WWII's sky_c): the view turned a quarter about
        // Z, (x, y) / (|D| + |0.919831 z + 0.080169 |D||) * 0.5 + 0.5, the rim 5 degrees below the
        // horizon (mirrored under it)
        Dome,
        // a 2D image of every direction (Black Ops III's sky_latlong_hdr): u = 0.5 - azimuth / 2pi,
        // v = the angle from straight up / pi, Blender's own equirectangular
        LatLong,
        // a 2D image of an octahedron unfolded, turned 45 degrees (Modern Warfare 2019's and Vanguard's sky_3_sky):
        // n = D / (|x| + |y| + |z|), v = (n.x + n.y + 1) / 2, u = (n.y - n.x + 1) / 2 of the upper half; the
        // lower one's u = (n.x - n.y + 1) / 2, the two side by side unless the image holds the Upper alone
        // (mirrored below), their uv then drawn in by Inset (of 1, or of InsetTexels texels)
        Octahedral,
    };

    // What a texel's RGB holds
    enum class SkyTexels
    {
        Auto,           // a float format's linear values; 8 bits: sRGB (what Blender made of it before)
        Squared,        // 8 bits squared (Black Ops II's skycubemaphdr without its HDR flag)
        OverAlpha,      // rgb / (a + 1e-6) (Black Ops II's skycubemaphdr with it)
        TimesAlpha,     // 8 bits: (rgb a)^2 (Modern Warfare 2's sky.hlsl)
        Stored,         // 8 bits as they are (CubePanoramaPng)
        StoredTimesAlpha,   // 8 bits, rgb a (World at War's reflection probes)
    };

    struct SkyLook
    {
        SkyMapping Mapping = SkyMapping::Cube;
        SkyTexels Texels = SkyTexels::Auto;
        bool TurnOfMaterial = false;   // Turn read off the sky's material (WWII): worldspawn's skyrotation left alone
        float Turn = 0;   // degrees the game turns the sky about Z (worldspawn's skyrotation), counter-clockwise from above
        float Span = 1;   // a panorama's v is its angle from straight up / pi, times this, at most 1 (2: it holds the upper half alone)
        float Scale = 1;  // the texels times this (Black Ops II's skyColorParm.y)
        bool Tinted = false;    // then the colour (a row) times Tint (Black Ops' r_skyColorTemp)
        float Tint[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        bool Flip = false;      // the cube read upside down (Black Ops: skyBoxRotation.w < 0)
        bool Upper = false;         // Octahedral's
        float Inset[2] = { 0, 0 }, InsetTexels[2] = { 0, 0 };
        bool OfModel = false;   // the image is the sky model's own (Black Ops): the panorama stands for the model
    };

    struct SkyPanorama
    {
        bool Seen = false;            // its pixels were read (as a sink wrote them, or a DDS file)
        bool Written = false;
        bool Fits = false;            // the image is what the mapping reads (a cube for Cube, 2D for the others)
        bool Hdr = false;             // the texels are floats, or OverAlpha
        uint32_t Size = 0, Width = 0; // the image's (a face's) width, the panorama's (its height half)
        std::string Format;           // the image's DXGI format, as a number
        float Bright[3] = { 0, 0, 0 };   // toward the brightest region above the horizon (game axes): the sun's place
    };

    // What worldspawn says of the sky (a numbered key named by Scene.EntityKeys): skyrotation (the
    // degrees the game turns the sky about Z), and sundirection (pitch, yaw, roll) as the unit
    // vector toward the sun (HasSun false: none)
    struct WorldspawnSky
    {
        float Turn = 0;
        bool HasSun = false;
        float Sun[3] = { 0, 0, 0 };
    };
    WorldspawnSky SkyOfWorldspawn(const MapScene& Scene);

    // The cube a sky model's material samples toward the view (Black Ops II's mc_skycubemaphdr:
    // a box around the camera showing a cube, as the IW engine's sky surfaces do), "" when its
    // materials name none: the sky's image when the game draws its sky as that model. Look gets
    // how the material reads it: its vertex shader turns the view by skyBoxRotation (sin, cos,
    // -sin: the cube's direction is the view turned that way), its pixel shader decodes rgb / a
    // when skyColorParm.x > 0 (else rgb squared), times skyColorParm.y.
    std::string SkyCubeOfModel(const MapScene& Scene, SkyLook& Look);

    // The panorama of the sky image Image: <maps>/textures/<image>_sky.hdr
    std::filesystem::path SkyPanoramaFile(const std::filesystem::path& MapDir, const std::string& Image);

    // The panorama of a sky image (its DDS bytes) written to Out
    SkyPanorama WriteSkyPanorama(const void* Dds, size_t Size, const std::string& Out, const SkyLook& Look);

    // A cube image (its DDS bytes), its mip Mip (or its last), as a panorama of its 8-bit texels as
    // stored, PNG bytes (a water's reflection: MaterialDescription.h's WaterSurface::Environment).
    // With Most, a cube holding rgb / (a + 1e-6) (Black Ops II's probes): the square root of those
    // over their highest, which goes to Most (64 at most, a choice: the sun's few texels cut)
    // Up gets the texel straight up (four floats, as stored).
    bool CubePanoramaPng(const void* Dds, size_t Size, uint32_t Mip, std::vector<uint8_t>& Png, float* Most = nullptr, float* Up = nullptr);

    // A 2D image's first level (its DDS bytes) as stored, from 0 to 1, four floats a texel
    bool StoredTexels(const void* Dds, size_t Size, uint32_t& W, uint32_t& H, std::vector<float>& Rgba);
    // Three bytes a texel as PNG bytes
    bool RgbPng(const std::vector<uint8_t>& Rgb, uint32_t W, uint32_t H, std::vector<uint8_t>& Png);

    // The panorama at Out from a cube its reader holds (its DDS bytes), unless made this run already
    // The panorama of a cube's faces at Mip, W x W / 2 RGB floats (ReflectionAtlas::Add)
    bool CubePanorama(const void* Dds, size_t Size, SkyTexels Texels, uint32_t Mip, uint32_t W, std::vector<float>& Rgb);
    SkyPanorama SkyFromCube(const void* Dds, size_t Size, const std::string& Out, const SkyLook& Look);

    // When an image sink writes ImageFile (the sky image, any format), its panorama goes to Out
    void WatchSky(const std::string& ImageFile, const std::string& Out, const SkyLook& Look);
    // What the panorama at Out got this run (Seen false: not made)
    SkyPanorama SkyResult(const std::string& Out);
    // The panorama at Out from ImageFile when it is a DDS on disk (an image an earlier run or zone
    // wrote, which no sink rewrote), and not made yet
    SkyPanorama SkyFromFile(const std::string& ImageFile, const std::string& Out, const SkyLook& Look);
}
