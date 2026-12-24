#pragma once

// What the game stores of a map's light and post, as it stores it: MapScene::Look, filled by the game's reader, written
// beside the .glb as <map>_look.json (format "graywolf-look": doc/maps.md, "The light as the game stores it") with its
// images in the textures folder. Nothing here is turned into Blender's units: a value is the game's, under the game's own
// name where one is known, its unit beside it. What the reader worked out rather than read is named by Inferred. A
// section left empty is left out of the file; a map with none has no file.

#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace Maps
{
    struct Look
    {
        using Json = nlohmann::ordered_json;

        // Values read at one place of the files
        struct Section
        {
            std::string From;                    // the asset (and field) or file they come from
            std::string Kind;                    // which of its sort ("height", "volumetric"...), where a map has several
            Json Values = Json::object();        // in the order they were set
            Json Units = Json::object();         // by value's name, where it has one
            std::vector<std::string> Inferred;   // the values whose meaning (not the number) was worked out

            Section& Set(const std::string& Name, float V, const std::string& Unit = "", bool Guess = false);
            Section& Set(const std::string& Name, const float* V, size_t Count, const std::string& Unit = "", bool Guess = false);
            Section& Text(const std::string& Name, const std::string& V, bool Guess = false);
            Section& Whole(const std::string& Name, int64_t V, bool Guess = false);
            Section& Flag(const std::string& Name, bool V, bool Guess = false);
            bool Empty() const { return Values.empty(); }
        };

        // The colour table the game's post reads: Size^3 colours, red changing first, then green, then blue
        struct ColorTable
        {
            Section About;             // the film or tone values that go with it; From: the table's asset
            std::string Name;          // the game's name of it
            uint32_t Size = 0;
            std::vector<float> Rgb;    // as stored; written as <map>_grading.cube
            std::string Input, Output; // the space it is read with and gives ("srgb", "linear", the curve's formula); "" unknown
            std::string File;          // set by WriteLookImages, or by a reader that wrote its own
        };

        // A reflection probe. Its image: Rgb (Width x Width / 2 linear floats, the panorama CubePanorama makes of its
        // cube, as in ReflectionAtlas), which WriteLookImages stacks with the others'; or File, one the reader wrote
        struct ReflectionProbe
        {
            std::string Name;
            float Origin[3] = { 0, 0, 0 };
            // the box it stands for, world units: Center + the sum of a_k Axis row k, |a_k| <= Half[k]
            bool HasBox = false;
            float Center[3] = { 0, 0, 0 }, Half[3] = { 0, 0, 0 }, Axis[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
            Section About;             // what else its record holds
            uint32_t Width = 0;
            std::vector<float> Rgb;
            std::string File, Layout;  // Layout "panorama" or "cube"
            // Rgb read when it is written, Width already set (a map of hundreds of probes); false: no image
            std::function<bool(ReflectionProbe&)> Load;
            int Slice = -1, Slices = 0;   // which of the panoramas stacked in File, from the top (-1: File holds it alone)
        };

        // The game's own text or names and values, untouched
        struct RawSource
        {
            std::string From;
            std::string Text;                 // whole, or
            Json Values = Json::object();     // its names and values
        };

        Section Sun, Exposure;
        std::vector<Section> Fog, Volumetrics, Weather;
        ColorTable Grading;
        std::vector<ReflectionProbe> Probes;
        std::vector<RawSource> Raw;

        bool Empty() const;
    };

    // Writes the images of Scene's Look under Dir, named after Map, frees their pixels and names their files
    void WriteLookImages(Look& L, const std::filesystem::path& Dir, const std::string& Map, std::map<std::string, size_t>& Counters);
}
