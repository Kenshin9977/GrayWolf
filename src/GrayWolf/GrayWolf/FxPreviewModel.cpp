#include "stdafx.h"

#include "FxPreviewModel.h"

#include "Games/IW/Vfx.h"
#include "ModelPreview.h"   // LoadPreviewGeometry: a mesh spawn shape's triangles
#include "Strings.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <climits>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>

namespace fs = std::filesystem;

namespace FxPreview
{
namespace
{
    using Json = nlohmann::json;

    std::string Lower(std::string S)
    {
        for (char& C : S) C = (char)std::tolower((unsigned char)C);
        return S;
    }
    bool Has(const std::string& S, const char* Part) { return S.find(Part) != std::string::npos; }

    // paths as UTF-8 text
    fs::path PathOf(const std::string& S)
    {
        try { return fs::path(Strings::ToUnicodeString(S)); }
        catch (const std::exception&) { return fs::path(S); }
    }
    std::string Text(const fs::path& P) { return Strings::ToNormalString(P.wstring()); }

    // a field, null when it is missing (a const json's [] on a missing key is undefined) or the
    // value is not an object / array: the writers' JSON read whatever it lacks
    const Json& Get(const Json& J, const char* Key)
    {
        static const Json None;
        if (!J.is_object()) return None;
        const auto It = J.find(Key);
        return It == J.end() ? None : *It;
    }
    const Json& Get(const Json& J, int I)
    {
        static const Json None;
        return J.is_array() && I >= 0 && I < (int)J.size() ? J[(size_t)I] : None;
    }
    // a number, 0 when it is something else
    float Num(const Json& J) { return J.is_number() ? J.get<float>() : 0.0f; }
    int Int(const Json& J) { return J.is_number() ? (int)std::clamp(J.get<double>(), (double)INT_MIN, (double)INT_MAX) : 0; }

    Range RangeOf(const Json& J)
    {
        Range R;
        if (J.is_array() && J.size() >= 2 && J[0].is_number() && J[1].is_number())
        {
            R.Base = Num(J[0]);
            R.Amp = Num(J[1]);
        }
        return R;
    }
    std::string Str(const Json& J, const char* Key)
    {
        const auto It = J.find(Key);
        return It != J.end() && It->is_string() ? It->get<std::string>() : std::string();
    }
    bool HasFlag(const Json& E, const char* Name)
    {
        const auto It = E.find("flags");
        if (It == E.end() || !It->is_array()) return false;
        for (const auto& F : *It)
            if (F.is_string() && F.get<std::string>() == Name) return true;
        return false;
    }

    ElemType TypeOf(const std::string& T)
    {
        static const std::pair<const char*, ElemType> Types[] = {
            { "billboardSprite", ElemType::Billboard }, { "orientedSprite", ElemType::Oriented },
            { "rotatedSprite", ElemType::Rotated }, { "tail", ElemType::Tail }, { "line", ElemType::Line },
            { "trail", ElemType::Trail }, { "cloud", ElemType::Cloud }, { "model", ElemType::Model },
            { "omniLight", ElemType::Light }, { "dynamicLight", ElemType::Light }, { "spotLight", ElemType::SpotLight },
            { "sound", ElemType::Sound }, { "dynamicSound", ElemType::Sound }, { "decal", ElemType::Decal },
            { "lensFlare", ElemType::LensFlare }, { "beamSource", ElemType::Beam },
            { "runner", ElemType::Runner }, { "cylinder", ElemType::Cylinder },
            // the Infinity Ward games' (IwEffects.h, and World at War's, MW2's, MW3's): a flare is their
            // lens flare, a spark cloud a cloud, a spark fountain's sparks stretched along their velocity
            { "flare", ElemType::LensFlare }, { "sparkCloud", ElemType::Cloud }, { "sparkFountain", ElemType::Tail },
            // CoD2's camera shake; Ghosts' to WWII's vector fields (forces, Effect::Fields) and
            // particle sim animations (baked frames the export does not hold: a puff of their
            // material where the sim plays, FxPreview's stand-in)
            { "cameraShake", ElemType::CameraShake }, { "vectorField", ElemType::VectorField },
            { "particleSimAnimation", ElemType::Cloud },
        };
        for (const auto& [N, Ty] : Types)
            if (T == N) return Ty;
        return ElemType::Other;
    }

    // How a material blends, from its techset when the export names it, else from its name's
    // suffixes (the games' naming: _add additive, _em emissive, _lit lit)
    void Classify(Material& M)
    {
        const std::string T = Lower(M.Techset);
        std::string N = Lower(M.Name);
        if (const size_t Slash = N.find_last_of("/\\"); Slash != std::string::npos) N = N.substr(Slash + 1);
        const auto Token = [&](const char* Tok) {
            const std::string S = std::string("_") + Tok;
            for (size_t P = N.find(S); P != std::string::npos; P = N.find(S, P + 1))
            {
                const size_t E = P + S.size();
                if (E == N.size() || N[E] == '_' || std::isdigit((unsigned char)N[E])) return true;
            }
            return false;
        };
        M.Lit = Has(T, "lit") ? true : Token("lit");
        M.Distortion = Has(T, "distort") || Has(N, "distort");
        M.LightSprite = Has(T, "spritelight");
        // the game's own blend factors first (GFXS_BLEND_*: 1 zero, 2 one, 5 src alpha, 6 inv src alpha)
        if (M.BlendSrc >= 0)
        {
            const int S = M.BlendSrc, D = M.BlendDst;
            if (S == 0 || (S == 2 && D == 1)) M.Mode = Blend::Opaque;
            else if (D == 2) M.Mode = Blend::Additive;
            else if (S == 2 && D == 6) M.Mode = Blend::Premultiplied;
            else M.Mode = Blend::Alpha;
            return;
        }
        if (!T.empty())
        {
            // MW2019 and MWIII's effect techsets are "effect_bad" (blend add) on opaque-alpha
            // textures: drawn additive
            if (Has(T, "add") || Has(T, "screen") || Has(T, "_bad_")) M.Mode = Blend::Additive;
            else if (Has(T, "emissive")) M.Mode = Blend::Premultiplied;
            else if (Has(T, "replace") || Has(T, "opaque")) M.Mode = Blend::Opaque;
            else M.Mode = Blend::Alpha;
            if (Has(T, "emissive") && !Has(T, "lit_emissive")) M.Lit = false;
            return;
        }
        // an emissive map alone (Black Ops 6/7's fire, sparks): added
        if (M.Emissive)
        {
            M.Mode = Blend::Additive;
            return;
        }
        if (Token("add") || Token("sadd") || Token("screen")) M.Mode = Blend::Additive;
        else if (Token("em")) M.Mode = Blend::Premultiplied;
        else M.Mode = Blend::Alpha;
    }

