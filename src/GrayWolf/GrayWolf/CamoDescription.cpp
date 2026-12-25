#include "stdafx.h"

#include "CamoDescription.h"
#include "FiniteNumber.h"
#include "MaterialJson.h"

#include <algorithm>
#include <cmath>

namespace Materials
{
bool UvMotion::Moves() const
{
    if (Columns * Rows > 1) return true;
    if (Corner) return TurnRate != 0 || Scroll[0] != 0 || Scroll[1] != 0;
    if (Columns > 0 && !CellsLast) return false;
    return (Rotate != 0 && Spin != 0) || TurnRate != 0 || Scroll[0] != 0 || Scroll[1] != 0 || (PulseRate != 0 && Pulse[0] != Pulse[1]) || Wobble[0] != 0 || Wobble[1] != 0;
}

bool UvMotion::Plain() const
{
    return !Moves() && !Corner && Columns == 0 && Rotate == 0 && Tile[0] == 1 && Tile[1] == 1 && Offset[0] == 0 && Offset[1] == 0 && Pulse[0] == 1 &&
           Parallax == 0 && !Clamp[0] && !Clamp[1];
}

bool ValueTrack::Moves() const
{
    if (By == Driver::Game) return false;
    const auto Differ = [](const std::vector<Key>& Ks) {
        return std::any_of(Ks.begin(), Ks.end(), [&](const Key& K) { return !std::equal(std::begin(K.Value), std::end(K.Value), std::begin(Ks[0].Value)); });
    };
    return Low != High && (Keys.empty() || Differ(Keys));
}

namespace
{
    // Black Ops 7's noise (0x430e2a0, its constants from the seed 0x42f7130): values at the whole numbers hashed,
    // the cosine between two, octaves at twice the last's frequency; read along one line of its lattice. The
    // lattice's wrap (after 1 200 000 / Frequency milliseconds) is not smoothed over
    float NoiseAt(const ValueTrack::Waves& W, double Milliseconds)
    {
        uint32_t State = (uint32_t)W.Seed + 2;
        const auto Random = [&](double Low, double High) {
            State = State * 0x19660Du + 0x3C6EF35Fu;
            return (uint32_t)(int32_t)(Low + (double)(State & 0xFFFFFF00u) / 0xFFFFFF00u * (High - Low));
        };
        const uint32_t A = Random(1e3, 1e4) + (uint32_t)W.Seed * 10, B = Random(1e5, 1e6) + (uint32_t)W.Seed * 1000,
                       C = Random(1e8, 1e9) + (uint32_t)W.Seed * 1000000;
        const auto Value = [&](uint32_t N) {
            N ^= N << 13;
            return 1.0 - ((N * (N * N * A + B) + C) & 0x7FFFFFFFu) / 1073741824.0;
        };
        double X = std::fmod(std::trunc(Milliseconds * W.Frequency), 1200000.0) * 0.01, Sum = 0, Amplitude = W.Amplitude, Whole = 0;
        for (int K = 0; K < std::clamp(W.Octaves, 1, 16); K++, X *= 2, Amplitude *= W.Persistence)
        {
            const double Cell = std::floor(X), S = 0.5 - 0.5 * std::cos((X - Cell) * 3.14159265358979);
            const auto N = (uint32_t)(int64_t)Cell;
            Sum += Amplitude * (Value(N) * (1 - S) + Value(N + 1) * S), Whole += Amplitude;
        }
        if (W.Normalized) Sum = Sum / std::max(Whole, 1.0) * 0.5 + 0.5;
        return (float)std::clamp(Sum + W.Offset, 0.0, 1.0);
    }

