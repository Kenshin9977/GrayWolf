#include "stdafx.h"

#include "Games/IW/IwLayerStack.h"

#include "CoDAssets.h"
#include "CoDAssetType.h"
#include "GameReaders.h"
#include "Games/IW/IwBlendLayers.h"
#include "HalfFloats.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <regex>

namespace IwLayerStack
{
    const uint8_t* Rows::Find(uint32_t Semantic) const
    {
        for (size_t At = 0; At + Size <= Bytes.size(); At += Size)
            if (Word(Bytes.data() + At) == Semantic) return Bytes.data() + At + 4;
        return nullptr;
    }
    bool Rows::Floats(uint32_t Semantic, float Out[4]) const
    {
        const uint8_t* P = Find(Semantic);
        if (P != nullptr) std::memcpy(Out, P, 16);
        return P != nullptr;
    }
    Rows Rows::Of(const Materials::Source& M)
    {
        return M.Constants.empty() ? Rows{} : Rows{ std::span<const uint8_t>(M.Constants[0]) };
    }
    Rows Rows::Of(const XMaterial_t& M)
    {
        return M.Constants.empty() ? Rows{} : Rows{ std::span<const uint8_t>(M.Constants[0]) };
    }
    float Half(const uint8_t* At)
    {
        uint16_t H;
        std::memcpy(&H, At, 2);
        return HalfFloats::ToFloat(H);
    }
    uint32_t Word(const uint8_t* At)
    {
        uint32_t V;
        std::memcpy(&V, At, 4);
        return V;
    }

    void Placed(const uint8_t* Halves, Materials::StackLayer& L)
    {
        float H[6];
        for (int I = 0; I < 6; I++) H[I] = Half(Halves + I * 2);
        const float UV[6] = { H[0] * H[2], H[1] * H[3], H[4], -H[1] * H[2], H[0] * H[3], H[5] };
        for (int I = 0; I < 6; I++) L.UV[I] = UV[I] + 0.0f;   // (no -0)
    }

    Techset Named(const std::string& Name)
    {
        static const std::regex Shape("^,?~?([a-z0-9]*)/?([a-z]+_[0-9]+_[a-z0-9]+)_(rpl|alt|bad|bar|[a-z]{3})_([a-z0-9]+)_(.*)");
        Techset T;
        if (std::smatch M; std::regex_match(Name, M, Shape)) T.Folder = M[1], T.Family = M[2], T.State = M[3], T.Target = M[4];
        else return T;
        for (size_t At = Name.find("_" + T.State + "_" + T.Target + "_") + T.State.size() + T.Target.size() + 3; At < Name.size();)
        {
            const size_t End = (std::min)(Name.find('_', At), Name.size());
            uint64_t V = 0;
            std::from_chars(Name.data() + At, Name.data() + End, V, 16);
            T.Words.push_back(V), At = End + 1;
        }
        return T;
    }

    namespace
    {
        std::string Stem(const Materials::Source::Image& I) { return std::filesystem::path(I.Path).stem().string(); }
    }

    Materials::StackMap Real(const Materials::Source::Image* I, int Channel, float* Value)
    {
        if (I == nullptr || I->Path.empty()) return {};
        const std::string S = Stem(*I);
        if (S.empty() || S[0] != '$') return { I->Path, Channel };
        if (Value != nullptr) *Value = S.rfind("$black", 0) == 0 ? 0.0f : 1.0f;
        return {};
    }

    bool Describe(const Materials::Source& M, Materials::Description& D, const Table& T, Weights By, bool VertexColor)
    {
        const Rows C = Rows::Of(M);
        const bool Composite = By == Weights::Layers;
        const bool OwnUvs = IwBlendLayers::Count(M.Name) > 1;
        const Techset Set = T.SecondUvBit != 0 && !OwnUvs ? Named(M.Techset) : Techset{};
        const auto Mask = T.Mask != 0 ? Real(M.BySemantic(T.Mask), 0) : Materials::StackMap{};
        Materials::LayerStack S;
        bool Second[8] = {};
        for (uint32_t K = 0; K < T.MaxLayers; K++)
        {
            Materials::StackLayer L;
            Table::Used U;
            const uint32_t At = K * T.Stride;
            const auto* Color = M.BySemantic(T.Color + At);
            if (!T.Read(C, K, L, U) || (K > 0 && Color == nullptr && M.BySemantic(T.Nog + At) == nullptr)) break;
            if (!U.Color) Color = nullptr;
            L.Albedo = Real(Color, 0, &L.Value);
            if (U.Nog) L.Nog = Real(M.BySemantic(T.Nog + At), 0);
            Second[K & 7] = U.SecondUv;
            if (OwnUvs || T.OwnUvs) L.UVSet = (int)K;
            else if (const size_t W = T.LayerWord + (size_t)K * T.LayerStep; Set.SecondUVs() && W < Set.Words.size() && (Set.Words[W] & T.SecondUvBit) != 0) L.UVSet = 1;
            if (K == 0 && T.Waves != 0)
                for (uint32_t I = 0; I < 2; I++)
                    if (float W[4]; C.Floats(T.Waves + I, W)) std::copy_n(W, 2, L.Waves[I]);   // (then its drift)
            L.Weight = Composite ? (int)K : Materials::StackLayer::VertexAlpha;
            float Opaque = 1.0f, Shown = 1.0f, Painted = 1.0f;
            if (U.Opacity) L.Opacity = Real(M.BySemantic(T.Opacity + At), 0, &Opaque);
            if (U.Reveal) L.Reveal = Real(M.BySemantic(T.Reveal + At), T.RevealChannel, &Shown);
            if (U.PaintMask) L.PaintMask = Real(M.BySemantic(T.PaintMask + At), 0, &Painted);
            if (Painted == 0.0f) std::fill_n(L.Paint, 3, 1.0f);
            if (!U.Opacity || L.Opacity.Empty()) L.Step = -1.0f;
            if (K > 0 && !Mask.Empty() && K <= 3) L.Mask = { Mask.Path, (int)K - 1 };
            else if (K > 0 && T.OwnMask != 0 && U.OwnMask) L.Mask = Real(M.BySemantic(T.OwnMask + At), 0, &Shown);
            if (K > 0 && (Opaque == 0.0f || Shown == 0.0f)) continue;   // it covers nothing
            S.Layers.push_back(std::move(L));
        }
        if (S.Layers.empty()) return false;
        // a model's, some of its layers on the second set: the others on the first
        if (T.OwnUvs && !OwnUvs && std::ranges::find(Second, true) != std::end(Second))
            for (auto& L : S.Layers) L.UVSet = Second[L.UVSet & 7] ? 1 : 0;
        for (uint32_t K = 0; T.Sea != 0 && K < 3; K++)
        {
            float W[4], Turn[4];
            Materials::StackWave Wave;
            Wave.Image = Real(M.BySemantic(K < 2 ? T.SeaFirst : T.SeaSecond), 0);
            if (Wave.Image.Empty() || !C.Floats(T.Sea + K, W)) continue;
            Wave.Scale = W[0], Wave.Strength = K < 2 ? W[3] : W[2];
            if (K == 1 && C.Floats(T.Sea + 3, Turn)) std::copy_n(Turn, 2, Wave.Turn);
            S.Sea.push_back(std::move(Wave));
        }
        S.VertexColor = VertexColor;
        S.Covers = D.Alpha == Materials::AlphaMode::Cutout || D.Alpha == Materials::AlphaMode::Blend;
        D.Stack = std::move(S);
        return true;
    }

