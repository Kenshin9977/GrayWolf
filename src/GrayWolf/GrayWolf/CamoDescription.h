#pragma once

#include "MaterialDescription.h"

// A weapon camo as it lies on a model, for every game: which of the model's materials it covers, how
// its own surface is laid on them and how it moves. Written in the model's materials sidecar
// ("camo"), only when the model is exported with one; what the previews draw, animated.

#include <memory>
#include <string>
#include <vector>

struct XMaterial_t;

namespace Materials
{
    // How a map's UVs move with the time t (seconds). q = uv - 0.5 + V Parallax (V: the view direction
    // in tangent space over its z, reversed); then
    //   p = (q + Offset) Tile, turned by a = Rotate (1 + Spin t) degrees: (cos a x + sin a y, cos a y - sin a x),
    //   p += Scroll t Tile (Scroll t when ScrollUntiled)
    //   p /= lerp(Pulse[0], Pulse[1], 0.5 - 0.5 cos(PulseRate t))
    //   p += (0.5 sin(Wobble t) + 0.5) Tile, on each axis whose Wobble is not 0
    // and the map is read at p + 0.5 (each axis kept within 0..1 when Clamp).
    // With Corner, about the map's corner instead (uv already pushed, and moved by 10 smoothstep((x + 5) / 10) - 5
    // of V's x and y, times Parallax):
    //   p = ((uv - 0.5) Centred + 0.5) Tile, turned by a = Rotate + TurnRate t degrees: (cos a x - sin a y,
    //   sin a x + cos a y), p += Offset + Scroll t, and the map is read at p; with Columns, at (frac(p) + cell) /
    //   (Columns, Rows), its cell number trunc(t / FrameTime) mod (Columns Rows), rows counted from the top.
    // TurnRate turns it too: a = Rotate (1 + Spin t) + TurnRate t degrees. With CellsLast, its Columns are a flipbook
    // read last, where all this ends: at (frac(p + 0.5) + cell) / (Columns, Rows), rows counted from the top.
    // With Columns: a flipbook instead, its cell number trunc(t / FrameTime) mod (Columns Rows), rows
    // counted from the bottom, read at (2 frac(uv / 2) + cell) / (Columns, Rows).
    struct UvMotion
    {
        float Rotate = 0, Spin = 0, Scroll[2] = { 0, 0 };
        float Tile[2] = { 1, 1 }, Offset[2] = { 0, 0 };
        float Pulse[2] = { 1, 1 }, PulseRate = 0, Wobble[2] = { 0, 0 };
        float Parallax = 0;
        bool Clamp[2] = { false, false }, ScrollUntiled = false;
        int Columns = 0, Rows = 0;
        float FrameTime = 1;
        bool Corner = false;
        // a stacked layer's flipbook: a cell fading into the next by the time left over (its colour and its light)
        bool CellsFade = false;
        float Centred[2] = { 1, 1 }, TurnRate = 0;
        bool CellsLast = false;
        bool Moves() const;
        bool Plain() const;   // the UVs as they are
    };

    // A map pushing other maps' UVs: uv += (2 texel.xy - 1) times what each is pushed by (Push), itself
    // moving. BaseUV: laid by the mesh's first UV set, not the camo's.
    struct UvFlow
    {
        Map Image;
        UvMotion Motion;
        bool BaseUV = false;
        bool Empty() const { return Image.Empty(); }
    };

    // A value read in a row of a map by the time: lerp(Low, High, |Image[Channel] at (U, Speed t + Phase)|^Power)
    struct Flicker
    {
        Map Image;
        float U = 0, Speed = 0, Phase = 0, Power = 1, Low = 1, High = 1;
        bool Empty() const { return Image.Empty(); }
    };

    // One layer of light: Color (linear) x Image.rgb x Image.a x Brightness x Weight x the view's
    // |n.v|^ViewPower (or (1 - n.v)^ViewPower, ViewInverse) x its flicker; it hides Image.a Weight of the
    // layers before it.
    struct GlowLayer
    {
        Map Image;            // empty: a plain white
        UvMotion Motion;
        float Push[2] = { 0, 0 };   // how far the camo's Flow pushes it
        float Color[3] = { 1, 1, 1 }, Brightness = 1, Weight = 1;
        float ViewPower = 0;
        bool ViewInverse = false;
        Flicker Flick;
    };

