#pragma once

// CoD1's shader scripts (scripts/<file>.shader, the effects' fxshaders/<file>.shader, Quake 3's
// syntax): what a surface, a model skin or an effect named after a shader draws. For the material
// description only the drawing matters: the colour map (the first stage's image, neither the
// lightmap nor an environment map; an animMap's frames), how it blends, and whether the surface is
// drawn at all (nodraw: clip, caulk...) or is the sky.

#include <map>
#include <string>
#include <vector>

namespace IW12
{
    struct Shader
    {
        enum class Blend { Opaque, Cutout, Blend, Add, Multiply };
        std::string ColorMap;     // as the script writes it (often without extension), lower case
        // an animated colour map (animMap <rate> <maps...>, or CoD1's animMap <rate> then a map
        // line a frame): its frames, ColorMap the first, played at FrameRate a second
        std::vector<std::string> Frames;
        float FrameRate = 0;
        Blend Mode = Blend::Opaque;
        bool NoDraw = false, Sky = false, TwoSided = false;
        bool VertexAlpha = false;   // alphaGen vertex: the colour stage's opacity is the vertex's times the map's
        bool VertexLit = false;     // a world surface without a lightmap, its colour stage times its vertices' colour (rgbGen vertex, nolightmap or no $lightmap stage)
        bool OnOthers = false;      // polygonOffset: it lies on another surface
        // a water (a stage with a waterMap): the cubes of its colour and of what it reflects (six images, as
        // SkyBox's), drawn as lerp(colour, reflection, the reflection's alpha); WaterBlends: by the vertices' alpha
        std::vector<std::string> WaterCubes;
        bool WaterBlends = false;
        std::string SkyBox;       // skyParms <box>: the sky's six images, <box>_rt, _lf, _bk, _ft, _up, _dn ("": none)
        // the technique-set word CoD2's materials use for the same blending ("replace", "alphatest",
        // "blend", "add", "multiply"): one vocabulary for the adapter; "blend_vertex": VertexAlpha too
        const char* BlendWord() const;
    };

    // Without a shader of its own, an image named "<type>@<name>" draws as shadertypes/world/<type>.stype
    // (a level's) or shadertypes/model/<type>.stype (a skin's) says: a shader without a name, its
    // $texturename the image (ColorMap keeps that word).
    //
    // Every shader the scripts define, by lower-case name; the first definition wins, as in the
    // game. Scripts that do not parse are counted in Failed, their shaders up to the error kept.
    struct ShaderScripts
    {
        std::map<std::string, Shader> Shaders;
        size_t Files = 0, Failed = 0;
        void Parse(const std::string& Text, bool& Ok);
    };
}
