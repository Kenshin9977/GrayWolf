#include "stdafx.h"

#include "IwVision.h"

#include "ExportNaming.h"
#include "Games/IW/IwLook.h"

#include <cmath>
#include <regex>
#include <unordered_map>

namespace
{
    // how much of the haze's extinction is the same for every colour; its name was not found, ours is (GreyKey: Vanguard's)
    constexpr const char* GreyExtinction = "foggreyextinction";
    constexpr uint64_t GreyKey = 0x9cb2745a40b818db;

    // a dvar's name and Modern Warfare 2019's key of it ("": none seen)
    constexpr const char* Names[][2] = {
        { "rimlightscale", "LLPRLLRRRM" },
        { "rimlightstartdistance", "MSNNNKMSSR" },
        { "rimlightdistance", "MMMPPKPOMN" },
        { "rimlightfill", "NKMONTORPL" },
        { "evcompbounds", "NTLPOKSSTL" },
        { "evcompgrayreference", "NMPKSTQSPM" },
        { "skyblendamount", "LLQOLROKNQ" },
        { "skyblendfeather", "NSMOTTMQOT" },
        { "fogdensity", "MSTOLQOTKN" },
        { "fogstartdist", "RPNOKKL" },
        { "fogcolorintensity", "NTPTLNNQQL" },
        { "fogcolor", "NMLMMNQLSQ" },
        { "fogmaxopacity", "TRPROKTLS" },
        { "fogsundensity", "MPNPSMMTTT" },
        { "fogsuncolorintensity", "MLORTTKOLN" },
        { "fogsuncolor", "MRTOMMTTQM" },
        { "fogsunbeginfadeangle", "NKLTMMOOLP" },
        { "fogsunendfadeangle", "NONQQTPNLT" },
        { "fogsundir", "RLNQONPKS" },
        { "fogskyintensity", "NORQKLTPTR" },
        { "fogskyminangle", "LOROLOTNMP" },
        { "fogskymaxangle", "SPQNRNKQR" },
        { "fogatmosphericscattering", "MKKLQTSKSO" },
        { "foghalfplanedistance", "SNNNRLTML" },
        { "fogmaxdistance", "NRTMTRQTRQ" },
        { "fogskydistance", "NLQKSSPMKP" },
        { GreyExtinction, "MKQSQRPPQR" },
        { "foginscatteringev", "LNOQTMMLSP" },
        { "fograyleighalbedo", "LNMRMNLNTT" },
        { "fogmiealbedo", "LRKPNSNORL" },
        { "fogmieanisotropy", "MPRLMQNQO" },
        { "fogmieblendstrength", "NPMPRRLNPO" },
        { "fogheightfogbaseheight", "NOSTLRKPQ" },
        { "fogheightfoghalfplanedistance", "POKSTQPPQ" },
        { "fogspline", "MLOSSOSRMM" },
        { "tonemapmode", "LTTOTTRLTS" },
        { "tonemapauto", "NLMSSPLMPK" },
        { "tonemapautoexposureadjustcurve", "MRKQQMPTKN" },
        { "tonemapexposure", "LPKQPKSRKQ" },
        { "tonemapautoexposureadjust", "NOOTTPORTQ" },
        { "tonemapmaxexposure", "LTNRTLQOKQ" },
        { "tonemapexposureadjust", "NNRKNLLSQN" },
        { "tonemapadaptspeed", "MMQMQKSTS" },
        { "tonemapdarkev", "LSLPLPRQNO" },
        { "tonemapmidev", "NLPRMSTSMM" },
        { "tonemaplightev", "MOPORNQOTQ" },
        { "tonemapdarkexposureadjust", "MTPSRMRRLP" },
        { "tonemapmidexposureadjust", "LRPSSPPPPT" },
        { "tonemaplightexposureadjust", "NMKNKNMKNN" },
        { "clut0image", "" },
        { "ssaostrength", "" },
        { "tonemapminexposureadjust", "MNMNSSLLOR" },
        { "tonemapmaxexposureadjust", "NLSRLSTPTN" },
        { "tonemapgrainstrength", "" },
        { "tonewhitepoint", "" },
        { "veilstrength", "" },
        { "volumetricairdensity", "" },
        { "volumetricabsorption", "" },
        { "volumetricalbedo", "" },
        { "volumetricsunbrightness", "" },
        { "volumetricspotbrightness", "" },
        { "volumetricomnibrightness", "" },
        { "volumetricambientbrightness", "" },
        { "volumetricsunanisotropy", "" },
        { "sunshadowsoftness", "" },
        { "cloudshadowscale", "" },
        { "cloudshadowscrollrate", "" },
        { "cloudshadowscrollheading", "" },
        { "cloudshadowopacity", "" },
        { "cloudshadowlowthreshold", "" },
        { "cloudshadowhighthreshold", "" },
        { "whitebalancemethod", "" },
    };
}

