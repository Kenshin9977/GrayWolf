#include "stdafx.h"

#include "TreyarchLook.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <regex>
#include <set>

namespace TreyarchLook
{
std::string Uncommented(const std::string& T)
{
    std::string O;
    O.reserve(T.size());
    for (size_t I = 0; I < T.size();)
    {
        if (T.compare(I, 2, "/*") == 0)
        {
            const size_t E = T.find("*/", I + 2);
            I = E == std::string::npos ? T.size() : E + 2;
        }
        else if (T.compare(I, 2, "//") == 0)
        {
            const size_t E = T.find('\n', I);
            I = E == std::string::npos ? T.size() : E;
        }
        else
            O += T[I++];
    }
    return O;
}

std::string StreamedRawfile(const uint8_t* Zone, size_t Size, const std::string& Want)
{
    const std::string Key = Want + '\0';
    const uint8_t* const End = Zone + Size;
    for (const uint8_t* At = Zone; Size >= 12 && (At = std::search(At, End, Key.begin(), Key.end())) != End; At++)
    {
        const size_t Name = (size_t)(At - Zone);
        if (Name < 12) continue;
        uint32_t Ptr = 0, Len = 0, Buf = 0;
        std::memcpy(&Ptr, At - 12, 4), std::memcpy(&Len, At - 8, 4), std::memcpy(&Buf, At - 4, 4);
        if (Ptr != 0xFFFFFFFFu || Buf != 0xFFFFFFFFu || Name + Key.size() + Len > Size) continue;
        return std::string(reinterpret_cast<const char*>(At + Key.size()), Len);
    }
    return {};
}

namespace
{
    std::string StemOf(const std::string& Name)
    {
        std::string S = Name.substr(Name.find_last_of("/\\") + 1);
        const size_t Dot = S.find('.');
        return Dot == std::string::npos ? S : S.substr(0, Dot);
    }

    std::string Lower(std::string S)
    {
        for (char& C : S) C = (char)std::tolower((unsigned char)C);
        return S;
    }

    // the fog of one setVolFog call: Text holds the assignments it reads (the last of each name)
    bool FogOf(const std::string& Text, Maps::Fog& Fog);

