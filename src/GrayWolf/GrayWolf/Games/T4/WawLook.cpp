#include "stdafx.h"

#include "WawLook.h"

#include "Games/Treyarch/TreyarchLook.h"

#include <cstdlib>
#include <regex>

namespace
{
    // an argument: a number, or the first value assigned to the name (a split screen's come after)
    bool ValueOf(const std::string& Text, const std::string& Argument, float& Out)
    {
        char* End = nullptr;
        Out = std::strtof(Argument.c_str(), &End);
        if (End != Argument.c_str()) return true;
        static const std::regex Assign(R"(\b([A-Za-z_]\w*)\s*=\s*(-?[0-9]*\.?[0-9]+)\s*;)");
        for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Assign); It != std::sregex_iterator(); ++It)
            if ((*It)[1].str() == Argument)
            {
                Out = std::strtof((*It)[2].str().c_str(), nullptr);
                return true;
            }
        return false;
    }

    // SetVolFog(start, half distance, half height, base height, r, g, b, time), as the fogged shaders
    // draw it (wc_l_sm_r0c0n0s0_sco's vertex shader: 2^(start / half - distance / half x density), the
    // pixels' display values drawn towards the colour; wc_sky's has no fog). The exe keeps no height
    // under 1
    void ReadFog(const std::string& Text, Maps::Fog& Fog)
    {
        static const std::regex Call(R"(setvolfog\s*\(([^()]*)\))", std::regex::icase), Word(R"([^\s,]+)");
        std::smatch M;
        if (!std::regex_search(Text, M, Call)) return;
        const std::string Arguments = M[1].str();
        float V[7];
        int N = 0;
        for (auto It = std::sregex_iterator(Arguments.begin(), Arguments.end(), Word); It != std::sregex_iterator() && N < 7; ++It, N++)
            if (!ValueOf(Text, It->str(), V[N])) return;
        if (N < 7 || V[1] <= 0) return;
        Fog.Set = Fog.Display = true;
        Fog.Start = V[0], Fog.HalfDistance = V[1], Fog.HalfHeight = V[2] >= 1 ? V[2] : 0, Fog.BaseHeight = V[3];
        for (int K = 0; K < 3; K++) Fog.Color[K] = V[4 + K];
    }

    float Number(const Maps::Vision& V, const char* Name, float Default)
    {
        const auto It = V.Dvars.find(Name);
        return It == V.Dvars.end() ? Default : std::strtof(It->second.c_str(), nullptr);
    }

    void Three(const Maps::Vision& V, const char* Name, float Out[3])
    {
        const auto It = V.Dvars.find(Name);
        if (It == V.Dvars.end()) return;
        const char* P = It->second.c_str();
        for (int K = 0; K < 3; K++)
        {
            char* End = nullptr;
            Out[K] = std::strtof(P, &End), P = End;
        }
    }

    // the film pass: its constants as the exe makes them of the vision's dvars (0x6dba20), the pixel
    // shader of code_post_gfx_mp (colorBias, colorTintBase, colorTintDelta)
    void ReadFilm(Maps::Vision& V)
    {
        if (Number(V, "r_filmEnable", 0) == 0) return;
        auto& P = V.Film;
        P.Set = P.Ramp = true;
        P.Desaturation = Number(V, "r_filmDesaturation", 0);
        P.Contrast = Number(V, "r_filmContrast", 1);
        P.Bias = Number(V, "r_filmBrightness", 0) + 0.5f - 0.5f * P.Contrast;
        if (Number(V, "r_filmInvert", 0) != 0) P.Contrast = -P.Contrast, P.Bias += 1;
        Three(V, "r_filmDarkTint", P.Dark);
        Three(V, "r_filmLightTint", P.Light);
        P.Luma[0] = 0.299f, P.Luma[1] = 0.587f, P.Luma[2] = 0.114f;
    }
}

void WawLook::Read(Maps::MapScene& Scene, const std::function<std::string(const std::string&)>& Rawfile)
{
    std::string Map = Scene.Name.substr(Scene.Name.find_last_of('/') + 1);
    Map = Map.substr(0, Map.find('.'));
    if (Map.empty()) return;
    std::string Art = Rawfile("maps/mp/createart/" + Map + "_art.gsc");
    if (Art.empty()) Art = Rawfile("maps/createart/" + Map + "_art.gsc");
    Art = TreyarchLook::Uncommented(Art);
    ReadFog(Art, Scene.Fog);
    // the vision a campaign's script gives every player, else the map's own (common_mp's scripts: its name)
    static const std::regex Named(R"re((?:set_all_players_visionset|VisionSetNaked)\s*\(\s*"([^"]+)")re", std::regex::icase);
    std::smatch M;
    const std::string Name = std::regex_search(Art, M, Named) ? M[1].str() : Map;
    const std::string Text = Rawfile("vision/" + Name + ".vision");
    if (Text.empty()) return;
    Scene.Vision.Name = Name;
    TreyarchLook::ParseVision(Text, Scene.Vision);
    ReadFilm(Scene.Vision);
}
