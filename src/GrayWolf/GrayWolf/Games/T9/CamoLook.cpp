#include "stdafx.h"

#include "Games/T9/CamoLook.h"
#include "CoDAssetType.h"
#include "ExportWriters.h"
#include "LiveExport.h"
#include "Games/Treyarch/TreyarchCamos.h"
#include "Games/Treyarch/TreyarchMaterials.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

// Black Ops Cold War's camos as the game's pixel shaders draw them. What each constant does is read off the
// shaders' code (their names are in it), the UV motion checked by value on every camo material. Not in it, and
// taken for granted here:
//  - the time constant (PerSceneConsts.gameTime.w) counts seconds;
//  - the 2x3 matrix an instance lays the second UV set with (its rows at 224 and 240) is the record's scale,
//    turn and move, its blends (192.x, .y) the record's, and 192.z (the base's colour mixed in) the zero every
//    record holds at 0x24;
//  - the mask's weights (208) are its red, the weapons' masks being grey;
//  - renderTargetSize.zw, what a distortion is scaled by, is one over a 1920 x 1080 screen;
//  - the light's least exposure, relHDRExposure.x (LeastLit): the shaders take it as the floor of the lit
//    surface's luminance and multiply what they give by .y. Black Ops 3's exe fills that constant with a scale
//    and one over it, so the floor is 1 in the light as shown; not traced in this game's exe.
namespace ColdWarCamos
{
namespace
{
    using Materials::CamoMaterial;
    using Materials::Map;
    using Materials::UvMotion;
    using Look = Materials::Source;

    struct Row
    {
        uint64_t Techset;
        const char* Text;
    };
    const Row Rows[] = {
#include "CamoShaders.inc"
    };

    constexpr uint32_t TintMask = 0x199A03D3, FlickerMap = 0x53A3FCE2, WobbleMap = 0x9783E4CD;
    constexpr uint32_t LightMap[3] = { 0xC089AC16, 0xC089AC15, 0xC089AC14 };
    constexpr uint32_t OwnMask = 1;   // a record's own mask, put among its camo material's images (no semantic of the game's)
    constexpr float LeastLit = 1.0f;
    constexpr float PerPixel[2] = { 1.0f / 1920.0f, 1.0f / 1080.0f };

    // a technique set's row: its words, what is not drawn of it, its constants' places by name
    struct Pass
    {
        std::set<std::string> Words;
        std::vector<std::string> Unread;
        std::map<std::string, size_t> At;
    };
    const Pass* PassOf(const std::string& Techset)
    {
        static const std::unordered_map<uint64_t, Pass> ByTechset = [] {
            std::unordered_map<uint64_t, Pass> T;
            for (const Row& R : Rows)
            {
                Pass& P = T[R.Techset];
                const std::string Text = R.Text;
                for (size_t From = 0; From < Text.size();)
                {
                    const size_t To = std::min(Text.find(' ', From), Text.size());
                    const std::string W = Text.substr(From, To - From);
                    const size_t Eq = W.find('=');
                    if (Eq == std::string::npos) P.Words.insert(W);
                    else if (W.compare(0, Eq, "unread") == 0) P.Unread.push_back(W.substr(Eq + 1));
                    else P.At.emplace(W.substr(0, Eq), (size_t)std::strtoul(W.c_str() + Eq + 1, nullptr, 10));
                    From = To + 1;
                }
            }
            return T;
        }();
        const std::string Prefix = "xtechset_";
        const std::string Hash = Techset.rfind(Prefix, 0) == 0 ? Techset.substr(Prefix.size()) : Techset;
        const auto It = ByTechset.find(std::strtoull(Hash.c_str(), nullptr, 16) & 0x0FFFFFFFFFFFFFFFull);
        return It != ByTechset.end() ? &It->second : nullptr;
    }

    std::string FileOf(const std::string& Path)
    {
        const size_t Slash = Path.find_last_of("/\\");
        return Path.substr(Slash == std::string::npos ? 0 : Slash + 1);
    }

