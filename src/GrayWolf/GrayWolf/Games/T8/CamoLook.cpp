#include "stdafx.h"

#include "Games/T8/CamoLook.h"
#include "CoDAssetType.h"
#include "ExportWriters.h"
#include "LiveExport.h"
#include "Games/Treyarch/TreyarchCamos.h"
#include "Games/Treyarch/TreyarchMaterials.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

// Black Ops 4's camos as the game's pixel shaders draw them (the forward lit pass of the camo technique
// sets). What each constant does is read off the shaders' code; three things are not in it and are
// taken for granted here:
//  - the time constant (cb2[89].w) counts seconds;
//  - the 2x3 matrix an instance lays the second UV set with is the channel's scale, its turn, its move;
//  - cb2[61].zw, what a distortion is scaled by, is one over a 1920 x 1080 screen.
namespace Bo4Camos
{
namespace
{
    using Materials::CamoMaterial;
    using Materials::Map;
    using Look = Materials::Source;
    using Materials::UvMotion;

    struct Row
    {
        uint64_t Techset;
        const char* Text;
    };
    const Row Rows[] = {
#include "CamoShaders.inc"
    };

    // What a camo's stage gives its three lights (activecamoinfo's robLayer<n>_Fade, _Tint)
    struct Stage
    {
        uint32_t Camo;
        float Fade[3], Tint[3];
    };
    const Stage FirstStages[] = {
#include "CamoStages.inc"
    };
    const Stage* FirstStage(uint32_t Camo)
    {
        const auto It = std::find_if(std::begin(FirstStages), std::end(FirstStages), [&](const Stage& S) { return S.Camo == Camo; });
        return It != std::end(FirstStages) ? It : nullptr;
    }

    constexpr uint32_t TintMask = 0x199A03D3, FlickerMap = 0x53A3FCE2;
    constexpr uint32_t LightMap = 0xC089AC16;   // the first light's; the second's and the third's are the two numbers before
    constexpr uint32_t OwnMask = 1;   // a channel's own mask, put among its camo material's images (no semantic of the game's)
    constexpr float PerPixel[2] = { 1.0f / 1920.0f, 1.0f / 1080.0f };

    std::vector<std::string> Split(const std::string& S, char By)
    {
        std::vector<std::string> Out(1);
        for (const char C : S)
            if (C == By) Out.emplace_back();
            else Out.back() += C;
        return Out;
    }
    std::string FileOf(const std::string& Path)
    {
        const size_t Slash = Path.find_last_of("/\\");
        return Path.substr(Slash == std::string::npos ? 0 : Slash + 1);
    }
    // "x" to "w" as a map's channel
    int Component(const std::string& C) { return C == "y" ? 1 : C == "z" ? 2 : C == "w" ? 3 : 0; }
    size_t Place(const std::string& S) { return (size_t)std::strtoul(S.c_str(), nullptr, 10); }

    // a technique set's row against a material's constants
    struct Reader
    {
        const Look& M;
        CamoMaterial& Out;
        const Stage* Now = nullptr;   // the camo's stage (null: one without, its lights whole)
        std::vector<std::pair<std::string, std::string>> Fields;   // in the row's order

        const std::string* Field(const char* Key) const
        {
            for (const auto& [K, V] : Fields)
                if (K == Key) return &V;
            return nullptr;
        }
        // a field's values; none when there are fewer than N
        std::vector<std::string> List(const char* Key, size_t N) const
        {
            const std::string* V = Field(Key);
            std::vector<std::string> L = V ? Split(*V, ',') : std::vector<std::string>();
            if (L.size() < N) L.clear();
            return L;
        }
        float At(size_t Offset) const
        {
            float V = 0;
            if (M.Constants.empty() || Offset + 4 > M.Constants[0].size()) return 0;
            std::memcpy(&V, M.Constants[0].data() + Offset, 4);
            return std::isfinite(V) ? V : 0.0f;
        }
        // "272": the constant there; "=1.5": a value the shader holds
        float At(const std::string& S) const { return !S.empty() && S[0] == '=' ? std::strtof(S.c_str() + 1, nullptr) : At(Place(S)); }