// The haze (fogatmosphericscattering), as Modern Warfare 2019's exe makes its constants (iw8_flat.exe 0x5530460,
// Vanguard's holds the same) and the post that draws it reads them (code_post_gfx, a pixel shader over the frame):
// Advanced Warfare's, with its two scatterings by their physical names, a longest distance and a grey share of the
// extinction. Its fogspline (none seen) is not read.
static bool Haze(const Maps::Vision& Vision, Maps::Fog& Fog)
{
    const auto Get = [&](const char* Name, float Else = 0) { return IwLook::Number(Vision, Name, Else); };
    const float Half = Get("foghalfplanedistance"), Blend = Get("fogmieblendstrength"), Grey = Get(GreyExtinction);
    float Air[3] = {}, Mist[3] = {};
    if (!(Half > 0) || !IwLook::Numbers(Vision, "fograyleighalbedo", Air, 3) || !IwLook::Numbers(Vision, "fogmiealbedo", Mist, 3)) return false;
    const auto Linear = [](float V) { return V <= 0.04045f ? V / 12.92f : std::pow((V + 0.055f) / 1.055f, 2.4f); };
    const float Light = std::exp2(Get("foginscatteringev") - 2.84f) / 1000;
    for (int K = 0; K < 3; K++)
    {
        Fog.Air[K] = Linear(Air[K]) * (1 - Blend), Fog.Haze[K] = Linear(Mist[K]) * Blend;
        const float Taken = (std::max)((Fog.Air[K] + Fog.Haze[K]) * (1 - Grey) + Grey, 1e-6f);
        Fog.Extinction[K] = Taken * 0.693147f / Half, Fog.InScatter[K] = Light / Taken;
    }
    Fog.Set = Fog.Atmosphere = true, Fog.HalfDistance = Half, Fog.Opacity = 1, Fog.DistanceScale = 1;
    Fog.Start = Get("fogstartdist"), Fog.MaxDistance = Get("fogmaxdistance"), Fog.SkyDistance = Get("fogskydistance");
    Fog.BaseHeight = Get("fogheightfogbaseheight"), Fog.HalfHeight = Get("fogheightfoghalfplanedistance");
    Fog.HazeSpread = -Get("fogmieanisotropy");   // (1 - g cos)^2 here, Advanced Warfare's (1 + g cos)^2
    constexpr float Rad = 3.14159265f / 180;
    const float Low = Get("fogskyminangle") * Rad, Range = (std::max)(Get("fogskymaxangle") * Rad - Low, 1e-6f);
    Fog.SkyFadeByAngle = true, Fog.SkyFade[0] = 1 / Range, Fog.SkyFade[1] = -Low / Range;
    float Dir[3] = {};
    if (IwLook::Numbers(Vision, "fogsundir", Dir, 3))
        if (const float Length = std::sqrt(Dir[0] * Dir[0] + Dir[1] * Dir[1] + Dir[2] * Dir[2]); Length > 1e-6f)
            for (int K = 0; K < 3; K++) Fog.SunDir[K] = Dir[K] / Length;
    return true;
}

void IwVision::Parse(const std::string& Text, Maps::Vision& Out)
{
    static const std::unordered_map<std::string, std::string> ByKey = [] {
        std::unordered_map<std::string, std::string> M;
        for (const auto& [Name, Old] : Names)
        {
            M.emplace(std::to_string(ExportNaming::Fnv1a(Name)), Name);
            if (*Old) M.emplace(Old, Name);
        }
        M.emplace(std::to_string(GreyKey), GreyExtinction);
        return M;
    }();
    static const std::regex Line(R"re((?:#x0([0-9a-f]{1,16})|([K-T]{3,10}))[ \t]+"([^"\r\n]*)")re");
    for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Line); It != std::sregex_iterator(); ++It)
    {
        const bool Hex = (*It)[1].matched;
        const std::string Key = Hex ? std::to_string(std::stoull((*It)[1].str(), nullptr, 16)) : (*It)[2].str();
        const auto Named = ByKey.find(Key);
        Out.Dvars[Named != ByKey.end() ? Named->second : Hex ? "0x" + (*It)[1].str() : Key] = (*It)[3].str();
    }
}

bool IwVision::Look(Maps::MapScene& Scene, const std::function<size_t&(const std::string&)>& Count)
{
    if (IwLook::Number(Scene.Vision, "fogatmosphericscattering", 0) == 0) IwLook::DvarFog(Scene.Vision, Scene.Fog);
    else Count(Haze(Scene.Vision, Scene.Fog) ? "map_atmosphere" : "map_atmospheric_fog_unread") += 1;
    float Dark = 0, Light = 0;
    if (!IwLook::Numbers(Scene.Vision, "tonemapdarkev", &Dark, 1) || !IwLook::Numbers(Scene.Vision, "tonemaplightev", &Light, 1)) return false;
    float Unit = 0;
    if (!Scene.Lightmaps.empty() && Scene.Lightmaps.front().Median > 0)
    {
        const auto Fits = [&](float Nits) {
            const float Ev = std::log2(Nits * Scene.Lightmaps.front().Median * 0.3f) + 2.84f;
            return Ev >= Dark - 1 && Ev <= Light + 1;
        };
        if (!Fits(1000.0f) && Fits(1.0f)) Unit = 1.0f;
    }
    if (!IwLook::Exposure(Scene.Vision, Unit)) return false;
    IwLook::Film(Scene.Vision);   // (none: these games' vision files hold no film)
    return true;
}
