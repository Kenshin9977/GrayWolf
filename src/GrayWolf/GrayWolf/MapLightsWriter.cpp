#include "stdafx.h"

// The level's primary lights (MapScene::Lights) as JSON, <map>_lights.json beside the .glb: what a
// writer without lights (the Cast scene: the format has no light node) or another tool reads them
// from. Format "graywolf-lights": game units (inches, Z up), as the game keeps them; each light is
// the .glb's node light_<index>.

#include "MapSceneWriter.h"

#include <cmath>
#include <format>
#include <fstream>
#include <string>

namespace Maps
{
namespace
{
    void Text(std::string& Out, const std::string& S)
    {
        Out += '"';
        for (const unsigned char C : S)
        {
            if (C == '"' || C == '\\') Out += '\\', Out += (char)C;
            else if (C < 0x20) Out += std::format("\\u{:04x}", C);
            else Out += (char)C;
        }
        Out += '"';
    }

    // a float as the shortest text that reads back the same (a NaN or infinity, which JSON has
    // not, as null)
    void Number(std::string& Out, float V)
    {
        if (std::isfinite(V)) Out += std::format("{}", V);
        else Out += "null";
    }

    void Vector(std::string& Out, const float* V)
    {
        Out += '[';
        for (int K = 0; K < 3; K++)
        {
            if (K) Out += ',';
            Number(Out, V[K]);
        }
        Out += ']';
    }

    constexpr float Degrees = 57.29577951f;

    class LightsSceneWriter final : public ISceneWriter
    {
    public:
        const char* Extension() const override { return "_lights.json"; }
        bool Write(const MapScene& Scene, const std::string& Path, const Materials::IAdapter&, SceneWriteResult& Result,
                   std::string& Error, const WriteProgress&) const override
        {
            // a level whose game reads no light has nothing to write: not a failure
            if (Scene.Lights.empty()) return true;
            std::string Out = "{\"format\":\"graywolf-lights\",\"version\":1,\"map\":";
            Text(Out, Scene.Name);
            // "color_space": "gamma" when the colours are (MapScene::GammaLights: CoD4, World at War);
            // left out, linear
            Out += ",\"units\":\"inches\",";
            if (Scene.GammaLights) Out += "\"color_space\":\"gamma\",";
            Out += "\n\"lights\":[";
            size_t Inner = 0;
            for (size_t I = 0; I < Scene.Lights.size(); I++)
            {
                const Light& L = Scene.Lights[I];
                Out += I ? ",\n" : "\n";
                Out += std::format("{{\"name\":\"light_{}\",\"type\":\"{}\",\"origin\":", I,
                                   L.Kind == Light::Type::Sun ? "sun" : L.Kind == Light::Type::Spot ? "spot" : "point");
                Vector(Out, L.Origin);
                Out += ",\"direction\":";
                Vector(Out, L.Dir);
                Out += ",\"color\":";
                Vector(Out, L.Color);
                Out += ",\"radius\":";
                Number(Out, L.Radius);
                if (L.Kind == Light::Type::Spot)
                {
                    // the cones as the game keeps them (cosines of the half angles) and in degrees
                    Out += ",\"cos_half_fov_outer\":";
                    Number(Out, L.CosHalfFovOuter);
                    Out += ",\"outer_half_angle\":";
                    Number(Out, L.OuterHalfAngle() * Degrees);
                    if (L.HasInner())
                    {
                        Out += ",\"cos_half_fov_inner\":";
                        Number(Out, L.CosHalfFovInner);
                        Out += ",\"inner_half_angle\":";
                        Number(Out, L.InnerHalfAngle() * Degrees);
                        Inner++;
                    }
                }
                if (L.Shadows >= 0) Out += L.Shadows ? ",\"shadows\":true" : ",\"shadows\":false";
                if (L.Effect) Out += L.Effect == 1 ? ",\"effect\":\"placed\"" : ",\"effect\":\"scripted\"";
                if (L.HasFalloff)
                {
                    Out += ",\"d_attenuation\":";
                    Number(Out, L.Attenuation);
                    Out += ",\"falloff\":[";
                    for (int K = 0; K < 4; K++)
                    {
                        if (K) Out += ',';
                        Number(Out, L.Falloff[K]);
                    }
                    Out += ']';
                }
                if (!L.Def.empty())
                {
                    Out += ",\"def\":";
                    Text(Out, L.Def);
                }
                Out += '}';
            }
            Out += "]}\n";
            std::ofstream File(Path, std::ios::binary);
            if (!File || !(File << Out))
            {
                Error = "cannot write " + Path;
                return false;
            }
            Result.Counters = { { "map_lights_json", Scene.Lights.size() }, { "map_lights_inner_cone", Inner } };
            return true;
        }
    };
}

const ISceneWriter& LightsWriter()
{
    static const LightsSceneWriter Writer;
    return Writer;
}
}
