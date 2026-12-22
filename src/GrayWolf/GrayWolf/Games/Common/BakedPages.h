#pragma once

// The baked light as the Infinity Ward engine keeps it from Modern Warfare 2019 on (Vanguard, Modern Warfare II
// and III, Black Ops 6 and 7, Modern Warfare 4): a lightmap page for the world (the ambient share, the colour,
// the light's direction) and, for each placed model, a small box of light in one atlas of two 3D images.
// Facts and their proof: graywolf-tools docs/games/IW9/lighting.md.

#include "MapScene.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace BakedPages
{
    // An image's pixels in the zone, its format a DXGI_FORMAT
    struct Image
    {
        int Format = 0;
        uint32_t Width = 0, Height = 0, Depth = 1;
        const uint8_t* Pixels = nullptr;
        size_t Size = 0;
    };

    // Every texel of an image (its slices in a row) as four floats; false and Why when it does not decode
    bool Texels(const Image& In, std::vector<float>& Out, std::string& Why);

    // A lightmap page (its ambient share, colour and direction images) as MapScene's Lightmap, its
    // direction page octahedral, or (Flat, Layout's) a unit direction's x and y (Maps::Lightmap::Unit); false and Why
    // when an image does not decode
    bool ReadLightmap(const Image& Share, const Image& Colour, const Image& Direction, bool Flat, Maps::Lightmap& Out, std::string& Why);

    // The light boxes of a transient zone: the atlas, and for each box its place there {scale xyz, 0, bias xyz,
    // 0} and its three rows world -> box in [0, 1], then its flags
    struct Volumes
    {
        uint32_t Zone = 0;
        Image Colour, Direction;
        std::vector<std::array<float, 8>> Places;
        std::vector<std::array<float, 16>> Boxes;
    };
    // A placed model's box: Maps::Instance::LightIndex numbers these
    struct Placement
    {
        uint32_t Zone = 0, Volume = 0;
        float Origin[3] = { 0, 0, 0 };
    };
    // The placed models' light out of them, its data copied; Title: the game's, in the .glb's extras.
    // nullptr and Why when an atlas does not decode
    std::shared_ptr<Maps::BakedLight> ModelLight(const std::vector<Volumes>& Zones, std::vector<Placement> Placed, const std::string& Title,
                                                 std::string& Why);

    // ---- the records a map's zones keep them in

    // The bytes at an address (N of them), nullptr outside
    using Locate = std::function<const uint8_t*(uint64_t Address, uint64_t N)>;
    using Counters = std::function<size_t&(const std::string&)>;

    // Where a title keeps them. An image: its format u32 0, size u32 8, width u16 0xc, height 0xe, depth 0x10,
    // pixels 0x20 (0x28 bytes). The lightmap record: 32 pages of three images from Page. The light boxes' record:
    // their count u32 8, the atlas' two images at Atlas, the places and the boxes. Packed (Black Ops 6 on): a place
    // is its first texel and its texels less one, two u32 of x (6 bits), y (6), z; a box is its translation (3
    // floats), then its 3 x 3 rows (halves), 32 bytes in all
    struct Layout
    {
        uint32_t R11G11B10 = 0x23;   // that format's number; BC4, BC5 and BC6H come 7, 8 and 10 after it
        int64_t Page = 0x10, Atlas = 0x10, Places = 0x60, Boxes = 0x70;
        bool Packed = false;
        // a placement's light: its record's size and where its transient zone's number is: a u16 at ZoneAt, or
        // (-1) the bits over the box's 21 in the u32 at 0
        int64_t LightSize = 8, ZoneAt = 6;
        // the ambient share is the whole of it whatever the normal, and the light's direction is used as it is (Modern
        // Warfare 2019 and Vanguard, proven: their world pixel shaders); false: Modern Warfare II's
        bool Flat = false;
    };
    static constexpr Layout ModernWarfare2019{ .R11G11B10 = 0x22, .Boxes = 0xa8, .Flat = true };   // Vanguard's too
    static constexpr Layout ModernWarfareII{};                                       // and III's
    static constexpr Layout BlackOps6{ .R11G11B10 = 39, .Page = 0x18, .Atlas = 0x18, .Places = 0x68, .Boxes = 0x70, .Packed = true, .LightSize = 12, .ZoneAt = -1 };
    static constexpr Layout BlackOps7{ .R11G11B10 = 40, .Page = 0x18, .Atlas = 0x18, .Places = 0x68, .Boxes = 0x70, .Packed = true, .LightSize = 4, .ZoneAt = -1 };
    static constexpr Layout ModernWarfare4{ .R11G11B10 = 40, .Page = 0x20, .Atlas = 0x18, .Places = 0x68, .Boxes = 0x70, .Packed = true, .LightSize = 4, .ZoneAt = -1 };

    // A transient zone's: its number, its lightmap record and its light boxes' (addresses, 0: none)
    struct Records
    {
        uint32_t Zone = 0;
        uint64_t Lightmap = 0, Boxes = 0;
    };

    // The world's lightmaps into Scene, one page a transient zone (every map read keeps at most one: a vertex says
    // its zone and not its page, so one past the first is counted and left out); Index: a zone's in Scene.Lightmaps
    void AddLightmaps(Maps::MapScene& Scene, const Layout& L, const Locate& At, const std::vector<Records>& Zones, std::map<uint32_t, int>& Index,
                      const Counters& Count);
    // The placed models' light into Scene.Lighting: Held placements (24 bytes each, at Places; Scaled:
    // Maps::PackedPlacement's) and their boxes (at Lights, the same number in both)
    void AddModelLight(Maps::MapScene& Scene, const Layout& L, const Locate& At, const std::vector<Records>& Zones, uint32_t Held, uint64_t Places,
                       uint64_t Lights, bool Scaled, const std::string& Title, const Counters& Count);

    // ---- the sun and the lamps the game draws over them

    // The scene's lights in the lightmaps' unit, drawn live over them (the lightmaps hold their bounce only): a
    // light's colour times its intensity (proven, from Modern Warfare 2019 on: a lamp's is candela x 1550.0031 / pi,
    // what a white surface an inch away shows), the sun's too (its illuminance / pi). SunScale, LampScale: what puts
    // each in the lightmaps' unit (Modern Warfare 4's is 1 cd/m^2, its sun's 1 000; Modern Warfare II's and III's lamps
    // are in candela beside a sun in thousands of lux: inferred)
    void LiveLights(Maps::MapScene& Scene, float SunScale = 1.0f, float LampScale = 1.0f);

    // The sun as a lightstate asset gives it (Black Ops 6 on), when the scene's lights hold none: P its record (colour
    // sRGB at 0x18, illuminance 0x24, pitch and yaw in degrees 0x2c and 0x30). Proven against com_map's sun where both
    // are (mp_t10_sm_blitz, mp_sat_flushed, mp_sat_sm_onsen: the same direction; colour linear over its luminance;
    // illuminance / pi)
    void AddLightStateSun(Maps::MapScene& Scene, const uint8_t* P);

    // The game's metering with mp_jup_trainingfacility's range and adjustments (Modern Warfare III), a stand-in for the
    // titles whose own is not read (Black Ops 6, 7, Modern Warfare 4), counted map_exposure_stand_in. Unit: what a
    // light of 1 is, cd/m^2
    void StandInExposure(Maps::MapScene& Scene, float Unit, const Counters& Count);
}