    struct Reader
    {
        const Look& M;
        const Pass& P;
        CamoMaterial& Out;

        bool Has(const std::string& Word) const { return P.Words.count(Word) != 0; }
        float At(const std::string& Constant, int Component = 0, float Default = 0) const
        {
            const auto It = P.At.find(Constant);
            float V = 0;
            if (It == P.At.end() || M.Constants.empty() || It->second + 4 * Component + 4 > M.Constants[0].size()) return Default;
            std::memcpy(&V, M.Constants[0].data() + It->second + 4 * Component, 4);
            return std::isfinite(V) ? V : Default;
        }
        // The map of a semantic. The engine's plain ones ($white..., $black...) are no files: Plain is their
        // value, -1 for a map of its own
        Map Image(uint32_t Semantic, int Channel, float& Plain) const
        {
            Plain = 1.0f;   // an empty slot reads white
            const Look::Image* I = M.BySemantic(Semantic);
            if (I == nullptr) return {};
            const std::string File = FileOf(I->Path);
            const auto Is = [&](const char* Start) { return File.rfind(Start, 0) == 0; };
            // (the values in core_common's own images: two of them hold the other end of what they are called)
            if (Is("$gloss.")) Plain = 158.0f / 255.0f;
            else if (Is("$specular.")) Plain = 0.04f;
            else if (Is("$black_gloss.")) Plain = 1.0f;
            else if (Is("$white_smoothness.")) Plain = 0.0f;
            else if (Is("$black")) Plain = 0.0f;
            else if (Is("$gray") || Is("$grey")) Plain = 0.5f;
            else if (File.empty() || File[0] != '$') Plain = -1.0f;
            else if (!Is("$white") && !Is("$occlusion") && !Is("$identity") && !Is("$normal")) Out.Unread.push_back("engine map " + File);
            return Plain >= 0.0f ? Map{} : Map{ I->Path, Channel, false };
        }

        // a layer's motion: the constants' names end in K ("" for the first layer's and the colour's)
        UvMotion Motion(const std::string& K) const
        {
            UvMotion U;
            const float Toggle = At("uvMotionToggle" + (K.empty() ? std::string("1") : K));
            if (Toggle > 0.5f)
            {
                U.Columns = std::max(1, (int)At("columnCount" + K)), U.Rows = std::max(1, (int)At("rowCount" + K)), U.FrameTime = At("imageTime" + K);
                U.CellsLast = true;
                if (U.FrameTime == 0.0f) U.FrameTime = 1.0f;
                if (Toggle <= 1.5f) return U;   // the flipbook alone, where the map lies
            }
            U.Rotate = At("rotateUVs" + K), U.TurnRate = At("rotateUVs" + K, 1);
            U.PulseRate = At("zoomRate" + K);
            for (int C = 0; C < 2; C++)
            {
                U.Scroll[C] = At("scrollUVs" + K, C), U.Tile[C] = At("scaleUVs" + K, C, 1.0f), U.Offset[C] = At("offsetUVs" + K, C);
                U.Pulse[C] = At("zoomUVs" + K, C, 1.0f);
                const float Pan = At("panUVs" + K, C);
                U.Wobble[C] = Pan >= 1e-4f ? Pan : 0.0f;
                U.Clamp[C] = At((C ? "clampV" : "clampU") + K) != 0.0f;   // (a bool)
            }
            if (U.Pulse[0] == 0.0f && U.Pulse[1] == 0.0f) U.Pulse[0] = U.Pulse[1] = 1.0f;   // (the game divides by it)
            U.Parallax = At(K.empty() ? "layerDepth" : "layer" + K + "Depth");
            return U;
        }