    // a material's images from its slots: the colour map first (diffuse, then emissive, then any
    // image not a known other kind); an opacity, transmittance or ramp image to its own field
    void SelectImages(Material& M)
    {
        M.Images.clear();
        M.AlphaMask.clear();
        M.Opacity.clear(), M.Ramp.clear(), M.OpacityInverted = M.Emissive = false;
        // Black Ops 4's mask (semantic 0x34614347: *_alpha, *_mask, $white_reveal beside the
        // colour map of every effect material that has two images)
        constexpr uint32_t Bo4Mask = 0x34614347;
        for (const auto& S : M.Slots)
            if (S.Semantic == Bo4Mask && !S.Name.empty() && S.Name[0] != '$') M.AlphaMask = S.Name;
        for (int Pass = 0; Pass < 3; Pass++)
            for (const auto& S : M.Slots)
            {
                const std::string& U = S.Usage;
                if (S.Name.empty() || S.Name[0] == '$' || S.Name == M.AlphaMask) continue;
                if (Pass == 0 && (U == "opacity" || U == "transmittance"))
                    M.Opacity = S.Name, M.OpacityInverted = U == "transmittance";
                else if (Pass == 0 && U == "ramp")
                    M.Ramp = S.Name;
                if (U == "opacity" || U == "transmittance" || U == "ramp" || U == "normal" || U == "specular") continue;
                if (Pass == (U == "diffuse" ? 0 : U == "emissive" ? 1 : 2))
                {
                    if (Pass == 1 && M.Images.empty()) M.Emissive = true;
                    M.Images.push_back(S.Name);
                }
            }
    }

    // ---- vector fields
    // A field's grids from the export's def (Ghosts' to WWII's VectorField, IwEffects.cpp): each
    // sub field a box (min, max) of numEntries cells cellSize apart, a vec4 a cell, a force or a
    // velocity, flag 1 the first cell's vector everywhere in the box; "turned" and "scaled" as
    // the game places it (Ghosts: neither)
    bool ReadFieldGrids(const Json& Def, std::vector<ForceField>& Out)
    {
        const Json& Subs = Get(Def, "subFields");
        if (!Subs.is_array()) return false;
        const size_t Before = Out.size();
        for (const Json& S : Subs)
        {
            ForceField F;
            const Json& N = Get(S, "numEntries");
            const Json& Data = Get(S, "data");
            if (!N.is_array() || N.size() < 3 || !Data.is_array()) continue;
            size_t Cells = 1;
            for (int K = 0; K < 3; K++)
            {
                F.Dims[K] = std::clamp(Int(N[K]), 0, 1024);
                Cells *= (size_t)F.Dims[K];
                F.Min[K] = Num(Get(Get(S, "min"), K));
                F.Max[K] = Num(Get(Get(S, "max"), K));
                F.Cell[K] = Num(Get(Get(S, "cellSize"), K));
            }
            if (Cells == 0 || Cells > (1u << 22) || Data.size() < Cells * 4) continue;
            F.Vectors.assign(Cells * 3, 0.0f);
            for (size_t C = 0; C < Cells; C++)
                for (int K = 0; K < 3; K++)
                {
                    const float V = Num(Data[C * 4 + K]);
                    F.Vectors[C * 3 + K] = std::isfinite(V) ? V : 0.0f;
                }
            const Json& T = Get(S, "type");
            F.Velocity = T.is_string() ? T.get<std::string>() == "velocity" : Int(T) == 2;
            F.Constant = (Int(Get(S, "flags")) & 1) != 0;
            F.Turned = Get(Def, "turned") == true;
            F.Scaled = Get(Def, "scaled") == true;
            F.PerUpdate = true;
            F.Type = ForceField::Kind::Grid;
            F.Strength = 1;
            Out.push_back(std::move(F));
        }
        return Out.size() > Before;
    }
    // A field the export only names, its shape read from the name (vf_grenade_radial_force,
    // vf_wind_primary_-1_0_0, vf_wind_turbulence_a, vf_conical_out_med_d4, vf_uts19_burst): the
    // strengths are the preview's guesses (units/s^2, a wind's units/s), times the element's scale
    // graph. False for a name that says nothing of its shape.
    bool GuessField(const std::string& Name, ForceField& F)
    {
        const std::string N = Lower(Name);
        const auto Any = [&](std::initializer_list<const char*> Words) {
            for (const char* W : Words)
                if (Has(N, W)) return true;
            return false;
        };
        using K = ForceField::Kind;
        F.Guessed = true;
        // a direction written in the name: its last three numbers
        float Dir[3];
        int Found = 0;
        {
            std::vector<float> Nums;
            for (size_t P = 0; P < N.size();)
            {
                if (N[P] == '_' && P + 1 < N.size() && (std::isdigit((unsigned char)N[P + 1]) || N[P + 1] == '-'))
                {
                    char* End = nullptr;
                    const float V = std::strtof(N.c_str() + P + 1, &End);
                    if (End && End != N.c_str() + P + 1 && (*End == '_' || *End == 0))
                    {
                        Nums.push_back(V);
                        P = (size_t)(End - N.c_str());
                        continue;
                    }
                }
                P++;
            }
            if (Nums.size() >= 3)
            {
                for (int I = 0; I < 3; I++) Dir[I] = Nums[Nums.size() - 3 + I];
                Found = 3;
            }
        }
        if (Any({ "turbul", "noise", "chaos" })) { F.Type = K::Turbulence; F.Strength = 400; }
        else if (Any({ "vortex", "swirl", "spiral", "tornado", "curl", "twist" })) { F.Type = K::Vortex; F.Strength = 600; }
        else if (Any({ "radial", "pulse", "burst", "conical", "explo", "_out", "push" })) { F.Type = K::Radial; F.Strength = Any({ "_in_", "suck", "implo" }) ? -8000.0f : 8000.0f; }   // a 50 ms burst: about 250 u/s
        else if (Any({ "wind", "exhaust", "_up", "_down", "direction", "force", "blow" }) || Found)
        {
            F.Type = K::Directional;
            F.Velocity = Has(N, "wind");
            F.Strength = F.Velocity ? 120.0f : 800.0f;
            if (Found && (Dir[0] != 0 || Dir[1] != 0 || Dir[2] != 0))
            {
                for (int I = 0; I < 3; I++) F.Axis[I] = Dir[I];
                F.World = true;
            }
            else if (Any({ "_up", "_down" }))
            {
                F.Axis[0] = F.Axis[1] = 0;
                F.Axis[2] = Has(N, "_down") ? -1.0f : 1.0f;
                F.World = true;
            }
        }
        else return false;
        return true;
    }

