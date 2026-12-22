#include "stdafx.h"

// What an Infinity Ward level looks like beyond its geometry: its sky's material, its vision set and light set
// (Games/IW/IwLook.h reads their text).

#include "Games/IW/IWZone.h"

#include "ExportNaming.h"
#include "FastFile.h"
#include "Games/IW/IwLook.h"
#include "MapScene.h"

#include <miniz/miniz.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace fs = std::filesystem;

bool IWZone::MaterialConstant(int64_t Pos, const MapLayout& M, const char* Name, float Out[4]) const
{
    if (Pos < 0 || M.MaterialConstants < 0) return false;
    const auto& Img = Image();
    const int64_t List = Off(PointerAt(Pos + M.MaterialConstants));
    for (int K = 0, N = At<uint8_t>(Img, Pos + M.MaterialConstantCount); List >= 0 && K < N; K++)
    {
        const int64_t C = List + K * 32;
        if ((uint64_t)C + 32 > Img.size()) return false;
        if (_strnicmp(reinterpret_cast<const char*>(Img.data()) + C + 4, Name, std::min<size_t>(12, std::strlen(Name))) != 0) continue;
        for (int J = 0; J < 4; J++) Out[J] = At<float>(Img, C + 16 + J * 4);
        return true;
    }
    return false;
}

bool IWZone::LoadBeside(const std::string& File, IwBeside::Set& Beside)
{
    if (WalkProfile() == nullptr) return false;
    const fs::path Dir = fs::path(FastFilePath()).parent_path();
    std::error_code Ec;
    std::vector<fs::path> Folders = { Dir };
    for (const auto& E : fs::directory_iterator(Dir, Ec))
        if (E.is_directory(Ec)) Folders.push_back(E.path());
    const auto Held = [&] { return std::find_if(Folders.begin(), Folders.end(), [&](const fs::path& F) { return fs::exists(F / File, Ec); }); };
    auto Folder = Held();
    if (Folder == Folders.end() && PullBeside(File)) Folder = Held();
    if (Folder == Folders.end()) return false;
    std::map<std::string, size_t> Loads;
    return Beside.Load({ (*Folder / File).string() }, *WalkProfile(), 1ull << 44, Loads) != 0;
}

namespace
{
    // the assets of a type in a zone loaded beside (each walk numbers its types on its own)
    std::vector<uint64_t> BesideAssets(const IwBeside::Zone& Z, const char* Type)
    {
        std::vector<uint64_t> Out;
        for (const auto& I : Z.R.Instances)
            if (I.Owner < Z.R.OwnerNames.size() && Z.R.OwnerNames[I.Owner] == Type) Out.push_back(Z.Base + (uint64_t)I.Pos);
        return Out;
    }

    template <class T>
    T BesideAt(const IwBeside::Set& Beside, uint64_t Address)
    {
        T V{};
        if (const uint8_t* P = Beside.Locate(Address, sizeof(T))) std::memcpy(&V, P, sizeof(T));
        return V;
    }

    // the text of the string pointer at Address
    std::string BesideText(const IwBeside::Set& Beside, uint64_t Address)
    {
        const uint64_t At = BesideAt<uint64_t>(Beside, Address);
        std::string S;
        for (const uint8_t* P; S.size() < 256 && (P = Beside.Locate(At + S.size(), 1)) != nullptr && *P != 0;) S.push_back((char)*P);
        return S;
    }

    // a rawfile's bytes, as ZonekitZone::RawBytes reads them (zlib when a packed size is set)
    bool BesideRaw(const IwBeside::Set& Beside, uint64_t At, int64_t SizeAt, int64_t DataAt, int64_t PackedAt, std::vector<uint8_t>& Out)
    {
        const auto Size = BesideAt<uint32_t>(Beside, At + (uint64_t)SizeAt), Packed = PackedAt >= 0 ? BesideAt<uint32_t>(Beside, At + (uint64_t)PackedAt) : 0;
        const uint32_t Held = Packed ? Packed : Size;
        const uint8_t* Data = Held ? Beside.Locate(BesideAt<uint64_t>(Beside, At + (uint64_t)DataAt), Held) : nullptr;
        if (Data == nullptr) return false;
        if (!Packed)
        {
            Out.assign(Data, Data + Size);
            return true;
        }
        Out.resize((size_t)Size + 1);
        mz_ulong Got = (mz_ulong)Out.size();
        if (mz_uncompress(Out.data(), &Got, Data, (mz_ulong)Packed) != MZ_OK) return false;
        Out.resize(std::min<size_t>(Got, Size));
        return true;
    }
}

