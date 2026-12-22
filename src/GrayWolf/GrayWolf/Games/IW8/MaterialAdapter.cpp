#include "stdafx.h"

#include "Games/IW/IwBlendLayers.h"
#include "Games/IW/IwLayerStack.h"
#include "Games/IW/IwMaterialAlpha.h"
#include "MaterialDescription.h"

// Modern Warfare (2019) materials: a slot's semantic is a u32 (docs/games/IW8.md, the material
// books). 0 the colour ("_c&_s": the specular packed in its alpha, not an opacity), 9 the
// "_n&_g" / "_n&_o&_g" map packed as MWIII's "nog" (gloss r, the normal octahedral in g and a, occlusion b:
// "oct"), 0x12 the emissive ("_e"). Measured 2026-11-12 over mp_shipment's props and characters
// (493 materials) and mp_av_acog_00 (90): 0 and 9 in every one. Each has eight layers; the other slots of a
// layer: 0x1b its opacity (red) and reveal (green), 0x3b its paint's mask, 0x7a its own cover, 0x7e the upper
// layers' covers; 0x44 the light it lets through. Left out: thermal 0x2d, camo 0x80. Without these: the names and hints.
namespace
{
    constexpr uint32_t Color = 0, Nog = 9, Emissive = 0x12;

    // Layer K's record, as the lit pixel shaders read it (26f08d9cdcb4 of twc4/lit_3_lit_rpl, its material's
    // cbuffer): constant K the flags u32 0 and the UVs' halves (cos, sin, scale, offset) 4; 9 + K the paint's bytes 0-2,
    // the reveal's softness byte 3; 0x36 + K the ranges' bytes, x (b + 1) + b, over 256
    bool ReadLayer(const IwLayerStack::Rows& C, uint32_t K, Materials::StackLayer& L, IwLayerStack::Table::Used& U)
    {
        const uint8_t* Place = C.Find(K);
        if (Place == nullptr) return false;
        const uint32_t F = IwLayerStack::Word(Place);
        IwLayerStack::Placed(Place + 4, L);
        L.Normal = F & 1, L.Occlusion = F & 2, L.Glossy = F & 4;
        U.Opacity = F & 8, U.Reveal = F & 0x10, U.OwnMask = F & 0x20, U.PaintMask = F & 0x40;
        L.Over = (Materials::StackLayer::Color)(F >> 7 & 3);
        L.Bumps = (F >> 9 & 3) == 0 ? Materials::StackLayer::Bump::Replace : (F >> 9 & 3) == 2 ? Materials::StackLayer::Bump::None : Materials::StackLayer::Bump::Add;
        L.Ramp = 0.5f;
        if (const uint8_t* P = C.Find(9 + K))
        {
            for (int I = 0; I < 3; I++) L.Paint[I] = (float)P[I] / 255.0f;
            L.Soft = (float)P[3] / 255.0f;
        }
        if (const uint8_t* P = C.Find(0x36 + K))
        {
            L.Reflect[0] = (float)(P[0] + 1) / 256.0f, L.Reflect[1] = (float)P[1] / 256.0f;
            L.Gloss[0] = (float)(P[4] + 1) / 256.0f, L.Gloss[1] = (float)P[5] / 256.0f;
            L.NormalScale = (float)(P[6] + 1) / 256.0f;
        }
        return true;
    }
    constexpr IwLayerStack::Table Stack{ .Color = Color, .Nog = Nog, .Opacity = 0x1b, .Reveal = 0x1b, .PaintMask = 0x3b, .RevealChannel = 1,
                                         // (the name's words: "..._0_2_1_0_0_13810015b_0_0_1_0_0_0_0_3818015f_...", 291b8afb89de)
                                         .Mask = 0x7e, .OwnMask = 0x7a, .Waves = 0x72, .Sea = 0x53, .SeaFirst = 0x8a, .SeaSecond = 0x8c, .LayerWord = 7, .LayerStep = 8, .SecondUvBit = 0x80000, .Read = &ReadLayer };

    using Materials::Role;
    class ModernWarfare2019Materials final : public Materials::SemanticAdapter
    {
    public:
        ModernWarfare2019Materials()
            : SemanticAdapter("mw2019", {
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
            if (!BySemantic) return;
            if (!D.Normal.Empty()) D.NormalEnc = Materials::NormalEncoding::Oct;
            if (D.Emissive.Path.find('$') != std::string::npos) D.Emissive = {};   // "$black": none
            // the nog's gloss as its lit shaders read it (Infinite Warfare's curve): g = 1 - sqrt(1 - R),
            // GGX alpha^2 = 2 / (exp2(20 g) + 2) (131 of the 132 exp2(20 x) of the carved DXBC)
            if (!D.Roughness.Empty() && D.Roughness.Invert)
                D.GlossRange[0] = 0.0f, D.GlossRange[1] = 20.0f, D.GlossSqrt = true;
            // the colour's alpha is the packed specular (cloth 1-30/255, brass 190): never a cutout. The technique
            // set says how it is drawn: "alt" discards in its depth pass where its opacity is not over 128 / 255,
            // "bad" and "bar" blend by it
            const auto Set = IwLayerStack::Named(M.Techset);
            D.Alpha = Set.State == "alt" && Set.Lit() ? Materials::AlphaMode::Cutout
                    : (Set.State == "bad" || Set.State == "bar") && Set.Lit() ? Materials::AlphaMode::Blend : Materials::AlphaMode::Opaque;
            D.AlphaCutoff = D.Alpha == Materials::AlphaMode::Cutout ? 128.0f / 255.0f : D.AlphaCutoff;
            if (Set.Lit() && Set.State != "rpl") D.Decal = IwLayerStack::DecalKey(M.SortKey);
            IwMaterialAlpha::ColourReflectance(D);
            // a map's composite: its layers' colour k and nog 9 + k (Games/IW/IwBlendLayers.h)
            const bool Composite = IwBlendLayers::Count(M.Name) > 1;
            IwBlendLayers::Describe(M, D, [&](uint32_t K, bool N) { return M.BySemantic((N ? Nog : Color) + K); });
            // its layers whole: a composite's by its vertices' weights, any other's by their colour's alpha, the colour times
            // their colour (white where the mesh holds none, as the sets without vertex colours read it)
            if (Set.Lit() && IwLayerStack::Describe(M, D, Stack, Composite ? IwLayerStack::Weights::Layers : IwLayerStack::Weights::Alpha, !Composite))
            {
                // (a blended set with a transmission map is a pane too: it lets 1 - F of the frame through)
                D.Stack.Glass = Set.State == "bar" || (Set.State == "bad" && M.BySemantic(0x44) != nullptr);
                IwLayerStack::DescribePlain(D);
                // a pane's own (0x44) colours the light that comes through it: left out
                IwLayerStack::DescribeLight(M, D, 0x24, D.Stack.Glass ? 0 : 0x44, 0x12);
            }
        }
    };
    const ModernWarfare2019Materials Adapter;
    const Materials::AdapterRegistration Registered("IW8", Adapter);
}