        // The map of a semantic. The engine's plain ones ($white..., $black...) are no files: Plain is
        // their value, -1 for a map of its own
        Map Image(uint32_t Semantic, int Channel, float& Plain) const
        {
            Plain = 1.0f;   // an empty slot reads white
            const Look::Image* I = M.BySemantic(Semantic);
            if (I == nullptr) return {};
            const std::string File = FileOf(I->Path);
            const auto Is = [&](const char* Start) { return File.rfind(Start, 0) == 0; };
            if (Is("$black")) Plain = 0.0f;
            else if (Is("$gray")) Plain = 0.5f;
            else if (File.empty() || File[0] != '$') Plain = -1.0f;
            else if (!Is("$white") && !Is("$occlusion") && !Is("$identity") && !Is("$normal")) Out.Unread.push_back("engine map " + File);
            return Plain >= 0.0f ? Map{} : Map{ I->Path, Channel, false };
        }
        Map Image(const std::string& Hex, int Channel, float& Plain) const { return Image((uint32_t)std::strtoul(Hex.c_str(), nullptr, 16), Channel, Plain); }

        // "<first>[@<turn>][n][w]" at F[First] and the flipbook's four places after it
        UvMotion Motion(const std::vector<std::string>& F, size_t First) const
        {
            UvMotion U;
            if (First >= F.size() || F[First] == "-") return U;
            char* End = nullptr;
            const size_t Run = std::strtoul(F[First].c_str(), &End, 10);
            size_t Turn = Run;
            if (*End == '@') Turn = std::strtoul(End + 1, &End, 10);
            const bool Short = *End == 'n', WobbleOnly = *End == 'w';
            if (F.size() > First + 4 && At(F[First + 1]) > 0.5f)
            {
                U.Columns = std::max(1, (int)At(F[First + 2])), U.Rows = std::max(1, (int)At(F[First + 3])), U.FrameTime = At(F[First + 4]);
                if (U.FrameTime == 0.0f) U.FrameTime = 1.0f;
                return U;
            }
            if (!Short)
            {
                for (int C = 0; C < 2; C++)
                {
                    const float W = At(Run + 40 + 4 * C);
                    U.Wobble[C] = W >= 1e-4f ? W : 0.0f;
                    U.Clamp[C] = At(Run + 56 + 4 * C) != 0.0f;
                }
                U.Parallax = At(Run + 52);
            }
            if (WobbleOnly) return U;
            U.Rotate = At(Turn), U.Spin = At(Turn + 4);
            for (int C = 0; C < 2; C++)
            {
                U.Scroll[C] = At(Run + 8 + 4 * C), U.Tile[C] = At(Run + 16 + 4 * C), U.Offset[C] = At(Run + 24 + 4 * C);
                U.Pulse[C] = At(Run + 32 + 4 * C);
            }
            U.PulseRate = At(Run + (Short ? 40 : 48));
            if (U.Pulse[0] == 0.0f && U.Pulse[1] == 0.0f) U.Pulse[0] = U.Pulse[1] = 1.0f;
            return U;
        }
        // uv * tile + scroll * t, as a UvMotion (which turns about the middle)
        static UvMotion Straight(float TileU, float TileV, float ScrollU, float ScrollV)
        {
            UvMotion U;
            U.ScrollUntiled = true;
            const float T[2] = { TileU, TileV };
            for (int C = 0; C < 2; C++) U.Tile[C] = T[C], U.Offset[C] = T[C] != 0.0f ? 0.5f - 0.5f / T[C] : 0.0f;
            U.Scroll[0] = ScrollU, U.Scroll[1] = ScrollV;
            return U;
        }
        void Push(const std::string& By, float (&To)[2]) const
        {
            if (By != "-" && !Out.Flow.Empty())
                for (int C = 0; C < 2; C++) To[C] = At(By) * PerPixel[C];
        }

