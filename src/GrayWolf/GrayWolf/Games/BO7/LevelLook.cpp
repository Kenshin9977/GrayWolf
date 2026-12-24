#include "stdafx.h"

#include "Games/BO7/LevelLook.h"

#include "Games/BO7/GameBlackOps7.h"
#include "Games/Common/BakedPages.h"
#include "ExportNaming.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwVision.h"

#include <DirectXTex.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <sstream>

namespace
{
    using Section = Maps::Look::Section;

    template <class T> T Get(const uint8_t* P)
    {
        T V;
        std::memcpy(&V, P, sizeof V);
        return V;
    }

    // The exe's table of a vision file's keys (0xcc27c90): a key's default, taken when the file does not say it or says
    // a number out of its range (0x7b20e40, 0x7b27cd0). The exposure's
    struct Key
    {
        const char* Name;
        float Default, Least, Most;
        const char* Unit;
    };
    constexpr Key Exposure[] = {
        { "tonemapmode", 3, 0, 5, "" },
        { "tonemapauto", 0, 0, 1, "" },
        { "tonemapautoexposureadjustcurve", 0, 0, 1, "" },
        { "tonemapexposure", 10, -10, 32, "EV" },
        { "tonemapautoexposureadjust", 0, -20, 20, "EV" },
        { "tonemapmaxexposure", -10, -10, 32, "EV" },
        { "tonemapexposureadjust", 0, -20, 20, "EV" },
        { "tonemapadaptspeed", 0.02f, 0.0001f, 1, "" },
        { "tonemapdarkev", 2.84f, -10.16f, 28.81f, "EV" },
        { "tonemapmidev", 7.823f, -10.16f, 28.81f, "EV" },
        { "tonemaplightev", 12.81f, -10.16f, 28.81f, "EV" },
        { "tonemapdarkexposureadjust", -3.17f, -7.5f, 7.5f, "EV" },
        { "tonemapmidexposureadjust", -0.651f, -7.5f, 7.5f, "EV" },
        { "tonemaplightexposureadjust", 1.47f, -7.5f, 7.5f, "EV" },
        { "tonemapminexposureadjust", -3.17f, -7.5f, 7.5f, "EV" },
        { "tonemapmaxexposureadjust", 2.3f, -7.5f, 7.5f, "EV" },
    };

    // names of keys IwVision has none for, found by their hash
    constexpr const char* MoreNames[] = {
        "r_evcompbounds", "r_rimlightdistance", "r_rimlightfill", "r_rimlightscale", "r_skyblendamount",
        "r_dustheading", "r_dustintensity", "r_dustpitch", "r_dusttiling",
        "fogextinctiondesaturation", "volumetricheightfogbaseheight", "volumetricheightfoghalfplanedistance", "cloudshadowimage",
        "whitebalanceilluminant", "whitebalancegreenmagentashift", "chromaradius", "chromastrength", "chromaaberration",
        "hdrcolorizelift", "hdrcolorizegamma", "hdrcolorizegain", "clutnvgimage",
        "tonemaplocalstrength", "tonemaplocalevbounds", "tonemaplocalshadowcontrast", "tonemaplocalshadowevthreshold",
        "tonemaplocalhighlightcontrast", "tonemaplocalhighlightevthreshold", "tonemaplocalmidpointevoffset",
        "tonemaplocalviewmodelstrength", "tonemaplocalskystrength", "tonemaplocaldistancestart", "tonemaplocaldistancerange",
        "exposureoffset1", "exposureoffset2", "exposureoffset3", "exposureoffset4", "exposureoffset5", "exposureoffset6",
        "exposureoffset7", "exposureoffset8", "exposureoffset9", "exposureoffset10", "exposureoffset11", "exposureoffset12",
        "vignetteimage", "vignetteintensity", "vignettefalloff", "vignettefalloffstart", "vignettesaturation",
        "vignettesizex", "vignettesizey", "vignetteoffsetx", "vignetteoffsety",
        "colornvg", "scopednvg", "eyehighlightcolor", "eyehighlightintensity", "eyehighlightheading", "eyehighlightpitch",
        "thermalcoldcolor", "thermalhotcolor", "thermalcolorscale", "thermalcutoff", "thermalfog", "thermallutimage",
        "thermalambientreflection", "thermalambienttemperature", "thermalaostrength", "thermalfogextinctionweight",
    };

    // assets every map of the game holds the same of: the shared default weather's own
    constexpr uint64_t SharedVolume = 0x4b63834be1a8c968, SharedWind = 0x74a53e3a315ca7b5;

    uint64_t HashAt(const uint8_t* P) { return Get<uint64_t>(P) & 0x7FFFFFFFFFFFFFFFull; }

    // a dvar's text as a value: a number, its numbers, else the text
    void SetText(Section& To, const std::string& Name, const std::string& Text)
    {
        std::vector<float> V;
        std::istringstream In(Text);
        for (std::string Word; In >> Word;)
        {
            char* End = nullptr;
            V.push_back(std::strtof(Word.c_str(), &End));
            if (End == Word.c_str() || *End) return (void)To.Text(Name, Text);
        }
        if (V.size() == 1) To.Set(Name, V[0]);
        else if (V.size() > 1) To.Set(Name, V.data(), V.size());
        else To.Text(Name, Text);
    }

