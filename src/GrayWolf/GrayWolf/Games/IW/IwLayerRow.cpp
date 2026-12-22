#include "stdafx.h"

#include "Games/IW/IwLayerRow.h"

#include "CoDAssetType.h"
#include "HalfFloats.h"

#include <cstring>

namespace IwLayerRow
{
    namespace
    {
        // an 11 11 10 float's three
        void Three(uint32_t V, float (&Out)[3])
        {
            Out[0] = HalfFloats::ToFloat((uint16_t)((V << 4) & 0x7ff0)), Out[1] = HalfFloats::ToFloat((uint16_t)((V >> 7) & 0x7ff0));
            Out[2] = HalfFloats::ToFloat((uint16_t)((V >> 22) << 5));
        }
        float Byte(const uint8_t* At) { return (float)*At / 255.0f; }
        // a constant's row, zeros when the material has none
        const uint8_t* RowOf(const IwLayerStack::Rows& C, const Places& P, uint32_t K, uint32_t R)
        {
            static const uint8_t None[16] = {};
            const uint8_t* At = C.Find(P.Row + K * P.RowLayer + R * P.RowNext);
            return At != nullptr ? At : None;
        }
    }

    bool Read(const Places& P, const IwLayerStack::Rows& C, uint32_t K, Materials::StackLayer& L, IwLayerStack::Table::Used& U)
    {
        using Layer = Materials::StackLayer;
        const uint8_t* Place = C.Find(P.Row + K * P.RowLayer);
        if (Place == nullptr) return false;
        const uint32_t F = IwLayerStack::Word(Place), More = IwLayerStack::Word(Place + 4);
        if (F == 0) return false;
        const Bits& B = P.Flags;
        const uint8_t *Ranges = RowOf(C, P, K, 1), *Paint = RowOf(C, P, K, 3), *Curve = RowOf(C, P, K, 4);

        // the UVs
        float S[3];
        if (P.HalfScale)
            S[0] = IwLayerStack::Half(Place + 8), S[1] = IwLayerStack::Half(Place + 10), S[2] = IwLayerStack::Half(RowOf(C, P, K, 9) + 2);
        else Three(IwLayerStack::Word(Place + 8), S);
        if ((More & B.NoScale) != 0) S[0] = S[1] = 1.0f;
        const float X = IwLayerStack::Half(Curve + 12), Y = IwLayerStack::Half(Curve + 14);
        const float A = S[0] * X, E = S[1] * Y, Ao = S[0] * 0.5f * (1 - X), Eo = S[1] * 0.5f * (1 - Y);
        const float Cos = std::cos(S[2]), Sin = std::sin(S[2]);
        const float UV[6] = { Cos * A, -Sin * E, Cos * Ao - Sin * Eo + IwLayerStack::Half(Place + 12),
                              Sin * A, Cos * E,  Sin * Ao + Cos * Eo + IwLayerStack::Half(Place + 14) };
        // a flipbook's first picture
        const float Columns = (float)std::max<int>(Ranges[2], 1), Lines = (float)std::max<int>(Ranges[3], 1);
        for (int I = 0; I < 6; I++) L.UV[I] = UV[I] / (I < 3 ? Columns : Lines) + 0.0f;

        L.Reflect[0] = Byte(Ranges), L.Reflect[1] = Byte(Ranges + 1);
        L.Gloss[0] = Byte(Ranges + 4), L.Gloss[1] = Byte(Ranges + 5), L.NormalScale = Byte(Ranges + 6);
        float Reveal[3];
        Three(IwLayerStack::Word(Ranges + 12), Reveal);
        L.Soft = Reveal[0], L.Ramp = Reveal[1], L.Plain = (More & B.RevealPlain) != 0;

        // the paint: the bytes squared, but the curve's as they are
        for (int I = 0; I < 3; I++) L.Paint[I] = Byte(Paint + I) * ((F & B.Curve) != 0 ? 1.0f : Byte(Paint + I));
        if ((F & B.Curve) != 0)
        {
            L.Painted = Layer::PaintMode::Curve;
            for (int I = 0; I < 3; I++) L.Pivot[I] = Byte(Paint + 4 + I), L.Contrast[I] = IwLayerStack::Half(Paint + 8 + 2 * I);
        }
        else if ((F & B.Overlay) != 0) L.Painted = Layer::PaintMode::Overlay;
        if ((F & B.GlossCurve) != 0)
            for (int I = 0; I < 3; I++) L.GlossCurve[I] = IwLayerStack::Half(Curve + 2 * I);

        U.Opacity = (F & B.Opacity) != 0, U.Reveal = (F & B.Reveal) != 0, U.PaintMask = (F & B.PaintMask) != 0, U.OwnMask = true;
        U.SecondUv = (F & B.SecondUv) != 0;
        U.Color = (F & B.Color) != 0, U.Nog = (F & B.Nog) != 0;
        if (U.Opacity && (F & B.Step) != 0) L.Step = 128.0f / 255.0f;
        L.Normal = (F & B.Normal) != 0, L.Occlusion = (F & B.Occlusion) != 0, L.Glossy = (F & B.Gloss) != 0;
        L.Over = (Layer::Color)(F & 3);
        if (!U.Color && K > 0) L.Over = Layer::Color::None;
        const uint32_t Bump = (F >> 2) & 3;
        L.Bumps = Bump == 0 ? Layer::Bump::Replace : Bump == 3 ? Layer::Bump::None : Layer::Bump::Add;
        L.Darker = Bump == 1 || Bump == 2, L.Rougher = Bump == 1;
        const uint32_t Channel = B.ChannelShift != 0 ? (F >> B.ChannelShift) & 7 : 4;
        L.Weight = Channel < 4 ? (int)Channel : (int)K;
        return true;
    }

