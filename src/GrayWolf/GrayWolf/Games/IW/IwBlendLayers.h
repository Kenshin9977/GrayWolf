#pragma once

// A world material the map compiler merged from layers ("*<id>_<id>...", in Modern Warfare III
// after a folder: "*23n_28n_49n" in twc), Modern Warfare 2019 to Modern Warfare 4: layer k drawn on
// UV set k (TEXCOORD_k), over the layers below by the vertex colour's channel k (G, B, A; layers 4
// to 7, up to eight in IW8 and S4, by the second four colour bytes, Surface::MoreWeights). How it
// was read: doc/maps.md, "Blended surfaces".

#include "MaterialDescription.h"

#include <filesystem>
#include <functional>

namespace IwBlendLayers
{
    // a composite's layer count, its name's ids ("*23n_28n_49n": 3, a folder before it skipped;
    // Modern Warfare 2019 names them without the "*": "12n_22n_13n", each id digits then n, d or z
    // letters); 0 when not a composite
    inline uint32_t Count(const std::string& Name)
    {
        const size_t Slash = Name.find_last_of("/\\");
        size_t I = Slash == std::string::npos ? 0 : Slash + 1;
        if (I < Name.size() && Name[I] == ',') I++;
        const bool Star = I < Name.size() && Name[I] == '*';
        if (Star) I++;
        uint32_t N = 0;
        while (I < Name.size() && Name[I] != '(')
        {
            size_t Digits = 0;
            for (; I < Name.size() && Name[I] >= '0' && Name[I] <= '9'; I++) Digits++;
            if (Digits == 0) return 0;
            for (; I < Name.size() && Name[I] != '_' && Name[I] != '('; I++)
                if (!Star && Name[I] != 'n' && Name[I] != 'd' && Name[I] != 'z') return 0;
            N++;
            if (I < Name.size() && Name[I] == '_') I++;
        }
        return Star || N > 1 ? N : 0;
    }

    // A composite's layers after the first (D's maps are the first's): layer k's colour and nog
    // (gloss in r) from Slot(k, false / true), on UV set k, weighted by vertex colour channel k. A
    // layer without a real colour ("$black") is left out. False when M is no composite, or one in
    // folder "tw" (its shaders read no vertex colour: their blend, by the layers' maps, not read).
    inline bool Describe(const Materials::Source& M, Materials::Description& D,
                         const std::function<const Materials::Source::Image*(uint32_t Layer, bool Nog)>& Slot)
    {
        const uint32_t N = (std::min)(Count(M.Name), 8u);
        if (N < 2) return false;
        const size_t Slash = M.Name.find_last_of("/\\");
        if (Slash != std::string::npos && Slash >= 2 && M.Name.compare(Slash - 2, 2, "tw") == 0 &&
            (Slash == 2 || M.Name[Slash - 3] == '/' || M.Name[Slash - 3] == '\\'))
            return false;
        const auto Real = [](const Materials::Source::Image* I) {
            return I && !I->Path.empty() && std::filesystem::path(I->Path).stem().string().rfind('$', 0) != 0;
        };
        std::vector<Materials::Layer> Upper;
        for (uint32_t K = 1; K < N; K++)
        {
            const auto* Color = Slot(K, false);
            if (!Real(Color)) continue;
            Materials::Layer L;
            L.Albedo = { Color->Path, 0, false };
            if (const auto* Nog = Slot(K, true); Real(Nog)) L.Roughness = { Nog->Path, 0, true };
            L.UVSet = (int)K;
            L.Weight = (int)K;
            Upper.push_back(L);
        }
        if (Upper.empty()) return false;
        Materials::Layer First;
        First.Albedo = D.Albedo;
        First.Roughness = D.Roughness;
        D.Layers = { First };
        D.Layers.insert(D.Layers.end(), Upper.begin(), Upper.end());
        return true;
    }
}
