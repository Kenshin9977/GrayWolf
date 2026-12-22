#pragma once

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwLayerStack.h"
#include "Games/IW/IwMaterialAlpha.h"

// The layer record Modern Warfare II, Modern Warfare III, Black Ops 6, Black Ops 7 and Modern Warfare 4 share: five
// constants a layer, read the same by their lit pixel shaders (Modern Warfare II b61ba09f9ee8, III 353fe6855e433c68,
// Black Ops 6 7eaa5ca9e2377d1b, 7 72ad6f00887be89c, Modern Warfare 4 59362b94313f47fa, folded in
// graywolf-tools scripts/shadergap_iw), at each title's own semantics and flag bits (Places):
//   row 0  u32 flags, u32 more flags, the UVs' scale x y and rotation (radians) in an 11 11 10 float, their offset in halves
//   row 1  bytes over 255 (word 2's third, times 2: the light let through): the reflectance's scale and bias (the colour map's alpha), a flipbook's columns and rows as they
//          are; the gloss's scale and bias, the normal's strength; 4 bytes not read; the reveal's softness and power (11 11 10)
//   row 2  word 1 the emission's colour (11 11 10)
//   row 3  the paint's bytes r g b; for the curve its pivot's (word 1) and its contrasts in halves (words 2 and 3)
//   row 4  words 0 and 1 the gloss's curve in halves: contrast, pivot, what is added; word 3 a second scale x y, around the middle
// uv' = R(rotation) (((uv - 0.5) second + 0.5) scale) + offset. Not read: the scrolls, a reveal map's own UVs, the weight's
// parallax and view angle, the sheen's and the scattering's rows.
namespace IwLayerRow
{
    // a flag's bit in each title's numbering
    struct Bits
    {
        uint32_t Color, Nog, Emissive, Opacity, Reveal, PaintMask, Step, Normal, Occlusion, Gloss, Curve, GlossCurve, Overlay;
        uint32_t RevealPlain, NoScale;   // in the second word
        // the vertex colour's channel weighing the layer (4: the layer's own number); 0: always its own
        uint32_t ChannelShift;
        // the light let through: drawn, its map a colour (else its green alone); the emission times the frame's exposure
        uint32_t Through, ThroughColor, Exposed;
        uint32_t SecondUv;   // the layer lies on its mesh's second UV set
    };
    struct Places
    {
        // layer K's row R is constant Row + K RowLayer + R RowNext
        uint32_t Row, RowLayer, RowNext;
        Bits Flags;
        // the first layer's image of the light let through, and the material's own flags (constant, word) with the bit
        // that multiplies it by the albedo's hue, c / max(c)
        uint32_t ThroughImage, Own, OwnWord, HueBit;
        bool HalfScale = false;   // Modern Warfare 4: row 0's word 2 the scale in halves, the rotation in row 9's first half pair
    };
    // Modern Warfare II, its three modes a bit lower than Modern Warfare III's
    inline constexpr Places ModernWarfare2{ 0, 1, 4, { 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x80000, 0x200000, 0x400000, 0x800000, 0x2000000, 0x4000000, 0x8000000, 0, 0, 0, 0x2000, 0x100000, 0x20000, 0x40000 },
                                                 38, 28, 1, 1 };
    inline constexpr Places ModernWarfare3{ 0, 1, 4, { 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x100000, 0x400000, 0x800000, 0x1000000, 0x4000000, 0x8000000, 0x10000000, 0, 0, 0, 0x2000, 0x200000, 0x20000, 0x40000 },
                                                 38, 36, 0, 0x40 };
    inline constexpr Places BlackOps6{ 103, 10, 1, { 0x10, 0x20, 0x40, 0x80, 0x100, 0x200, 0x100000, 0x400000, 0x800000, 0x1000000, 0x4000000, 0x8000000, 0x10000000, 0x2000, 0x80000, 0, 0x2000, 0x200000, 0x20000, 0x40000 },
                                            89, 8, 0, 0x20000 };
    inline constexpr Bits Late{ 0x80, 0x100, 0x200, 0x400, 0x800, 0x1000, 0x800000, 0x2000000, 0x4000000, 0x8000000, 0x20000000, 0x40000000, 0x80000000, 0x10000, 0x400000, 4, 0x10000, 0x1000000, 0x100000, 0x200000 };
    inline constexpr Places BlackOps7{ 90, 11, 1, Late, 78, 8, 0, 0x20000 };
    inline constexpr Places ModernWarfare4{ 86, 11, 1, { Late.Color, Late.Nog, Late.Emissive, Late.Opacity, Late.Reveal, Late.PaintMask, Late.Step, Late.Normal,
                                                         Late.Occlusion, Late.Gloss, Late.Curve, Late.GlossCurve, Late.Overlay, 0x8000, 0x100000, 4, Late.Through, Late.ThroughColor, Late.Exposed, Late.SecondUv }, 78, 8, 0, 0x20000, true };

    // layer K of a material into L (IwLayerStack::Table::Read)
    bool Read(const Places& P, const IwLayerStack::Rows& C, uint32_t K, Materials::StackLayer& L, IwLayerStack::Table::Used& U);
    template <const Places& P>
    bool Reader(const IwLayerStack::Rows& C, uint32_t K, Materials::StackLayer& L, IwLayerStack::Table::Used& U) { return Read(P, C, K, L, U); }

    // M's vertices' colours: its layers' weights, when it has layers to weigh or is blended (a decal fades by its first's);
    // its mesh's second UV set, when a layer lies on it
    void Weigh(XMaterial_t& M, const Places& P);

    // D's fields a reader without the stack draws (the preview, the GDT, the split maps): the first layer's gloss,
    // reflectance, normal strength and paint, its emission's colour
    void Describe(const Materials::Source& M, Materials::Description& D, const IwLayerStack::Table& T, const Places& P);
}
