#pragma once

#include "Games/IW/IWMaterialBooks.h"
#include "LayerStack.h"
#include "MaterialDescription.h"

#include <cstdint>
#include <functional>
#include <span>

struct XMaterial_t;

// The layer record of the modern Infinity Ward materials (Modern Warfare 2019 to Modern Warfare 4), read in their
// lit pixel shaders: each layer's flags, UV transform, texture ranges, paint and reveal lie in the material's
// constants, at places of each title's own (Table). The layers as Materials::LayerStack.
namespace IwLayerStack
{
    // A material's constants as XMaterial_t::Constants[0] keeps them: {u32 semantic, 16 bytes} rows
    struct Rows
    {
        std::span<const uint8_t> Bytes;
        static constexpr size_t Size = 20;
        const uint8_t* Find(uint32_t Semantic) const;   // its 16 bytes; null: none
        bool Floats(uint32_t Semantic, float Out[4]) const;
        static Rows Of(const Materials::Source& M);
        static Rows Of(const XMaterial_t& M);
    };
    float Half(const uint8_t* At);
    uint32_t Word(const uint8_t* At);
    // L's UVs from six halves (cos, sin, scale x y, offset x y): scaled, turned, then moved
    void Placed(const uint8_t* Halves, Materials::StackLayer& L);

    // Where a title keeps layer k: its images' slots (the first layer's; k Stride added) and its record's reader
    struct Table
    {
        uint32_t Color, Nog, Opacity, Reveal, PaintMask;
        int RevealChannel = 0;      // (Modern Warfare 2019: the opacity image's green)
        uint32_t Mask = 0;          // the upper layers' covers in one image, layer 1 its red (0: none)
        uint32_t OwnMask = 0;       // a layer's own, its red (0: none)
        uint32_t Waves = 0;         // a water's two waves, constants {strength, scale, drift x y} (0: none)
        uint32_t MaxLayers = 8, Stride = 1;
        bool OwnUvs = false;        // layer k drawn on UV set k whatever the material's name (a mesh without it: its first), unless Used says which lie on the second
        // a sea's generated waves: constants Sea (its first atlas, strength w), + 1 (the same again, turned by + 3's xy),
        // + 2 (the second, strength z), each {scale, frames a second, ...}; the atlases' slots (0: none)
        uint32_t Sea = 0, SeaFirst = 0, SeaSecond = 0;
        // the technique set's name: layer k's word is its end's field LayerWord + k LayerStep, its bit SecondUvBit says the
        // second UV set (0: no such name)
        uint32_t LayerWord = 0, LayerStep = 0, SecondUvBit = 0;
        // the layer's flags as Used, its transform, ranges, paint, reveal and modes into L; false: no layer k
        struct Used { bool Opacity = false, Reveal = false, PaintMask = false, OwnMask = false, Color = true, Nog = true, SecondUv = false; };
        bool (*Read)(const Rows& C, uint32_t K, Materials::StackLayer& L, Used& U) = nullptr;
    };

    // What the technique set's name says ("tmco/lit_3_lit_alt_ta1_...", Modern Warfare 2019 and Vanguard, their
    // names in clear)
    struct Techset
    {
        // "tmco"; "lit_3_lit"; "rpl" opaque, "alt" tested against its alpha, "bad" blended, "bar" glass; "ta1", "tca"
        std::string Folder, Family, State, Target;
        bool Lit() const { return Family == "lit_3_lit"; }
        // a model whose mesh holds a second UV set ("tm2o"), and the layers its record's word (Layer) lays on it
        bool SecondUVs() const { return Folder.find("m2") != std::string::npos; }
        std::vector<uint64_t> Words;   // the hexadecimal fields of the name's end, the numbers between them as they are
    };
    Techset Named(const std::string& Name);

    // How the vertices weigh the layers after the first: by a composite's layer weights, layer k their component k
    // (white where the mesh has none), or all by the colour's alpha
    enum class Weights { Layers, Alpha };
    // D's stack, from its material's images and constants: false when it has no record
    bool Describe(const Materials::Source& M, Materials::Description& D, const Table& T, Weights By, bool VertexColor);
    // ... and the first layer's paint, normal strength and opacity, a composite's layers' paints, for the readers of the
    // description's other fields
    void DescribePlain(Materials::Description& D);
    // An image's file and channel for the stack; empty, and Value its one value, when it is a placeholder
    Materials::StackMap Real(const Materials::Source::Image* I, int Channel, float* Value = nullptr);
    // The light a surface emits and lets through (Modern Warfare 2019, Vanguard): D's Emissive times the constant Glow (its
    // brightest channel the scale, in the map's unit of light), and the image at slot Through times the constant
    // ThroughColor, not times the albedo (0: none)
    void DescribeLight(const Materials::Source& M, Materials::Description& D, uint32_t Glow, uint32_t Through, uint32_t ThroughColor);
    // a surface laid on others: the game's sort keys between the opaque ones (2, the sky's 3) and the blended (21 on)
    inline bool DecalKey(int SortKey) { return SortKey >= 4 && SortKey <= 20; }

    // ---- the material asset

    // where a title's material keeps its surface flags (u32, GameReaders::NoDrawFlags), its sort key (u8), its
    // technique set (its name first) and its constants {u32 semantic, float4} (their count a u8)
    struct AssetLayout
    {
        int64_t Surface = 0xc, SortKey = 0x19, ConstantCount = 0x1d, Techset = 0, Constants = 0;
    };
    using ElsewhereFn = std::function<bool(const std::string& Name, IWMaterialBooks::Extra& Out)>;
    // M's flags, sort key, technique set and constants from the material at Address, a name-only header's (",name")
    // from the zone defining it (Elsewhere)
    void ReadAsset(XMaterial_t& M, uint64_t Address, const AssetLayout& L, const ElsewhereFn& Elsewhere);
}