        void Surface()
        {
            float Plain = 0;
            Materials::Description D = Materials::AdapterFor("T8").Describe(M);
            D.Layers.clear(), D.Tint = {}, D.Color = {}, D.Emissive = {}, D.Transmission = {}, D.AlphaMap = {};
            D.Object = {}, D.DetailNormal = {}, D.SpecularMetal = false, D.LitVertexColor = false;
            D.Alpha = Materials::AlphaMode::Blend, D.Additive = false;
            D.Albedo = Field("color") ? Image(TreyarchMaterials::ColorMap, 0, Plain) : Map{};
            if (D.Albedo.Empty())
                for (float& C : D.BaseColor) C = Field("color") ? Plain : 1.0f;
            D.Normal = Field("normal") ? Image(TreyarchMaterials::NormalMap, 0, Plain) : Map{};
            if (const std::string* S = Field("nstr")) D.NormalStrength = At(*S);
            D.Occlusion = Field("occ") ? Image(TreyarchMaterials::OcclusionMap, 0, Plain) : Map{};
            D.Specular = Field("spec") ? Image(TreyarchMaterials::SpecularMap, 0, Plain) : Map{};
            D.SpecularMask = false, D.SpecularScale = 1.0f, D.SpecularGamma = 0.0f, D.LegacySpecular = false;
            D.Metalness = {}, D.MetalnessValue = 0.0f;   // without a specular map, a dielectric of 0.04
            D.Roughness = {};
            constexpr float Whole[2] = { 0.0f, 17.0f };
            if (const auto G = List("gloss_range", 3); !G.empty())
            {
                const float Range[2] = { std::clamp(At(G[0]), 0.0f, 17.0f), std::clamp(At(G[1]), 0.0f, 17.0f) };
                D.Roughness = Image(TreyarchMaterials::GlossMap, Component(G[2]), Plain);
                D.Roughness.Invert = !D.Roughness.Empty();
                std::copy_n(Range, 2, D.GlossRange);
                if (D.Roughness.Empty()) D.RoughnessValue = Materials::RoughnessFromGloss(Plain, Range), Out.Gloss = Plain;
            }
            else if (const std::string* V = Field("gloss_value"))
                D.RoughnessValue = Materials::RoughnessFromGloss(std::clamp(At(*V) / 17.0f, 0.0f, 1.0f), Whole), D.GlossRange[0] = -1.0f;
            if (const auto T = List("tint", 2); !T.empty())
            {
                const Map Mask = T[1] == "own" ? Image(TreyarchMaterials::ColorMap, 3, Plain) : Image(TintMask, Component(T[1]), Plain);
                const float Color[3] = { At(Place(T[0])), At(Place(T[0]) + 4), At(Place(T[0]) + 8) };
                if ((!Mask.Empty() || Plain > 0.0f) && (Color[0] != 1.0f || Color[1] != 1.0f || Color[2] != 1.0f))
                {
                    D.Color.Mask = Mask, D.Color.Whole = Mask.Empty();
                    std::copy_n(Color, 3, D.Color.Color);
                }
            }
            Out.Surface = std::move(D);
        }

        void Light(const std::string& Text)
        {
            // <semantic>:<colour>:<factors>:<motion>:<push>:<flicker>
            const std::vector<std::string> F = Split(Text, ':');
            if (F.size() < 6) return;
            Materials::GlowLayer L;
            float Plain = 0;
            L.Image = Image(F[0], 0, Plain);
            if (L.Image.Empty() && Plain <= 0.0f) return;
            if (F[1].find(';') != std::string::npos)
            {
                const auto C = Split(F[1], ';');
                for (size_t K = 0; K < 3 && K < C.size(); K++) L.Color[K] = At(C[K]);
            }
            else
                for (int K = 0; K < 3; K++) L.Color[K] = At(Place(F[1]) + 4 * K);
            // the factor every layer shares is the light's brightness, the other the layer's weight
            const std::string* Common = Field("common");
            const auto Shared = Common ? Split(*Common, '/') : std::vector<std::string>();
            const auto Factors = Split(F[2], '/');
            for (const std::string& By : Factors)
            {
                if (By == "-") continue;
                const bool Bright = Factors.size() == 1 || std::find(Shared.begin(), Shared.end(), By) != Shared.end();
                (Bright ? L.Brightness : L.Weight) *= At(By);
            }
            // the camo's stage: its light hidden, of another of its four colours
            const std::string* Staged = Field("staged");
            const uint32_t N = LightMap - (uint32_t)std::strtoul(F[0].c_str(), nullptr, 16);
            if (Now != nullptr && Staged != nullptr && N < 3)
            {
                L.Weight *= 1.0f - std::clamp(Now->Fade[N], 0.0f, 1.0f);
                if (const float T = Now->Tint[N]; *Staged == "tint" && T != 0.0f)
                    for (int K = 0; K < 3; K++)
                    {
                        const int From = std::clamp((int)std::ceil(T) - 1, 0, 2);
                        const float A = At(Place(F[1]) + 16 * From + 4 * K), B = At(Place(F[1]) + 16 * From + 16 + 4 * K);
                        L.Color[K] = T < 0.0f ? 1.0f : A + (B - A) * (T - (float)From);
                    }
            }
            L.Motion = Motion(Split(F[3], ','), 0);
            Push(F[4], L.Push);
            if (const auto K = Split(F[5], ','); K.size() >= 7)
            {
                L.Flick.Image = Image(FlickerMap, Component(K[6]), Plain);
                L.Flick.U = At(K[0]), L.Flick.Speed = At(K[1]), L.Flick.Phase = At(K[2]);
                L.Flick.Power = At(K[3]), L.Flick.Low = At(K[4]), L.Flick.High = At(K[5]);
            }
            if (L.Brightness * L.Weight == 0.0f || (L.Color[0] <= 0 && L.Color[1] <= 0 && L.Color[2] <= 0)) return;
            Out.Glow.push_back(std::move(L));
        }

