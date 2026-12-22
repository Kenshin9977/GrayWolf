#pragma once

#include <string>
#include <vector>

// The layers of a modern Infinity Ward surface (Modern Warfare 2019 to Modern Warfare 4) as its lit pixel
// shaders lay them, one record a layer (Games/IW/IwLayerStack.h reads it). The sidecar's "stack": what the
// Blender import scripts draw in place of the description's other maps, which stay the first layer's (or a
// composite's, Materials::Layer) for the readers that draw no such stack.
//
// Layer k, its maps at uv' = UV (uv, 1) on UV set UVSet:
//   colour  c = Albedo.rgb (Value without a map) * lerp(1, Paint, PaintMask)
//   v       = Albedo.a * Reflect[0] + Reflect[1]: metal saturate((v - 0.1) / 0.9), a non-metal's F0 min(v, 0.1)
//   gloss   = Nog.r * Gloss[0] + Gloss[1], occlusion Nog.b, normal (Nog.ga - 0.5) * NormalScale + 0.5 ("oct")
//   cover   w = weight * Opacity * Reveal * Mask, the weight the vertex's (Weight), 1 without one;
//           with a Reveal map r: saturate((r - lo) / (hi - lo)) in the weight's place, lo = saturate(1 - w - Soft w^Ramp),
//           hi = saturate(1 - w + Soft (1 - w)^Ramp), or w r (Plain); Step >= 0: Opacity > Step in its place
// A water's first layer (Waves): the Nog twice, at uv' times each wave's scale, its gloss, occlusion and unit normal
// (x, y) times each one's strength, added.
// over what is below, b: Over Lerp lerp(b, c, w) (and v alike), Multiply b lerp(1, c, w), Overlay
// b (2 s + b (1 - 2 s)), s = lerp(0.5, display(c), w); None: b. Its normal, occlusion and gloss (Writes) cover
// those below by w, or are laid on them (Bumps Add: the normal below whole, the smaller occlusion when Darker).
// The first layer's own cover is the surface's opacity, with the largest of the others' (Covers).
namespace Materials
{
    struct StackMap
    {
        std::string Path;
        int Channel = 0;
        bool Empty() const { return Path.empty(); }
    };
    struct StackLayer
    {
        enum class Color { Lerp, Multiply, Overlay, None };
        enum class Bump { Replace, Add, None };
        StackMap Albedo, Nog, Opacity, Reveal, PaintMask, Mask;   // Mask: on the first UV set, untransformed
        float Value = 1.0f;                                       // the colour without an Albedo
        int UVSet = 0;
        float UV[6] = { 1, 0, 0, 0, 1, 0 };                       // two rows: u' = [0] u + [1] v + [2], v' = [3] u + [4] v + [5]
        float Waves[2][2] = { { 0, 0 }, { 0, 0 } };               // {strength, scale}; strengths 0: none
        float Reflect[2] = { 1, 0 }, Gloss[2] = { 1, 0 }, NormalScale = 1.0f;
        float Paint[3] = { 1, 1, 1 };   // linear
        // Modern Warfare II on, m the PaintMask (1 without one), s = c^(1/2): Times c lerp(1, Paint, m); Overlay the square of
        // s (s (1 - o) + o), o = 2 lerp(0.5, Paint^(1/2), m); Curve lerp(c, saturate((s - Pivot) Contrast + Paint)^2, m),
        // Paint then as displayed. The gloss: lerp(g, saturate((g - [1]) [0] + [2]), m) of GlossCurve ([0] 0: none)
        enum class PaintMode { Times, Overlay, Curve };
        PaintMode Painted = PaintMode::Times;
        float Pivot[3] = { 0, 0, 0 }, Contrast[3] = { 1, 1, 1 }, GlossCurve[3] = { 0, 0, 0 };
        float Soft = 0.0f, Ramp = 0.5f, Step = -1.0f;
        bool Plain = false;
        // the vertex's weight: -1 none, 0..7 its layer weights' component (Materials::Layer::Weight), 8 its colour's alpha
        static constexpr int VertexAlpha = 8;
        int Weight = -1;
        Color Over = Color::Lerp;
        Bump Bumps = Bump::Replace;
        bool Normal = true, Occlusion = true, Glossy = true, Darker = false;   // what it writes
        bool Rougher = false;   // its gloss g on the one below, h: 1 - ((1 - g)^3 + (1 - h)^3)^(1/3), the shaders' fit within 0.035
    };
    // A sea's generated waves (one frame of them) laid on the world: the slopes (x, y) / z of an "oct" map at the
    // world's xy, in game inches, times Scale, turned by Turn (cos, sin), times Strength, added to the surface's
    struct StackWave
    {
        StackMap Image;
        float Scale = 0.0f, Strength = 1.0f, Turn[2] = { 1, 0 };
    };
    struct LayerStack
    {
        std::vector<StackLayer> Layers;
        std::vector<StackWave> Sea;
        bool VertexColor = false;   // the colour times the vertices' (as light)
        bool Covers = false;        // the surface's opacity is its layers' cover
        // a pane: its lit colour (times its cover) and its reflection F over what lies behind it times 1 - F
        bool Glass = false;
        bool Empty() const { return Layers.empty(); }
    };
}
