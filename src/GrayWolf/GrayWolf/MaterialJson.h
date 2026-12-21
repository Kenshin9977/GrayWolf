#pragma once

#include "MaterialDescription.h"
#include <nlohmann/json.hpp>

// The sidecar's JSON, shared by its writers (MaterialDescription.cpp, CamoDescription.cpp)
namespace Materials
{
    nlohmann::json ToJson(const Description& D);
    Description DescriptionFromJson(const nlohmann::json& J);
    void PutMap(nlohmann::json& J, const char* Key, const Map& M, bool Channel);
    void GetMap(const nlohmann::json& J, const char* Key, Map& M);

    nlohmann::json ToJson(const struct CamoSet& C);
    std::shared_ptr<CamoSet> CamoFromJson(const nlohmann::json& J);
}
