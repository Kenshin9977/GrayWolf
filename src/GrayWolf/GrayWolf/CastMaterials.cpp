#include "stdafx.h"

#include "CastMaterials.h"
#include "CastExport.h"
#include "MaterialSplit.h"

#include <atomic>
#include <filesystem>
#include <map>
#include <set>

namespace Materials
{
namespace
{
    std::atomic<int> SplitRuns{ 0 };

    // "..\..\images\x.dds" as the model reader spells it -> "../../images/x.dds"
    std::string Portable(const std::string& Path)
    {
        return std::filesystem::path(Path).lexically_normal().generic_string();
    }

    // The split file of a packed image (MaterialSplit: <stem><suffix><ext> beside it)
    std::string SplitFile(const std::string& Path, const char* Suffix)
    {
        const std::filesystem::path P(Path);
        return Portable((P.parent_path() / (P.stem().string() + Suffix + MaterialSplit::Extension())).string());
    }

    // how many roles of D read each image
    std::map<std::string, int> RoleCounts(const Description& D)
    {
        std::map<std::string, int> N;
        for (const Map* M : { &D.Albedo, &D.Normal, &D.Roughness, &D.Metalness, &D.Specular, &D.Occlusion, &D.Emissive })
            if (!M->Empty()) N[M->Path]++;
        return N;
    }

    CastMaterialSlots SlotsOf(const Description& D, const std::set<std::string>& Packed)
    {
        CastMaterialSlots S;
        S.Name = D.Name;
        const auto Roles = RoleCounts(D);
        std::vector<std::string> Moved;   // the maps no importer would read right: extra slots
        const auto Add = [&S](const char* Slot, const std::string& Path) { S.Files.emplace_back(Slot, Portable(Path)); };
        // a map the importers read whole (its rgb, as a colour or a grey) as what the slot means:
        // the image read in that role alone, the value in r
        const auto Plain = [&](const Map& M) { return Roles.at(M.Path) == 1 && M.Channel == 0; };
        const auto Split = [&](const Map& M) { return Packed.count(M.Path) > 0; };

        if (!D.Albedo.Empty()) Add("albedo", D.Albedo.Path);
        if (!D.Normal.Empty())
        {
            // an importer takes x, y, z: not an "ag", nog or slope normal, nor a two-channel one stored
            // as DDS (its blue near 0 turns every normal inward: the model a dark chrome)
            const bool Xyz = D.NormalEnc == NormalEncoding::XYZ || (D.NormalEnc == NormalEncoding::XY && !MaterialSplit::NoZ(D));
            if (Split(D.Normal)) Add("normal", SplitFile(D.Normal.Path, "_normal"));
            else if (Xyz && Roles.at(D.Normal.Path) == 1) Add("normal", D.Normal.Path);
            else Moved.push_back(D.Normal.Path);
        }
        if (!D.Roughness.Empty())
        {
            // the split file is the roughness itself (through the game's gloss curve); a plain gloss
            // map stays a gloss map, the importers invert it
            if (Split(D.Roughness)) Add("roughness", SplitFile(D.Roughness.Path, "_roughness"));
            else if (Plain(D.Roughness)) Add(D.Roughness.Invert ? "gloss" : "roughness", D.Roughness.Path);
            else Moved.push_back(D.Roughness.Path);
        }
        // a metalness read from a reflectance (a colour's alpha, WWII's specular red) is no metal
        // fraction: a "metal" slot on it made cloth and skin metal
        if (!D.Metalness.Empty())
        {
            if (Split(D.Metalness)) Add("metal", SplitFile(D.Metalness.Path, "_metalness"));
            else if (D.MetalEnc == Description::MetalEncoding::Linear && Plain(D.Metalness)) Add("metal", D.Metalness.Path);
            else Moved.push_back(D.Metalness.Path);
        }
        // its rgb is the specular colour whatever its alpha holds
        if (!D.Specular.Empty()) Add("specular", D.Specular.Path);
        if (!D.Occlusion.Empty())
        {
            if (Split(D.Occlusion)) Add("ao", SplitFile(D.Occlusion.Path, "_ao"));
            else if (Plain(D.Occlusion)) Add("ao", D.Occlusion.Path);
            else Moved.push_back(D.Occlusion.Path);
        }
        if (!D.Emissive.Empty()) Add("emissive", D.Emissive.Path);

        int Extra = 0;
        std::set<std::string> Named;
        for (const auto& [Slot, Path] : S.Files) Named.insert(Path);
        const auto AddExtra = [&](const std::string& Path) {
            if (Path.empty()) return;
            const std::string P = Portable(Path);
            if (!Named.insert(P).second) return;
            S.Files.emplace_back("extra" + std::to_string(Extra++), P);
        };
        for (const std::string& Path : Moved) AddExtra(Path);
        AddExtra(D.Color.Mask.Path);
        AddExtra(D.Tint.Image.Path);
        AddExtra(D.Tint.Offset.Path);
        for (const Layer& L : D.Layers)
        {
            AddExtra(L.Albedo.Path);
            AddExtra(L.Normal.Path);
            AddExtra(L.Roughness.Path);
            AddExtra(L.Mask.Path);
            AddExtra(L.Color.Mask.Path);
        }
        AddExtra(D.Transmission.Image.Path);   // Cast has no transmission or opacity slot
        AddExtra(D.AlphaMap.Image.Path);
        return S;
    }

    std::set<std::string> PackedImages(const std::vector<Description>& Materials)
    {
        std::set<std::string> Packed;
        if (SplitRuns.load() > 0)
            for (const auto& [Path, Outputs] : MaterialSplit::Plan(Materials)) Packed.insert(Path);
        return Packed;
    }
}

CastSplitScope::CastSplitScope(bool On) : On(On)
{
    if (On) SplitRuns++;
}
CastSplitScope::~CastSplitScope()
{
    if (On) SplitRuns--;
}

CastMaterialSlots CastSlots(const Description& D)
{
    return SlotsOf(D, PackedImages({ D }));
}

std::vector<CastMaterialSlots> CastSlots(const std::vector<Description>& Materials)
{
    const std::set<std::string> Packed = PackedImages(Materials);
    std::vector<CastMaterialSlots> Out;
    Out.reserve(Materials.size());
    for (const Description& D : Materials) Out.push_back(SlotsOf(D, Packed));
    return Out;
}
}