    void DescribePlain(Materials::Description& D)
    {
        const auto Paint = [](const Materials::StackLayer& L) {
            Materials::ColorTint T;
            if (L.Paint[0] == 1.0f && L.Paint[1] == 1.0f && L.Paint[2] == 1.0f) return T;
            std::copy_n(L.Paint, 3, T.Color);
            T.Whole = L.PaintMask.Empty();
            if (!T.Whole) T.Mask = { L.PaintMask.Path, L.PaintMask.Channel, false };
            return T;
        };
        if (D.Stack.Empty()) return;
        const auto& First = D.Stack.Layers[0];
        if (!D.Normal.Empty()) D.NormalStrength = First.NormalScale;
        if (D.Alpha != Materials::AlphaMode::Opaque && !First.Opacity.Empty()) D.AlphaMap.Image = { First.Opacity.Path, First.Opacity.Channel, false };
        if (D.Layers.empty()) D.Color = Paint(First);
        else
            for (auto& L : D.Layers)
                for (const auto& S : D.Stack.Layers)
                    if (S.UVSet == L.UVSet) L.Color = Paint(S);
    }

    void DescribeLight(const Materials::Source& M, Materials::Description& D, uint32_t Glow, uint32_t Through, uint32_t ThroughColor)
    {
        const Rows C = Rows::Of(M);
        float V[4];
        if (!D.Emissive.Empty() && C.Floats(Glow, V))
            if (const float Top = (std::max)({ V[0], V[1], V[2] }); Top > 0.0f)
            {
                D.EmissiveScale = Top;
                for (int I = 0; I < 3; I++) D.EmissiveColor[I] = V[I] / Top;
            }
        if (Through == 0 || !C.Floats(ThroughColor, V) || (V[0] <= 0.0f && V[1] <= 0.0f && V[2] <= 0.0f)) return;
        const auto Map = Real(M.BySemantic(Through), 0);
        if (Map.Empty()) return;
        D.Transmission.Image = { Map.Path, 0, false };
        D.Transmission.Srgb = true, D.Transmission.Power = 0.0f;
        std::copy_n(V, 3, D.Transmission.Color);
    }

    void ReadAsset(XMaterial_t& M, uint64_t Address, const AssetLayout& L, const ElsewhereFn& Elsewhere)
    {
        auto* Game = CoDAssets::GameInstance.get();
        const auto Unnamed = [](std::string S) { return !S.empty() && S[0] == ',' ? S.substr(1) : S; };
        IWMaterialBooks::Extra X;
        const std::string Name = Game->ReadNullTerminatedString(Game->Read<uint64_t>(Address));
        if (!Name.empty() && Name[0] == ',')
        {
            if (!Elsewhere || !Elsewhere(Name.substr(1), X)) return;
        }
        else
        {
            X.Surface = Game->Read<uint32_t>(Address + (uint64_t)L.Surface);
            X.SortKey = Game->Read<uint8_t>(Address + (uint64_t)L.SortKey);
            if (const auto T = Game->Read<uint64_t>(Address + (uint64_t)L.Techset))
                if (const auto N = Game->Read<uint64_t>(T)) X.Techset = Unnamed(Game->ReadNullTerminatedString(N));
            const size_t Count = Game->Read<uint8_t>(Address + (uint64_t)L.ConstantCount);
            if (const auto At = Game->Read<uint64_t>(Address + (uint64_t)L.Constants); At != 0 && Count != 0)
            {
                X.Constants.resize(Count * Rows::Size);
                if (Game->Read(X.Constants.data(), At, X.Constants.size()) != X.Constants.size()) X.Constants.clear();
            }
        }
        M.NoDraw = GameReaders::NoDrawFlags(X.Surface);
        M.SortKey = X.SortKey, M.TechsetName = std::move(X.Techset);
        if (!X.Constants.empty()) M.Constants.assign(1, std::move(X.Constants));
    }
}