    void Weigh(XMaterial_t& M, const Places& P)
    {
        const auto C = IwLayerStack::Rows::Of(M);
        const uint8_t* Second = C.Find(P.Row + P.RowLayer);
        if ((Second != nullptr && IwLayerStack::Word(Second) != 0) || (M.SortKey > 2 && C.Find(P.Row) != nullptr)) M.Vertices = XMaterial_t::VertexUse::Weights;
        for (uint32_t K = 0; K < 4; K++)
            if (const uint8_t* At = C.Find(P.Row + K * P.RowLayer); At != nullptr && (IwLayerStack::Word(At) & P.Flags.SecondUv) != 0) M.ReadsSecondUVs = true;
    }

    void Describe(const Materials::Source& M, Materials::Description& D, const IwLayerStack::Table& T, const Places& P)
    {
        // (a composite's vertices always hold its layers' weights; a model's are read so by the same shaders)
        if (!IwLayerStack::Describe(M, D, T, IwLayerStack::Weights::Layers, false)) return;
        const auto C = IwLayerStack::Rows::Of(M);
        const Materials::StackLayer& First = D.Stack.Layers.front();
        // a blended surface without an opacity is a pane: it shows what lies behind it through its reflection
        D.Stack.Glass = D.Alpha == Materials::AlphaMode::Blend && M.SortKey >= 21 && First.Opacity.Empty();
        if (D.Alpha == Materials::AlphaMode::Blend) D.Decal = IwLayerStack::DecalKey(M.SortKey);
        IwLayerStack::DescribePlain(D);
        if (!D.Roughness.Empty() && D.Roughness.Invert) Materials::GlossSpan(First.Gloss[0], First.Gloss[1], D.RoughnessRange);
        if (!D.Metalness.Empty() && D.MetalEnc == Materials::Description::MetalEncoding::ReflectanceLinear)
            std::copy_n(First.Reflect, 2, D.ReflectanceRange);
        for (Materials::Layer& L : D.Layers)
            for (const Materials::StackLayer& S : D.Stack.Layers)
                if (S.UVSet == L.UVSet && !L.Roughness.Empty() && L.Roughness.Invert) Materials::GlossSpan(S.Gloss[0], S.Gloss[1], L.RoughnessRange);
        // the emission's colour; none where the flags draw none
        const uint32_t F = IwLayerStack::Word(RowOf(C, P, 0, 0));
        if (!D.Emissive.Empty() && (F & P.Flags.Emissive) == 0) D.Emissive = {};
        float Glow[3];
        Three(IwLayerStack::Word(RowOf(C, P, 0, 2) + 4), Glow);
        if (const float Top = std::max({ Glow[0], Glow[1], Glow[2] }); !D.Emissive.Empty() && Top > 0.0f)
        {
            D.EmissiveScale = Top, D.EmissiveRelative = (F & P.Flags.Exposed) != 0;
            for (int I = 0; I < 3; I++) D.EmissiveColor[I] = Glow[I] / Top;
        }
        else D.Emissive = {};
        // the light let through: the map times twice a byte, times the albedo's hue when the material says so
        float Through = 2.0f * Byte(RowOf(C, P, 0, 1) + 10), White = 0.0f;
        const auto* Leaf = M.BySemantic(P.ThroughImage);
        if ((F & P.Flags.Through) == 0 || Through <= 0.0f || Leaf == nullptr || D.Stack.Glass) return;
        const auto Map = IwLayerStack::Real(Leaf, 0, &White);
        if (Map.Empty() && White <= 0.0f) return;   // ("$white": the same everywhere)
        const uint8_t* Own = C.Find(P.Own);
        D.Transmission.Srgb = (F & P.Flags.ThroughColor) != 0;
        if (Map.Empty()) D.Transmission.Whole = true, D.Transmission.Srgb = false;
        else D.Transmission.Image = { Map.Path, D.Transmission.Srgb ? 0 : 1, false };
        D.Transmission.Power = 0.0f, D.Transmission.Hue = Own != nullptr && (IwLayerStack::Word(Own + 4 * P.OwnWord) & P.HueBit) != 0;
        std::fill_n(D.Transmission.Color, 3, Through);
    }
}