        void Surface()
        {
            float Plain = 0;
            Materials::Description D = Materials::AdapterFor("T9").Describe(M);
            D.Layers.clear(), D.Tint = {}, D.Color = {}, D.Emissive = {}, D.Transmission = {}, D.AlphaMap = {};
            D.Object = {}, D.DetailNormal = {}, D.SpecularMetal = false, D.LitVertexColor = false;
            D.Alpha = Has("mask") ? Materials::AlphaMode::Blend : Materials::AlphaMode::Opaque, D.Additive = false;
            D.Albedo = Image(TreyarchMaterials::ColorMap, 0, Plain);
            if (D.Albedo.Empty())
                for (float& C : D.BaseColor) C = Plain;
            // lerp(1, colorTint, the colour map's alpha, or the tint mask)
            const float Tint[3] = { At("colorTint", 0, 1.0f), At("colorTint", 1, 1.0f), At("colorTint", 2, 1.0f) };
            if (Tint[0] != 1.0f || Tint[1] != 1.0f || Tint[2] != 1.0f)
            {
                const Map Mask = Has("tintmask") ? Image(TintMask, 0, Plain) : Image(TreyarchMaterials::ColorMap, 3, Plain);
                if (!Mask.Empty() || Plain > 0.0f)
                {
                    D.Color.Mask = Mask, D.Color.Whole = Mask.Empty();
                    std::copy_n(Tint, 3, D.Color.Color);
                }
            }
            D.Normal = Image(TreyarchMaterials::NormalMap, 0, Plain);
            D.NormalStrength = At("baseNormalHeight", 0, 1.0f);
            D.Occlusion = Has("ao") ? Image(TreyarchMaterials::OcclusionMap, 0, Plain) : Map{};
            D.SpecularMask = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f, D.LegacySpecular = false;
            D.Metalness = {}, D.MetalnessValue = 0.0f;   // without a specular map, a dielectric of 0.04
            D.Specular = Has("spec") ? Image(TreyarchMaterials::SpecularMap, 0, Plain) : Map{};
            if (D.Specular.Empty() && Has("spec") && Plain != 0.04f) Out.Unread.push_back("a plain specular colour");
            if (!D.Specular.Empty() && At("useColorSpec") == 0.0f)
            {
                // the map then weighs specColorTint against 0.04 and darkens the colour: not drawn
                D.Specular = {};
                Out.Unread.push_back("the specular map as a weight");
            }
            // sat(map (max(y, x + 0.001) - x) + x), x at least 0.001, once the base's is mixed in
            D.Roughness = Image(TreyarchMaterials::ColdWarRoughnessMap, 0, Plain);
            D.GlossRange[0] = D.GlossRange[1] = -1.0f;
            const float Lo = std::clamp(At("perceptualRoughnessRange"), 0.001f, 0.999f);
            D.RoughnessRange[0] = Lo, D.RoughnessRange[1] = std::clamp(At("perceptualRoughnessRange", 1, 1.0f), Lo + 0.001f, 1.0f);
            if (D.Roughness.Empty()) Out.Gloss = 1.0f - Plain, D.RoughnessValue = Lo + Plain * (D.RoughnessRange[1] - Lo);
            Out.Surface = std::move(D);
        }

        void Light(int N)
        {
            const std::string K = N == 0 ? std::string() : std::to_string(N + 1), One = std::to_string(N + 1);
            if (!Has("light" + One)) return;
            Materials::GlowLayer L;
            float Plain = 0;
            L.Image = Image(LightMap[N], 0, Plain);
            if (L.Image.Empty() && Plain <= 0.0f) return;
            for (int C = 0; C < 3; C++) L.Color[C] = At("emissiveTint" + One, C);
            L.Brightness = At("hdrScale");
            L.Motion = Motion(K);
            if (!Out.Flow.Empty())
                for (int C = 0; C < 2; C++) L.Push[C] = At("layer" + One + "Wobble") * PerPixel[C];
            if (Has("flicker"))
            {
                L.Flick.U = At("flickerSeed" + K), L.Flick.Speed = At("flickerSpeed" + K);
                L.Flick.Phase = At("flickerSeed" + K, 1) - std::floor(At("flickerSeed" + K, 1));
                L.Flick.Power = At("flickerPower" + K), L.Flick.Low = At("flickerRange" + K), L.Flick.High = At("flickerRange" + K, 1);
                // a steady one: the high value (x^0 is 1), in the colour, since a layer's Weight also says how much it hides
                if (L.Flick.Low == L.Flick.High || L.Flick.Power == 0.0f)
                {
                    for (float& C : L.Color) C *= L.Flick.High;
                    L.Flick = {};
                }
                else L.Flick.Image = Image(FlickerMap, 0, Plain);
            }
            Out.Glow.push_back(std::move(L));   // (a black one too: it hides those under it)
        }