// Advanced Warfare to WWII's sky pixel shaders: image * hdrColorParms.x + hdrColorParms.y (0 on every sky read), then
// the exposure every surface gets; WWII's vertex shader turns the view by skyRotationParms (its sine, its cosine, the
// degrees) before the dome's lookup, which MapSky.cpp turns a quarter
void IWZone::SkyFromMaterial(Maps::MapScene& Scene, int64_t Material, const MapLayout& M)
{
    // a material named only (,name: the Remastered games'): its constants are in the level's techsets_ zone
    IwBeside::Set Beside;
    uint64_t Defined = 0;
    if (const std::string Named = Material >= 0 ? StringAt(PointerAt(Material)) : std::string(); M.MaterialConstants >= 0 && Named.starts_with(','))
    {
        const std::string Level = Scene.Name.substr(Scene.Name.find_last_of('/') + 1);
        if (LoadBeside("techsets_" + Level.substr(0, Level.find('.')) + ".ff", Beside))
            for (const auto& Z : Beside.All())
                for (const uint64_t At : BesideAssets(*Z, "material"))
                    if (_stricmp(BesideText(Beside, At).c_str(), Named.c_str() + 1) == 0) Defined = At;
        Counter(Defined != 0 ? "map_sky_material_beside" : "map_sky_material_unread")++;
    }
    const auto Constant = [&](const char* Name, float (&Out)[4]) {
        if (Defined == 0) return MaterialConstant(Material, M, Name, Out);
        const auto List = BesideAt<uint64_t>(Beside, Defined + (uint64_t)M.MaterialConstants);
        for (uint64_t K = 0, N = BesideAt<uint8_t>(Beside, Defined + (uint64_t)M.MaterialConstantCount); K < N; K++)
        {
            const uint8_t* C = Beside.Locate(List + K * 32, 32);
            if (C == nullptr || _strnicmp(reinterpret_cast<const char*>(C) + 4, Name, std::min<size_t>(12, std::strlen(Name))) != 0) continue;
            std::memcpy(Out, C + 16, sizeof(Out));
            return true;
        }
        return false;
    };
    float V[4];
    if (Constant("hdrColorParms", V) && V[0] > 0)
        Scene.Sky.Look.Scale = V[0], Scene.SkyUnit = 1.0f;
    if (Constant("skyRotationParms", V) && std::fabs(V[0] * V[0] + V[1] * V[1] - 1) < 0.01f)
        Scene.Sky.Look.Turn = 90.0f - std::atan2(V[0], V[1]) * 180 / 3.14159265f, Scene.Sky.Look.TurnOfMaterial = true;
}

std::string IWZone::RawfileText(const std::string& Name, const RawLayout& L) const
{
    for (const auto& I : Walk().Instances)
    {
        if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
        std::vector<uint8_t> Bytes;
        if (_stricmp(AssetName(DiskGame::Kind::Rawfile, I.Pos).c_str(), Name.c_str()) == 0 && RawBytes(I.Pos, L, Bytes))
            return std::string(Bytes.begin(), std::find(Bytes.begin(), Bytes.end(), (uint8_t)0));
    }
    return std::string();
}

