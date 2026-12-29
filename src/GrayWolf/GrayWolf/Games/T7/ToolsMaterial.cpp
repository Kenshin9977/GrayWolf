#include "stdafx.h"

#include "Games/T7/ToolsMaterial.h"

#include "ExportNaming.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace T7
{
namespace
{
    // "name|category|decal 0/1|texture...|constant...", a type a line:
    //   texture   hash:field:semantic:default image
    //   constant  technique:offset:how:field, how the field became the constant (Back)
    const char* const Lines[] = {
#include "Games/T7/ToolsTypes.inc"
    };

    struct Texture { uint32_t Hash; std::string Field, Semantic, Default; };
    struct Constant { size_t Technique, Offset; std::string How, Field; };
    struct Type { std::string Category; bool Decal = false; std::vector<Texture> Textures; std::vector<Constant> Constants; };

    std::vector<std::string> Split(const std::string& Text, char By)
    {
        std::vector<std::string> Out;
        std::stringstream In(Text);
        for (std::string Part; std::getline(In, Part, By);) Out.push_back(Part);
        return Out;
    }

    const Type* Find(const std::string& Name)
    {
        static const std::unordered_map<std::string, Type> Types = [] {
            std::unordered_map<std::string, Type> All;
            for (const char* Line : Lines)
            {
                const std::vector<std::string> P = Split(Line, '|');
                if (P.size() < 3) continue;
                Type T;
                T.Category = P[1], T.Decal = P[2] == "1";
                if (P.size() > 3)
                    for (const std::string& One : Split(P[3], ','))
                        if (const auto F = Split(One + ":", ':'); F.size() >= 3)
                            T.Textures.push_back({ (uint32_t)std::stoul(F[0], nullptr, 16), F[1], F[2], F.size() > 3 ? F[3] : std::string() });
                if (P.size() > 4)
                    for (const std::string& One : Split(P[4], ','))
                        if (const auto F = Split(One, ':'); F.size() == 4) T.Constants.push_back({ std::stoul(F[0]), std::stoul(F[1]), F[2], F[3] });
                All.emplace(P[0], std::move(T));
            }
            return All;
        }();
        const auto It = Types.find(Name);
        return It == Types.end() ? nullptr : &It->second;
    }

    std::string Text(double V)
    {
        char B[32];
        std::snprintf(B, sizeof(B), "%g", std::round(V * 1e5) / 1e5);
        return B;
    }

    double Srgb(double L) { return L <= 0.0031308 ? L * 12.92 : 1.055 * std::pow(L, 1.0 / 2.4) - 0.055; }

    // The field's value from the constant at At; "" when it says nothing
    std::string Back(const std::string& How, const std::vector<uint8_t>& Block, size_t At)
    {
        const bool Color = How == "c" || How == "C";
        if (At + (Color ? 12 : 4) > Block.size()) return std::string();
        if (How == "b")
        {
            uint32_t On = 0;
            std::memcpy(&On, Block.data() + At, 4);
            return On ? "1" : "0";
        }
        float V[3] = {};
        std::memcpy(V, Block.data() + At, Color ? 12 : 4);
        for (const float F : V)
            if (!std::isfinite(F)) return std::string();
        if (Color)   // srgb_to_linear( <f> ), of 0..255 ("C")
        {
            const double By = How == "C" ? 255.0 : 1.0;
            return Text(Srgb(V[0]) * By) + " " + Text(Srgb(V[1]) * By) + " " + Text(Srgb(V[2]) * By) + " 1";
        }
        if (How == "r") return Text(V[0] * 57.29577951308232);   // radians( <f> )
        if (How == "i") return V[0] == 0.0f ? std::string() : Text(1.0 / V[0]);
        if (How == "q") return Text((double)V[0] * V[0]);        // sqrt( <f> )
        if (How == "n") return Text(1.0 - V[0]);
        if (How == "B") return Text(V[0] * 255.0);
        return Text(V[0]);
    }
}

void DescribeTools(const Materials::Source& M, Materials::Description& D)
{
    // ",mc/lit_decal#e6142445": the vertex format's folder, the type, the hash of its build
    std::string Name = M.Techset.substr(0, M.Techset.find('#'));
    Name = ExportNaming::Lower(Name.substr(Name.find_last_of(",/") + 1));   // (npos + 1: the whole name)
    const Type* T = Name.empty() ? nullptr : Find(Name);
    if (T == nullptr) return;
    Materials::ToolsMaterial& Out = D.Tools;
    Out.Type = Name, Out.Category = T->Category, Out.Decal = T->Decal;
    for (const Texture& X : T->Textures)
    {
        const Materials::Source::Image* I = M.BySemantic(X.Hash);
        // (the type's own default image, "$white_reveal": the empty slot says it)
        if (I == nullptr || I->Path.empty() || (!X.Default.empty() && ExportNaming::Lower(std::filesystem::path(I->Path).stem().string()) == X.Default)) continue;
        Out.Slots.push_back({ X.Field, { I->Path }, X.Semantic });
    }
    bool Gloss = false;
    for (const Constant& C : T->Constants)
    {
        // (a field's places are the vertex formats' builds': the first this material holds a block for)
        if (C.Technique >= M.Constants.size() || (!Out.Values.empty() && Out.Values.back().first == C.Field)) continue;
        std::string V = Back(C.How, M.Constants[C.Technique], C.Offset);
        if (V.empty()) continue;
        Gloss = Gloss || C.Field == "glossRangeMax";
        Out.Values.emplace_back(C.Field, std::move(V));
    }
    if (Gloss) Out.Values.emplace_back("glossSurfaceType", "<custom>");
}
}
