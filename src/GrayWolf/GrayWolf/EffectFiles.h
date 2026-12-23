#pragma once

// An exported effect's files (Kind::Fx), whichever reader wrote it: where its JSON is, what it names

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <nlohmann/json.hpp>

#include "DiskGame.h"
#include "ExportNaming.h"

namespace DiskGame
{
    // Under the fx folder: explosions/fx_exp_grenade.json, its folders kept, each part a safe file name
    inline std::filesystem::path EffectFile(const std::string& Name)
    {
        std::filesystem::path File;
        std::string Part;
        for (char Ch : Name + "/")
            if (Ch == '/' || Ch == '\\')
            {
                if (!Part.empty() && Part != "." && Part != "..") File /= ExportNaming::SafeFileName(Part);
                Part.clear();
            }
            else Part += Ch;
        File += ".json";
        return File;
    }

    // What an effect's JSON names, whichever reader wrote it: {"material": ...}, {"model": ...}, the effects
    // under "effect" and its events, a vector field another zone holds (its grids are not beside its name)
    inline void EffectRefs(const nlohmann::json& J, const std::function<void(Kind, const std::string&)>& Found)
    {
        if (J.is_array())
        {
            for (const auto& V : J) EffectRefs(V, Found);
            return;
        }
        if (!J.is_object()) return;
        static const std::map<std::string, Kind, std::less<>> Keys = {
            { "material", Kind::Material }, { "model", Kind::Model },   { "effect", Kind::Fx },     { "effects", Kind::Fx },
            { "fxOnImpact", Kind::Fx },     { "fxOnDeath", Kind::Fx },  { "fxEmitted", Kind::Fx },  { "fxAttached", Kind::Fx } };
        const auto Name = [&](Kind K, const nlohmann::json& V, const char* Folder = "") {
            if (!V.is_string()) return;
            std::string N = V.get<std::string>();
            if (!N.empty() && N[0] == ',') N.erase(0, 1);
            if (!N.empty() && N[0] != '$') Found(K, N.find('/') == std::string::npos ? Folder + N : N);
        };
        for (const auto& [Key, V] : J.items())
        {
            if (const auto It = Keys.find(Key); It != Keys.end())
            {
                Name(It->second, V);
                if (V.is_array())
                    for (const auto& Each : V) Name(It->second, Each);
            }
            else if (Key == "vectorField" && !J.contains("vectorFieldDef"))
                Name(Kind::Fx, V, "vectorfields/");
            if (V.is_structured()) EffectRefs(V, Found);
        }
    }
}