bool IWZone::ReadVision(Maps::MapScene& Scene, const RawLayout& L, const std::vector<std::string>& Common)
{
    const std::string Map = Scene.Name.substr(Scene.Name.find_last_of('/') + 1), Stem = Map.substr(0, Map.find('.'));
    std::string Text = RawfileText("vision/" + Stem + ".vision", L);
    if (Text.empty())
    {
        // Infinite Warfare's: its name is a string of the zone's ncs_vsn_level list (the visions of the level, in
        // alphabetical order: <map>.vision before <map>_interior.vision), which the reader does not resolve: of the
        // rawfiles that are visions and have no name here, the one whose name comes first (proven on mp_proto: the
        // two references are 23 bytes apart, the length of the first)
        uint64_t First = ~0ull;
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "rawfile")) continue;
            const std::string N = AssetName(DiskGame::Kind::Rawfile, I.Pos);
            const uint64_t Reference = At<uint64_t>(Image(), I.Pos);
            std::vector<uint8_t> Bytes;
            if (N.find('/') != std::string::npos || Reference >= First || !RawBytes(I.Pos, L, Bytes)) continue;
            const std::string Read(Bytes.begin(), std::find(Bytes.begin(), Bytes.end(), (uint8_t)0));
            if (Read.find("tonemapMode") != std::string::npos) Text = Read, First = Reference;
        }
    }
    if (Text.empty() && !Common.empty())
    {
        // the visions of a zone every level loads (Modern Warfare Remastered's patch_common_mp), read once a run
        static std::mutex Lock;
        static std::map<std::string, std::map<std::string, std::string>> Kept;
        const std::lock_guard Guard(Lock);
        for (const std::string& File : Common)
        {
            const auto [It, New] = Kept.try_emplace((fs::path(FastFilePath()).parent_path() / File).string());
            IwBeside::Set Beside;
            if (New && LoadBeside(File, Beside))
                for (const auto& Z : Beside.All())
                    for (const uint64_t At : BesideAssets(*Z, "rawfile"))
                    {
                        const std::string Name = ExportNaming::Lower(BesideText(Beside, At));
                        std::vector<uint8_t> Bytes;
                        if (Name.starts_with("vision/") && BesideRaw(Beside, At, L.SizeAt, L.DataAt, L.PackedAt, Bytes)) It->second[Name] = std::string(Bytes.begin(), std::find(Bytes.begin(), Bytes.end(), (uint8_t)0));
                    }
            if (const auto Held = It->second.find("vision/" + ExportNaming::Lower(Stem) + ".vision"); Held != It->second.end())
            {
                Text = Held->second;
                Counter("map_vision_common")++;
                break;
            }
        }
    }
    if (Text.empty()) return false;
    Scene.Vision.Name = Stem;
    IwLook::ParseVision(Text, Scene.Vision);
    return true;
}

bool IWZone::ReadLightSet(Maps::MapScene& Scene)
{
    const std::string Map = Scene.Name.substr(Scene.Name.find_last_of('/') + 1), Stem = Map.substr(0, Map.find('.'));
    const std::string Table = "maps/createart/" + Stem + "_lightsets_hdr.csv";
    uint32_t Columns = 0, Rows = 0;
    std::vector<std::string> Cells;
    for (const auto& I : Walk().Instances)
        if (OwnerIs(I, "stringtable") && _stricmp(AssetName(DiskGame::Kind::Data, I.Pos).c_str(), Table.c_str()) == 0 &&
            StringTableCells(I.Pos, {}, Columns, Rows, Cells) && IwLook::AddLightSet(Columns, Rows, Cells, Stem, Scene.Vision))
            return true;
    // the level's localized zones: the table is the same in every language
    static constexpr const char* Languages[] = { "eng", "fra", "ger", "deu", "spa", "ita", "rus", "pol", "por", "jpn", "kor", "chs", "cht", "ens", "mex", "ara", "cze" };
    for (const char* Patch : { "patch_", "" })
        for (const char* Language : Languages)
        {
            IwBeside::Set Beside;
            if (!LoadBeside(std::string(Language) + "_" + Patch + Stem + ".ff", Beside)) continue;
            for (const auto& Z : Beside.All())
                for (const uint64_t At : BesideAssets(*Z, "stringtable"))
                {
                    if (_stricmp(BesideText(Beside, At).c_str(), Table.c_str()) != 0) continue;
                    const auto Wide = BesideAt<int32_t>(Beside, At + 8), High = BesideAt<int32_t>(Beside, At + 12);
                    const auto List = BesideAt<uint64_t>(Beside, At + 16);
                    if (Wide <= 1 || High <= 1 || (int64_t)Wide * High > 1 << 20) continue;
                    Cells.clear();
                    for (int64_t K = 0; K < (int64_t)Wide * High; K++) Cells.push_back(BesideText(Beside, List + (uint64_t)K * 16));
                    if (IwLook::AddLightSet((uint32_t)Wide, (uint32_t)High, Cells, Stem, Scene.Vision))
                    {
                        Counter("map_light_set_beside")++;
                        return true;
                    }
                }
        }
    return false;
}

