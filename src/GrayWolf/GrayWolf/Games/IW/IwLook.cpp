#include "stdafx.h"

#include "Games/IW/IwLook.h"

#include "ExportNaming.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <regex>

namespace IwLook
{
void ParseVision(const std::string& Text, Maps::Vision& Vision)
{
    static const std::regex Line(R"re(([A-Za-z_]\w*)[ \t]+"([^"\r\n]*)")re");
    for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Line); It != std::sregex_iterator(); ++It)
        Vision.Dvars[(*It)[1].str()] = (*It)[2].str();
}

bool AddLightSet(uint32_t Columns, uint32_t Rows, const std::vector<std::string>& Cells, const std::string& Map, Maps::Vision& Vision)
{
    if (Columns < 2 || Rows < 2 || Cells.size() < (size_t)Columns * Rows) return false;
    uint32_t Set = 1;
    for (uint32_t C = 1; C < Columns; C++)
        if (ExportNaming::Lower(Cells[C]) == ExportNaming::Lower(Map)) { Set = C; break; }
    bool Any = false;
    for (uint32_t R = 1; R < Rows; R++)
    {
        const std::string Name = ExportNaming::Lower(Cells[(size_t)R * Columns]);
        const std::string& Value = Cells[(size_t)R * Columns + Set];
        if (Name.rfind("tonemap", 0) != 0 || Name.ends_with("_time") || Value.empty()) continue;
        Vision.Dvars[Name] = Value;
        Any = true;
    }
    return Any;
}

std::string Dvar(const Maps::Vision& Vision, const std::string& Name)
{
    const auto Bare = [](const std::string& N) {
        const std::string L = ExportNaming::Lower(N);
        return L.rfind("r_", 0) == 0 ? L.substr(2) : L;
    };
    const std::string Want = Bare(Name);
    for (const auto& [K, V] : Vision.Dvars)
        if (Bare(K) == Want) return V;
    return std::string();
}

bool Numbers(const Maps::Vision& Vision, const std::string& Name, float* Out, int Count)
{
    const std::string Text = Dvar(Vision, Name);
    const char* P = Text.c_str();
    std::vector<float> Read;
    for (int K = 0; K < Count; K++)
    {
        char* End = nullptr;
        Read.push_back(std::strtof(P, &End));
        if (End == P) return false;
        P = End;
    }
    std::copy(Read.begin(), Read.end(), Out);
    return true;
}

float Number(const Maps::Vision& Vision, const std::string& Name, float Else)
{
    Numbers(Vision, Name, &Else, 1);
    return Else;
}

bool Exposure(Maps::Vision& Vision, float Unit)
{
    auto& P = Vision.Film;
    if (!Numbers(Vision, "tonemapdarkev", &P.Ev[0], 1) || !Numbers(Vision, "tonemapmidev", &P.Ev[1], 1) || !Numbers(Vision, "tonemaplightev", &P.Ev[2], 1))
        return false;
    // the defaults: the exe's dvars'
    P.Adjust[0] = Number(Vision, "tonemapdarkexposureadjust", -3.17f), P.Adjust[1] = Number(Vision, "tonemapmidexposureadjust", -0.0651f);
    P.Adjust[2] = Number(Vision, "tonemaplightexposureadjust", 1.47f);
    P.MinAdjust = Number(Vision, "tonemapminexposureadjust", -3.17f), P.MaxAdjust = Number(Vision, "tonemapmaxexposureadjust", 2.3f);
    P.Auto = Number(Vision, "tonemapauto", 1) != 0;
    // the middle grey whatever the light: the light sets' lock; Infinite Warfare's curve switch off
    P.Lock = Number(Vision, "tonemaplockautoexposureadjust", 0) != 0 || Number(Vision, "tonemapautoexposureadjustcurve", 1) == 0;
    P.AutoAdjust = Number(Vision, "tonemapautoexposureadjust", 0);
    P.Exposure = Number(Vision, "tonemapexposure", 10), P.ExposureAdjust = Number(Vision, "tonemapexposureadjust", 0);
    P.MaxExposure = Number(Vision, "tonemapmaxexposure", -10), P.Unit = Unit;
    P.Set = P.Meter = true;

    const float B = Number(Vision, Dvar(Vision, "tonemapblackpoint").empty() ? "tonemapblack" : "tonemapblackpoint", 0);
    const float W = Number(Vision, Dvar(Vision, "tonemapwhitepoint").empty() ? "tonemapwhite" : "tonemapwhitepoint", 512);
    const float C = Number(Vision, "tonemapcrossover", 2);
    const float S = std::pow(std::clamp(Number(Vision, "tonemapshoulder", 0.95f), 0.0f, 0.9999f), 0.25f);
    const float Toe = Number(Vision, "tonemaptoe", 0.2f), T = Toe * Toe;
    const float Low = (C - B) * (1 - T), Up = (W - C) * (1 - S);
    if (!(Low + Up > 1e-6f) || !(C > B) || !(W > C)) return true;   // (no curve of that shape)
    const float K = Low / (Low + Up);
    P.Segments = true, P.Crossover = C;
    P.Low[0] = K * (1 - T), P.Low[1] = -K * B * (1 - T), P.Low[2] = -T, P.Low[3] = C - B * (1 - T);
    P.High[0] = K * S - K + 1, P.High[1] = K * W * (1 - S) - C, P.High[2] = S, P.High[3] = W * (1 - S) - C;
    return true;
}

void Film(Maps::Vision& Vision)
{
    auto& P = Vision.Film;
    P.Set = true, P.Tints = true;
    P.NoFilm = Number(Vision, "r_filmEnable", 0) == 0;
    if (P.NoFilm) return;
    P.Contrast = Number(Vision, "r_filmContrast", 1);
    P.Bias = Number(Vision, "r_filmBrightness", 0) + 0.5f - 0.5f * P.Contrast;
    if (Number(Vision, "r_filmInvert", 0) != 0) P.Contrast = -P.Contrast, P.Bias += 1;
    P.Desaturation = Number(Vision, "r_filmDesaturation", 0);
    P.DesaturationDark = Number(Vision, "r_filmDesaturationDark", P.Desaturation);
    Numbers(Vision, "r_filmDarkTint", P.Dark, 3);
    Numbers(Vision, "r_filmMediumTint", P.Mid, 3);
    Numbers(Vision, "r_filmLightTint", P.Light, 3);
    P.Luma[0] = 0.299f, P.Luma[1] = 0.587f, P.Luma[2] = 0.114f;
}

namespace
{
    // a script's colour times its intensity: the shaders' FOG_COLOR_LINEAR beside FOG_COLOR_GAMMA, linear from sRGB
    void LinearColor(const float* In, float Intensity, float* Out)
    {
        for (int K = 0; K < 3; K++) Out[K] = (In[K] <= 0.04045f ? In[K] / 12.92f : std::pow((In[K] + 0.055f) / 1.055f, 2.4f)) * Intensity;
    }
    // The sky's share of a fog, as Advanced Warfare's exe hands it to the shader (0x1405fb9c0): its intensity within the
    // fog's own maximum, from Min to Max degrees, Max a hundredth of a radian past a Min that is not under it
    void SkyShare(Maps::Fog& Fog, float Intensity, float Min, float Max)
    {
        Fog.SkyIntensity = Intensity * Fog.Opacity, Fog.SkyMin = Min, Fog.SkyMax = Min < Max ? Max : Min + 0.573f;
    }

