#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwLayerStack.h"
#include "MaterialDescription.h"

#include <filesystem>

// Vanguard materials: a slot's semantic is a u32, eight layers per map (README.md beside this file):
// 0-7 colour, 8-15 "nog", 16-23 emissive, 24-31 opacity, 32-39 reveal. Read off global_stream_mp's
// books 2026-11-20: a weapon's slot 0 is its "_c&_s" (the specular packed in the colour's alpha, not
// an opacity), 8 its "_n&_u&_g", 0x19 "loot_opacity_0_a", 1-2 / 9-10 / 0x19-0x1a the loot layers'.
// The first layer described: the colour, the nog as Modern Warfare 2019's (gloss r, the normal
// octahedral in g and a, occlusion b: "oct"), the emissive, the opacity map as the technique set's name says;
// then every layer (the record below; 79 on a layer's paint mask, 159 the upper layers' covers). Without these
// slots: the names and the readers' hints.
namespace
{
    constexpr uint32_t Color = 0, Nog = 8, Emissive = 16, OpacityMap = 24;

    // an engine placeholder ("$white", "$black"): none
    bool Placeholder(const std::string& Path)
    {
        const std::string Stem = std::filesystem::path(Path).stem().string();
        return !Stem.empty() && Stem[0] == '$';
    }

    // Layer K's record, as the lit pixel shaders read it (f806addf2f16 of twc/lit_3_lit_rpl): constant K the flags u32 0 and
    // the UVs' halves (cos, sin, scale, offset) 4; 8 + K the paint's bytes 0-2, the reveal's softness and power,
    // halves 0xc, 0xe; 48 + K the ranges' bytes, x b + b, over 255
    bool ReadLayer(const IwLayerStack::Rows& C, uint32_t K, Materials::StackLayer& L, IwLayerStack::Table::Used& U)
    {
        const uint8_t* Place = C.Find(K);
        if (Place == nullptr) return false;
        const uint32_t F = IwLayerStack::Word(Place);
        IwLayerStack::Placed(Place + 4, L);
        L.Normal = F & 4, L.Occlusion = F & 8, L.Glossy = F & 0x10;
        U.Opacity = F & 0x20, U.Reveal = F & 0x40, U.PaintMask = F & 0x100;
        if (F & 0x80) L.Step = 128.0f / 255.0f;
        L.Over = (Materials::StackLayer::Color)(F >> 9 & 3);
        const uint32_t Bump = F >> 11 & 3;   // 1 and 2 on top, the smaller occlusion of the two
        L.Bumps = Bump == 0 ? Materials::StackLayer::Bump::Replace : Bump == 3 ? Materials::StackLayer::Bump::None : Materials::StackLayer::Bump::Add;
        L.Darker = Bump == 1 || Bump == 2, L.Rougher = Bump == 1;
        if (const uint8_t* P = C.Find(8 + K))
        {
            for (int I = 0; I < 3; I++) L.Paint[I] = (float)P[I] / 255.0f;
            L.Soft = IwLayerStack::Half(P + 12), L.Ramp = IwLayerStack::Half(P + 14);
        }
        if (const uint8_t* P = C.Find(48 + K))
        {
            L.Reflect[0] = (float)P[0] / 255.0f, L.Reflect[1] = (float)P[1] / 255.0f;
            L.Gloss[0] = (float)P[4] / 255.0f, L.Gloss[1] = (float)P[5] / 255.0f;
            L.NormalScale = (float)P[6] / 255.0f;
        }
        return true;
    }
    constexpr IwLayerStack::Table Stack{ .Color = Color, .Nog = Nog, .Opacity = OpacityMap, .Reveal = 32, .PaintMask = 79, .Mask = 159, .Sea = 96, .SeaFirst = 164, .SeaSecond = 166,
                                         .LayerWord = 6, .LayerStep = 7, .SecondUvBit = 0x100000, .Read = &ReadLayer };

    using Materials::Role;
    class VanguardMaterials final : public Materials::SemanticAdapter
    {
    public:
        VanguardMaterials()
            : SemanticAdapter("vanguard", {
                  { Color, Role::Albedo },
                  { Nog, Role::Normal },
                  { Nog, Role::Gloss, 0 },
                  { Nog, Role::Occlusion, 2 },
                  { Emissive, Role::Emissive },
              }, Unmatched::Names) {}
    protected:
        // the colour's semantic is 0, also the one an image without a semantic has: a material
        // whose images all have 0 is read by its names
        std::vector<Materials::SemanticRole> TableFor(const Materials::Source& M) const override
        {
            for (const auto& I : M.Images)
                if (I.Semantic != 0) return SemanticAdapter::TableFor(M);
            return {};
        }
        void Refine(const Materials::Source& M, Materials::Description& D, bool BySemantic) const override
        {
            if (!D.Normal.Empty()) D.NormalEnc = Materials::NormalEncoding::Oct;
            if (!BySemantic) return;
            if (!D.Emissive.Empty() && Placeholder(D.Emissive.Path)) D.Emissive = {};
            // how it is drawn: the technique set's name ("alt" discards where its opacity is under the frame's dither,
            // so that a decal's fades, "bad" and "bar" blend by it, "rpl" reads none), else its opacity map
            const auto Set = IwLayerStack::Named(M.Techset);
            const auto* Op = M.BySemantic(OpacityMap);
            if (Set.Lit() ? Set.State != "rpl" : Op && !Placeholder(Op->Path))
            {
                const bool Fades = Set.State == "bad" || Set.State == "bar" || (Set.State == "alt" && (Set.Target == "tca" || IwLayerStack::DecalKey(M.SortKey)));
                if (Op && !Placeholder(Op->Path)) D.AlphaMap.Image = { Op->Path, 0, false };
                D.Alpha = Fades ? Materials::AlphaMode::Blend : Materials::AlphaMode::Cutout;
                D.Decal = Set.Lit() && IwLayerStack::DecalKey(M.SortKey);
            }
            else
                D.Alpha = Materials::AlphaMode::Opaque;
            // a map's composite: its layers' colour k and nog 8 + k (Games/IW/IwBlendLayers.h)
            IwBlendLayers::Describe(M, D, [&](uint32_t K, bool N) { return M.BySemantic((N ? Nog : Color) + K); });
            // its layers whole, by its vertices' weights (white where the mesh holds none)
            if (Set.Lit() && IwLayerStack::Describe(M, D, Stack, IwLayerStack::Weights::Layers, false))
            {
                D.Stack.Glass = Set.State == "bar";
                // a model's ("tmco/...", every "m" folder) vertex shader hands its colour on as (a, r, g, b), a world's as it is:
                // layer 1's weight its red, 2's its green, 3's its blue, the first's its alpha (read in the lit sets of
                // techsets_sp_rus_summer: mco, tmco, tm2co, m2co; tm/s4_rus_vista_bldg_station_01)
                if (Set.Folder.find('m') != std::string::npos && Set.Folder.find('c') != std::string::npos)
                    for (auto& L : D.Stack.Layers)
                        if (L.Weight >= 0 && L.Weight < 4) L.Weight = (L.Weight + 3) & 3;
                IwLayerStack::DescribePlain(D);
                IwLayerStack::DescribeLight(M, D, 32, 0, 0);
            }
        }
    };
    const VanguardMaterials Adapter;
    const Materials::AdapterRegistration Registered("S4", Adapter);
}