namespace
{
    // the sky's factor of the vision, r_hdrSkyIntensity x r_hdrSkyColorTint (Infinite Warfare's w_sky and Ghosts'
    // sky_blml: the cube times that constant)
    void SkyFromVision(Maps::MapScene& Scene)
    {
        if (IwLook::Dvar(Scene.Vision, "r_hdrSkyIntensity").empty()) return;
        float Tint[3] = { 1, 1, 1 };
        IwLook::Numbers(Scene.Vision, "r_hdrSkyColorTint", Tint, 3);
        Scene.Sky.Look.Scale = IwLook::Number(Scene.Vision, "r_hdrSkyIntensity", 1);
        if (Tint[0] != 1 || Tint[1] != 1 || Tint[2] != 1)
        {
            Scene.Sky.Look.Tinted = true;
            for (int K = 0; K < 3; K++) Scene.Sky.Look.Tint[K * 4] = Tint[K];
        }
        Scene.SkyUnit = 1.0f;
    }
}

void IWZone::ReadLook(Maps::MapScene& Scene, const std::vector<std::string>& Common)
{
    const bool Vision = ReadVision(Scene, { 0xc, 0x10, 8 }, Common);
    if (IwLook::Dvar(Scene.Vision, "tonemapmidev").empty()) ReadLightSet(Scene);
    Counter(Vision ? "map_vision" : "map_without_vision")++;
    if (!Scene.Vision.Dvars.empty()) IwLook::Film(Scene.Vision);
    Counter(IwLook::Exposure(Scene.Vision) ? "map_exposure_rule" : "map_without_exposure_rule")++;
    SkyFromVision(Scene);
    ReadFog(Scene, { 0xc, 0x10, 8 });
}

// Modern Warfare 3's exe (0x1401d85d0; Modern Warfare 2's alike, 0x140060b20) multiplies a primary light's colour by
// the vision's r_primaryLightTweakDiffuseStrength, then makes it linear from sRGB; its lit shaders add colour *
// falloff(distance / radius)^2, the falloff an image of the light's definition. No inverse square: the lamp written
// is the one shedding the same light in all within the radius under a straight falloff, 1 - x (the integral of
// x^2 (1 - x)^2 is 1 / 30; a choice for the other falloffs, near them)
void IWZone::DisplayLight(const Maps::MapScene& Scene, float Color[3])
{
    const float Strength = IwLook::Number(Scene.Vision, "r_primaryLightUseTweaks", 0) != 0 ? IwLook::Number(Scene.Vision, "r_primaryLightTweakDiffuseStrength", 1) : 1.0f;
    for (int K = 0; K < 3; K++)
    {
        const float C = Color[K] * Strength;
        Color[K] = C <= 0.03928f ? C / 12.92f : std::pow((C + 0.055f) / 1.055f, 2.4f);
    }
}

void IWZone::ReadDisplayLook(Maps::MapScene& Scene, const RawLayout& L)
{
    const bool Vision = ReadVision(Scene, L);
    Counter(Vision ? "map_vision" : "map_without_vision")++;
    if (Vision)
    {
        IwLook::Film(Scene.Vision);
        Scene.Vision.Film.Srgb = true;
    }
    ReadFog(Scene, L);
    for (Maps::Light& Lamp : Scene.Lights)
    {
        DisplayLight(Scene, Lamp.Color);
        Lamp.GivenAt = Lamp.Radius * std::sqrt(1.0f / 30);
    }
    Scene.LampUnit = Maps::CandelaAtOneInch;
    Scene.FixedExposure = true, Scene.LightExposure = 0;
    Scene.SkyUnit = 1.0f;
}