    // the keys' value at X: two keys' between them, or the first's
    void KeyedAt(const std::vector<ValueTrack::Key>& Keys, float X, bool Steps, float (&Out)[4])
    {
        size_t N = 0;
        while (N + 1 < Keys.size() && Keys[N + 1].Time <= X) N++;
        const ValueTrack::Key &K = Keys[N], &Next = Keys[std::min(N + 1, Keys.size() - 1)];
        const float Span = Next.Time - K.Time, F = Steps || Span <= 0 ? 0.0f : std::clamp((X - K.Time) / Span, 0.0f, 1.0f);
        for (int C = 0; C < 4; C++) Out[C] = K.Value[C] + (Next.Value[C] - K.Value[C]) * F;
    }
}

void ValueTrack::At(float Seconds, float (&Out)[4]) const
{
    const double Turns = Period > 0 ? (double)Seconds / Period : 0.0;
    double X = By == Driver::Game ? Fixed : By == Driver::Noise ? NoiseAt(Noise, Seconds * 1000.0) : Turns - std::floor(Turns);
    if (By == Driver::PingPong) X = X > 0.5 ? 2 - 2 * X : 2 * X;
    switch (Shape)
    {
    case Curve::Linear: break;
    case Curve::Inverted: X = 1 - X; break;
    case Curve::Triangle: X = X <= Peak ? (Peak > 1e-6f ? X / Peak : 0.0) : (1 - Peak > 1e-6f ? 1 - (X - Peak) / (1 - Peak) : 1.0); break;
    case Curve::Smooth: X = 0.5 - 0.5 * std::cos(X * 3.14159265358979); break;
    case Curve::Graph:
        if (!Points.empty())
        {
            float P[4];
            KeyedAt(Points, (float)X, false, P);
            X = P[0];
        }
        break;
    }
    X = std::clamp(X, 0.0, 1.0);
    double From = Low, To = High;
    if (RandomSteps > 1)
    {
        // (Black Ops 7 0x7a78aff: the period's number hashed)
        const int32_t Hash = (int32_t)((uint32_t)(int64_t)std::floor(Turns) * 0x41C64E6Du + 0x3039u);
        const int Step = ((Hash / 65536) & 0x7FFF) % RandomSteps;
        From = (Step + Low) / RandomSteps, To = (Step + High) / RandomSteps;
    }
    const float V = (float)(From + (To - From) * X);
    if (Keys.empty()) Out[0] = V * Scale, Out[1] = Out[2] = Out[3] = 0;
    else KeyedAt(Keys, V, Steps, Out);
}

bool CamoMaterial::Moves() const
{
    const auto Pushed = [&](const float (&P)[2]) { return !Flow.Empty() && Flow.Motion.Moves() && (P[0] != 0 || P[1] != 0); };
    if (Motion.Moves() || (!Cover.Rise.Empty() && Cover.RiseMotion.Moves()) || (!Shade.Empty() && ShadeMotion.Moves()) || Pushed(Push)) return true;
    if (std::any_of(Tracks.begin(), Tracks.end(), [](const ValueTrack& T) { return T.Moves(); })) return true;
    return std::any_of(Glow.begin(), Glow.end(), [&](const GlowLayer& L) {
        const bool Lights = L.Brightness * L.Weight != 0 && (L.Color[0] != 0 || L.Color[1] != 0 || L.Color[2] != 0);
        return Lights && ((!L.Image.Empty() && (L.Motion.Moves() || Pushed(L.Push))) ||
                          (!L.Flick.Empty() && L.Flick.Speed != 0 && L.Flick.Low != L.Flick.High));
    });
}

bool CamoSet::Moves() const
{
    return std::any_of(Materials.begin(), Materials.end(), [](const CamoMaterial& M) { return !M.Own && M.Moves(); });
}

std::vector<const CamoMaterial*> CamoSet::On(const std::string& Base) const
{
    std::vector<const CamoMaterial*> Out;
    for (const CamoMaterial& M : Materials)
        if (M.Base == Base) Out.push_back(&M);
    return Out;
}

void ForEachPath(CamoSet& C, const std::function<void(std::string& Path)>& F)
{
    for (CamoMaterial& M : C.Materials)
    {
        ForEachPath(M.Surface, F);
        std::vector<Map*> Maps{ &M.Mask, &M.Shade, &M.Flow.Image, &M.Cover.Rise, &M.Cover.Fall, &M.Cover.Reveal, &M.Stack.Through, &M.Stack.Worn };
        for (GlowLayer& L : M.Glow) Maps.push_back(&L.Image), Maps.push_back(&L.Flick.Image);
        for (Map* P : Maps)
            if (!P->Empty()) F(P->Path);
    }
}

namespace
{
    using nlohmann::json;