    std::string TextOf(const uint8_t* Vs, const IwProbes::Locate& At)
    {
        const uint32_t Length = Get<uint32_t>(Vs + 8);
        const uint8_t* Text = Length ? At(Get<uint64_t>(Vs + 0x10), Length) : nullptr;
        std::string Out = Text ? std::string((const char*)Text, Length) : std::string();
        while (!Out.empty() && Out.back() == '\0') Out.pop_back();
        return Out;
    }

    // The vision's keys that start with one of Prefixes
    void Take(Section& To, const std::map<std::string, std::string>& Dvars, std::initializer_list<const char*> Prefixes)
    {
        for (const auto& [Name, Text] : Dvars)
            if (std::any_of(Prefixes.begin(), Prefixes.end(), [&](const char* P) { return Name.rfind(P, 0) == 0; })) SetText(To, Name, Text);
    }

    // The table the vision names, of the zones read: 32^3 texels of 16-bit RGBA, red changing first
    void Grading(Maps::Look& L, const std::string& Name, const BO7Look::Source& In, const BO7Look::Counters& Count)
    {
        L.Grading.Name = Name;
        const uint64_t Hash = IwctxReaders::AssetHash(Name);
        for (const BO7Look::Asset& A : In.Assets)
        {
            const uint8_t* Clut = A.Type == "gradingclut" ? In.At(A.Address, 0x18) : nullptr;
            if (!Clut || HashAt(Clut) != Hash) continue;
            const uint8_t* Image = In.At(Get<uint64_t>(Clut + 0x10), 0x40);
            const uint32_t Side = Image ? Get<uint16_t>(Image + 0x20) : 0, Bytes = Side * Side * Side * 8;
            constexpr uint8_t Unorm16 = 0x0e;
            const uint8_t* Texels = Side >= 2 && Side <= 64 && Get<uint16_t>(Image + 0x22) == Side && Get<uint16_t>(Image + 0x24) == Side && Image[0x2a] == Unorm16 &&
                                            Get<uint32_t>(Image + 0x18) == Bytes
                                        ? In.At(Get<uint64_t>(Image + 0x38), Bytes)
                                        : nullptr;
            if (!Texels) break;
            L.Grading.Size = Side;
            L.Grading.Rgb.reserve((size_t)Bytes / 8 * 3);
            for (uint32_t K = 0; K < Bytes; K += 8)
                for (int C = 0; C < 3; C++) L.Grading.Rgb.push_back(Get<uint16_t>(Texels + K + C * 2) / 65535.0f);
            L.Grading.About.From = "gradingclut " + Name;
            return;
        }
        Count("map_look_grading_unread")++;
    }
}

bool BO7Look::Wanted(const std::string& Type)
{
    return Type == "visionset" || Type == "gradingclut" || Type == "lightstate" || Type == "volumetricheightmap" || Type == "volumetriccloud" ||
           Type == "weatherwind";
}

void BO7Look::Vision(Maps::MapScene& Scene, const Source& In, const Counters& Count)
{
    Maps::Look& L = Scene.Look;
    std::string Text, From;
    bool Own = false;
    for (const Asset& A : In.Assets)
    {
        const uint8_t* Vs = A.Type == "visionset" ? In.At(A.Address, 0x18) : nullptr;
        if (!Vs) continue;
        std::string Name;
        for (const std::string& Map : In.Names)
            if (const std::string N = "vision/" + Map + ".vision"; IwctxReaders::AssetHash(N) == HashAt(Vs)) Name = N;
        const bool Mine = !Name.empty();
        if (!Mine) Name = GameBlackOps7::HashName("visionset", HashAt(Vs));
        const std::string Read = TextOf(Vs, In.At);
        if (Read.empty()) continue;
        L.Raw.push_back({ Name + " (visionset)", Read });
        if (!Text.empty() && (Own || !Mine)) continue;
        Text = Read, From = Name + " (visionset)", Own = Mine;
    }
    Scene.Vision.Name = Scene.Name;
    IwVision::Parse(Text, Scene.Vision);
    Count(Own ? "map_vision_own" : Text.empty() ? "map_vision_none" : "map_vision_other")++;

    if (Text.empty()) From = "the exe's defaults: the map has no vision file";
    else From += Own ? "; the exe's defaults for the values of \"defaults\"" : "; not named after the map: which one its scripts set is not read";
    L.Exposure.From = From;
    Maps::Look::Json Defaults = Maps::Look::Json::array();
    for (const Key& K : Exposure)
    {
        std::string& Said = Scene.Vision.Dvars[K.Name];
        const float V = std::strtof(Said.c_str(), nullptr);
        if (Said.empty() || !(V >= K.Least && V <= K.Most)) Said = std::format("{}", K.Default), Defaults.push_back(K.Name);
        L.Exposure.Set(K.Name, std::strtof(Said.c_str(), nullptr), K.Unit);
    }
    if (!Defaults.empty()) L.Exposure.Values["defaults"] = Defaults;
    // (no file: the defaults are a fixed exposure, which the level's scripts may change; the drawing keeps its stand-in)
    if (Text.empty()) Scene.Vision.Dvars.clear();
}