// Ghosts: the exe gives a primary light's colour as it is on a world of version 58 or more (0x140548a4c: every map
// read is 74; before, linear from sRGB as Modern Warfare 3) times the vision's strength for the PC (_NG). The
// tonemapping asset (0x70, its name at 0x68) named by the vision's toneMapping: seven rows of three, in the order of
// Infinite Warfare's names for them (toneToeStrength, toneToeAngleNumerator, toneToeAngleDenominator,
// toneLinearStrength, toneLinearAngle, toneShoulderStrength) and the white point (inferred: 3 to 11), then
// toneExposure, toneExposureMax, toneExposureTargetSceneLuminance and the two rates; the pixel shader
// postfx_macroclut's curve. Its colour table (the colorization set's grading) is not read
float IWZone::ReadIrisLook(Maps::MapScene& Scene)
{
    const bool Vision = ReadVision(Scene, { 0xc, 0x10, 8 });
    Counter(Vision ? "map_vision" : "map_without_vision")++;
    SkyFromVision(Scene);
    ReadFog(Scene, { 0xc, 0x10, 8 });
    const float Strength = IwLook::Number(Scene.Vision, "r_primaryLightUseTweaks_NG", 0) != 0 ? IwLook::Number(Scene.Vision, "r_primaryLightTweakDiffuseStrength_NG", 1) : 1.0f;
    if (Strength != 1.0f)
    {
        for (Maps::Light& Lamp : Scene.Lights)
            for (float& C : Lamp.Color) C *= Strength;
        Scene.Sky.SunBrightness *= Strength;
    }
    for (Maps::Light& Lamp : Scene.Lights) Lamp.GivenAt = Lamp.Radius * std::sqrt(1.0f / 30);   // (ReadDisplayLook)
    const std::string Tone = IwLook::Dvar(Scene.Vision, "toneMapping");
    for (const auto& I : Walk().Instances)
    {
        if (Tone.empty() || !OwnerIs(I, "tonemapping") || _stricmp(StringAt(PointerAt(I.Pos + 0x68)).c_str(), Tone.c_str()) != 0) continue;
        const auto Row = [&](int K) { return At<float>(Image(), I.Pos + K * 12 + 4); };   // (green: the rows' three are near)
        auto& P = Scene.Vision.Film;
        const float D = Row(0), E = Row(1), F = Row(2), B = Row(3), C = Row(4), A = Row(5), W = Row(6);
        const auto H = [&](float X) { return (X * (A * X + C * B) + D * E) / (X * (A * X + B) + D * F) - E / F; };
        if (F == 0 || !(H(W) > 1e-6f)) break;
        P.Set = P.NoFilm = P.Tone = P.Iris = true;
        const float Curve[6] = { A, B, C, D, E, F };
        std::copy(Curve, Curve + 6, P.Curve);
        P.White = 1 / H(W), P.Scale = 1;
        P.IrisLeast = At<float>(Image(), I.Pos + 0x54), P.IrisMost = At<float>(Image(), I.Pos + 0x58), P.IrisTarget = At<float>(Image(), I.Pos + 0x5c);
        Counter("map_exposure_rule")++;
        Scene.LampUnit = Maps::CandelaAtOneInch;
        return Strength;
    }
    Counter("map_without_exposure_rule")++;
    return Strength;
}

void IWZone::ReadFog(Maps::MapScene& Scene, const RawLayout& L)
{
    const std::string Map = Scene.Name.substr(Scene.Name.find_last_of('/') + 1), Stem = Map.substr(0, Map.find('.'));
    bool Atmospheric = false;
    if (!IwLook::DvarFog(Scene.Vision, Scene.Fog))
        for (const char* End : { "_fog_hdr.gsc", "_fog.gsc", "_art.gsc" })
        {
            std::string Text;
            for (const char* Folder : { "maps/createart/", "maps/mp/createart/" })
                if (Text.empty()) Text = RawfileText(Folder + Stem + End, L);
            if (!Text.empty() && (IwLook::VisionFog(Text, Stem, Scene.Fog, Atmospheric) || Atmospheric || IwLook::ExpFog(Text, Scene.Fog))) break;
        }
    // a sun fog's direction written the other way round from the sun's (Infinite Warfare's mp_dome_iw)
    if (Maps::Fog& F = Scene.Fog; F.Ray)
        if (const float* S = Scene.Sky.Sun; F.SunDir[0] * S[0] + F.SunDir[1] * S[1] + F.SunDir[2] * S[2] < -0.9f)
            for (float& D : F.SunDir) D = -D;
    Counter(Scene.Fog.Atmosphere ? "map_atmosphere" : Scene.Fog.Set ? "map_fog" : Atmospheric ? "map_atmospheric_fog_unread" : "map_without_fog")++;
}
