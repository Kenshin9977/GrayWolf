#pragma once

#include "MaterialDescription.h"

// The texture semantics of Treyarch's PBR games (Black Ops 3, Black Ops 4, Black Ops Cold War): the
// hash of the shader's own texture name (mod tools' techsetdefs), so one name means one slot in each.
// Colour BC7 sRGB, normal x,y in r,g (b holds something else: z is rebuilt), gloss and occlusion BC4,
// specular colour BC1. 4E07583B/AB07D475/01782DE2 are the character shader's colour, normal and
// gloss. Cold War's E9817F0D (its _g maps) is a roughness (Games/T9/MaterialAdapter.cpp), and its
// 34614347 (emissive) is mostly the engine's "$black_color" placeholder.
namespace TreyarchMaterials
{
    constexpr uint32_t ColorMap = 0xA0AB1041, NormalMap = 0x59D30D0F, GlossMap = 0x6D0A6C98, SpecularMap = 0xEC443804,
                       OcclusionMap = 0x07176BF2, EmissiveMap = 0x34614347, ColdWarRoughnessMap = 0xE9817F0D;

    inline const std::vector<Materials::SemanticRole>& Table()
    {
        using Materials::Role;
        static const std::vector<Materials::SemanticRole> Rows = {
            { ColorMap, Role::Albedo },       { 0x4E07583B, Role::Albedo },
            { NormalMap, Role::Normal },      { 0xAB07D475, Role::Normal },
            { GlossMap, Role::Gloss },        { 0x01782DE2, Role::Gloss },    { ColdWarRoughnessMap, Role::Gloss },
            { SpecularMap, Role::Specular },  { OcclusionMap, Role::Occlusion },
            { EmissiveMap, Role::Emissive },
        };
        return Rows;
    }

    // What a technique set's shader does with them, by its shading.txt row R and the material's
    // constant blob (Black Ops 4, Cold War):
    int ChannelOf(const std::string& C);   // "r", "g", "b", "a"
    // the colour tint, rgb *= lerp(1, tint_color, tint_mask): a white one left out, unless KeepWhite
    // and its mask is a map of its own
    void DescribeColorTint(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D, bool KeepWhite);
    // the emission, emissive_map (else the one found) times emissive_color; black under it without a colour map
    void DescribeEmission(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D);
    // how it is drawn over the frame, by its technique set's render state ("blend"): after the others
    // (M: the maps a cut-out one is cut by, "cut_map"; its colour map's alpha without)
    void DescribeState(const Materials::Recipe& R, Materials::Description& D, const Materials::Source* M = nullptr);
    // what a normal-only decal darkens (the darken_ fields: places in Blob)
    void DescribeDarkening(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D);
    // the roughness map's range, or the roughness of a material without one (rough_range, rough_value:
    // places in Data, Cold War's instance data)
    void DescribeRoughness(const Materials::Recipe& R, ByteView Data, Materials::Description& D);
    // the two or three colour maps laid over one another ("layers", layer1_color...), Blob holding
    // their constants (Cold War: the instance data)
    void DescribeLayers(const Materials::Recipe& R, ByteView Blob, const Materials::Source& M, Materials::Description& D);
    // glass (glass_*): blended by its opacity and the view's angle, its body and what a thick one absorbs
    bool DescribeGlass(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D);
    // the light let through (scatter_*: leaves, cloth): Constants, those of the pass it was read in
    void DescribeThrough(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D);
    // a sea, river or pool (the "water" recipe, Black Ops III too: graywolf-tools' zonekit/shading_water.py has
    // its shader): true when it is one, the description then the water's alone
    bool DescribeWater(const Materials::Recipe& R, ByteView Constants, const Materials::Source& M, Materials::Description& D);
    // the gbuffer shader's surface (TreyarchSurface.cpp), over what the others described: false, D as it was,
    // when R does not hold for this material
    struct SurfaceConstants
    {
        ByteView Main, Globals;     // the pixel shader's constants (Cold War: the instance data, and its $Globals)
        ByteView Weather;           // the level's cover: the direction it faces, its tint (six floats; empty: none)
    };
    bool DescribeSurface(const Materials::Recipe* R, const SurfaceConstants& C, const Materials::Source& M, Materials::Description& D);
    int WaterSelfTest(std::string& Failures);   // TreyarchWater.Tests.cpp
}