    float Cosine(float Degrees) { return std::cos(Degrees * 3.14159265f / 180); }

    // An exposure value as light in the maps' unit, a thousandth of a cd/m^2 (Advanced Warfare's exe, 0x14059ebf0 and
    // 0x1400597b0: 2^(EV - 2.84) times the view's unit; -8 stands for 1)
    float EvLight(float Ev) { return Ev == -8 ? 1.0f : std::exp2(Ev - 2.84f) / 1000; }

    // the haze (atmosFog...), as Advanced Warfare's exe makes its shader's constants of the script's fields (0x1405fb0b0);
    // the half distances reach it as ln 2 over them (0x140050497)
    bool Haze(const std::function<float(const char*, float)>& Get, const std::function<bool(const char*, float (&)[3])>& Triple, Maps::Fog& Fog)
    {
        const float Half = Get("atmosfoghalfplanedistance", 0), Strength = Get("atmosfoghazestrength", 0);
        float Sun[3] = {}, Mist[3] = {};
        if (!(Half > 0) || !Triple("atmosfogsunfogcolor", Sun) || !Triple("atmosfoghazecolor", Mist)) return false;
        LinearColor(Sun, 1 - Strength, Fog.Air), LinearColor(Mist, Strength, Fog.Haze);
        const float Light = EvLight(Get("atmosfoginscatterstrength", -8));
        for (int K = 0; K < 3; K++)
        {
            const float Sum = (std::max)(Fog.Air[K] + Fog.Haze[K], 1e-6f);
            Fog.Extinction[K] = Sum * 0.693147f / Half, Fog.InScatter[K] = Light / Sum;
        }
        Fog.Set = Fog.Atmosphere = true;
        Fog.Start = Get("atmosfogstartdistance", 0), Fog.DistanceScale = Get("atmosfogdistancescale", 1), Fog.HalfDistance = Half;
        Fog.SkyDistance = Get("atmosfogskydistance", 0), Fog.Opacity = Get("atmosfogextinctionstrength", 1);
        Fog.HazeSpread = (std::min)(0.999f, Get("atmosfoghazespread", 0.5f) * 2 - 1);
        if (Get("atmosfogheightfogenabled", 0) != 0) Fog.BaseHeight = Get("atmosfogheightfogbaseheight", 0), Fog.HalfHeight = Get("atmosfogheightfoghalfplanedistance", 0);
        if (Get("atmosfogskyangularfalloffenabled", 0) != 0)
        {
            const float Range = Get("atmosfogskyfalloffanglerange", 0) * 3.14159265f / 180, Turns = std::floor(Range / 1.570796f);
            const float Over = (std::max)(0.001f, std::sin(Range - Turns * 1.570796f) + Turns);
            Fog.SkyFade[0] = 1 / Over, Fog.SkyFade[1] = -std::sin(Get("atmosfogskyfalloffstartangle", 0) * 3.14159265f / 180) / Over;
        }
        if (float Dir[3]; Triple("atmosfogsundirection", Dir))
            if (const float Length = std::sqrt(Dir[0] * Dir[0] + Dir[1] * Dir[1] + Dir[2] * Dir[2]); Length > 1e-6f)
                for (int K = 0; K < 3; K++) Fog.SunDir[K] = Dir[K] / Length;
        return true;
    }
}

bool ExpFog(const std::string& Script, Maps::Fog& Fog)
{
    static const std::regex Call(R"re(setExpFog\s*\(([^)]*)\))re", std::regex::icase);
    std::smatch M;
    if (!std::regex_search(Script, M, Call)) return false;
    std::vector<float> V;
    const std::string List = M[1].str();
    for (const char* P = List.c_str(); *P;)
    {
        char* End = nullptr;
        const float X = std::strtof(P, &End);
        if (End == P) { P++; continue; }
        V.push_back(X), P = End;
    }
    if (V.size() < 6 || !(V[1] > 0)) return false;
    Fog.Set = Fog.Ray = true, Fog.Start = V[0], Fog.HalfDistance = V[1], Fog.Opacity = V[5];
    std::copy(V.begin() + 2, V.begin() + 5, Fog.Color);
    LinearColor(Fog.Color, 1, Fog.LinearColor);
    return true;
}

bool VisionFog(const std::string& Script, const std::string& Name, Maps::Fog& Fog, bool& Atmospheric)
{
    static const std::regex Create(R"re(create_vision_set_fog\s*\(\s*"([^"]*)"\s*\)\s*;)re", std::regex::icase);
    static const std::regex Field(R"re(\w+\.(\w+)\s*=\s*\(?\s*"?([^;"()]*)"?\s*\)?\s*;)re");
    std::map<std::string, std::map<std::string, std::string>> Sets;
    for (auto It = std::sregex_iterator(Script.begin(), Script.end(), Create); It != std::sregex_iterator();)
    {
        const std::string Set = ExportNaming::Lower((*It)[1].str());
        const size_t From = (size_t)(It->position() + It->length());
        ++It;
        const std::string Body = Script.substr(From, It == std::sregex_iterator() ? std::string::npos : (size_t)It->position() - From);
        for (auto F = std::sregex_iterator(Body.begin(), Body.end(), Field); F != std::sregex_iterator(); ++F)
            Sets[Set][ExportNaming::Lower((*F)[1].str())] = (*F)[2].str();
    }
    auto Found = Sets.find(ExportNaming::Lower(Name));
    if (Found == Sets.end()) return false;
    if (const auto Hdr = Found->second.find("hdroverride"); Hdr != Found->second.end())
        if (const auto Over = Sets.find(ExportNaming::Lower(Hdr->second)); Over != Sets.end()) Found = Over;
    const auto Get = [&](const char* K, float Else) {
        const auto V = Found->second.find(K);
        return V == Found->second.end() || V->second.empty() ? Else : std::strtof(V->second.c_str(), nullptr);
    };
    const auto Triple = [&](const char* K, float (&Out)[3]) {
        const auto V = Found->second.find(K);
        return V != Found->second.end() && sscanf_s(V->second.c_str(), "%f , %f , %f", &Out[0], &Out[1], &Out[2]) == 3;
    };
    Atmospheric = Get("atmosfogenabled", 0) != 0;
    if (Atmospheric) return Haze(Get, Triple, Fog);
    // the intensities are exposure values where the script has a haze's fields, factors before (Ghosts)
    const auto Intensity = [&](const char* K) { return Found->second.contains("atmosfogenabled") ? EvLight(Get(K, -8)) : Get(K, 1); };
    const float Half = Get("halfwaydist", 0);
    if ( !(Half > 0) || !(Get("maxopacity", 1) > 0)) return false;
    Fog.Set = Fog.Ray = true, Fog.Start = Get("startdist", 0), Fog.Opacity = Get("maxopacity", 1), Fog.HalfDistance = Fog.SunHalf = Half;
    Fog.Color[0] = Get("red", 0), Fog.Color[1] = Get("green", 0), Fog.Color[2] = Get("blue", 0);
    LinearColor(Fog.Color, Intensity("hdrcolorintensity"), Fog.LinearColor);
    if (Get("sunfogenabled", 0) != 0)
    {
        const float Sun[3] = { Get("sunred", 0), Get("sungreen", 0), Get("sunblue", 0) };
        LinearColor(Sun, Intensity("hdrsuncolorintensity"), Fog.SunColor);
        Triple("sundir", Fog.SunDir);
        Fog.SunCos[0] = Cosine(Get("sunbeginfadeangle", 0)), Fog.SunCos[1] = Cosine(Get("sunendfadeangle", 0));
        // the density away from the sun is the scale's (the shader's FOG_SUN_CONSTS.w beside .x, the sun's)
        Fog.HalfDistance = Half / (std::max)(Get("normalfogscale", 1), 1e-3f);
    }
    SkyShare(Fog, Get("skyfogintensity", 0), Get("skyfogminangle", 0), Get("skyfogmaxangle", 0));
    return true;
}

bool DvarFog(const Maps::Vision& Vision, Maps::Fog& Fog)
{
    const float Half = Number(Vision, "fogDensity", 0), Opacity = Number(Vision, "fogMaxOpacity", 0);
    if (!(Half > 0) || !(Opacity > 0)) return false;
    Fog.Set = Fog.Ray = true, Fog.HalfDistance = Half, Fog.Opacity = Opacity, Fog.Start = Number(Vision, "fogStartDist", 0);
    float Sun[3] = { 0, 0, 0 };
    Numbers(Vision, "fogColor", Fog.Color, 3), Numbers(Vision, "fogSunColor", Sun, 3), Numbers(Vision, "fogSunDir", Fog.SunDir, 3);
    LinearColor(Fog.Color, Number(Vision, "fogColorIntensity", 1), Fog.LinearColor);
    LinearColor(Sun, Number(Vision, "fogSunColorIntensity", 1), Fog.SunColor);
    Fog.SunHalf = Number(Vision, "fogSunDensity", 0);
    if (Fog.SunHalf > 0)
        Fog.SunCos[0] = Cosine(Number(Vision, "fogSunBeginFadeAngle", 0)), Fog.SunCos[1] = Cosine(Number(Vision, "fogSunEndFadeAngle", 0));
    SkyShare(Fog, Number(Vision, "fogSkyIntensity", 0), Number(Vision, "fogSkyMinAngle", 0), Number(Vision, "fogSkyMaxAngle", 0));
    return true;
}
}
