#pragma once

// The packed maps of an export split into standard files beside them (the split_maps setting):
// for every image a <model>.materials.json reads in more than one role (a "nog": gloss, normal,
// occlusion; a specular map with its gloss in alpha; a colour with its metalness in alpha), or as
// an "ag", "oct" or "slope" normal, or one without its z (NoZ), one file per role in the layout other tools read: <stem>_normal
// (the unit x, y, z), <stem>_roughness (a gloss inverted, through the game's curve when known),
// <stem>_ao, <stem>_metalness, <stem>_specular (rgb, sRGB),
// <stem>_albedo (rgb), <stem>_thickness, <stem>_opacity. Only the descriptions are read, so a
// game supports it through its material adapter; the sidecars keep describing the files as stored.

#include "MaterialDescription.h"

#include <string>
#include <vector>

namespace DiskGame { struct Context; struct Totals; }

namespace MaterialSplit
{
    // One file a split writes: Suffix after the source's stem, what it takes of the source
    struct Output
    {
        enum class Op { Normal, Grey, Rgb };
        std::string Suffix;            // "_roughness"
        Op What = Op::Grey;
        int Channel = 0;               // Grey: the source's channel
        bool Invert = false;           // Grey: 255 - value (a gloss as a roughness)
        Materials::NormalEncoding Enc = Materials::NormalEncoding::XY;   // Normal: where x is
        NormalSlope::Params Slope = NormalSlope::IwDxt5nm;                 // Normal, Enc Slope: its channels, scale, bias
        float Gamma = 0.0f;            // Rgb: a gamma 2.0 map (> 0) written as sRGB, srgb(v^2)
        float GlossRange[2] = { -1.0f, -1.0f };   // Grey roughness: through Materials::RoughnessFromSample
        float RoughnessRange[2] = { -1.0f, -1.0f };   // or over this, linearly (Description::RoughnessRange)
        float GlossBias = 2.0f;
        bool GlossSqrt = false;
        Materials::Description::MetalEncoding Metal = Materials::Description::MetalEncoding::Linear;   // Grey: a metalness decoded
        float ReflectanceRange[2] = { 1.0f, 0.0f };   // Description::ReflectanceRange
        bool operator<(const Output& O) const { return Suffix < O.Suffix; }
    };

    // A normal map of two channels written as DDS: its file holds no z (as stored, blue is other data)
    bool NoZ(const Materials::Description& D);

    // What the split of one material's images writes, by image path (as the description gives it):
    // the packed ones only. Materials of one sidecar: an image packed in one is split for all.
    std::vector<std::pair<std::string, std::vector<Output>>> Plan(const std::vector<Materials::Description>& Materials);

    // The split files' extension: .tga when the images are TGA, else .png
    std::string Extension();

    // The packed images of the run split (kept when newer than their source): split_maps=on, every
    // sidecar under its output folder; auto, its models' (and its maps') written in Cast. A colour a
    // .cast names the _metalness of, though its format holds no alpha: a 4x4 black one.
    // Counters: split_maps_images, split_maps_files, split_maps_unread.
    void WriteForRun(const DiskGame::Context& C, DiskGame::Totals& T);
}