    // ---- the Treyarch adapter: Black Ops, Black Ops II, Black Ops III (and Cold War's types and
    // visuals, without timings)
    // a material's techset, images and blend factors as the fx kind's visuals and the material
    // kind's files write them
    void ReadMaterialFields(const Json& V, Material& M)
    {
        M.Techset = Str(V, "techset");
        if (const auto B = V.find("blend"); B != V.end() && B->is_array() && B->size() == 2)
        {
            M.BlendSrc = (int)Num((*B)[0]);
            M.BlendDst = (int)Num((*B)[1]);
        }
        // Black Ops III's emissive effect techsets (ei/effect_lit_emissive_blend...): hdrScale, the
        // float at byte 184 of technique 6's static pixel cbuffer (its pixel shader's $Globals);
        // their "_i<N>" names say the same (gfx_spark_blink_anim_em_i12000: 12000)
        M.HdrScale = 0;
        if (Has(Lower(M.Techset), "effect_lit_emissive"))
            if (const auto C = V.find("constants"); C != V.end() && C->is_array() && C->size() > 6 && (*C)[6].is_array() &&
                                                    (*C)[6].size() > 46 && (*C)[6][46].is_number())
                M.HdrScale = Num((*C)[6][46]);
        if (const auto A = V.find("atlas"); A != V.end() && A->is_array() && A->size() == 2 && (*A)[0].is_number() && (*A)[1].is_number())
        {
            M.AtlasRows = (int)Num((*A)[0]);
            M.AtlasCols = (int)Num((*A)[1]);
        }
        M.Frames.clear();
        M.FrameRate = 0;
        if (const auto Fr = V.find("frames"); Fr != V.end() && Fr->is_array() && Fr->size() <= 64)
        {
            for (const auto& F : *Fr)
                if (F.is_string() && !F.get<std::string>().empty()) M.Frames.push_back(F.get<std::string>());
            const float Rate = Num(Get(V, "frameRate"));
            M.FrameRate = std::isfinite(Rate) ? std::clamp(Rate, 0.0f, 1000.0f) : 0.0f;
            if (M.Frames.size() < 2 || M.FrameRate <= 0) M.Frames.clear(), M.FrameRate = 0;
        }
        M.Slots.clear();
        if (const auto Im = V.find("images"); Im != V.end() && Im->is_array())
            for (const auto& I : *Im)
                M.Slots.push_back({ Str(I, "usage"), (uint32_t)Int(Get(I, "semantic")), Str(I, "name") });
        SelectImages(M);
        Classify(M);
    }

    void ReadVisuals(const Json& E, Element& El)
    {
        const auto It = E.find("visuals");
        if (It == E.end() || !It->is_array()) return;
        for (const auto& V : *It)
        {
            if (!V.is_object()) continue;
            if (const std::string N = Str(V, "material"); !N.empty())
            {
                Material M;
                M.Name = N;
                ReadMaterialFields(V, M);
                El.Materials.push_back(std::move(M));
            }
            if (const std::string N = Str(V, "model"); !N.empty()) El.Models.push_back(N);
            if (const std::string N = Str(V, "effect"); !N.empty()) El.Effects.push_back(N);
        }
        if (const auto Fx = E.find("effects"); Fx != E.end() && Fx->is_array())
            for (const auto& N : *Fx)
                if (N.is_string() && !N.get<std::string>().empty()) El.Effects.push_back(N.get<std::string>());
    }

    VisualSample VisualOf(const Json& S)
    {
        VisualSample V;
        const auto Part = [&](const char* Key, float* Color, int K) {
            const auto It = S.find(Key);
            if (It == S.end()) return;
            const Json& P = *It;
            if (const auto C = P.find("color"); C != P.end() && C->is_array() && C->size() == 4)
                for (int I = 0; I < 4; I++) Color[I] = Num((*C)[I]) / 255.0f;
            const auto F = [&](const char* Name, Range& R) {
                const auto X = P.find(Name);
                if (X == P.end() || !X->is_number()) return;
                (K == 0 ? R.Base : R.Amp) = Num(*X);
            };
            F("rotationDelta", V.RotationDelta);
            F("rotationTotal", V.RotationTotal);
            F("scale", V.Scale);
            F("lightIntensity", V.LightIntensity);
            F("lightRadius", V.LightRadius);
            F("lightFov", V.LightFov);
            if (const auto Sz = P.find("size"); Sz != P.end() && Sz->is_array() && Sz->size() == 2)
                for (int I = 0; I < 2; I++) (K == 0 ? V.Size[I].Base : V.Size[I].Amp) = Num((*Sz)[I]);
        };
        Part("base", V.ColorBase, 0);
        Part("amplitude", V.ColorAmp, 1);
        return V;
    }

    VelocitySample VelocityOf(const Json& S)
    {
        VelocitySample V;
        const char* Frames[] = { "local", "world" };
        for (int F = 0; F < 2; F++)
        {
            const auto It = S.find(Frames[F]);
            if (It == S.end()) continue;
            const auto Pair = [&](const char* Key, Range* Out) {
                const auto P = It->find(Key);
                if (P == It->end()) return;
                const Json& B = Get(*P, "base");
                const Json& A = Get(*P, "amplitude");
                for (int I = 0; I < 3 && B.is_array() && A.is_array() && I < (int)B.size() && I < (int)A.size(); I++)
                    Out[I] = Range{ Num(B[I]), Num(A[I]) };
            };
            Pair("velocity", V.Velocity[F]);
            Pair("totalDelta", V.TotalDelta[F]);
        }
        return V;
    }

    // the Infinity Ward games' extended defs (Games/IW/IwEffects.cpp, TreyarchEffects.cpp
    // IwExtended): a spark fountain's, a trail's profile, a spot light's
    void ReadExtended(const Json& E, Element& El)
    {
        // a number, or Else when missing; finite and within a hundred million (an odd file)
        const auto Field = [](const Json& J, const char* Key, float Else = 0.0f) {
            const Json& V = Get(J, Key);
            const float F = V.is_number() ? V.get<float>() : Else;
            return std::isfinite(F) ? std::clamp(F, -1e8f, 1e8f) : Else;
        };
        if (const Json& S = Get(E, "sparkFountainDef"); S.is_object())
        {
            SparkFountain F;
            F.Gravity = Field(S, "gravity");
            F.BounceFrac = Field(S, "bounceFrac");
            F.BounceRand = Field(S, "bounceRand");
            F.Spacing = Field(S, "sparkSpacing");
            F.Length = Field(S, "sparkLength");
            F.Count = std::clamp(Int(Get(S, "sparkCount")), 0, 1024);
            F.LoopTime = Field(S, "loopTime");
            F.VelMin = Field(S, "velMin");
            F.VelMax = Field(S, "velMax");
            F.ConeFrac = std::clamp(Field(S, "velConeFrac", 1.0f), 0.0f, 1.0f);
            F.RestSpeed = Field(S, "restSpeed");
            F.BoostTime = Field(S, "boostTime");
            F.BoostFactor = Field(S, "boostFactor");
            El.Fountain = F;
        }
        if (const Json& T = Get(E, "trailDef"); T.is_object())
        {
            TrailDef D;
            D.ScrollTimeMsec = Int(Get(T, "scrollTimeMsec"));
            D.RepeatDist = std::max(0.0f, Field(T, "repeatDist"));
            if (const Json& V = Get(T, "verts"); V.is_array())
                for (const auto& X : V)
                {
                    if (!X.is_array() || X.size() < 5) break;
                    TrailDef::Vert Q{};
                    for (int K = 0; K < 5; K++)
                    {
                        const float F = Num(X[K]);
                        (K < 2 ? Q.Pos[K] : K < 4 ? Q.Normal[K - 2] : Q.U) = std::isfinite(F) ? std::clamp(F, -16.0f, 16.0f) : 0.0f;
                    }
                    D.Verts.push_back(Q);
                }
            // pairs of vertices it has
            if (const Json& I = Get(T, "inds"); I.is_array())
                for (size_t K = 0; K + 1 < I.size(); K += 2)
                {
                    const int A = Int(I[K]), B = Int(I[K + 1]);
                    if (A < 0 || B < 0 || A >= (int)D.Verts.size() || B >= (int)D.Verts.size()) continue;
                    D.Inds.push_back((uint16_t)A);
                    D.Inds.push_back((uint16_t)B);
                }
            El.Trail = std::move(D);
        }
        if (const Json& S = Get(E, "spotLightDef"); S.is_object())
        {
            LightShape& L = El.Light;
            L.Brightness = std::max(0.0f, Field(S, "brightness"));
            const float Length = std::max(0.0f, Field(S, "maxLength"));
            if (Get(S, "halfFovOuter").is_number())
            {
                // AW, MWR: half its angle (in degrees past a right angle's radians) and its reach
                float Half = std::fabs(Field(S, "halfFovOuter"));
                L.HalfFov = std::min(Half > 1.6f ? Half * 3.14159265f / 180.0f : Half, 1.5f);
                L.Reach = std::max(0.0f, Field(S, "radius"));
                if (L.Reach <= 0) L.Reach = Length;
            }
            else
            {
                const float Start = std::max(0.0f, Field(S, "startRadius")), End = std::max(0.0f, Field(S, "endRadius"));
                L.StartRadius = Start;
                L.Reach = Length;
                if (Length > 0 && End > Start) L.HalfFov = std::min(std::atan((End - Start) / Length), 1.5f);
            }
        }
    }

