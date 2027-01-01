#include "stdafx.h"

#include "ModelWhole.h"
#include "ExportNaming.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace ModelWhole
{
    std::string Bare(const std::string& Name)
    {
        const size_t At = Name.rfind("_LOD");
        return At != std::string::npos && At + 4 < Name.size() && Name.find_first_not_of("0123456789", At + 4) == std::string::npos ? Name.substr(0, At) : Name;
    }

    std::string FileOf(const std::string& Path, const std::string& Name)
    {
        const std::string Body = Bare(Name);
        if (Body.ends_with(Suffix)) return {};
        const fs::path P(Path);
        const fs::path Whole = P.parent_path() / (Body + Suffix + "_LOD0" + P.extension().string());
        std::error_code Ec;
        return fs::is_regular_file(Whole, Ec) ? Whole.string() : std::string();
    }

    Parts Read(const std::string& WholeFile)
    {
        Parts Out;
        const fs::path P(WholeFile);
        std::ifstream In(P.parent_path() / (Bare(P.stem().string()) + ".parts.json"));
        const auto J = nlohmann::json::parse(In, nullptr, false);
        if (!J.is_object()) return Out;
        const auto Text = [](const nlohmann::json& V) { return V.is_string() ? V.get<std::string>() : std::string(); };
        if (J.contains("model")) Out.Model = Text(J["model"]);
        if (J.contains("parts") && J["parts"].is_array())
            for (const auto& X : J["parts"])
                if (X.is_object() && X.contains("model")) Out.Pieces.push_back(Text(X["model"]));
        if (J.contains("missing") && J["missing"].is_array())
            for (const auto& X : J["missing"]) Out.Missing.push_back(Text(X));
        return Out;
    }

    std::vector<File> OnePerModel(const std::vector<File>& Files, const File& Shown)
    {
        std::vector<File> Out;
        std::unordered_map<std::string, size_t> At;
        const auto Rank = [&](const File& F) { return F.Path == Shown.Path ? 2 : F.Root == Shown.Root ? 1 : 0; };
        for (const File& F : Files)
        {
            const auto [It, New] = At.try_emplace(ExportNaming::Lower(Bare(F.Name)), Out.size());
            if (New) Out.push_back(F);
            else if (Rank(F) > Rank(Out[It->second])) Out[It->second] = F;
        }
        return Out;
    }

    std::string Hint(const std::string& Name)
    {
        const std::string N = ExportNaming::Lower(Bare(Name));
        if (N.rfind("c_", 0) != 0 && N.rfind("body_", 0) != 0 && N.rfind("head_", 0) != 0) return {};   // no character's
        if (N.ends_with(ExportNaming::Lower(Suffix)) || N.find("_assembled") != std::string::npos || N.find('+') != std::string::npos) return {};       // joined already
        for (const char* Part : { "_armor_", "_armorpiece_", "_helmet", "_head", "_hat", "_mask", "_backpack", "_hair", "_gear" })
            if (const size_t At = N.find(Part); N.rfind("head_", 0) == 0 || (At != std::string::npos && At > 0))
                return "By its name this is one part of a character. Open its body to see it whole.";
        if (N.rfind("body_", 0) == 0 || N.ends_with("_body")) return "A body alone: its head is another model. An export also writes them joined when the game pairs them.";
        return {};
    }

    std::string SelfTest()
    {
        if (Bare("c_boss_LOD0") != "c_boss" || Bare("c_LODGE") != "c_LODGE") return "Bare";
        const std::vector<File> Files = { { "p/b_LOD0.cast", "b_LOD0", "p", 0 }, { "e/a_LOD0.cast", "a_LOD0", "e", 1 }, { "e/B_LOD0.semodel", "B_LOD0", "e", 2 },
                                          { "e/b_LOD1.cast", "b_LOD1", "e", 3 } };
        const auto Rows = [&](const File& Shown) {
            std::string Out;
            for (const File& F : OnePerModel(Files, Shown)) Out += std::to_string(F.Row);
            return Out;
        };
        if (Rows(Files[3]) != "31") return "OnePerModel: the file shown, one of each model: " + Rows(Files[3]);
        if (Rows(Files[1]) != "21") return "OnePerModel: a file beside the one shown: " + Rows(Files[1]);
        if (Hint("c_t10_zmb_mangler_armor_torso_LOD0").empty() || Hint("body_mp_ghost_LOD0").empty()) return "Hint: a part, a body";
        for (const char* Whole : { "c_t10_zmb_mangler_LOD0", "c_t10_zmb_mangler_COMPLETE_LOD0", "c_boss_mask_ASSEMBLED_LOD0", "body_mp_ghost+head_mp_ghost_LOD0", "wpn_helmet_rack_LOD0" })
            if (!Hint(Whole).empty()) return std::string("Hint: nothing to say of ") + Whole;
        return {};
    }
}
