#include "stdafx.h"

#include "TreyarchMapEffects.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdlib>
#include <regex>
#include <set>

namespace TreyarchMapEffects
{
namespace
{
    float SrgbToLinear(float C) { return C <= 0.04045f ? C / 12.92f : std::pow((C + 0.055f) / 1.055f, 2.4f); }

    bool Floats3(const std::string& Text, float Out[3])
    {
        const char* P = Text.c_str();
        for (int K = 0; K < 3; K++)
        {
            char* End = nullptr;
            Out[K] = std::strtof(P, &End);
            if (End == P) return false;
            P = End;
            while (*P == ',' || *P == ' ' || *P == '\t') P++;
        }
        return true;
    }
}

std::map<std::string, std::string> EffectIds(const std::string& FxScript)
{
    std::map<std::string, std::string> Out;
    static const std::regex Line(R"re(level\._effect\[\s*"([^"]+)"\s*\]\s*=\s*loadfx\(\s*"([^"]+)")re", std::regex::icase);
    for (auto It = std::sregex_iterator(FxScript.begin(), FxScript.end(), Line); It != std::sregex_iterator(); ++It)
        Out[(*It)[1].str()] = (*It)[2].str();
    return Out;
}

std::vector<Placement> CreateFx(const std::string& Script, const std::map<std::string, std::string>& Ids)
{
    std::vector<Placement> Out;
    static const std::regex Fxid(R"re("fxid"\s*\]\s*=\s*"([^"]+)")re"), Org(R"re("origin"\s*\]\s*=\s*\(([^)]*)\))re"),
        Ang(R"re("angles"\s*\]\s*=\s*\(([^)]*)\))re");
    size_t At = Script.find("ent = ");
    while (At != std::string::npos)
    {
        const size_t Next = Script.find("ent = ", At + 6);
        const std::string Block = Script.substr(At, Next == std::string::npos ? std::string::npos : Next - At);
        std::smatch M;
        Placement P;
        if (std::regex_search(Block, M, Fxid) && (P.Id = M[1].str(), std::regex_search(Block, M, Org)) && Floats3(M[1].str(), P.Origin))
        {
            if (std::regex_search(Block, M, Ang)) Floats3(M[1].str(), P.Angles);
            if (const auto It = Ids.find(P.Id); It != Ids.end()) P.Fx = It->second;
            Out.push_back(P);
        }
        At = Next;
    }
    return Out;
}

bool Struct(const std::string& MapEnts, const std::string& TargetName, float Origin[3], float Angles[3])
{
    const size_t Key = MapEnts.find("\"targetname\" \"" + TargetName + "\"");
    if (Key == std::string::npos) return false;
    const size_t Open = MapEnts.rfind('{', Key), Close = MapEnts.find('}', Key);
    if (Open == std::string::npos || Close == std::string::npos) return false;
    const std::string Ent = MapEnts.substr(Open, Close - Open);
    std::smatch M;
    static const std::regex Org(R"re("origin"\s+"([^"]*)")re"), Ang(R"re("angles"\s+"([^"]*)")re");
    if (!std::regex_search(Ent, M, Org)) return false;
    std::string O = M[1].str();
    for (char& C : O) if (C == ' ') C = ',';
    if (!Floats3(O, Origin)) return false;
    Angles[0] = Angles[1] = Angles[2] = 0;
    if (std::regex_search(Ent, M, Ang))
    {
        std::string A = M[1].str();
        for (char& C : A) if (C == ' ') C = ',';
        Floats3(A, Angles);
    }
    return true;
}

Parts Read(const std::string& EffectJson, bool Quads)
{
    Parts Out;
    const nlohmann::json J = nlohmann::json::parse(EffectJson, nullptr, false);
    if (!J.is_object() || !J.contains("elements")) return Out;
    std::set<std::string> Seen;
    Maps::Light Glow;   // the brightest looping glow (a billboard sprite), for an effect with no light
    float GlowWeight = 0;
    for (const auto& E : J["elements"])
    {
        const std::string Type = E.value("type", "");
        if (!E.contains("visualSamples") || E["visualSamples"].empty()) continue;
        const auto& Base = E["visualSamples"][0]["base"];
        float Offset[3] = { 0, 0, 0 };
        if (E.contains("spawnOrigin"))
            for (int A = 0; A < 3 && A < (int)E["spawnOrigin"].size(); A++) Offset[A] = E["spawnOrigin"][A][0].get<float>();
        const auto& Col = Base["color"];
        const float Rgba[4] = { Col[0].get<float>() / 255, Col[1].get<float>() / 255, Col[2].get<float>() / 255, Col[3].get<float>() / 255 };
        if (Type == "omniLight")
        {
            Maps::Light L;
            L.Kind = Maps::Light::Type::Point;
            for (int A = 0; A < 3; A++) L.Origin[A] = Offset[A], L.Color[A] = SrgbToLinear(Rgba[A]);
            L.Radius = Base["size"][0].get<float>();
            L.Shadows = 0;
            if (L.Radius > 0 && (L.Color[0] > 0 || L.Color[1] > 0 || L.Color[2] > 0)) Out.Lights.push_back(L);
        }
        else if (Type == "billboardSprite" && E.value("group", "") == "looping" && E.contains("visuals") && !E["visuals"].empty() &&
                 E["visuals"][0].value("material", "").rfind("gfx_fxt_light_", 0) == 0)
        {   // a light's glow (the art's gfx_fxt_light_* textures: flares, halos), not smoke or dust
            const float Size = Base["size"][0].get<float>(), W = Size * (Rgba[0] + Rgba[1] + Rgba[2]) * Rgba[3];
            if (W > GlowWeight)
            {
                GlowWeight = W;
                Glow = {};
                for (int A = 0; A < 3; A++) Glow.Origin[A] = Offset[A], Glow.Color[A] = SrgbToLinear(Rgba[A] * Rgba[3]);
                Glow.Radius = Size;
                Glow.Shadows = 0;
                Glow.Def = "glow";
            }
        }
        if (Quads && Type == "orientedSprite" && E.contains("visuals") && !E["visuals"].empty())
        {
            Quad Q;
            Q.Material = E["visuals"][0].value("material", "");
            if (Q.Material.empty() || !Seen.insert(Q.Material).second) continue;   // one quad per material
            for (int A = 0; A < 3; A++) Q.Offset[A] = Offset[A];
            Q.Half[0] = Base["size"][0].get<float>(), Q.Half[1] = Base["size"][1].get<float>();
            if (Q.Half[1] <= 0) Q.Half[1] = Q.Half[0];
            for (int A = 0; A < 4; A++) Q.Color[A] = Rgba[A];
            if (E.contains("atlas") && E["atlas"].is_object())
            {
                const auto& At = E["atlas"];
                const int Cb = At.value("colIndexBits", 0), Rb = At.value("rowIndexBits", 0), Ix = At.value("index", 0);
                const float Cols = (float)(1 << Cb), Rows = (float)(1 << Rb);
                const int Col = Ix & ((1 << Cb) - 1), Row = (Ix >> Cb) & ((1 << Rb) - 1);
                Q.Uv[0] = Col / Cols, Q.Uv[1] = Row / Rows, Q.Uv[2] = (Col + 1) / Cols, Q.Uv[3] = (Row + 1) / Rows;
            }
            Out.Quads.push_back(Q);
        }
    }
    if (Out.Lights.empty() && GlowWeight > 0) Out.Lights.push_back(Glow);
    return Out;
}

void Axis(const float Angles[3], float Axis[9])
{
    const double D = 3.14159265358979323846 / 180;
    const double Sp = std::sin(Angles[0] * D), Cp = std::cos(Angles[0] * D), Sy = std::sin(Angles[1] * D), Cy = std::cos(Angles[1] * D),
                 Sr = std::sin(Angles[2] * D), Cr = std::cos(Angles[2] * D);
    const double F[3] = { Cp * Cy, Cp * Sy, -Sp };
    const double R[3] = { -Sr * Sp * Cy + Cr * Sy, -Sr * Sp * Sy - Cr * Cy, -Sr * Cp };   // right
    const double U[3] = { Cr * Sp * Cy + Sr * Sy, Cr * Sp * Sy - Sr * Cy, Cr * Cp };
    for (int A = 0; A < 3; A++) Axis[A] = (float)F[A], Axis[3 + A] = (float)-R[A], Axis[6 + A] = (float)U[A];
}
}