    // A particle sim's baked frames from the export's def (IwEffects.cpp: the particles' bytes
    // in base64); null when it has none or they do not add up
    std::shared_ptr<const ParticleSimData> ReadParticleSim(const Json& D, const std::string& Game)
    {
        if (!D.is_object()) return nullptr;
        auto S = std::make_shared<ParticleSimData>();
        S->Rate = Num(Get(D, "playbackRate"));
        if (!(S->Rate > 0) || S->Rate > 1000) S->Rate = 30;
        S->Duration = Num(Get(D, "duration"));
        // an export without it: every frame plays
        if (!(S->Duration > 0)) S->Duration = (float)Get(D, "frames").size() / S->Rate;
        S->PerParticle = Get(D, "evalVisStatePerParticle") == true;
        S->TableColor = Game != "ghosts";
        for (int K = 0; K < 3; K++)
        {
            S->Min[K] = Num(Get(Get(D, "min"), K));
            S->Delta[K] = Num(Get(Get(D, "boundsDelta"), K));
        }
        S->MaxWidth = Num(Get(D, "maxWidth"));
        S->MaxHeight = Num(Get(D, "maxHeight"));
        if (const Json& Cs = Get(D, "colors"); Cs.is_array())
            for (const auto& C : Cs) S->Colors.push_back({ Num(Get(C, 0)), Num(Get(C, 1)), Num(Get(C, 2)), Num(Get(C, 3)) });
        const Json& Data = Get(D, "particleData");
        if (!Data.is_string()) return nullptr;
        const std::vector<uint8_t> Bytes = Strings::FromBase64String(Data.get<std::string>());
        S->Particles.resize(Bytes.size() / 2);
        std::memcpy(S->Particles.data(), Bytes.data(), S->Particles.size() * 2);
        const size_t Count = S->Particles.size() / 16;
        if (const Json& Cells = Get(D, "particleCells"); Cells.is_string()) S->Cells = Strings::FromBase64String(Cells.get<std::string>());
        if (S->Cells.size() < Count * 2) S->Cells.clear();
        if (const Json& Fs = Get(D, "frames"); Fs.is_array())
            for (const auto& F : Fs)
            {
                const uint32_t First = (uint32_t)std::max(0, Int(Get(F, 0))), N = (uint32_t)std::max(0, Int(Get(F, 1)));
                S->Frames.push_back({ First, (uint32_t)std::min<size_t>(N, First < Count ? Count - First : 0) });
            }
        if (S->Frames.empty() || Count == 0) return nullptr;
        return S;
    }