void BO7Look::Read(Maps::MapScene& Scene, const Source& In, const Counters& Count)
{
    Maps::Look& L = Scene.Look;

    // the vision's other values, under their names
    std::map<std::string, std::string> Dvars;
    for (const auto& [Name, Text] : Scene.Vision.Dvars)
    {
        std::string N = Name == "foggreyextinction" ? "fogextinctiondesaturation" : Name;
        if (N.rfind("0x", 0) == 0)
        {
            const uint64_t Hash = std::strtoull(N.c_str() + 2, nullptr, 16);
            for (const char* Known : MoreNames)
                if (ExportNaming::Fnv1a(Known) == Hash) N = Known;
        }
        Dvars[N.rfind("r_", 0) == 0 ? N.substr(2) : N] = Text;
    }
    const std::string From = L.Raw.empty() ? std::string() : L.Exposure.From.substr(0, L.Exposure.From.find(';'));
    Section Fog, Volume, Clouds;
    Fog.From = Volume.From = Clouds.From = L.Grading.About.From = From;
    Fog.Kind = "vision", Volume.Kind = "vision", Clouds.Kind = "cloud_shadows";
    Take(Fog, Dvars, { "fog" }), Take(Volume, Dvars, { "volumetric" }), Take(Clouds, Dvars, { "cloudshadow" });
    L.Fog.push_back(Fog), L.Volumetrics.push_back(Volume), L.Weather.push_back(Clouds);
    Take(L.Exposure, Dvars, { "tonemaplocal", "exposureoffset", "veilstrength" });
    Take(L.Grading.About, Dvars, { "clut", "whitebalance", "hdrcolorize", "tonewhitepoint", "tonemapgrain", "vignette", "chroma" });
    if (const auto Clut = Dvars.find("clut0image"); Clut != Dvars.end() && !Clut->second.empty()) Grading(L, Clut->second, In, Count);

    for (const Asset& A : In.Assets)
    {
        if (A.Type == "lightstate" && L.Sun.Empty())
            if (const uint8_t* P = In.At(A.Address, 0xe8))
            {
                float Color[3];
                std::memcpy(Color, P + 0x18, 12);
                L.Sun.From = "lightstate";
                L.Sun.Set("color", Color, 3, "srgb", true).Set("illuminance", Get<float>(P + 0x24), "", true);
                L.Sun.Set("pitch", Get<float>(P + 0x2c), "degrees", true).Set("yaw", Get<float>(P + 0x30), "degrees", true);
            }
        const uint8_t* V = A.Type == "volumetricheightmap" ? In.At(A.Address, 0xc0) : nullptr;
        if (V && HashAt(V) != SharedVolume)
        {
            // the numbers from 0x48 on, by their place: what they are is not known
            Section S;
            S.Kind = "height_map", S.From = GameBlackOps7::HashName("volumetricheightmap", HashAt(V));
            float F[7];
            std::memcpy(F, V + 0x20, 24);
            S.Set("corner", F, 3, "inches", true).Set("size", F + 3, 3, "inches", true);
            std::memcpy(F, V + 0x38, 12);
            S.Set("color", F, 3, "", true);
            for (int O = 0x44; O < 0xbc; O += 4)
                if (O != 0x90 && O != 0x94) S.Set(std::format("field_{:x}", O), Get<float>(V + O));
            L.Volumetrics.push_back(S);
        }
        const uint8_t* C = A.Type == "volumetriccloud" ? In.At(A.Address, 0xb8) : nullptr;
        if (C)
        {
            Section S;
            S.Kind = "cloud", S.From = GameBlackOps7::HashName("volumetriccloud", HashAt(C));
            for (int O = 0x28; O < 0xb8; O += 4)
                if (O != 0xa8 && O != 0xac) S.Set(std::format("field_{:x}", O), Get<float>(C + O));
            L.Volumetrics.push_back(S);
        }
        const uint8_t* W = A.Type == "weatherwind" ? In.At(A.Address, 0x60) : nullptr;
        if (W && HashAt(W) != SharedWind)
        {
            Section S;
            S.Kind = "wind", S.From = GameBlackOps7::HashName("weatherwind", HashAt(W));
            S.Set("speed", Get<float>(W + 0x10), "", true).Set("pitch", Get<float>(W + 0x14), "degrees", true);
            S.Set("yaw", Get<float>(W + 0x18), "degrees", true);
            for (int O = 0x1c; O < 0x60; O += 4)
                if (O != 0x4c && O != 0x50) S.Set(std::format("field_{:x}", O), Get<float>(W + O));
            L.Weather.push_back(S);
        }
    }

    std::map<std::string, size_t> Probes;
    IwProbes::Read(L, IwProbes::Layout(), In.World, In.ProbeZones, In.At, In.Fetch, Probes);
    for (const auto& [Name, N] : Probes) Count(Name) += N;
}