        void Cover()
        {
            float Plain = 0;
            if (const auto R = List("rise", 2); !R.empty())
            {
                Out.Cover.Rise = Image(R[0], 0, Plain);
                Out.Cover.RiseMotion = Motion(R, 1);
                std::copy_n(Out.Motion.Wobble, 2, Out.Cover.RiseMotion.Wobble);   // the shader gives it the surface's
            }
            if (const std::string* F = Field("fall")) Out.Cover.Fall = Image(*F, 0, Plain);
            if (const auto R = List("rim", 2); !R.empty()) Out.Cover.ViewPower = At(R[0]), Out.Cover.ViewScale = At(R[1]);
            if (const auto R = List("reveal", 3); !R.empty())
            {
                // the reveal's ramp with the vertex alpha whole (a = 0.998 + 0.001)
                const float A = 0.999f, Soft = At(R[1]), Ramp = std::clamp(At(R[2]), 0.0f, 1.0f);
                Out.Cover.Reveal = Image(R[0], 0, Plain);
                Out.Cover.Low = std::clamp(1.0f - A - Soft * std::pow(A, Ramp), 0.0f, 1.0f);
                Out.Cover.High = std::clamp(1.0f - A + Soft * std::pow(1.0f - A, Ramp), 0.0f, 1.0f);
            }
        }

        void Read()
        {
            float Plain = 0;
            Surface();
            if (!Field("basegloss")) Out.GlossBlend = 1.0f;   // its pass does not read the base's gloss
            if (const std::string* U = Field("uv")) Out.Motion = Motion(Split(*U, ','), 0);
            if (const auto F = List("flow", 6); !F.empty())
            {
                Out.Flow.Image = Image(F[0], 0, Plain);
                Out.Flow.Motion = Straight(At(F[1]), At(F[2]), At(F[3]), At(F[4])), Out.Flow.BaseUV = F[5] == "1";
            }
            else if (const auto G = List("flow_uv", 2); !G.empty())
                Out.Flow.Image = Image(G[0], 0, Plain), Out.Flow.Motion = Motion(G, 1);
            if (const std::string* P = Field("push")) Push(*P, Out.Push);
            for (const auto& [K, V] : Fields)
                if (K == "light") Light(V);
                else if (K == "unread") Out.Unread.push_back("map " + V);
            if (const auto V = List("view", 2); !V.empty()) Out.GlowViewPower = At(V[0]), Out.GlowViewInverse = At(V[1]) != 0.0f;
            if (const std::string* L = Field("lit")) Out.GlowLit = At(*L) != 0.0f;
            Out.GlowCovered = Field("covered") != nullptr;
            if (const auto S = List("shade", 3); !S.empty())
            {
                Out.Shade = Image(S[0], 0, Plain);
                Out.ShadeMotion = Straight(At(Place(S[1])), At(Place(S[1]) + 4), At(Place(S[2])), At(Place(S[2]) + 4));
            }
            Cover();
            // where the cover hides it the light shows raised to a high power: nothing at the strengths seen
            if (const auto H = List("halo", 2); !H.empty())
                for (const auto& L : Out.Glow)
                    if (std::pow(std::max({ L.Color[0], L.Color[1], L.Color[2] }), At(H[0])) * L.Brightness > 1e-3f) Out.Unread.push_back("the light's halo");
        }
    };

