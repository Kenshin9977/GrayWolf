#include "stdafx.h"

#include "Vfx.h"

#include "ExportNaming.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Vfx
{
namespace
{
    using Json = nlohmann::ordered_json;
    using ExportNaming::At;

    constexpr int MaxCount = 1 << 16;      // a count beyond is not one (a wrong layout)
    constexpr int MaxKeys = 4096;

    const char* const GroupNames[] = { "init", "update", "test" };

    std::string Hex(uint64_t V, int Digits)
    {
        char B[24];
        std::snprintf(B, sizeof(B), "0x%0*llx", Digits, (unsigned long long)V);
        return B;
    }

    // a float as JSON: a NaN or infinity (an uninitialised field) as null
    Json Num(float F) { return std::isfinite(F) ? Json(F) : Json(nullptr); }

    std::string Base64(const uint8_t* P, size_t N)
    {
        static const char* const A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string Out;
        Out.reserve((N + 2) / 3 * 4);
        for (size_t I = 0; I < N; I += 3)
        {
            const uint32_t V = (uint32_t)P[I] << 16 | (I + 1 < N ? (uint32_t)P[I + 1] << 8 : 0) | (I + 2 < N ? P[I + 2] : 0);
            Out += A[V >> 18 & 63];
            Out += A[V >> 12 & 63];
            Out += I + 1 < N ? A[V >> 6 & 63] : '=';
            Out += I + 2 < N ? A[V & 63] : '=';
        }
        return Out;
    }

    struct Reader
    {
        const Treyarch::EffectZone& Z;
        const Layout& L;
        Counts& C;
        const std::function<std::string(uint64_t)>& Outside;

        ByteView Image() const { return *Z.Image; }
        bool Holds(int64_t O, int64_t N) const { return O >= 0 && N >= 0 && (uint64_t)(O + N) <= Image().size(); }
        uint64_t Ptr(int64_t O) const { return Holds(O, 8) ? At<uint64_t>(Image(), O) : 0; }
        template <class T> T Get(int64_t O) const { return Holds(O, sizeof(T)) ? At<T>(Image(), O) : T{}; }

        // an asset's name through its header (its first field the name pointer; "," a reference)
        std::string Asset(uint64_t Address) const
        {
            if (Z.Off(Address) < 0) return Address && Outside ? Outside(Address) : std::string();
            return Z.Asset(Address);
        }

        // ScaleAt: where its scale is (-1: the curve's +0xc, -2: none, 1)
        Json Curve(int64_t O, int64_t ScaleAt = -1) const
        {
            const uint64_t Keys = Ptr(O);
            const int32_t N = Get<int32_t>(O + 8);
            Json J{ { "scale", ScaleAt == -2 ? Json(1.0f) : Num(Get<float>(ScaleAt >= 0 ? ScaleAt : O + 12)) } };
            Json K = Json::array();
            const int64_t At = Z.Off(Keys);
            if (N > 0 && N <= MaxKeys && Holds(At, (int64_t)N * 16))
                for (int32_t I = 0; I < N; I++) K.push_back(Json::array({ Num(Get<float>(At + I * 16)), Num(Get<float>(At + I * 16 + 4)) }));
            J["keys"] = std::move(K);
            return J;
        }

        Json Value(int64_t O, FieldType T) const
        {
            switch (T)
            {
            case FieldType::U8: return Get<uint8_t>(O);
            case FieldType::Bool: return Get<uint8_t>(O) != 0;
            case FieldType::U16: return Get<uint16_t>(O);
            case FieldType::U32: return Get<uint32_t>(O);
            case FieldType::I32: return Get<int32_t>(O);
            case FieldType::F32: return Num(Get<float>(O));
            case FieldType::Hex32: return Hex(Get<uint32_t>(O), 8);
            case FieldType::Hex64: return Hex(Get<uint64_t>(O), 16);
            case FieldType::Range: return Json::array({ Num(Get<float>(O)), Num(Get<float>(O + 4)) });
            case FieldType::IntRange: return Json::array({ Get<int32_t>(O), Get<int32_t>(O + 4) });
            case FieldType::Vec4:
                return Json::array({ Num(Get<float>(O)), Num(Get<float>(O + 4)), Num(Get<float>(O + 8)), Num(Get<float>(O + 12)) });
            case FieldType::Curve: return Curve(O);
            case FieldType::CurveArray: break;   // CurvesOf
            case FieldType::Bytes: break;        // BytesOf
            }
            return nullptr;
        }
        // the bytes a Bytes field points at, as hex (null when the zone does not hold them)
        Json BytesOf(int64_t Base, const Field& F) const
        {
            const int64_t At = Z.Off(Ptr(Base + F.Offset));
            const uint32_t N = F.Scale >= 0 ? Get<uint32_t>(Base + F.Scale) : (uint32_t)std::max(0, F.Count);
            if (N == 0 || N > (1u << 20) || !Holds(At, N)) return nullptr;
            std::string Hex;
            Hex.reserve((size_t)N * 2);
            static const char Digits[] = "0123456789abcdef";
            for (uint32_t I = 0; I < N; I++)
            {
                const uint8_t B = Image()[(size_t)(At + I)];
                Hex += Digits[B >> 4];
                Hex += Digits[B & 15];
            }
            return Hex;
        }
        static int64_t Width(FieldType T)
        {
            switch (T)
            {
            case FieldType::U8: case FieldType::Bool: return 1;
            case FieldType::U16: return 2;
            case FieldType::Hex64: case FieldType::Range: case FieldType::IntRange: return 8;
            case FieldType::Vec4: case FieldType::Curve: return 16;
            default: return 4;
            }
        }
        // a field's curves (Curve: Count in place; CurveArray: Count behind a pointer, scales apart)
        void CurvesOf(int64_t Base, const Field& F, Json& Out) const
        {
            if (F.Type == FieldType::Curve)
                for (int I = 0; I < F.Count; I++) Out.push_back(Curve(Base + F.Offset + I * 16));
            if (F.Type != FieldType::CurveArray) return;
            const int64_t Arr = Z.Off(Ptr(Base + F.Offset));
            for (int I = 0; Arr >= 0 && I < F.Count; I++)
                Out.push_back(Curve(Arr + I * 16, F.Scale >= 0 ? Base + F.Scale + I * 4 : -2));
        }
        void Fields(Json& Out, int64_t Base, const std::vector<Field>& Fs) const
        {
            for (const Field& Fd : Fs)
            {
                Field F = Fd;
                if (F.Via >= 0)
                {
                    // through the pointer the parent holds there
                    const int64_t To = Z.Off(Ptr(Base + F.Via));
                    if (To < 0)
                    {
                        Out[F.Name] = nullptr;
                        continue;
                    }
                    F.Offset += To - Base;
                }
                if (F.Type == FieldType::CurveArray)
                {
                    Json A = Json::array();
                    CurvesOf(Base, F, A);
                    Out[F.Name] = std::move(A);
                    continue;
                }
                if (F.Type == FieldType::Bytes)
                {
                    Out[F.Name] = BytesOf(Base, F);
                    continue;
                }
                if (F.Count <= 1)
                {
                    Out[F.Name] = Value(Base + F.Offset, F.Type);
                    continue;
                }
                Json A = Json::array();
                for (int I = 0; I < F.Count; I++) A.push_back(Value(Base + F.Offset + I * Width(F.Type), F.Type));
                Out[F.Name] = std::move(A);
            }
        }

        // a particle sim held whole by the zone (Layout::ParticleSimSize; Infinite Warfare's 0x78,
        // the iw7 tables): name, material 8, the header of Ghosts' to WWII's at 0x10 (playbackRate,
        // duration, frameCount, min, boundsDelta, maxWidth, maxHeight, colorTableSize,
        // particleDataCount 0x40; then a u32 of its own, evalVisStatePerParticle 0x48 and
        // sortParticlesAtRuntime 0x49), particles 0x50 (0x20 each, their u16s), frames 0x68, colours
        // 0x70. Its own arrays, read by the draws (sprites 0x140a931a0, models 0x140a91420): 0x58
        // (8 bytes a particle, under u8 0x4a), an oriented sprite's or a model's angles about x and y
        // beside the particle's own about z {u16, u16 of 2 pi, s16, s16 the change to the next frame,
        // of pi}; 0x60 (2, under 0x4b), its atlas cell or model in this frame and the next. The game
        // decodes the rest as Ghosts' to WWII's (0x140a95550). Null when not whole here
        Json ParticleSimDef(int64_t O) const
        {
            if (!Holds(O, L.ParticleSimSize) || Z.String(Ptr(O)).starts_with(",")) return nullptr;
            const uint32_t Frames = Get<uint32_t>(O + 0x18), Colors = Get<uint32_t>(O + 0x3c), Count = Get<uint32_t>(O + 0x40);
            if (Frames == 0 || Frames > 100000 || Colors > 1000000 || Count == 0 || Count > (1u << 24)) return nullptr;
            const int64_t P = Z.Off(Ptr(O + 0x50)), F = Z.Off(Ptr(O + 0x68)), C = Colors ? Z.Off(Ptr(O + 0x70)) : 0;
            if (!Holds(P, 0x20 * (int64_t)Count) || !Holds(F, 8 * (int64_t)Frames) || (Colors && !Holds(C, 16 * (int64_t)Colors))) return nullptr;
            const auto Vec3 = [&](int64_t At_) { return Json::array({ Num(Get<float>(At_)), Num(Get<float>(At_ + 4)), Num(Get<float>(At_ + 8)) }); };
            Json J{ { "playbackRate", Num(Get<float>(O + 0x10)) }, { "duration", Num(Get<float>(O + 0x14)) }, { "frameCount", Frames },
                    { "min", Vec3(O + 0x1c) }, { "boundsDelta", Vec3(O + 0x28) }, { "maxWidth", Num(Get<float>(O + 0x34)) },
                    { "maxHeight", Num(Get<float>(O + 0x38)) }, { "evalVisStatePerParticle", Get<uint8_t>(O + 0x48) != 0 },
                    { "sortParticlesAtRuntime", Get<uint8_t>(O + 0x49) != 0 } };
            Json Fs = Json::array();
            for (uint32_t I = 0; I < Frames; I++) Fs.push_back(Json::array({ Get<uint32_t>(F + 8 * I), Get<uint32_t>(F + 8 * I + 4) }));
            J["frames"] = std::move(Fs);
            Json Cs = Json::array();
            for (uint32_t I = 0; I < Colors; I++)
                Cs.push_back(Json::array({ Num(Get<float>(C + 16 * I)), Num(Get<float>(C + 16 * I + 4)), Num(Get<float>(C + 16 * I + 8)), Num(Get<float>(C + 16 * I + 12)) }));
            J["colors"] = std::move(Cs);
            J["particleCount"] = Count;
            J["particleData"] = Base64(Image().data() + P, 0x20 * (size_t)Count);
            const auto Own = [&](const char* Key, int64_t Flag, int64_t Field, int64_t Each) {
                const int64_t A = Get<uint8_t>(O + Flag) ? Z.Off(Ptr(O + Field)) : -1;
                if (Holds(A, Each * Count)) J[Key] = Base64(Image().data() + A, (size_t)(Each * Count));
            };
            Own("particleAnglesXY", 0x4a, 0x58, 8);
            Own("particleCells", 0x4b, 0x60, 2);
            return J;
        }

        // a vector field held whole by the zone (Layout::VectorFieldSub; Infinite Warfare's, the
        // iw7 tables: AW's 0x30 head, its sub fields of 0x50): IwEffects.cpp's vectorFieldDef
        Json VectorFieldDef(int64_t O) const
        {
            if (!Holds(O, 0x30) || Z.String(Ptr(O)).starts_with(",")) return nullptr;
            const uint32_t Count = Get<uint32_t>(O + 0x28);
            const int64_t First = Z.Off(Ptr(O + 8));
            if (Count == 0 || Count > 64 || !Holds(First, Count * L.VectorFieldSub)) return nullptr;
            const auto Vec3 = [&](int64_t At_) { return Json::array({ Num(Get<float>(At_)), Num(Get<float>(At_ + 4)), Num(Get<float>(At_ + 8)) }); };
            Json Subs = Json::array();
            for (uint32_t I = 0; I < Count; I++)
            {
                const int64_t S = First + I * L.VectorFieldSub;
                uint64_t Cells = 1;
                Json N = Json::array();
                for (int K = 0; K < 3; K++)
                {
                    const uint32_t V = Get<uint32_t>(S + 0x2c + 4 * K);
                    Cells *= V;
                    N.push_back(V);
                }
                const int64_t D = Z.Off(Ptr(S));
                if (Cells == 0 || Cells > (1u << 20) || !Holds(D, (int64_t)Cells * 16)) continue;
                const uint32_t Type = Get<uint32_t>(S + 0x3c);
                Json J{ { "type", Type == 1 ? Json("force") : Type == 2 ? Json("velocity") : Json(Type) }, { "flags", Get<uint32_t>(S + 0x38) },
                        { "min", Vec3(S + 8) }, { "max", Vec3(S + 0x14) }, { "cellSize", Vec3(S + 0x20) }, { "numEntries", std::move(N) } };
                Json Cs = Json::array();
                for (uint64_t C = 0; C < Cells * 4; C++) Cs.push_back(Num(Get<float>(D + 4 * (int64_t)C)));
                J["data"] = std::move(Cs);
                Subs.push_back(std::move(J));
            }
            if (Subs.empty()) return nullptr;
            // turned and scaled by its element as AW's to WWII's code does: not read in iw7's
            return Json{ { "worldBounds", Json{ { "min", Vec3(O + 0x10) }, { "max", Vec3(O + 0x1c) } } }, { "flags", Get<uint32_t>(O + 0x2c) },
                         { "turned", true }, { "scaled", true }, { "subFields", std::move(Subs) } };
        }

        // one linked asset entry, by what the module's list holds
        Json Linked(AssetKind K, int64_t E) const
        {
            const auto Material = [&](uint64_t A) {
                Json V;
                const std::string N = Asset(A);
                if (N.empty()) return V;
                V["material"] = N;
                // a name-only header (",name"; a hashed title's: its atlas 0 x 0): defined in another
                // zone, its atlas and techset there
                const int64_t O = Z.Off(A);
                const std::string Raw = O >= 0 ? Z.String(Ptr(O)) : std::string();
                const bool Reference = !Raw.empty() && Raw[0] == ',';
                if (!Reference && O >= 0 && L.MaterialAtlasRows >= 0 && L.MaterialAtlasCols >= 0)
                    if (const uint8_t Rows = Get<uint8_t>(O + L.MaterialAtlasRows), Cols = Get<uint8_t>(O + L.MaterialAtlasCols); Rows > 0 && Cols > 0)
                        V["atlas"] = Json::array({ Rows, Cols });
                // defined in another zone (a name-only header here): pulled from there
                Treyarch::EffectZone::MaterialInfo M;
                if (Z.AddMaterial(V, N, A, Reference, &M))
                    for (const auto& I : M.Images)
                        if (!I.Name.empty() && I.Name[0] != '$') C.Images.insert(I.Name);
                return V;
            };
            switch (K)
            {
            case AssetKind::Material: return Material(Ptr(E));
            case AssetKind::Decal:
            {
                // three materials (ParticleMarkVisuals)
                Json A = Json::array();
                for (int I = 0; I < 3; I++)
                    if (Json V = Material(Ptr(E + 8 * I)); !V.is_null()) A.push_back(std::move(V));
                return Json{ { "decal", std::move(A) } };
            }
            case AssetKind::Sound: return Json{ { "sound", Z.String(Ptr(E)) } };
            case AssetKind::SoundHash:
            {
                const uint64_t H = Get<uint64_t>(E);
                if (H == 0) return nullptr;
                return Json{ { "sound", Outside ? Outside(H | (1ull << 63)) : Hex(H, 16) } };
            }
            case AssetKind::Physics: return Json{ { "physicsPipeline", Asset(Ptr(E)) }, { "physicsShape", Asset(Ptr(E + 8)) } };
            case AssetKind::ParticleSim:
                if (L.ParticleSimSize > 0)
                {
                    Json J{ { "particleSim", Asset(Ptr(E)) } };
                    if (Json D = ParticleSimDef(Z.Off(Ptr(E))); !D.is_null()) J["particleSimDef"] = std::move(D);
                    return J;
                }
                break;
            case AssetKind::VectorField:
                if (L.VectorFieldSub > 0)
                {
                    Json J{ { "vectorField", Asset(Ptr(E)) } };
                    if (Json D = VectorFieldDef(Z.Off(Ptr(E))); !D.is_null()) J["vectorFieldDef"] = std::move(D);
                    return J;
                }
                break;
            default: break;
            }
            const char* Key = K == AssetKind::Model ? "model" : K == AssetKind::Effect ? "effect" : K == AssetKind::VectorField ? "vectorField"
                            : K == AssetKind::LightDef ? "lightDef" : K == AssetKind::ParticleSim ? "particleSim" : "asset";
            return Json{ { Key, Asset(Ptr(E)) } };
        }

        Json ModuleJson(int64_t M) const
        {
            const int Id = Get<uint16_t>(M + L.ModuleType);
            int64_t D = M + L.ModuleData;
            if (L.ModuleDataPointer) D = Z.Off(Ptr(M + L.ModuleData));
            const Module* T = L.Find(Id);
            Json J{ { "module", T ? T->Name : "unknown" }, { "id", Id } };
            C.Modules++;
            if (T == nullptr || D < 0)
            {
                C.Unknown++;
                C.UnknownIds[Id]++;
                // its bytes as they are, for a later reading
                const int64_t N = L.ModuleDataPointer ? 0x40 : L.ModuleSize - L.ModuleData;
                std::string Raw;
                for (int64_t I = 0; D >= 0 && I < N && Holds(D + I, 1); I++)
                {
                    char B[4];
                    std::snprintf(B, sizeof(B), "%02x", Image()[(size_t)(D + I)]);
                    Raw += B;
                }
                J["raw"] = Raw;
                return J;
            }
            J["flags"] = Hex(Get<uint32_t>(D + L.ModuleFlags), 8);
            // the module's curves gathered, in field order
            Json Curves = Json::array();
            std::vector<Field> Plain;
            for (const Field& F : T->Fields)
                if (F.Type == FieldType::Curve || F.Type == FieldType::CurveArray) CurvesOf(D, F, Curves);
                else Plain.push_back(F);
            Fields(J, D, Plain);
            if (!Curves.empty()) J["curves"] = std::move(Curves);
            if (T->AssetList >= 0)
            {
                Json A = Json::array();
                const int64_t List = Z.Off(Ptr(D + T->AssetList));
                const int32_t N = Get<int32_t>(D + T->AssetList + 8);
                if (N > 0 && List < 0) C.AssetListsOutside++;
                for (int32_t I = 0; List >= 0 && N > 0 && N < MaxCount && I < N && Holds(List + I * L.AssetSize, L.AssetSize); I++)
                    if (Json V = Linked(T->Assets, List + I * L.AssetSize); !V.is_null()) A.push_back(std::move(V));
                    else C.AssetsUnnamed++;
                J["assets"] = std::move(A);
            }
            else if (T->AssetAt >= 0 && Ptr(D + T->AssetAt) != 0)
                J["assets"] = Json::array({ Linked(T->Assets, D + T->AssetAt) });
            return J;
        }

        bool State(int64_t S, Json& Out) const
        {
            const uint32_t Type = Get<uint32_t>(S + L.StateElementType);
            // an id the game does not name: the number itself
            const bool Named = Type < L.ElementTypes.size() && L.ElementTypes[Type] && *L.ElementTypes[Type];
            Out["elementType"] = Named ? Json(L.ElementTypes[Type]) : Json(Type);
            Fields(Out, S, L.StateFields);
            const int64_t Groups = Z.Off(Ptr(S + L.StateGroups));
            if (Groups < 0) return false;
            for (int G = 0; G < L.GroupCount && G < 3; G++)
            {
                const int64_t Gp = Groups + G * L.GroupSize;
                const int32_t N = Get<int32_t>(Gp + L.GroupModuleCount);
                Json Mods = Json::array();
                const int64_t Arr = Z.Off(Ptr(Gp + L.GroupModules));
                if (N < 0 || N > MaxCount || (N > 0 && !Holds(Arr, (int64_t)N * L.ModuleSize))) return false;
                for (int32_t I = 0; I < N; I++) Mods.push_back(ModuleJson(Arr + I * L.ModuleSize));
                Out[GroupNames[G]] = std::move(Mods);
            }
            C.States++;
            return true;
        }
    };
}

const Module* Layout::Find(int Id) const
{
    for (const Module& M : Modules)
        if (M.Id == Id) return &M;
    return nullptr;
}

void AddAtlas(nlohmann::ordered_json& J, const Layout& L, ByteView Image, int64_t O, int64_t Size)
{
    if (O >= 0 && (uint64_t)O + Size <= Image.size())
        J["atlas"] = { At<uint8_t>(Image, O + L.MaterialAtlasRows), At<uint8_t>(Image, O + L.MaterialAtlasCols) };
}

bool ReadSystem(const Treyarch::EffectZone& Z, const Layout& L, int64_t Pos, const std::string& Name, std::string& Out, Counts* Count,
                const std::function<std::string(uint64_t)>& Outside)
{
    Counts Local;
    Reader R{ Z, L, Count ? *Count : Local, Outside };
    Json J{ { "format", "vfx" }, { "game", L.Game }, { "name", Name } };
    R.Fields(J, Pos, L.SystemFields);
    const int32_t N = R.Get<int32_t>(Pos + L.SystemEmitterCount);
    const int64_t Emitters = Z.Off(R.Ptr(Pos + L.SystemEmitters));
    if (N < 0 || N > MaxCount || (N > 0 && !R.Holds(Emitters, (int64_t)N * L.EmitterSize))) return false;
    Json Es = Json::array();
    for (int32_t I = 0; I < N; I++)
    {
        const int64_t E = Emitters + I * L.EmitterSize;
        Json Ej;
        R.Fields(Ej, E, L.EmitterFields);
        const int32_t Ns = R.Get<int32_t>(E + L.EmitterStateCount);
        const int64_t States = Z.Off(R.Ptr(E + L.EmitterStates));
        if (Ns < 0 || Ns > MaxCount || (Ns > 0 && !R.Holds(States, (int64_t)Ns * L.StateSize))) return false;
        Json Ss = Json::array();
        for (int32_t S = 0; S < Ns; S++)
        {
            Json Sj;
            if (!R.State(States + S * L.StateSize, Sj)) return false;
            Ss.push_back(std::move(Sj));
        }
        Ej["states"] = std::move(Ss);
        Es.push_back(std::move(Ej));
        R.C.Emitters++;
    }
    J["emitters"] = std::move(Es);
    Out = J.dump(1, '\t', false, Json::error_handler_t::replace) + "\n";
    return true;
}
}