        void Read()
        {
            float Plain = 0;
            Out.UVSet = Has("firstuv") ? 0 : 1;
            for (const std::string& U : P.Unread) Out.Unread.push_back("the shader's " + U);
            Surface();
            if (Has("moves")) Out.Motion = Motion("");
            // a plain camo's other maps: at the camo's UVs, each times its own scale (a glowing or a whole one's: as they are)
            if (Has("mask") && !Has("light1"))
            {
                Out.OwnTiles = true;
                for (int C = 0; C < 2; C++)
                    Out.NormalTile[C] = At("normalScaleUVs", C), Out.RoughTile[C] = At("glossScaleUVs", C), Out.SpecularTile[C] = At("specularScaleUVs", C);
            }
            if (Has("wobble"))
            {
                // uv wobbleScale + wobbleScroll t, as a motion turning about the middle
                Out.Flow.Image = Image(WobbleMap, 0, Plain);
                UvMotion& U = Out.Flow.Motion;
                U.ScrollUntiled = true;
                for (int C = 0; C < 2; C++)
                {
                    U.Tile[C] = At("wobbleScale", C), U.Scroll[C] = At("wobbleScroll", C);
                    U.Offset[C] = U.Tile[C] != 0.0f ? 0.5f - 0.5f / U.Tile[C] : 0.0f;
                }
            }
            for (int N = 0; N < 3; N++) Light(N);
            Out.GlowViewPower = At("emissiveFalloffPower"), Out.GlowViewInverse = At("invertFalloff") != 0.0f;
            Out.GlowLit = At("relativeHDR") != 0.0f, Out.GlowLeast = Out.GlowLit ? LeastLit : 0.0f;
        }
    };
}

bool DescribeLook(const Look& M, CamoMaterial& Out)
{
    const Pass* P = PassOf(M.Techset);
    if (P == nullptr)
    {
        Out.Surface = Materials::AdapterFor("T9").Describe(M);
        Out.Unread.push_back("technique set " + M.Techset);
        return false;
    }
    Reader{ M, *P, Out }.Read();
    return true;
}

namespace
{
    // The light M shows of the camo material From: a layer without a transparent pixel hides those before it (the
    // diamonds': nothing of them moves but a pixel or so, through BC7's rounding); asked only where one of those moves,
    // a zone decodes the image
    void Uncovered(const Look& From, CamoMaterial& M, const std::function<bool(uint32_t Semantic)>& Opaque)
    {
        if (!M.Moves()) return;
        for (size_t K = M.Glow.size(); K-- > 1;)
        {
            const Look::Image* Over = nullptr;
            for (const uint32_t Semantic : LightMap)
                if (const Look::Image* At = From.BySemantic(Semantic); At != nullptr && At->Path == M.Glow[K].Image.Path) Over = At;
            if (Over == nullptr || M.Glow[K].Image.Empty() || !Opaque(Over->Semantic)) continue;
            M.Glow.erase(M.Glow.begin(), M.Glow.begin() + (ptrdiff_t)K);
            break;
        }
    }
    // the sets without a mask cover their base whole
    bool TakesMask(const std::string& Techset)
    {
        const Pass* P = PassOf(Techset);
        return P == nullptr || P->Words.count("mask") != 0;
    }
}

Treyarch::CamoPart::Look Listed(const Treyarch::CamoPart::Material& M)
{
    const Look From = LiveExport::SourceOf(Treyarch::ReaderMaterial(M, [](const std::string&) { return ExportWriters::ImageElsewhere; }));
    CamoMaterial Out;
    DescribeLook(From, Out);
    Uncovered(From, Out, [&](uint32_t Semantic) {
        return std::any_of(M.Images.begin(), M.Images.end(), [&](const auto& I) { return I.Semantic == Semantic && I.Opaque; });
    });
    return { Out.Moves(), !TakesMask(M.Techset) };
}

bool IsLightMap(uint32_t Semantic) { return std::find(std::begin(LightMap), std::end(LightMap), Semantic) != std::end(LightMap); }

Wear::Wear(std::string Name, std::string Display, std::vector<std::vector<Channel>> Sets, std::function<XMaterial_t(uint64_t)> Material,
           std::function<bool(uint64_t, uint32_t)> Opaque)
    : Name(std::move(Name)), Display(std::move(Display)), Sets(std::move(Sets)), Material(std::move(Material)), Opaque(std::move(Opaque))
{
}

std::vector<std::pair<size_t, const Channel*>> Wear::Dressed(const std::vector<std::string>& Bases) const
{
    std::vector<std::pair<size_t, const Channel*>> Best;
    for (const auto& Set : Sets)
    {
        std::vector<std::pair<size_t, const Channel*>> Here;
        for (size_t B = 0; B < Bases.size(); B++)
        {
            const auto It = std::find_if(Set.begin(), Set.end(), [&](const Channel& C) { return C.MaterialAddress != 0 && C.Base == Bases[B]; });
            if (It != Set.end()) Here.emplace_back(B, &*It);
        }
        if (Here.size() > Best.size()) Best = std::move(Here);
    }
    return Best;
}

std::vector<XMaterial_t> Wear::MaterialsFor(const std::vector<std::string>& Bases) const
{
    std::vector<XMaterial_t> Out;
    for (const auto& [Base, C] : Dressed(Bases))
    {
        Out.push_back(Material(C->MaterialAddress));
        if (!C->Mask.empty() && C->MaskAddress != 0)
            Out.back().Images.emplace_back(ImageUsageType::Unknown, OwnMask, C->MaskAddress, C->Mask);
    }
    return Out;
}

std::shared_ptr<Materials::CamoSet> Wear::Describe(const std::vector<Look>& Model, const std::vector<Look>& Camo) const
{
    std::vector<std::string> Bases;
    for (const Look& S : Model) Bases.push_back(S.Name);
    const auto On = Dressed(Bases);
    if (On.empty() || On.size() != Camo.size()) return nullptr;
    auto Set = std::make_shared<Materials::CamoSet>();
    Set->Name = Name, Set->Display = Display;
    for (size_t I = 0; I < On.size(); I++)
    {
        const Look& Base = Model[On[I].first];
        const Channel& C = *On[I].second;
        CamoMaterial M;
        M.Base = Base.Name, M.Material = Camo[I].Name;
        DescribeLook(Camo[I], M);
        Uncovered(Camo[I], M, [&](uint32_t Semantic) { return Opaque(C.MaterialAddress, Semantic); });
        if (TakesMask(Camo[I].Techset))
        {
            const Look::Image* Mask = C.Mask.empty() ? Base.BySemantic(Treyarch::BaseMask) : C.Mask[0] == '$' ? nullptr : Camo[I].BySemantic(OwnMask);
            const std::string File = Treyarch::MaskFile(C.Mask, Base, "T9");
            if (File.rfind("$black", 0) == 0) continue;   // covered nowhere
            if (File[0] != '$' && Mask != nullptr) M.Mask = { Mask->Path, 0, false };
            else if (File.rfind("$white", 0) != 0 && File != Treyarch::WhiteMask) M.Unread.push_back("mask " + File);
        }
        for (int K = 0; K < 2; K++) M.Scale[K] = C.Scale[K] != 0.0f ? C.Scale[K] : 1.0f, M.Translation[K] = C.Translation[K];
        M.Rotation = C.Rotation, M.NormalBlend = C.NormalBlend, M.GlossBlend = C.GlossBlend, M.KeepsBaseNormal = true;
        Set->Materials.push_back(std::move(M));
    }
    return Set->Materials.empty() ? nullptr : Set;
}
}