    // Where a camo shows that does not hide its base whole: saturate(Rise + saturate(n.v^ViewPower ViewScale) -
    // Fall + 1) x saturate((Reveal - Low) / (High - Low)), in place of the surface's alpha alone
    struct CamoCover
    {
        Map Rise, Fall, Reveal;
        UvMotion RiseMotion;
        float ViewPower = 0, ViewScale = 0, Low = 0, High = 1;
        bool Empty() const { return Rise.Empty() && Fall.Empty() && Reveal.Empty(); }
    };

    // One value of a camo driven by a clock or by the game, for those whose movement is not all in the maps'
    // UVs: the driver gives x in 0..1 over Period (seconds), the curve bends it, then Low + x (High - Low), times
    // Scale, is the value, or, with Keys, the time they are read at.
    struct ValueTrack
    {
        enum class Target { Weight, Emission, Tint, EmissionColor, UvOffset, Distortion, Frame };
        enum class Driver { Loop, PingPong, Noise, Game };   // Game: a value the game sets, GameValue its number, Fixed what stands for it
        enum class Curve { Linear, Inverted, Triangle, Smooth, Graph };   // Triangle: its top at Peak; Smooth: (1 - cos(pi x)) / 2; Graph: Points
        struct Key { float Time = 0, Value[4] = { 0, 0, 0, 0 }; };        // a colour's are linear (sRGB in the files: the reader converts)
        Target On = Target::Weight;
        Driver By = Driver::Loop;
        Curve Shape = Curve::Linear;
        float Period = 1, Peak = 0.5f, Low = 0, High = 1, Scale = 1;
        int GameValue = -1;
        float Fixed = 0;
        // Noise: octaves of smoothed value noise over the time (Frequency a millisecond's, the lattice 100 of them),
        // each Persistence times the one before, about Offset; Normalized: brought into 0..1
        struct Waves
        {
            float Frequency = 1, Amplitude = 1, Offset = 0, Persistence = 0.5f;
            int Octaves = 1, Seed = 0;
            bool Normalized = false;
        } Noise;
        int RandomSteps = 0;             // the range inside one of so many steps, another each period
        bool Steps = false;              // the keys' values held, not mixed
        std::vector<Key> Keys, Points;   // by time; Points: Value[0] alone
        bool Moves() const;              // with the time: not one the game sets
        void At(float Seconds, float (&Out)[4]) const;   // its value then (a single one in Out[0])
    };

    // How much a stacked layer (CamoMaterial::Stacked) shows, c its cover (its Mask) to start with:
    //   ViewPower not 0: c = saturate(saturate(n.v or, ViewInverse, 1 - n.v)^ViewPower ViewScale c)
    //   c *= Worn (the material's own mask, at the first UV set)
    //   no Through: w = c (its Weight track, when it has one, plays no part)
    //   Multiply:   w = Through c
    //   Edge, Wave: q = 1 - s, or s when Inverted, s the Weight track's value when it has one (Driven), else c;
    //     Edge: h = min(Edge[0] / 2, 0.5 - |0.5 - q|), r = saturate((Through - q + h) / (2 h)), Band: r = 4 r (1 - r); r^Edge[1]
    //     Wave: saturate(Edge[0] sin((q - Through) 2 pi + pi / 2) + Edge[1])
    //     and, Driven, times c
    struct StackCover
    {
        enum class Mode { Multiply, Edge, Wave };
        Map Through, Worn;       // Through: at the layer's own moved UVs
        Mode By = Mode::Multiply;
        bool Inverted = false, Band = false, Driven = false;
        float Edge[2] = { 1, 1 };
        float ViewPower = 0, ViewScale = 1;
        bool ViewInverse = false;
    };