    // the constants are written whole (a float's 7 digits): an emission's colour is often below 0.001
    json Number(float V)
    {
        char Text[32];
        std::snprintf(Text, sizeof(Text), "%.7g", FiniteNumber::Or(V, 0.0));
        return std::strtod(Text, nullptr);
    }
    json Numbers(const float* V, int N)
    {
        json A = json::array();
        for (int I = 0; I < N; I++) A.push_back(Number(V[I]));
        return A;
    }
    void Get(const json& J, const char* Key, float& V) { V = J.value(Key, V); }
    void Get(const json& J, const char* Key, float* V, int N)
    {
        if (!J.contains(Key) || !J[Key].is_array()) return;
        for (int I = 0; I < N && I < (int)J[Key].size(); I++)
            if (J[Key][I].is_number()) V[I] = J[Key][I].get<float>();
    }
    void Put(json& J, const char* Key, float V, float Default)
    {
        if (V != Default) J[Key] = Number(V);
    }
    void PutPair(json& J, const char* Key, const float* V, float Default)
    {
        if (V[0] != Default || V[1] != Default) J[Key] = Numbers(V, 2);
    }

    json MotionJson(const UvMotion& M)
    {
        json J = json::object();
        if (M.Columns > 0)
        {
            J["flipbook"] = { { "columns", M.Columns }, { "rows", M.Rows }, { "frame_time", Number(M.FrameTime) } };
            if (M.CellsLast) J["flipbook"]["last"] = true;
            if (M.CellsFade) J["flipbook"]["fade"] = true;
            if (!M.Corner && !M.CellsLast) return J;
        }
        if (M.Corner)
        {
            J["corner"] = true;
            PutPair(J, "centred", M.Centred, 1);
        }
        Put(J, "turn_rate", M.TurnRate, 0);
        Put(J, "rotate", M.Rotate, 0), Put(J, "spin", M.Spin, 0);
        PutPair(J, "scroll", M.Scroll, 0), PutPair(J, "tile", M.Tile, 1), PutPair(J, "offset", M.Offset, 0);
        if (M.ScrollUntiled) J["scroll_untiled"] = true;
        PutPair(J, "pulse", M.Pulse, 1), Put(J, "pulse_rate", M.PulseRate, 0);
        PutPair(J, "wobble", M.Wobble, 0), Put(J, "parallax", M.Parallax, 0);
        if (M.Clamp[0] || M.Clamp[1]) J["clamp"] = { M.Clamp[0], M.Clamp[1] };
        return J;
    }
    UvMotion MotionFrom(const json& Parent, const char* Key)
    {
        UvMotion M;
        if (!Parent.contains(Key) || !Parent[Key].is_object()) return M;
        const json& J = Parent[Key];
        if (J.contains("flipbook") && J["flipbook"].is_object())
        {
            const json& F = J["flipbook"];
            M.Columns = F.value("columns", 0), M.Rows = F.value("rows", 0), M.FrameTime = F.value("frame_time", 1.0f);
            M.CellsLast = F.value("last", false);
            M.CellsFade = F.value("fade", false);
        }
        Get(J, "rotate", M.Rotate), Get(J, "spin", M.Spin), Get(J, "scroll", M.Scroll, 2), Get(J, "tile", M.Tile, 2), Get(J, "offset", M.Offset, 2);
        M.ScrollUntiled = J.value("scroll_untiled", false);
        M.Corner = J.value("corner", false), Get(J, "centred", M.Centred, 2), Get(J, "turn_rate", M.TurnRate);
        Get(J, "pulse", M.Pulse, 2), Get(J, "pulse_rate", M.PulseRate), Get(J, "wobble", M.Wobble, 2), Get(J, "parallax", M.Parallax);
        if (J.contains("clamp") && J["clamp"].is_array() && J["clamp"].size() == 2)
            for (int I = 0; I < 2; I++) M.Clamp[I] = J["clamp"][I].is_boolean() && J["clamp"][I].get<bool>();
        return M;
    }
    void PutMotion(json& J, const char* Key, const UvMotion& M)
    {
        if (!M.Plain()) J[Key] = MotionJson(M);
    }