    // the block a place of T is in: At the place after its '{', If whether an if, a loop or a switch
    // encloses it (at any level)
    void BlockOf(const std::string& T, size_t Place, size_t& At, bool& If)
    {
        static const std::regex Branch(R"(\b(?:if|while|for|switch)\s*$)");
        At = std::string::npos, If = false;
        int Depth = 0;
        for (size_t I = Place; I-- > 0;)
        {
            if (T[I] == '}') Depth++;
            else if (T[I] == '{' && Depth > 0) Depth--;
            else if (T[I] == '{')
            {
                if (At == std::string::npos) At = I + 1;
                size_t E = T.find_last_not_of(" \t\r\n", I ? I - 1 : 0);
                if (E == std::string::npos || T[E] != ')') continue;
                int Parens = 0;
                do
                {
                    if (T[E] == ')') Parens++;
                    else if (T[E] == '(') Parens--;
                } while (Parens > 0 && E-- > 0);
                if (Parens != 0) continue;
                const size_t From = E > 16 ? E - 16 : 0;
                if (std::regex_search(T.substr(From, E - From), Branch)) If = true;
            }
        }
    }
}

bool ParseArtScript(const std::string& Text, Maps::Fog& Fog, std::string& VisionName)
{
    const std::string T = Uncommented(Text);
    static const std::regex Vis(R"re(VisionSetNaked\s*\(\s*"([^"]+)")re", std::regex::icase);
    std::smatch M;
    if (std::regex_search(T, M, Vis)) VisionName = M[1].str();
    const size_t Call = T.find("setVolFog");
    if (Call == std::string::npos) return false;
    return FogOf(T.substr(0, Call), Fog);   // the values assigned before the first call
}

std::string StandingVision(const std::string& ClientScript)
{
    const std::string T = Uncommented(ClientScript);
    std::map<std::string, std::string> Names;   // level._visionset_map_poweron = "zombie_cosmodrome_powerON"
    std::map<std::string, float> Priorities;
    static const std::regex Name(R"re((level\.\w+)\s*=\s*"([^"]*)")re"), Number(R"((level\.\w+)\s*=\s*([0-9.]+)\s*;)");
    for (auto It = std::sregex_iterator(T.begin(), T.end(), Name); It != std::sregex_iterator(); ++It)
        Names[Lower((*It)[1].str())] = Lower((*It)[2].str());
    for (auto It = std::sregex_iterator(T.begin(), T.end(), Number); It != std::sregex_iterator(); ++It)
        Priorities[Lower((*It)[1].str())] = std::strtof((*It)[2].str().c_str(), nullptr);
    const auto NameOf = [&](const std::string& A) {
        if (A.size() > 1 && A.front() == '"') return Lower(A.substr(1, A.size() - 2));
        const auto It = Names.find(Lower(A));
        return It == Names.end() ? std::string() : It->second;
    };
    static const std::regex Remove(R"re(zombie_vision_set_remove\s*\(\s*("[^"]*"|[\w.]+))re");
    static const std::regex Apply(R"re(zombie_vision_set_apply\s*\(\s*("[^"]*"|[\w.]+)\s*,\s*([\w.]+))re");
    std::set<std::string> Removed;
    for (auto It = std::sregex_iterator(T.begin(), T.end(), Remove); It != std::sregex_iterator(); ++It)
        Removed.insert(NameOf((*It)[1].str()));
    std::string Best;
    float Top = 0;
    for (auto It = std::sregex_iterator(T.begin(), T.end(), Apply); It != std::sregex_iterator(); ++It)
    {
        const std::string V = NameOf((*It)[1].str()), P = (*It)[2].str();
        const auto Known = Priorities.find(Lower(P));
        const float Priority = Known != Priorities.end() ? Known->second : std::strtof(P.c_str(), nullptr);
        if (!V.empty() && !Removed.count(V) && Priority > Top) Top = Priority, Best = V;
    }
    return Best;
}

bool StandingFog(const std::string& ClientScript, Maps::Fog& Fog)
{
    const std::string T = Uncommented(ClientScript);
    for (size_t Call = T.find("setVolFog"); Call != std::string::npos; Call = T.find("setVolFog", Call + 1))
    {
        size_t Block;
        bool If;
        BlockOf(T, Call, Block, If);
        if (!If && Block != std::string::npos && FogOf(T.substr(Block, Call - Block), Fog)) return true;
    }
    return false;
}

namespace
{
bool FogOf(const std::string& Text, Maps::Fog& Fog)
{
    std::map<std::string, float> V;
    static const std::regex Assign(R"(([A-Za-z_]\w*)\s*=\s*(-?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?)\s*;)");
    for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Assign); It != std::sregex_iterator(); ++It)
        V[(*It)[1].str()] = std::strtof((*It)[2].str().c_str(), nullptr);
    for (const char* K : { "start_dist", "half_dist", "half_height", "base_height", "fog_r", "fog_g", "fog_b" })
        if (!V.count(K)) return false;
    Fog.Set = V["half_dist"] > 0;
    Fog.Start = V["start_dist"], Fog.HalfDistance = V["half_dist"], Fog.HalfHeight = V["half_height"], Fog.BaseHeight = V["base_height"];
    Fog.Color[0] = V["fog_r"], Fog.Color[1] = V["fog_g"], Fog.Color[2] = V["fog_b"];
    Fog.Opacity = V.count("max_fog_opacity") ? V["max_fog_opacity"] : 1.0f;
    // as the shaders take it (FUN_007347d0, the fogged vertex shaders): the script's colours raw, in
    // linear light, times fog_scale; the sun's from sun_start_ang (full) to sun_stop_ang (none)
    const float Scale = V.count("fog_scale") ? V["fog_scale"] : 1.0f;
    Fog.Linear = true;
    for (int K = 0; K < 3; K++) Fog.LinearColor[K] = Fog.SunColor[K] = Fog.Color[K] * Scale;
    if (V.count("sun_col_r") && V.count("sun_col_g") && V.count("sun_col_b") && V.count("sun_dir_x") && V.count("sun_dir_y") &&
        V.count("sun_dir_z") && V.count("sun_start_ang") && V.count("sun_stop_ang"))
    {
        Fog.SunColor[0] = V["sun_col_r"] * Scale, Fog.SunColor[1] = V["sun_col_g"] * Scale, Fog.SunColor[2] = V["sun_col_b"] * Scale;
        Fog.SunDir[0] = V["sun_dir_x"], Fog.SunDir[1] = V["sun_dir_y"], Fog.SunDir[2] = V["sun_dir_z"];
        constexpr float Radian = 3.14159265f / 180;
        Fog.SunCos[0] = std::cos(V["sun_start_ang"] * Radian), Fog.SunCos[1] = std::cos(V["sun_stop_ang"] * Radian);
    }
    return Fog.Set;
}
}

Tweaks ParseTweaks(const std::string& Text)
{
    Tweaks Out;
    std::string T = Uncommented(Text);
    // main()'s body alone (a campaign level's other functions are its later areas')
    if (const size_t Main = T.find("main"); Main != std::string::npos)
        if (const size_t Open = T.find('{', Main); Open != std::string::npos)
        {
            size_t At = Open, Depth = 0;
            for (; At < T.size(); At++)
                if (T[At] == '{') Depth++;
                else if (T[At] == '}' && --Depth == 0) break;
            T = T.substr(Open, At - Open);
        }
    static const std::regex Set(R"re(Set(?:Saved)?Dvar\s*\(\s*"(r_\w+)"\s*,[\s("]*(-?[0-9]*\.?[0-9]+))re", std::regex::icase);
    for (auto It = std::sregex_iterator(T.begin(), T.end(), Set); It != std::sregex_iterator(); ++It)
    {
        const std::string Name = (*It)[1].str();
        const float V = std::strtof((*It)[2].str().c_str(), nullptr);
        // a value out of the dvar's domain is refused (mp_drivein's 2.702 and 3.825): it keeps its own
        if (Name == "r_skyColorTemp" && V >= 1650 && V <= 25000) Out.SkyKelvin = V;
        else if (Name == "r_lightTweakSunLight" && V >= 0 && V <= 32) Out.SunLight = V;
        else if (Name == "r_lightGridEnableTweaks") Out.Grid = V != 0;
        else if (Name == "r_lightGridIntensity" && V >= 0 && V <= 2) Out.GridIntensity = V;
        else if (Name == "r_lightGridContrast" && V >= -1 && V <= 1) Out.GridContrast = V;
    }
    return Out;
}

void ParseVision(const std::string& Text, Maps::Vision& Vision)
{
    static const std::regex Line(R"re((r_(?:film|sCurve|bloom)\w*)\s+"([^"]*)")re");
    for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Line); It != std::sregex_iterator(); ++It)
        Vision.Dvars[(*It)[1].str()] = (*It)[2].str();
}

namespace
{
    // 4x4 row-major matrices, row vectors (c * M), as the exe's multiply (FUN_004f8a20)
    struct M4
    {
        float V[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    };
    M4 Mul(const M4& A, const M4& B)
    {
        M4 O;
        for (int R = 0; R < 4; R++)
            for (int C = 0; C < 4; C++)
            {
                float S = 0;
                for (int K = 0; K < 4; K++) S += A.V[R * 4 + K] * B.V[K * 4 + C];
                O.V[R * 4 + C] = S;
            }
        return O;
    }
    M4 Of(std::initializer_list<float> L)
    {
        M4 O;
        std::copy(L.begin(), L.end(), O.V);
        return O;
    }
    // the exe rounds the 3x3 part to 1/1024 (floor(v * 1024 + 0.5) / 1024)
    void Round1024(M4& M)
    {
        for (int I : { 0, 1, 2, 4, 5, 6, 8, 9, 10 }) M.V[I] = std::floor(M.V[I] * 1024.0f + 0.5f) / 1024.0f;
    }

    // a colour temperature's chromaticity (x, y, 1 - x - y) (FUN_00860080: Kim et al.'s Planckian
    // fit below 4000 K, the CIE daylight locus above, T within 1650..25000)
    void Chromaticity(float Kelvin, float Out[3])
    {
        double T = Kelvin >= 1650.0f ? (std::min)((double)Kelvin, 25000.0) : 1650.0;
        const double T2 = T * T, T3 = T2 * T;
        double X;
        if (T < 4000.0) X = 877.6956 / T - (266123900.00000003 / T3 + 234358.0 / T2) + 0.17991;
        else if (T < 7000.0) X = 99.11 / T - 4607000000.0 / T3 + 2967800.0 / T2 + 0.244063;
        else X = 247.48000000000002 / T - 2006400000.0000002 / T3 + 1901800.0 / T2 + 0.23704;
        const double X2 = X * X;
        double Y;
        if (T >= 4000.0) Y = X * 2.87 - X2 * 3.0 - 0.275;
        else if (X > 0.50338 || T <= 2222.0) Y = X * 2.18555832 - (X2 * X * 1.1063814 + X2 * 1.3481102) - 0.20219683;
        else Y = X * 2.09137015 - (X2 * 1.37418593 + X2 * X * 0.9549476) - 0.16748867;
        Out[0] = (float)X, Out[1] = (float)Y, Out[2] = 1.0f - (float)X - (float)Y;
    }

    // FUN_005d21d0: sRGB -> XYZ, a Bradford adaptation from 6500 K to Kelvin, XYZ -> sRGB
    M4 Temperature(float Kelvin)
    {
        static const M4 ToXyz = Of({ 0.4124f, 0.2126f, 0.0193f, 0, 0.3576f, 0.7152f, 0.1192f, 0, 0.1805f, 0.0722f, 0.9505f, 0, 0, 0, 0, 1 });
        static const M4 Brad = Of({ 0.8951f, -0.7502f, 0.0389f, 0, 0.2664f, 1.7135f, -0.0685f, 0, -0.1614f, 0.0367f, 1.0296f, 0, 0, 0, 0, 1 });
        static const M4 BradInv = Of({ 0.986993f, 0.432305f, -0.008529f, 0, -0.147054f, 0.51836f, 0.040043f, 0, 0.159963f, 0.049291f, 0.968487f, 0, 0, 0, 0, 1 });
        static const M4 ToRgb = Of({ 3.24071f, -0.969258f, 0.0556352f, 0, -1.53726f, 1.87599f, -0.203996f, 0, -0.498571f, 0.0415557f, 1.05707f, 0, 0, 0, 0, 1 });
        float To[3], From[3];
        Chromaticity(Kelvin, To);
        Chromaticity(6500.0f, From);
        M4 D;
        for (int C = 0; C < 3; C++)
        {
            float N = 0, Q = 0;
            for (int K = 0; K < 3; K++) N += To[K] * Brad.V[K * 4 + C], Q += From[K] * Brad.V[K * 4 + C];
            N += Brad.V[12 + C], Q += Brad.V[12 + C];   // the fourth component, 1
            D.V[C * 5] = N / Q;
        }
        M4 M = Mul(Mul(ToXyz, Mul(Mul(Brad, D), BradInv)), ToRgb);
        Round1024(M);
        return M;
    }

    // FUN_005453e0: a rotation by Degrees about the grey axis (into an opponent space and back)
    M4 Hue(float Degrees)
    {
        static const M4 A = Of({ 0.8164965510f, 0, 0.5345108509f, 0, -0.4082482755f, 0.7071066499f, 1.0555115938f, 0,
                                 -0.4082482755f, -0.7071067691f, 0.1420482248f, 0, 0, 0, 0, 1 });
        static const M4 B = Of({ 0.8467885256f, -0.3779562116f, -0.3779562414f, 0, -0.3729280531f, 0.3341786861f, -1.0800347328f, 0,
                                 0.5773501992f, 0.5773501992f, 0.5773501992f, 0, 0, 0, 0, 1 });
        const float R = Degrees * 0.01745319925f, Cs = std::cos(R), Sn = std::sin(R);
        M4 M = Mul(Mul(A, Of({ Cs, Sn, 0, 0, -Sn, Cs, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 })), B);
        Round1024(M);
        return M;
    }

    // FUN_00567570: c' = s c + (1 - s) (0.25 r + 0.5 g + 0.25 b)
    M4 Saturation(float S)
    {
        const float Q = (1 - S) * 0.25f, H = (1 - S) * 0.5f;
        return Of({ Q + S, Q, Q, 0, H, H + S, H, 0, Q, Q, Q + S, 0, 0, 0, 0, 1 });
    }

    // a dvar's floats (Count of them: one value repeated), else Default
    void Floats(const Maps::Vision& V, const char* Name, float* Out, int Count, float Default)
    {
        std::fill(Out, Out + Count, Default);
        const auto It = V.Dvars.find(Name);
        if (It == V.Dvars.end()) return;
        const char* P = It->second.c_str();
        char* End = nullptr;
        for (int K = 0; K < Count; K++)
        {
            const float F = std::strtof(P, &End);
            if (End == P) { if (K == 1) std::fill(Out + 1, Out + Count, Out[0]); return; }
            Out[K] = F, P = End;
        }
    }
}

void BlackOpsPost(Maps::Vision& V)
{
    auto& P = V.Film;
    // the S-curve pass (code_post_gfx 0x4a9fa2, FUN_0072fd20): x = 8 c^2 of the buffer c = sqrt(sat(L
    // hdrControl0.x)), hdrControl0.x = exposure / 8 (FUN_006c22d0; the level's exposure, 1 assumed): L.
    // The bloom pass (FUN_00730700, which FUN_00734280 calls every frame) draws it and then the film
    // LUT (FUN_0072fe40) whatever r_sCurveEnable and r_filmEnable say: neither is read there, and the
    // multiplayer maps' vision files leave both out (the loader's slot is zeroed, FUN_00560dd0)
    {
        P.Tone = true;
        const char* Names[6] = { "r_sCurveShoulderStrength", "r_sCurveLinearStrength", "r_sCurveLinearAngle",
                                 "r_sCurveToeStrength", "r_sCurveToeNumerator", "r_sCurveToeDenominator" };
        const float Defaults[6] = { 0.1f, 0.5f, 0.1f, 0.2f, 0.02f, 0.3f };
        for (int K = 0; K < 6; K++) Floats(V, Names[K], &P.Curve[K], 1, Defaults[K]);
        const float A = P.Curve[0], B = P.Curve[1], C = P.Curve[2], D = P.Curve[3], E = P.Curve[4], F = P.Curve[5];
        const float W = 8.0f;   // DAT_00a4e388
        const float Hw = ((A * W + C * B) * W + D * E) / ((A * W + B) * W + D * F) - E / F;
        P.White = Hw != 0 ? 1.0f / Hw : 1.0f;
        P.Scale = 1.0f;
    }
    // the film LUT (code_post_gfx's create_lut2dv, 0x4aa6e6; its constants FUN_0072fe40) over the
    // identity LUT "indentitylutv360"
    P.Luma[0] = 0.25f, P.Luma[1] = 0.5f, P.Luma[2] = 0.25f;
    float Temp[3], HueDeg[3], Sat[3], Con[3], Tint[3][3];
    Floats(V, "r_filmColorTemp", Temp, 3, 6500);
    Floats(V, "r_filmHue", HueDeg, 3, 0);
    Floats(V, "r_filmSaturation", Sat, 3, 1);
    Floats(V, "r_filmContrast", Con, 3, 1);
    Floats(V, "r_filmBleach", P.Bleach, 3, 0);
    Floats(V, "r_filmDarkTint", Tint[0], 3, 1);
    Floats(V, "r_filmMidTint", Tint[1], 3, 1);
    Floats(V, "r_filmLightTint", Tint[2], 3, 1);
    for (int Z = 0; Z < 3; Z++)
    {
        const M4 M = Mul(Mul(Temperature(Temp[Z]), Hue(HueDeg[Z])), Saturation(Sat[Z]));
        for (int K = 0; K < 3; K++)
        {
            const float S = Tint[Z][K] * Con[Z];
            for (int J = 0; J < 3; J++) P.Rows[Z][K][J] = S * M.V[J * 4 + K];
            P.Rows[Z][K][3] = (1 - Con[Z]) * 0.5f;
        }
    }
    float Ms[1], Me[1], Fd[1], Fl[1];
    Floats(V, "r_filmMidStart", Ms, 1, 0.25f);
    Floats(V, "r_filmMidEnd", Me, 1, 0.75f);
    Floats(V, "r_filmDarkFeather", Fd, 1, 0);
    Floats(V, "r_filmLightFeather", Fl, 1, 0);
    const float MidEnd = (std::max)(Me[0], Ms[0]);
    float Dark = Ms[0] - Fd[0] * Ms[0], Light = (1 - MidEnd) * Fl[0] + MidEnd;
    if (Dark == Ms[0]) Dark -= 6.103515625e-05f;
    if (Light == MidEnd) Light += 6.103515625e-05f;
    P.Zones[0] = 1 / (Ms[0] - Dark), P.Zones[1] = -P.Zones[0] * Dark;
    P.Zones[2] = 1 / (Light - MidEnd), P.Zones[3] = -P.Zones[2] * MidEnd;
    // the bloom (RB_BloomLDR, KisakBlack rb_postfx.cpp; the shaders read from code_post_gfx): the
    // scene's c^2 / 8 = x / 64 (bloomDownsampleLDR 0x4a2691), down to an eighth through a tent
    // (0x4a31df), remapped (bloomRemap 0x4a393d: breakpoint b = 4 Breakpoint / 32, lo = b
    // sat(v / b)^(1 / LoGamma), hi = (1 - b) sat((v - b) / (1 - b))^(1 / HiGamma)), blurred
    // (RB_SetBlurConstants: a Gaussian of sigma BlurRadius within 1..3 eighth-pixels), times
    // ColorScale (bloomBlurY 0x4a845d), added as 64 x bloom to x (the S-curve pass 0x4a9fa2).
    // Not drawn: the streaks, the tint (TintScale x the luma's remap; Kino's and the defaults 0)
    float Scale[3], Bp[3], LoG[3], HiG[3], Radius[1];
    Floats(V, "r_bloomColorScale", Scale, 3, 0);
    Floats(V, "r_bloomCurveBreakpoint", Bp, 3, 1);
    Floats(V, "r_bloomCurveLoGamma", LoG, 3, 1);
    Floats(V, "r_bloomCurveHiGamma", HiG, 3, 1);
    Floats(V, "r_bloomBlurRadius", Radius, 1, 1.75f);
    if (P.Tone && (Scale[0] > 0 || Scale[1] > 0 || Scale[2] > 0))
    {
        P.Bloom = true;
        P.Input = 1.0f / 64;
        for (int K = 0; K < 3; K++)
        {
            P.Break[K] = std::clamp(Bp[K] * 4, 3.0517578e-05f, 32.0f) / 32;
            P.LoPower[K] = 1 / (LoG[0] == 0 ? 0.1f : LoG[K]);
            P.HiPower[K] = 1 / (HiG[0] == 0 ? 0.1f : HiG[K]);
            P.Gain[K] = 64 * Scale[K];
        }
        // the frame's height H at 1080 lines (the eighth-size target H / 8): the blur's sigma, and
        // the downsample and tent before the remap taken as one Gaussian (the tent of a 2-pixel step at a
        // quarter size: 0.71 eighth-pixel, with the 8x8 box: 0.75)
        constexpr float Eighths = 1080.0f / 8;
        P.Sigma = std::clamp(Radius[0], 1.0f, 3.0f) / Eighths;
        P.PreSigma = 0.75f / Eighths;
    }
    P.Set = true;
}

void ColorTemperature(float Kelvin, float Out[9])
{
    const M4 M = Temperature(Kelvin);
    for (int R = 0; R < 3; R++)
        for (int C = 0; C < 3; C++) Out[R * 3 + C] = M.V[R * 4 + C];
}

Tweaks Read(Maps::MapScene& Scene, const std::function<std::string(const std::string&)>& Rawfile)
{
    const std::string Map = StemOf(Scene.Name);
    Tweaks Set;
    if (Map.empty()) return Set;
    std::string VisionName;
    std::string Art = Rawfile("maps/createart/" + Map + "_art.gsc");
    if (Art.empty()) Art = Rawfile("maps/mp/createart/" + Map + "_art.gsc");   // a multiplayer map's
    if (!Art.empty()) ParseArtScript(Art, Scene.Fog, VisionName), Set = ParseTweaks(Art);
    if (VisionName.empty()) VisionName = Map;
    std::string Vis;
    // the client script takes another vision set up and keeps it (zombie_cosmodrome's once its power
    // is on, zombie_coast's from the spawn on): that one, and the fog its _fx script leaves
    if (const std::string Standing = StandingVision(Rawfile("clientscripts/" + Map + ".csc")); !Standing.empty() && Standing != Lower(VisionName))
        if (!(Vis = Rawfile("vision/" + Standing + ".vision")).empty())
        {
            VisionName = Standing;
            Maps::Fog Fog;
            if (StandingFog(Rawfile("clientscripts/" + Map + "_fx.csc"), Fog)) Scene.Fog = Fog;
        }
    if (Vis.empty()) Vis = Rawfile("vision/" + VisionName + ".vision");
    // a vision set no zone holds: the game loads vision/default.vision in its place (FUN_00794af0:
    // "couldn't open '%s'", then "default"; mp_cairo names mp_havana, mp_stadium mp_munich2)
    if (Vis.empty() && !(Vis = Rawfile("vision/default.vision")).empty()) VisionName = "default";
    if (Vis.empty()) return Set;
    Scene.Vision.Name = VisionName;
    ParseVision(Vis, Scene.Vision);
    return Set;
}
}