    // The camo on one of the model's materials: a layer of it, where several name one base (each laid over
    // those before it in the set)
    struct CamoMaterial
    {
        std::string Base, Material;     // the model's material, the camo's own
        // where it covers the base: saturate(Mask[channel]) at the first UV set; no mask: everywhere
        Map Mask;
        // its UVs: the mesh's UV set UVSet, turned by Rotation (degrees), times Scale, plus Translation
        int UVSet = 1;
        float Scale[2] = { 1, 1 }, Rotation = 0, Translation[2] = { 0, 0 };
        // how much of its normal is added to the base's (the base's own kept whole), and of its gloss
        float NormalBlend = 0, GlossBlend = 1;
        bool KeepsBaseNormal = false;
        // its gloss without a gloss map of its own, read as a map's sample is (Surface.GlossRange); < 0:
        // Surface.RoughnessValue
        float Gloss = -1;
        Description Surface;            // its lit surface, every map at the camo's UVs moved by Motion
        UvMotion Motion;
        // its normal, roughness and specular maps at the camo's UVs times these instead, unmoved
        bool OwnTiles = false;
        float NormalTile[2] = { 1, 1 }, RoughTile[2] = { 1, 1 }, SpecularTile[2] = { 1, 1 };
        float Push[2] = { 0, 0 };       // how far Flow pushes them
        UvFlow Flow;
        std::vector<GlowLayer> Glow;    // the light it gives, the first the lowest
        float GlowViewPower = 0;        // the whole's, as a layer's
        bool GlowViewInverse = false;
        bool GlowLit = false;           // the whole times the lit surface's luminance, at least GlowLeast
        float GlowLeast = 0;
        bool GlowCovered = false;       // the whole times how much the camo shows (Cover and all)
        Map Shade;                      // darkens the lit surface (its channel), read by ShadeMotion
        UvMotion ShadeMotion;
        CamoCover Cover;
        // the layer of the base material it covers, from 1 (0: the material whole), and its driven values
        int MaterialLayer = 0;
        std::vector<ValueTrack> Tracks;
        // the model's own material drawn this way, under the camo's layers (a piece made for a camo, whose shader
        // is a camo's): opaque, and not what makes the camo an animated one
        bool Own = false;
        // a layer composed in the base's own surface before it is lit, with the base's other stacked ones, the lowest
        // first: by its weight w (Stack), its colour and reflectance (Surface's, times its colour tint), its light
        // (Glow's first, its Brightness and Color) and, each when it has the map, its normal (xy added times w, or
        // ReplacesNormal: mixed), occlusion (the lowest of both, or mixed) and gloss (mixed). Its Tracks: Weight the
        // cover's, Emission x its light, EmissionColor in place of its Color, Tint in place of its tint, UvOffset
        // in place of Motion's Offset, Distortion in place of Push, Frame the flipbook's cell
        bool Stacked = false, ReplacesNormal = false;
        StackCover Stack;
        // a stacked layer's occlusion mixed all the same when its normal is added, and its gloss mixed with the one the
        // two surfaces' slopes have together (StackGloss)
        bool MixesOcclusion = false, CombinesGloss = false;
        // a stacked layer laid by the mesh's second UV set (the one switch of it: Modern Warfare II and III's
        // weapons too); and one whose reflectance is a colour of its own (Surface.Specular, its alpha the
        // gloss), its normal and its occlusion maps of their own (one such layer a material)
        bool SecondUV = false, OwnSpecular = false;
        // a flipbook layer's maps that are one image and no sheet, read without its cell
        enum : uint8_t { OneColour = 1, OneNog = 2, OneThrough = 4, OneLight = 8 };
        uint8_t OneImage = 0;
        // a stacked layer's samples as the game takes them: x [0] + [1] its reflectance and its gloss, its normal's
        // slope x NormalScale
        float ReflectanceRange[2] = { 1, 0 }, GlossRange[2] = { 1, 0 }, NormalScale = 1;
        // what could not be read of it, in words (the technique set's parts no reader knows): shown, not guessed
        std::vector<std::string> Unread;
        bool Moves() const;
    };
    struct CamoSet
    {
        std::string Name, Display;
        std::vector<CamoMaterial> Materials;
        // Pieces of the model that only some camos show hang from bones of their own: those named from
        // PieceBones ("" none), the one this camo shows being PieceShown
        std::string PieceBones, PieceShown;
        bool Hides(const std::string& Bone) const { return !PieceBones.empty() && Bone.rfind(PieceBones, 0) == 0 && Bone != PieceShown; }
        bool Moves() const;
        std::vector<const CamoMaterial*> On(const std::string& Base) const;   // its layers there, the lowest first
    };
    void ForEachPath(CamoSet& C, const std::function<void(std::string& Path)>& F);

    // A camo a model's export may wear: what its game reads of it (Games/<ENGINE>). Its materials are read as the
    // model's own, so their images are written and named the same way, then described.
    class ICamo
    {
    public:
        virtual ~ICamo() = default;
        // the camo's materials on a model of these materials; empty when the camo does not dress it
        virtual std::vector<XMaterial_t> MaterialsFor(const std::vector<std::string>& Bases) const = 0;
        // what it looks like on them. Model: the model's materials as described from; Camo: MaterialsFor's, their
        // images named as the files; null when nothing is dressed
        virtual std::shared_ptr<CamoSet> Describe(const std::vector<Source>& Model, const std::vector<Source>& Camo) const = 0;
    };
}