    json GlowJson(const GlowLayer& L)
    {
        json J = json::object();
        PutMap(J, "map", L.Image, false);
        PutMotion(J, "motion", L.Motion);
        PutPair(J, "push", L.Push, 0);
        J["color"] = Numbers(L.Color, 3), J["brightness"] = Number(L.Brightness);
        Put(J, "weight", L.Weight, 1), Put(J, "view_power", L.ViewPower, 0);
        if (L.ViewInverse) J["view_inverse"] = true;
        if (const Flicker& F = L.Flick; !F.Empty())
        {
            PutMap(J, "flicker", F.Image, true);
            json& K = J["flicker"];
            K["u"] = Number(F.U), K["speed"] = Number(F.Speed), K["phase"] = Number(F.Phase), K["power"] = Number(F.Power);
            K["low"] = Number(F.Low), K["high"] = Number(F.High);
        }
        return J;
    }
    GlowLayer GlowFrom(const json& J)
    {
        GlowLayer L;
        GetMap(J, "map", L.Image);
        L.Motion = MotionFrom(J, "motion"), Get(J, "push", L.Push, 2);
        Get(J, "color", L.Color, 3), Get(J, "brightness", L.Brightness), Get(J, "weight", L.Weight), Get(J, "view_power", L.ViewPower);
        L.ViewInverse = J.value("view_inverse", false);
        GetMap(J, "flicker", L.Flick.Image);
        if (!L.Flick.Empty())
        {
            const json& K = J["flicker"];
            Flicker& F = L.Flick;
            Get(K, "u", F.U), Get(K, "speed", F.Speed), Get(K, "phase", F.Phase), Get(K, "power", F.Power), Get(K, "low", F.Low), Get(K, "high", F.High);
        }
        return L;
    }