    // A vector field element's fields into its effect's, as Ghosts' to WWII's code places them
    // (iw6 0x1402f7180, s2 0x14051f310): one at each of its particles, moved with it (the
    // simulator, Carrier), turned by its angles (AW and after), its strength its colour's alpha
    // over its life (base and amplitude lerped by a random of the effect instance), its boxes
    // times its scale (AW and after; base + a random * amplitude, 0 or less: 1). The means and the
    // element's base origin stay for a simulator without the carrier
    void ReadEffectField(const Json& E, const Element& El, Effect& Fx)
    {
        const Json& Vs = Get(E, "visuals");
        if (!Vs.is_array()) return;
        std::vector<float> Gain;
        float Scale = 0;
        for (const auto& S : El.Visual)
        {
            Gain.push_back((S.ColorBase[3] + S.ColorAmp[3]) / 2);
            Scale += (S.Scale.Base + S.Scale.Amp / 2) / El.Visual.size();
        }
        for (const auto& V : Vs)
        {
            std::vector<ForceField> Fs;
            if (!V.is_object() || !ReadVectorField(V, Fs)) continue;
            for (ForceField& F : Fs)
            {
                for (int K = 0; K < 3; K++)
                {
                    F.Origin[K] = El.Origin[K].Base;
                    F.Angles[K] = El.Angles[K].Base;
                }
                if (!F.World && F.Type != ForceField::Kind::Grid)
                {
                    const float P = El.Angles[0].Base, Y = El.Angles[1].Base;
                    F.Axis[0] = std::cos(P) * std::cos(Y), F.Axis[1] = std::cos(P) * std::sin(Y), F.Axis[2] = -std::sin(P);
                }
                F.ElementScale = Scale > 0 ? Scale : 1.0f;
                F.Scale = F.Scaled ? F.ElementScale : 1.0f;
                F.Carrier = (int)Fx.Elements.size();
                for (const auto& S : El.Visual)
                {
                    F.GainBase.push_back(S.ColorBase[3]);
                    F.GainAmp.push_back(S.ColorAmp[3]);
                    F.ScaleBase.push_back(S.Scale.Base);
                    F.ScaleAmp.push_back(S.Scale.Amp);
                }
                if (El.Group == SpawnGroup::Looping)
                {
                    float Mean = 0;
                    for (float G : Gain) Mean += G / Gain.size();
                    F.Gain = { Gain.empty() ? 1.0f : Mean };
                }
                else
                {
                    F.StartMsec = El.DelayMsec.Base;
                    F.LifeMsec = std::max(1.0f, El.LifeMsec.Base);
                    F.Gain = Gain;
                }
                Fx.Fields.push_back(std::move(F));
            }
        }
    }
    bool ReadTreyarch(const Json& J, Effect& Fx)
    {
        Fx.Name = Str(J, "name");
        Fx.LoopingLifeMsec = Int(Get(J, "loopingLifeMsec"));
        Fx.NonLoopingLifeMsec = Int(Get(J, "nonLoopingLifeMsec"));
        if (const auto B = J.find("boundingBoxDim"); B != J.end() && B->is_array() && B->size() >= 3)
        {
            for (int I = 0; I < 3; I++) Fx.BoundsHalf[I] = std::max(1.0f, std::fabs(Num((*B)[I])));
            Fx.BoundsKnown = true;
        }
        if (const auto C = J.find("boundingCenter"); C != J.end() && C->is_array() && C->size() >= 3)
            for (int I = 0; I < 3; I++) Fx.BoundsCenter[I] = Num((*C)[I]);
        else if (const auto S = J.find("boundingSphere"); S != J.end() && S->is_array() && S->size() >= 3)
            for (int I = 0; I < 3; I++) Fx.BoundsCenter[I] = Num((*S)[I]);

        const auto Els = J.find("elements");
        if (Els == J.end() || !Els->is_array()) return false;
        Fx.Timed = false;
        for (const auto& E : *Els)
        try
        {
            Element El;
            const std::string G = Str(E, "group");
            El.Group = G == "looping" ? SpawnGroup::Looping : G == "emission" ? SpawnGroup::Emission : SpawnGroup::OneShot;
            El.TypeName = Str(E, "type");
            El.Type = TypeOf(El.TypeName);
            ReadVisuals(E, El);
            if (!E.contains("spawn"))
            {
                // no timings (Cold War): each element one still particle, side by side along Y
                // (24 units apart, centred on the origin): what each draws, one next to the other
                El.Group = SpawnGroup::Looping;
                El.IntervalMsec = 1000;
                El.LifeMsec = { 1000, 0 };
                El.Visual.resize(2);
                for (auto& V : El.Visual) V.Size[0] = V.Size[1] = { 10, 0 };
                El.Origin[1] = { 24.0f * Fx.Elements.size() - 12.0f * (Els->size() - 1), 0 };
                El.Origin[2] = { 12, 0 };
                Fx.Elements.push_back(std::move(El));
                continue;
            }
            Fx.Timed = true;
            const Range Spawn = RangeOf(Get(E, "spawn"));
            if (El.Group == SpawnGroup::Looping)
            {
                El.IntervalMsec = std::max(1, (int)Spawn.Base);
                El.LoopCount = Spawn.Amp >= (float)INT_MAX || Spawn.Amp <= 0 ? 0 : (int)Spawn.Amp;
                if (E.contains("spawnLoopingSpawnCount")) El.PerInterval = RangeOf(Get(E, "spawnLoopingSpawnCount"));
                if (El.PerInterval.Base <= 0 && El.PerInterval.Amp <= 0) El.PerInterval = { 1, 0 };
            }
            else El.OneShotCount = Spawn;
            El.DelayMsec = RangeOf(Get(E, "spawnDelayMsec"));
            El.LifeMsec = RangeOf(Get(E, "lifeSpanMsec"));
            for (int I = 0; I < 3; I++)
            {
                El.Origin[I] = RangeOf(Get(Get(E, "spawnOrigin"), I));
                El.Angles[I] = RangeOf(Get(Get(E, "spawnAngles"), I));
                El.AngularVelocity[I] = RangeOf(Get(Get(E, "angularVelocity"), I));
            }
            const std::string Off = Str(E, "spawnOffset");
            El.Offset = Off == "sphere" ? SpawnOffset::Sphere : Off == "cylinder" ? SpawnOffset::Cylinder : SpawnOffset::None;
            El.OffsetRadius = RangeOf(Get(E, "spawnOffsetRadius"));
            El.OffsetHeight = RangeOf(Get(E, "spawnOffsetHeight"));
            const std::string Run = Str(E, "runRelativeTo");
            El.Relative = Run == "world" ? RunRelative::World : Run == "spawn" ? RunRelative::Spawn
                        : Run == "offset" ? RunRelative::Offset : RunRelative::Effect;
            El.InitialRotation = RangeOf(Get(E, "initialRotation"));
            El.Gravity = RangeOf(Get(E, "gravity"));
            El.NonUniformScale = HasFlag(E, "nonUniformScale");
            El.Collide = HasFlag(E, "useCollision");
            El.DieOnTouch = HasFlag(E, "dieOnTouch");
            // the speed it keeps on a bounce (Ghosts' to WWII's elasticity: debris 0.1 to 0.5)
            if (El.Collide) El.Bounce = RangeOf(Get(E, "elasticity"));
            El.UseEffectFields = HasFlag(E, "useVectorFields");
            // a physics model: the physics engine drops it (the world's gravity) and bounces it,
            // whatever its gravity graph (0 in Ghosts' breach debris)
            if (HasFlag(E, "modelUsesPhysics") && El.Gravity.Base == 0 && El.Gravity.Amp == 0)
            {
                El.Gravity = { 1, 0 };
                if (!El.Collide)
                {
                    El.Collide = true;
                    El.Bounce = { 0.3f, 0 };
                }
            }
            El.LitType = Int(Get(E, "litType"));
            if (const auto X = E.find("extraFlags"); X != E.end() && X->is_array())
                for (const auto& F : *X) El.UnderwaterOnly |= F.is_string() && F.get<std::string>() == "underwaterOnly";
            // Black Ops and II say which graphs move the element; III moves by both
            if (!E.contains("extraFlags"))
            {
                El.UseLocalVelocity = HasFlag(E, "hasVelocityGraphLocal");
                El.UseWorldVelocity = HasFlag(E, "hasVelocityGraphWorld");
            }
            if (const auto A = E.find("atlas"); A != E.end() && A->is_object())
            {
                const int Behavior = Int(Get(*A, "behavior"));
                El.AtlasStart = Behavior & 3;
                El.AtlasOverLife = (Behavior & 4) != 0;
                El.AtlasLoopLimited = (Behavior & 8) != 0;
                El.AtlasIndex = Int(Get(*A, "index"));
                El.AtlasFps = Int(Get(*A, "fps"));
                El.AtlasLoops = Int(Get(*A, "loopCount"));
                El.AtlasCols = 1 << std::clamp(Int(Get(*A, "colIndexBits")), 0, 8);
                El.AtlasRows = 1 << std::clamp(Int(Get(*A, "rowIndexBits")), 0, 8);
            }
            // animated materials (CoD1's animMap): their frames side by side, played from each
            // particle's birth at their rate, looping, when the element's own atlas does not play
            // them (the game plays them on its clock: the phase differs); all its materials alike
            if (!El.Materials.empty() && El.AtlasCols * El.AtlasRows <= 1 &&
                std::all_of(El.Materials.begin(), El.Materials.end(), [&](const Material& M) {
                    return M.Frames.size() > 1 && M.Frames.size() == El.Materials[0].Frames.size() && M.FrameRate == El.Materials[0].FrameRate; }))
            {
                El.AtlasCols = (int)El.Materials[0].Frames.size();
                El.AtlasRows = 1;
                El.AtlasStart = 0, El.AtlasIndex = 0, El.AtlasOverLife = El.AtlasLoopLimited = false;
                El.AtlasFps = std::max(1, (int)std::lround(El.Materials[0].FrameRate));
            }
            if (const auto V = E.find("velocitySamples"); V != E.end() && V->is_array())
                for (const auto& S : *V) El.Velocity.push_back(VelocityOf(S));
            if (const auto V = E.find("visualSamples"); V != E.end() && V->is_array())
                for (const auto& S : *V) El.Visual.push_back(VisualOf(S));
            El.OnDeath = Str(E, "fxOnDeath");
            El.OnImpact = Str(E, "fxOnImpact");
            El.Emitted = Str(E, "fxEmitted");
            El.Attached = Str(E, "fxAttached");
            El.EmitDist = RangeOf(Get(E, "emitDist"));
            El.EmitDistVariance = RangeOf(Get(E, "emitDistVariance"));
            ReadExtended(E, El);
            if (El.Type == ElemType::VectorField) ReadEffectField(E, El, Fx);
            // a particle sim: its baked frames, drawn as sprites of its material; without them
            // (an older export, a sim another zone holds) a puff of its material four times its
            // size around it
            if (El.TypeName == "particleSimAnimation")
            {
                if (const Json& Vs = Get(E, "visuals"); Vs.is_array())
                    for (const auto& V : Vs)
                        if (auto S = ReadParticleSim(Get(V, "particleSimDef"), Fx.Game))
                        {
                            El.Sim = std::move(S);
                            El.Type = ElemType::Billboard;
                            break;
                        }
                if (!El.Sim)
                    for (auto& V : El.Visual)
                        if (V.Scale.Base <= 0) V.Scale = { 4 * std::max(V.Size[0].Base, 1.0f), 0 };
            }
            Fx.Elements.push_back(std::move(El));
        }
        catch (const std::exception&) {}   // an element whose fields are not what the writer writes: left out
        return true;
    }
}

void ReadMaterial(const nlohmann::json& V, Material& M) { ReadMaterialFields(V, M); }

bool ReadVectorField(const nlohmann::json& V, std::vector<ForceField>& Out)
{
    const std::string Name = Str(V, "vectorField");
    const size_t Before = Out.size();
    if (const Json& Def = Get(V, "vectorFieldDef"); Def.is_object() && ReadFieldGrids(Def, Out))
    {
        for (size_t I = Before; I < Out.size(); I++) Out[I].Name = Name;
        return true;
    }
    ForceField F;
    F.Name = Name;
    if (Name.empty() || !GuessField(Name, F)) return false;
    Out.push_back(std::move(F));
    return true;
}

std::shared_ptr<const ParticleSimData> ReadParticleSimDef(const nlohmann::json& D, const std::string& Game) { return ReadParticleSim(D, Game); }

int Effect::OneShotMsec() const
{
    int Most = 0;
    for (const auto& E : Elements)
        if (E.Group != SpawnGroup::Looping)
            Most = std::max(Most, (int)(E.DelayMsec.Base + std::max(0.0f, E.DelayMsec.Amp) + E.LifeMsec.Base + std::max(0.0f, E.LifeMsec.Amp)));
    return Most;
}

bool Effect::Loops() const
{
    for (const auto& E : Elements)
        if (E.Group == SpawnGroup::Looping) return true;
    return false;
}

bool LoadEffect(const std::string& JsonPath, Effect& Out, std::string& Error)
{
    std::ifstream In(PathOf(JsonPath), std::ios::binary);
    if (!In)
    {
        Error = "cannot open " + JsonPath;
        return false;
    }
    Json J;
    try { J = Json::parse(In); }
    catch (const std::exception& Ex)
    {
        Error = std::string("not JSON: ") + Ex.what();
        return false;
    }
    Out = Effect{};
    Out.File = JsonPath;
    // the module system of Infinite Warfare and after (Games/IW/Vfx.h)
    if (Str(J, "format") == "vfx")
    {
        try { return Vfx::ReadPreview(J, Out, Error); }
        catch (const std::exception& Ex)
        {
            Error = std::string("unexpected JSON: ") + Ex.what();
            return false;
        }
    }
    if (!J.is_object() || !J.contains("elements"))
    {
        Error = "not an effect (no elements)";
        return false;
    }
    // the Treyarch layout, which the Infinity Ward games' writer (IwEffects.h) writes too, its
    // game named; another game's adapter would be picked here by the fields its writer sets
    // (Black Ops: a bounding sphere; II and III: a bounding centre; Cold War: no lifetimes)
    Out.Game = J.contains("game") ? Str(J, "game")
             : !J.contains("loopingLifeMsec") ? "coldwar" : J.contains("boundingSphere") ? "bo1" : "treyarch";
    try
    {
        if (!ReadTreyarch(J, Out))
        {
            Error = "elements not read";
            return false;
        }
        // Advanced Warfare and MWR keep an element's colour linear (smoke at 12/255, lit by the
        // light grid): shown in sRGB, both colours a particle picks between (base and amplitude,
        // VisualAt). A lit element (litType 2, 3) that blends is lit as a neutral sky and sun
        // would light it, 3 times its colour: a tint, grey smoke at 40/255 to 178/255, black
        // smoke at 1/255 to 10/255 (fire_lp_m_blacksmk); unlit, the grey smoke draws black
        if (Out.Game == "aw" || Out.Game == "mwr" || Out.Game == "mw2cr")
            for (auto& E : Out.Elements)
            {
                float Light = 1;   // the light it gets, linear
                const bool Blends = !E.Materials.empty() && std::none_of(E.Materials.begin(), E.Materials.end(), [](const Material& M) {
                    return M.Mode == Blend::Additive || M.Distortion || M.LightSprite; });
                if ((E.LitType == 2 || E.LitType == 3) && Blends) Light = 3;
                for (auto& V : E.Visual)
                    for (int I = 0; I < 3; I++)
                    {
                        const auto Srgb = [](float C) { C = std::clamp(C, 0.0f, 1.0f); return C <= 0.0031308f ? 12.92f * C : 1.055f * std::pow(C, 1 / 2.4f) - 0.055f; };
                        V.ColorBase[I] = Srgb(V.ColorBase[I] * Light);
                        V.ColorAmp[I] = Srgb(V.ColorAmp[I] * Light);
                    }
            }
    }
    catch (const std::exception& Ex)
    {
        Error = std::string("unexpected JSON: ") + Ex.what();
        return false;
    }
    return true;
}

// ---- Library

Library::Library(std::string Root) : RootDir(std::move(Root)) {}

std::shared_ptr<const Effect> Library::LoadRoot(const std::string& JsonPath, std::string& Error)
{
    auto Fx = std::make_shared<Effect>();
    if (!LoadEffect(JsonPath, *Fx, Error)) return nullptr;
    if (RootDir.empty())
    {
        // fx/<a>/<b>.json named "a/b": the root is as many folders up as the name has parts
        fs::path Dir = PathOf(JsonPath).parent_path();
        for (char C : Fx->Name)
            if (C == '/' || C == '\\') Dir = Dir.parent_path();
        RootDir = Text(Dir);
    }
    Complete(*Fx);
    Cache[Lower(Fx->Name)] = Fx;
    return Fx;
}

void Library::Complete(Effect& Fx) const
{
    // a vector field the effect's zone only names (Ghosts' to WWII's maps name the common zones'):
    // the grids that zone's export wrote (fx/vectorfields/<name>.json), placed as the guess was
    const auto FindField = [&](const std::string& Name) -> const std::vector<ForceField>& {
        std::string Key = Lower(Name);
        std::replace(Key.begin(), Key.end(), '\\', '/');
        if (const auto It = FieldFiles.find(Key); It != FieldFiles.end()) return It->second;
        std::vector<ForceField> Got;
        std::vector<std::string> Dirs{ RootDir };
        Dirs.insert(Dirs.end(), Extra.begin(), Extra.end());
        for (const auto& D : Dirs)
        {
            if (D.empty()) continue;
            for (const std::string& Rel : { "vectorfields/" + Key + ".json", Key + ".json" })
            {
                std::error_code Ec;
                const fs::path P = PathOf(D) / PathOf(Rel);
                if (!fs::exists(P, Ec)) continue;
                try
                {
                    std::ifstream In(P, std::ios::binary);
                    const Json J = Json::parse(In);
                    if (Get(J, "vectorFieldDef").is_object()) ReadVectorField(J, Got);
                }
                catch (const std::exception&) {}
                if (!Got.empty()) break;
            }
            if (!Got.empty()) break;
        }
        return FieldFiles[Key] = std::move(Got);
    };
    const auto Resolve = [&](std::vector<ForceField>& List) {
        std::vector<ForceField> Out;
        for (auto& F : List)
        {
            const std::vector<ForceField>* Got = F.Guessed && !F.Name.empty() ? &FindField(F.Name) : nullptr;
            if (!Got || Got->empty())
            {
                Out.push_back(std::move(F));
                continue;
            }
            for (ForceField G : *Got)
            {
                std::copy(F.Origin, F.Origin + 3, G.Origin);
                std::copy(F.Angles, F.Angles + 3, G.Angles);
                G.Name = F.Name;
                G.Gain = F.Gain;
                G.GainOverParticle = F.GainOverParticle;
                G.StartMsec = F.StartMsec;
                G.LifeMsec = F.LifeMsec;
                G.ElementScale = F.ElementScale;
                G.Scale = G.Scaled ? F.ElementScale : 1.0f;
                G.Carrier = F.Carrier;
                G.GainBase = F.GainBase, G.GainAmp = F.GainAmp, G.ScaleBase = F.ScaleBase, G.ScaleAmp = F.ScaleAmp;
                Out.push_back(std::move(G));
            }
        }
        List = std::move(Out);
    };
    Resolve(Fx.Fields);
    for (auto& E : Fx.Elements) Resolve(E.Fields);

    // a material the effect's zone only named: as the zone that defines it wrote it
    if (Materials)
        for (auto& E : Fx.Elements)
            for (auto& M : E.Materials)
            {
                const Material* Def = Materials->FindMaterial(M.Name);
                if (!Def) continue;
                if (M.Images.empty())
                {
                    const std::string Name = M.Name;
                    M = *Def;
                    M.Name = Name;
                }
                else if (M.Techset.empty() && M.AtlasRows == 0 && Def->AtlasRows > 0)
                {
                    // a name-only material whose images were found elsewhere: its techset and atlas
                    // as the defining zone wrote them
                    auto Images = std::move(M.Images);
                    M = *Def;
                    if (M.Images.empty()) M.Images = std::move(Images);
                }
            }
    // an element spawned on a mesh: the exported model's triangles (at most 65536), their areas summed
    if (Materials)
        for (auto& E : Fx.Elements)
            for (const auto& Name : E.MeshModels)
            {
                const std::string Path = Name.empty() ? std::string() : Materials->FindModel(Name);
                PreviewGeometry G;
                if (Path.empty() || !LoadPreviewGeometry({ Path }, G)) continue;
                const size_t Tris = std::min<size_t>(G.Idx.size() / 3, 65536);
                for (size_t T = 0; T < Tris; T++)
                {
                    float V[9];
                    bool Ok = true;
                    for (int K = 0; K < 3; K++)
                    {
                        const size_t I = G.Idx[T * 3 + K];
                        Ok &= I * 3 + 2 < G.Pos.size();
                        for (int A = 0; A < 3 && Ok; A++) V[K * 3 + A] = G.Pos[I * 3 + A];
                    }
                    if (!Ok) continue;
                    const float Ux = V[3] - V[0], Uy = V[4] - V[1], Uz = V[5] - V[2], Wx = V[6] - V[0], Wy = V[7] - V[1], Wz = V[8] - V[2];
                    const float Cx = Uy * Wz - Uz * Wy, Cy = Uz * Wx - Ux * Wz, Cz = Ux * Wy - Uy * Wx;
                    const float Area = 0.5f * std::sqrt(Cx * Cx + Cy * Cy + Cz * Cz);
                    if (!(Area > 0) || !std::isfinite(Area)) continue;
                    E.MeshTriangles.insert(E.MeshTriangles.end(), V, V + 9);
                    E.MeshArea.push_back((E.MeshArea.empty() ? 0.0f : E.MeshArea.back()) + Area);
                }
            }
    // an element whose grid is its material's
    for (auto& E : Fx.Elements)
        if (E.AtlasFromMaterial && E.AtlasCols * E.AtlasRows <= 1)
            for (const auto& M : E.Materials)
                if (M.AtlasRows * M.AtlasCols > 1)
                {
                    E.AtlasRows = M.AtlasRows;
                    E.AtlasCols = M.AtlasCols;
                    break;
                }
}

std::shared_ptr<const Effect> Library::ByName(const std::string& Name)
{
    if (Name.empty()) return nullptr;
    std::string Key = Lower(Name);
    std::replace(Key.begin(), Key.end(), '\\', '/');
    if (const auto It = Cache.find(Key); It != Cache.end()) return It->second;
    std::shared_ptr<Effect> Fx;
    std::vector<std::string> Dirs{ RootDir };
    Dirs.insert(Dirs.end(), Extra.begin(), Extra.end());
    for (const auto& D : Dirs)
    {
        if (D.empty()) continue;
        std::error_code Ec;
        const fs::path P = PathOf(D) / PathOf(Key + ".json");
        if (!fs::exists(P, Ec)) continue;
        auto Loaded = std::make_shared<Effect>();
        std::string Error;
        if (LoadEffect(Text(P), *Loaded, Error))
        {
            Complete(*Loaded);
            Fx = Loaded;
            break;
        }
    }
    Cache[Key] = Fx;
    return Fx;
}

// ---- TextureIndex

void TextureIndex::AddFolder(const std::string& Dir)
{
    if (Dir.empty() || std::find(Folders.begin(), Folders.end(), Dir) != Folders.end()) return;
    Folders.push_back(Dir);
    std::error_code Ec;
    const fs::path Root = PathOf(Dir);
    if (!fs::is_directory(Root, Ec)) return;
    // Walked with FindFirstFileEx (a game's export is tens of thousands of files; a name is only
    // converted when it is kept), in the order recursive_directory_iterator walks: a folder's
    // entries in turn, each subfolder entered when met.
    const auto IsExt = [](const wchar_t* Dot, const wchar_t* Ext) { return Dot && _wcsicmp(Dot, Ext) == 0; };
    std::function<void(const std::wstring&, int)> Walk = [&](const std::wstring& Folder, int Depth) {
        WIN32_FIND_DATAW Fd{};
        const HANDLE Find = FindFirstFileExW((Folder + L"\\*").c_str(), FindExInfoBasic, &Fd, FindExSearchNameMatch, nullptr,
                                             FIND_FIRST_EX_LARGE_FETCH);
        if (Find == INVALID_HANDLE_VALUE) return;
        do
        {
            const wchar_t* Name = Fd.cFileName;
            if (Fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (std::wcscmp(Name, L".") == 0 || std::wcscmp(Name, L"..") == 0 || (Fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    continue;
                // an export's anims and sounds hold nothing an effect draws: not walked
                if (Depth == 0 && (_wcsicmp(Name, L"anims") == 0 || _wcsicmp(Name, L"sounds") == 0)) continue;
                Walk(Folder + L"\\" + Name, Depth + 1);
                continue;
            }
            const wchar_t* Dot = std::wcsrchr(Name, L'.');
            if (!Dot) continue;
            const bool Dds = IsExt(Dot, L".dds");
            const bool Image = Dds || IsExt(Dot, L".png") || IsExt(Dot, L".tga") || IsExt(Dot, L".tiff") || IsExt(Dot, L".tif");
            const bool Model = !Image && (IsExt(Dot, L".semodel") || IsExt(Dot, L".cast") || IsExt(Dot, L".xmodel_export"));
            const bool JsonFile = !Image && !Model && IsExt(Dot, L".json");
            if (!Image && !Model && !JsonFile) continue;
            const fs::path File = fs::path(Folder) / Name;
            if (JsonFile)
            {
                // <game>/materials/...: the material kind's files, by the name each holds (not the
                // models' <model>.materials.json sidecars, a thousand of them in a game)
                if (Lower(Text(fs::path(Folder))).find("materials") == std::string::npos) continue;
                std::ifstream In(File, std::ios::binary);
                Json J;
                try { J = Json::parse(In); }
                catch (const std::exception&) { continue; }
                if (!J.is_object() || !J.contains("images") || !J.contains("name")) continue;
                Material M;
                M.Name = Str(J, "name");
                try { ReadMaterialFields(J, M); }
                catch (const std::exception&) { continue; }
                if (!M.Name.empty()) MaterialFiles.emplace(Lower(M.Name), std::move(M));
                continue;
            }
            std::string Stem = Lower(Strings::ToNormalString(std::wstring(Name, Dot)));
            if (Model)
            {
                // models/<name>/<name>_LOD0.<ext>: the model's first LOD, by its name
                const size_t Lod = Stem.rfind("_lod");
                if (Lod != std::string::npos && Lod + 5 == Stem.size() && std::isdigit((unsigned char)Stem.back()))
                {
                    if (Stem.back() != '0') continue;
                    Stem.erase(Lod);
                }
                if (!Stem.empty()) ModelFiles.emplace(Stem, Text(File));
                continue;
            }
            if (Stem.empty()) continue;
            // a DDS (mips, block compressed) before the others; the first copy found otherwise
            const auto Old = Files.find(Stem);
            const auto IsDdsPath = [](const std::string& P) { return P.size() >= 4 && Lower(P.substr(P.size() - 4)) == ".dds"; };
            if (Old == Files.end()) Files.emplace(std::move(Stem), Text(File));
            else if (Dds && !IsDdsPath(Old->second)) Old->second = Text(File);
        } while (FindNextFileW(Find, &Fd));
        FindClose(Find);
    };
    Walk(Root.wstring(), 0);
}

const Material* TextureIndex::FindMaterial(const std::string& Name) const
{
    std::string N = Lower(Name);
    if (!N.empty() && N[0] == ',') N.erase(0, 1);
    const auto It = MaterialFiles.find(N);
    return It == MaterialFiles.end() ? nullptr : &It->second;
}

std::string TextureIndex::FindModel(const std::string& ModelName) const
{
    std::string N = Lower(ModelName);
    if (!N.empty() && N[0] == ',') N.erase(0, 1);   // another zone's
    // a name's folder is part of its file's name (WWII's me/rubble_1: me_rubble_1), or left out of it
    std::string Flat = N;
    std::replace_if(Flat.begin(), Flat.end(), [](char C) { return C == '/' || C == '\\'; }, '_');
    if (const auto Named = ModelFiles.find(Flat); Named != ModelFiles.end()) return Named->second;
    if (const size_t Slash = N.find_last_of("/\\"); Slash != std::string::npos) N = N.substr(Slash + 1);
    const auto It = ModelFiles.find(N);
    return It == ModelFiles.end() ? std::string() : It->second;
}

std::string TextureIndex::FindImage(const std::string& ImageName) const
{
    std::string N = Lower(ImageName);
    if (!N.empty() && N[0] == ',') N.erase(0, 1);
    if (const size_t Slash = N.find_last_of("/\\"); Slash != std::string::npos) N = N.substr(Slash + 1);
    const auto It = Files.find(N);
    return It == Files.end() ? std::string() : It->second;
}

std::string TextureIndex::Find(const Material& M) const
{
    for (const auto& I : M.Images)
        if (std::string P = FindImage(I); !P.empty()) return P;
    // by name: gfx_fxt_x (Black Ops) or gfx_x (Black Ops III) -> fxt_x, then without its last
    // _suffix, again, as long as something is left (gfx_fire_flicker_base_1_anim_em -> fxt_fire_flicker_base_1_anim)
    std::string N = Lower(M.Name);
    if (const size_t Slash = N.find_last_of("/\\"); Slash != std::string::npos) N = N.substr(Slash + 1);
    std::vector<std::string> Bases{ N };
    if (N.rfind("gfx_fxt_", 0) == 0) Bases.push_back(N.substr(4));
    else if (N.rfind("gfx_", 0) == 0) Bases.push_back("fxt_" + N.substr(4));
    if (N.rfind("mc/", 0) == 0) Bases.push_back(N.substr(3));
    for (int Trim = 0; Trim < 4; Trim++)
    {
        for (const auto& B : Bases)
            if (std::string P = FindImage(B); !P.empty()) return P;
        bool Any = false;
        for (auto& B : Bases)
            if (const size_t U = B.find_last_of('_'); U != std::string::npos && U > 4)
            {
                B.erase(U);
                Any = true;
            }
        if (!Any) break;
    }
    return std::string();
}

std::vector<std::string> GameFolders(const std::string& JsonPath)
{
    // <out>/<game>/fx/...: the game folder is the one above the nearest "fx" - or above a farther
    // one beside the images or the materials (the Infinity Ward games name effects fx/...)
    std::vector<std::string> Out;
    std::error_code Ec;
    fs::path P = PathOf(JsonPath).parent_path(), Fx;
    for (; !P.empty() && P.has_parent_path() && P.parent_path() != P; P = P.parent_path())
        if (Lower(Text(P.filename())) == "fx")
        {
            const bool Beside = fs::is_directory(P.parent_path() / "images", Ec) || fs::is_directory(P.parent_path() / "materials", Ec);
            if (Fx.empty() || Beside) Fx = P;
            if (Beside) break;
        }
    if (Fx.empty()) return Out;
    const fs::path Game = Fx.parent_path();
    Out.push_back(Text(Game));
    // <out2>/<game> beside <out>: another export of the same game (its common zone)
    const fs::path Export = Game.parent_path(), Above = Export.parent_path();
    const fs::path Id = Game.filename();
    if (Above.empty() || Above == Export) return Out;
    int Seen = 0;
    for (auto It = fs::directory_iterator(Above, Ec); !Ec && It != fs::directory_iterator() && Seen < 256; It.increment(Ec), Seen++)
    {
        if (!It->is_directory(Ec) || It->path() == Export) continue;
        const fs::path Other = It->path() / Id;
        if (fs::is_directory(Other / "images", Ec) || fs::is_directory(Other / "fx", Ec)) Out.push_back(Text(Other));
    }
    return Out;
}
}