    const char* RowOf(const std::string& Techset)
    {
        static const std::unordered_map<uint64_t, const char*> ByTechset = [] {
            std::unordered_map<uint64_t, const char*> T;
            for (const Row& R : Rows) T.emplace(R.Techset, R.Text);
            return T;
        }();
        const auto It = ByTechset.find(std::strtoull(Techset.c_str(), nullptr, 16));
        return It != ByTechset.end() ? It->second : nullptr;
    }
}

bool DescribeLook(const Look& M, CamoMaterial& Out, const uint32_t* Camo)
{
    const char* Text = RowOf(M.Techset);
    if (Text == nullptr)
    {
        Out.Surface = Materials::AdapterFor("T8").Describe(M);
        Out.Unread.push_back("technique set " + M.Techset);
        return false;
    }
    Reader R{ M, Out, Camo != nullptr ? FirstStage(*Camo) : nullptr, {} };
    for (const std::string& F : Split(Text, ' '))
    {
        const size_t Eq = F.find('=');
        R.Fields.emplace_back(F.substr(0, Eq), Eq == std::string::npos ? std::string() : F.substr(Eq + 1));
    }
    R.Read();
    return true;
}

Treyarch::CamoPart::Look Listed(const Treyarch::CamoPart::Material& M, uint32_t Camo)
{
    CamoMaterial Out;
    DescribeLook(LiveExport::SourceOf(Treyarch::ReaderMaterial(M, [](const std::string&) { return ExportWriters::ImageElsewhere; })), Out, &Camo);
    return { Out.Moves(), false };
}

std::vector<XMaterial_t> Bare::MaterialsFor(const std::vector<std::string>&) const { return {}; }

std::shared_ptr<Materials::CamoSet> Bare::Describe(const std::vector<Look>&, const std::vector<Look>&) const
{
    auto Set = std::make_shared<Materials::CamoSet>();
    Set->PieceBones = PieceBones;
    return Set;
}

Wear::Wear(uint32_t Number, std::string Name, std::string Display, std::vector<std::vector<Channel>> Sets, std::function<XMaterial_t(uint64_t)> Material)
    : Number(Number), Name(std::move(Name)), Display(std::move(Display)), Sets(std::move(Sets)), Material(std::move(Material))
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
    Set->PieceBones = PieceBones, Set->PieceShown = "tag_" + Name;
    for (const Look& S : Model)
    {
        if (RowOf(S.Techset) == nullptr) continue;
        CamoMaterial M;
        M.Base = M.Material = S.Name, M.UVSet = 0, M.Own = true;
        DescribeLook(S, M);
        // a plain surface, of a technique set some camos share with the weapons' parts: drawn as the model's own
        if (M.Glow.empty() && M.Cover.Empty() && M.Flow.Empty() && M.Shade.Empty() && !M.Motion.Moves()) continue;
        M.Surface.Alpha = Materials::AlphaMode::Opaque;
        Set->Materials.push_back(std::move(M));
    }
    const size_t Own = Set->Materials.size();
    for (size_t I = 0; I < On.size(); I++)
    {
        const Look& Base = Model[On[I].first];
        const Channel& C = *On[I].second;
        CamoMaterial M;
        M.Base = Base.Name, M.Material = Camo[I].Name, M.GlossBlend = C.GlossBlend;
        DescribeLook(Camo[I], M, &Number);
        // The channel's mask (Treyarch::MaskFile). The instance weighs a mask's three channels
        // (by a vector found in no file): its red is taken, the weapons' masks being grey
        const Look::Image* Mask = C.Mask.empty() ? Base.BySemantic(Treyarch::BaseMask) : C.Mask[0] == '$' ? nullptr : Camo[I].BySemantic(OwnMask);
        const std::string File = Treyarch::MaskFile(C.Mask, Base, "T8");
        if (File.rfind("$black", 0) == 0) continue;   // covered nowhere
        if (File[0] != '$' && Mask != nullptr) M.Mask = { Mask->Path, 0, false };
        else if (File.rfind("$white", 0) != 0 && File != Treyarch::WhiteMask) M.Unread.push_back("mask " + File);
        for (int K = 0; K < 2; K++) M.Scale[K] = C.Scale[K] != 0.0f ? C.Scale[K] : 1.0f, M.Translation[K] = C.Translation[K];
        M.Rotation = C.Rotation, M.NormalBlend = C.NormalBlend, M.KeepsBaseNormal = true;
        if (!C.Detail.empty() && C.DetailHeight != 0.0f) M.Unread.push_back("the channel's detail map " + C.Detail);
        Set->Materials.push_back(std::move(M));
    }
    return Set->Materials.size() == Own ? nullptr : Set;
}
}