    // a track's words, in their enums' order
    constexpr const char* Targets[] = { "weight", "emission", "tint", "emission_color", "uv_offset", "distortion", "frame" };
    constexpr const char* Drivers[] = { "loop", "ping_pong", "noise", "game" };
    constexpr const char* Covers[] = { "multiply", "edge", "wave" };
    constexpr const char* Curves[] = { "linear", "inverted", "triangle", "smooth", "graph" };
    template <typename E, size_t N> bool Word(const json& J, const char* Key, const char* const (&Words)[N], E& Out)
    {
        const std::string W = J.value(Key, std::string());
        const auto It = std::find(std::begin(Words), std::end(Words), W);
        if (It == std::end(Words)) return false;
        Out = (E)(It - std::begin(Words));
        return true;
    }
    // each key [time, values...]
    json KeysJson(const std::vector<ValueTrack::Key>& Keys, int N)
    {
        json A = json::array();
        for (const auto& K : Keys)
        {
            json R = Numbers(K.Value, N);
            R.insert(R.begin(), Number(K.Time));
            A.push_back(std::move(R));
        }
        return A;
    }
    std::vector<ValueTrack::Key> KeysFrom(const json& J, const char* Name)
    {
        std::vector<ValueTrack::Key> Out;
        for (const json& R : J.value(Name, json::array()))
        {
            if (!R.is_array() || R.empty() || !R[0].is_number()) continue;
            ValueTrack::Key K;
            K.Time = R[0].get<float>();
            for (size_t I = 1; I < R.size() && I < 5; I++)
                if (R[I].is_number()) K.Value[I - 1] = R[I].get<float>();
            Out.push_back(K);
        }
        return Out;
    }
    void PutTracks(json& J, const std::vector<ValueTrack>& Tracks)
    {
        using T = ValueTrack;
        if (Tracks.empty()) return;
        json A = json::array();
        for (const T& K : Tracks)
        {
            json R{ { "target", Targets[(int)K.On] }, { "driver", Drivers[(int)K.By] }, { "curve", Curves[(int)K.Shape] }, { "period", Number(K.Period) } };
            if (K.Shape == T::Curve::Triangle) R["peak"] = Number(K.Peak);
            R["low"] = Number(K.Low), R["high"] = Number(K.High);
            Put(R, "scale", K.Scale, 1);
            if (K.By == T::Driver::Game) R["game_value"] = K.GameValue, R["fixed"] = Number(K.Fixed);
            if (K.By == T::Driver::Noise)
                R["noise"] = { { "frequency", Number(K.Noise.Frequency) }, { "amplitude", Number(K.Noise.Amplitude) }, { "offset", Number(K.Noise.Offset) },
                               { "persistence", Number(K.Noise.Persistence) }, { "octaves", K.Noise.Octaves }, { "seed", K.Noise.Seed },
                               { "normalized", K.Noise.Normalized } };
            if (K.RandomSteps > 1) R["random_steps"] = K.RandomSteps;
            if (K.Steps) R["steps"] = true;
            const int N = K.On == T::Target::Tint || K.On == T::Target::EmissionColor ? 4 : K.On == T::Target::UvOffset ? 2 : 1;
            if (!K.Keys.empty()) R["keys"] = KeysJson(K.Keys, N);
            if (!K.Points.empty()) R["graph"] = KeysJson(K.Points, 1);
            A.push_back(std::move(R));
        }
        J["tracks"] = std::move(A);
    }
    std::vector<ValueTrack> TracksFrom(const json& J)
    {
        std::vector<ValueTrack> Out;
        for (const json& R : J.value("tracks", json::array()))
        {
            ValueTrack K;
            if (!R.is_object() || !Word(R, "target", Targets, K.On) || !Word(R, "driver", Drivers, K.By) || !Word(R, "curve", Curves, K.Shape)) continue;
            Get(R, "period", K.Period), Get(R, "peak", K.Peak), Get(R, "low", K.Low), Get(R, "high", K.High), Get(R, "scale", K.Scale);
            K.GameValue = R.value("game_value", -1), Get(R, "fixed", K.Fixed), K.Steps = R.value("steps", false);
            K.RandomSteps = R.value("random_steps", 0);
            if (R.contains("noise") && R["noise"].is_object())
            {
                const json& N = R["noise"];
                Get(N, "frequency", K.Noise.Frequency), Get(N, "amplitude", K.Noise.Amplitude), Get(N, "offset", K.Noise.Offset);
                Get(N, "persistence", K.Noise.Persistence);
                K.Noise.Octaves = N.value("octaves", 1), K.Noise.Seed = N.value("seed", 0), K.Noise.Normalized = N.value("normalized", false);
            }
            K.Keys = KeysFrom(R, "keys"), K.Points = KeysFrom(R, "graph");
            Out.push_back(std::move(K));
        }
        return Out;
    }
}

json ToJson(const CamoSet& C)
{
    json Mats = json::array();
    for (const CamoMaterial& M : C.Materials)
    {
        json J{ { "base", M.Base }, { "material", M.Material }, { "animated", M.Moves() } };
        PutMap(J, "mask", M.Mask, true);
        J["placement"] = { { "uv_set", M.UVSet }, { "scale", Numbers(M.Scale, 2) }, { "rotation", Number(M.Rotation) }, { "translation", Numbers(M.Translation, 2) } };
        if (M.KeepsBaseNormal) J["normal_blend"] = Number(M.NormalBlend);
        J["gloss_blend"] = Number(M.GlossBlend);
        Put(J, "gloss", M.Gloss, -1);
        J["surface"] = ToJson(M.Surface);
        // (a description writes it with its map alone)
        if (M.Surface.Roughness.Empty() && FiniteNumber::Range(M.Surface.RoughnessRange)) J["surface"]["roughness_range"] = Numbers(M.Surface.RoughnessRange, 2);
        if (M.OwnTiles) J["map_tiles"] = { { "normal", Numbers(M.NormalTile, 2) }, { "roughness", Numbers(M.RoughTile, 2) }, { "specular", Numbers(M.SpecularTile, 2) } };
        PutMotion(J, "motion", M.Motion);
        PutPair(J, "push", M.Push, 0);
        if (!M.Shade.Empty())
        {
            PutMap(J, "shade", M.Shade, true);
            PutMotion(J["shade"], "motion", M.ShadeMotion);
        }
        if (!M.Flow.Empty())
        {
            PutMap(J, "flow", M.Flow.Image, false);
            PutMotion(J["flow"], "motion", M.Flow.Motion);
            if (M.Flow.BaseUV) J["flow"]["base_uv"] = true;
        }
        if (!M.Glow.empty())
        {
            json Ls = json::array();
            for (const GlowLayer& L : M.Glow) Ls.push_back(GlowJson(L));
            J["glow"] = std::move(Ls);
            Put(J, "glow_view_power", M.GlowViewPower, 0);
            if (M.GlowViewInverse) J["glow_view_inverse"] = true;
            if (M.GlowLit) J["glow_lit"] = true;
            Put(J, "glow_lit_least", M.GlowLeast, 0);
            if (M.GlowCovered) J["glow_covered"] = true;
        }
        if (const CamoCover& K = M.Cover; !K.Empty())
        {
            json O = json::object();
            PutMap(O, "rise", K.Rise, true), PutMap(O, "fall", K.Fall, true), PutMap(O, "reveal", K.Reveal, true);
            PutMotion(O, "rise_motion", K.RiseMotion);
            O["view_power"] = Number(K.ViewPower), O["view_scale"] = Number(K.ViewScale), O["low"] = Number(K.Low), O["high"] = Number(K.High);
            J["cover"] = std::move(O);
        }
        if (M.MaterialLayer != 0) J["material_layer"] = M.MaterialLayer;
        PutTracks(J, M.Tracks);
        if (M.Own) J["own"] = true;
        if (M.Stacked)
        {
            const StackCover& K = M.Stack;
            json O = json::object();
            PutMap(O, "worn", K.Worn, true), PutMap(O, "through", K.Through, true);
            if (!K.Through.Empty())
            {
                O["by"] = Covers[(int)K.By], O["edge"] = Numbers(K.Edge, 2);
                for (const auto& [Key, On] : { std::pair("inverted", K.Inverted), std::pair("band", K.Band), std::pair("driven", K.Driven) })
                    if (On) O[Key] = true;
            }
            if (K.ViewPower != 0) O["view_power"] = Number(K.ViewPower), O["view_scale"] = Number(K.ViewScale);
            if (K.ViewInverse) O["view_inverse"] = true;
            if (M.ReplacesNormal) O["replaces_normal"] = true;
            for (const auto& [Key, R] : { std::pair("reflectance_range", &M.ReflectanceRange), std::pair("gloss_range", &M.GlossRange) })
                if ((*R)[0] != 1 || (*R)[1] != 0) O[Key] = Numbers(*R, 2);
            if (M.MixesOcclusion) O["mixes_occlusion"] = true;
            if (M.CombinesGloss) O["combines_gloss"] = true;
            if (M.SecondUV) O["second_uv"] = true;
            if (M.OwnSpecular) O["own_specular"] = true;
            if (M.OneImage != 0) O["one_image"] = M.OneImage;
            if (M.NormalScale != 1) O["normal_scale"] = Number(M.NormalScale);
            J["stacked"] = std::move(O);
        }
        if (!M.Unread.empty()) J["unread"] = M.Unread;
        Mats.push_back(std::move(J));
    }
    json Root{ { "name", C.Name }, { "animated", C.Moves() } };
    if (!C.Display.empty()) Root["display"] = C.Display;
    if (!C.PieceBones.empty()) Root["pieces"] = { { "bones", C.PieceBones }, { "shown", C.PieceShown } };
    Root["materials"] = std::move(Mats);
    return Root;
}

std::shared_ptr<CamoSet> CamoFromJson(const json& Root)
{
    auto C = std::make_shared<CamoSet>();
    C->Name = Root.value("name", std::string()), C->Display = Root.value("display", std::string());
    if (Root.contains("pieces") && Root["pieces"].is_object())
        C->PieceBones = Root["pieces"].value("bones", std::string()), C->PieceShown = Root["pieces"].value("shown", std::string());
    for (const json& J : Root.value("materials", json::array()))
    {
        CamoMaterial M;
        M.Base = J.value("base", std::string()), M.Material = J.value("material", std::string());
        GetMap(J, "mask", M.Mask);
        if (J.contains("placement") && J["placement"].is_object())
        {
            const json& P = J["placement"];
            M.UVSet = P.value("uv_set", 1);
            Get(P, "scale", M.Scale, 2), Get(P, "rotation", M.Rotation), Get(P, "translation", M.Translation, 2);
        }
        M.KeepsBaseNormal = J.contains("normal_blend");
        Get(J, "normal_blend", M.NormalBlend), Get(J, "gloss_blend", M.GlossBlend), Get(J, "gloss", M.Gloss);
        if (J.contains("surface") && J["surface"].is_object()) M.Surface = DescriptionFromJson(J["surface"]);
        M.Motion = MotionFrom(J, "motion"), Get(J, "push", M.Push, 2);
        if (J.contains("map_tiles") && J["map_tiles"].is_object())
        {
            const json& T = J["map_tiles"];
            M.OwnTiles = true, Get(T, "normal", M.NormalTile, 2), Get(T, "roughness", M.RoughTile, 2), Get(T, "specular", M.SpecularTile, 2);
        }
        GetMap(J, "shade", M.Shade);
        if (!M.Shade.Empty()) M.ShadeMotion = MotionFrom(J["shade"], "motion");
        GetMap(J, "flow", M.Flow.Image);
        if (!M.Flow.Empty())
            M.Flow.Motion = MotionFrom(J["flow"], "motion"), M.Flow.BaseUV = J["flow"].value("base_uv", false);
        for (const json& L : J.value("glow", json::array())) M.Glow.push_back(GlowFrom(L));
        Get(J, "glow_view_power", M.GlowViewPower), M.GlowViewInverse = J.value("glow_view_inverse", false), M.GlowLit = J.value("glow_lit", false);
        M.GlowCovered = J.value("glow_covered", false), Get(J, "glow_lit_least", M.GlowLeast);
        if (J.contains("cover") && J["cover"].is_object())
        {
            const json& O = J["cover"];
            GetMap(O, "rise", M.Cover.Rise), GetMap(O, "fall", M.Cover.Fall), GetMap(O, "reveal", M.Cover.Reveal);
            M.Cover.RiseMotion = MotionFrom(O, "rise_motion");
            Get(O, "view_power", M.Cover.ViewPower), Get(O, "view_scale", M.Cover.ViewScale), Get(O, "low", M.Cover.Low), Get(O, "high", M.Cover.High);
        }
        M.MaterialLayer = J.value("material_layer", 0), M.Tracks = TracksFrom(J);
        M.Own = J.value("own", false);
        if (J.contains("stacked") && J["stacked"].is_object())
        {
            const json& O = J["stacked"];
            StackCover& K = M.Stack;
            M.Stacked = true, M.ReplacesNormal = O.value("replaces_normal", false);
            GetMap(O, "worn", K.Worn), GetMap(O, "through", K.Through);
            Word(O, "by", Covers, K.By);
            M.MixesOcclusion = O.value("mixes_occlusion", false), M.CombinesGloss = O.value("combines_gloss", false);
            M.SecondUV = O.value("second_uv", false), M.OwnSpecular = O.value("own_specular", false);
            M.OneImage = O.value("one_image", (uint8_t)0);
            Get(O, "reflectance_range", M.ReflectanceRange, 2), Get(O, "gloss_range", M.GlossRange, 2), Get(O, "normal_scale", M.NormalScale);
            Get(O, "edge", K.Edge, 2), Get(O, "view_power", K.ViewPower), Get(O, "view_scale", K.ViewScale);
            K.Inverted = O.value("inverted", false), K.Band = O.value("band", false), K.Driven = O.value("driven", false), K.ViewInverse = O.value("view_inverse", false);
        }
        for (const json& U : J.value("unread", json::array()))
            if (U.is_string()) M.Unread.push_back(U.get<std::string>());
        C->Materials.push_back(std::move(M));
    }
    return C;
}
}
