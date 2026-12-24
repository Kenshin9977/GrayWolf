#include "stdafx.h"

// A map's light and post as the game stores them (MapScene::Look, MapLook.h) as JSON, <map>_look.json beside the .glb,
// and their images (WriteLookImages: the colour table as a .cube, the probes' panoramas stacked in .hdr files).

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "MapSceneWriter.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <fstream>

namespace Maps
{
namespace
{
    using Json = Look::Json;

    // a float as the shortest number that reads back the same (0.1, not 0.10000000149); null for a NaN or infinity
    Json Shortest(float V)
    {
        if (!std::isfinite(V)) return nullptr;
        char Text[64];
        const auto End = std::to_chars(Text, Text + sizeof Text, V).ptr;
        double D = V;
        std::from_chars(Text, End, D);
        return D;
    }

    Json Row(const float* V, size_t Count)
    {
        Json Out = Json::array();
        for (size_t K = 0; K < Count; K++) Out.push_back(Shortest(V[K]));
        return Out;
    }

    // an image's path as the file names it: from the file's own folder, forward slashes
    std::string Beside(const std::string& File, const std::filesystem::path& Folder)
    {
        std::error_code Ec;
        const std::filesystem::path Near = std::filesystem::proximate(File, Folder, Ec);
        const std::u8string U = (Ec ? std::filesystem::path(File) : Near).generic_u8string();
        return std::string(U.begin(), U.end());
    }

    Json Of(const Look::Section& S)
    {
        Json Out = Json::object();
        if (!S.Kind.empty()) Out["kind"] = S.Kind;
        if (!S.From.empty()) Out["from"] = S.From;
        if (!S.Values.empty()) Out["values"] = S.Values;
        if (!S.Units.empty()) Out["units"] = S.Units;
        if (!S.Inferred.empty()) Out["inferred"] = S.Inferred;
        return Out;
    }

    void AddList(Json& Out, const char* Name, const std::vector<Look::Section>& List)
    {
        for (const Look::Section& S : List)
            if (!S.Empty()) Out[Name].push_back(Of(S));
    }

    // an object's members a line each, a list of objects too, anything else on one line
    void Print(std::string& Out, const Json& J, int Depth)
    {
        const bool Object = J.is_object() && !J.empty(), List = J.is_array() && !J.empty() && J.front().is_object();
        if (!Object && !List)
        {
            // (a game's text may not be UTF-8: the odd byte is replaced, not a failure)
            Out += J.dump(-1, ' ', false, Json::error_handler_t::replace);
            return;
        }
        Out += Object ? '{' : '[';
        bool First = true;
        for (const auto& [Key, V] : J.items())
        {
            Out += First ? "\n" : ",\n";
            Out.append((size_t)Depth + 1, ' ');
            if (Object) Out += Json(Key).dump(-1, ' ', false, Json::error_handler_t::replace) + ": ";
            Print(Out, V, Depth + 1);
            First = false;
        }
        Out += '\n';
        Out.append((size_t)Depth, ' ');
        Out += Object ? '}' : ']';
    }

    class LookSceneWriter final : public ISceneWriter
    {
    public:
        const char* Extension() const override { return "_look.json"; }
        bool Write(const MapScene& Scene, const std::string& Path, const Materials::IAdapter&, SceneWriteResult& Result,
                   std::string& Error, const WriteProgress&) const override
        {
            const Look& L = Scene.Look;
            if (L.Empty()) return true;   // a game or map that gives none: not a failure
            const std::filesystem::path Folder = std::filesystem::path(Path).parent_path();
            Json Out = { { "format", "graywolf-look" }, { "version", 1 }, { "map", Scene.Name }, { "game", Scene.Game } };
            if (!L.Sun.Empty()) Out["sun"] = Of(L.Sun);
            if (!L.Exposure.Empty()) Out["exposure"] = Of(L.Exposure);
            AddList(Out, "fog", L.Fog);
            if (const Look::ColorTable& G = L.Grading; !G.Name.empty() || !G.File.empty() || !G.About.Empty())
            {
                Json& To = Out["color_grading"] = Of(G.About);
                if (!G.Name.empty()) To["name"] = G.Name;
                if (G.Size) To["size"] = G.Size;
                if (!G.File.empty()) To["file"] = Beside(G.File, Folder);
                if (!G.Input.empty()) To["input"] = G.Input;
                if (!G.Output.empty()) To["output"] = G.Output;
            }
            for (const Look::ReflectionProbe& P : L.Probes)
            {
                Json To = Json::object();
                if (!P.Name.empty()) To["name"] = P.Name;
                To["origin"] = Row(P.Origin, 3);
                if (P.HasBox) To["box"] = { { "center", Row(P.Center, 3) }, { "half", Row(P.Half, 3) }, { "axis", Row(P.Axis, 9) } };
                if (!P.File.empty())
                {
                    To["image"] = Beside(P.File, Folder);
                    To["layout"] = P.Layout;
                    if (P.Slice >= 0) To["slice"] = P.Slice, To["slices"] = P.Slices;
                }
                To.update(Of(P.About));
                Out["reflection_probes"].push_back(std::move(To));
            }
            AddList(Out, "volumetrics", L.Volumetrics);
            AddList(Out, "weather", L.Weather);
            for (const Look::RawSource& R : L.Raw)
            {
                Json To = { { "from", R.From } };
                if (!R.Text.empty()) To["text"] = R.Text;
                if (!R.Values.empty()) To["values"] = R.Values;
                Out["raw"].push_back(std::move(To));
            }
            std::ofstream File(Path, std::ios::binary);
            std::string Text;
            Print(Text, Out, 0);
            if (!File || !(File << Text << '\n'))
            {
                Error = "cannot write " + Path;
                return false;
            }
            Result.Counters = { { "map_look_json", 1 } };
            if (!L.Probes.empty()) Result.Counters.emplace_back("map_look_probes", L.Probes.size());
            return true;
        }
    };

    bool WriteCube(const Look::ColorTable& G, const std::filesystem::path& File)
    {
        std::string Out = std::format("TITLE \"{}\"\nLUT_3D_SIZE {}\n", ExportNaming::SafeFileName(G.Name), G.Size);
        for (size_t K = 0; K + 2 < G.Rgb.size(); K += 3) Out += std::format("{:.6f} {:.6f} {:.6f}\n", G.Rgb[K], G.Rgb[K + 1], G.Rgb[K + 2]);
        std::ofstream To(File, std::ios::binary);
        return To && To << Out;
    }
}

Look::Section& Look::Section::Set(const std::string& Name, float V, const std::string& Unit, bool Guess)
{
    Values[Name] = Shortest(V);
    if (!Unit.empty()) Units[Name] = Unit;
    if (Guess) Inferred.push_back(Name);
    return *this;
}

Look::Section& Look::Section::Set(const std::string& Name, const float* V, size_t Count, const std::string& Unit, bool Guess)
{
    Values[Name] = Row(V, Count);
    if (!Unit.empty()) Units[Name] = Unit;
    if (Guess) Inferred.push_back(Name);
    return *this;
}

Look::Section& Look::Section::Text(const std::string& Name, const std::string& V, bool Guess)
{
    Values[Name] = V;
    if (Guess) Inferred.push_back(Name);
    return *this;
}

Look::Section& Look::Section::Whole(const std::string& Name, int64_t V, bool Guess)
{
    Values[Name] = V;
    if (Guess) Inferred.push_back(Name);
    return *this;
}

Look::Section& Look::Section::Flag(const std::string& Name, bool V, bool Guess)
{
    Values[Name] = V;
    if (Guess) Inferred.push_back(Name);
    return *this;
}

bool Look::Empty() const
{
    const auto None = [](const std::vector<Section>& List) {
        return std::all_of(List.begin(), List.end(), [](const Section& S) { return S.Empty(); });
    };
    return Sun.Empty() && Exposure.Empty() && None(Fog) && None(Volumetrics) && None(Weather) && Grading.Name.empty() &&
           Grading.File.empty() && Grading.About.Empty() && Probes.empty() && Raw.empty();
}

void WriteLookImages(Look& L, const std::filesystem::path& Dir, const std::string& Map, std::map<std::string, size_t>& Counters)
{
    std::error_code Ec;
    if (Look::ColorTable& G = L.Grading; G.Size && G.Rgb.size() == (size_t)G.Size * G.Size * G.Size * 3)
    {
        std::filesystem::create_directories(Dir, Ec);
        const std::filesystem::path File = Dir / ExportNaming::SafeFileName(Map + "_grading.cube");
        if (WriteCube(G, File)) G.File = File.string(), Counters["map_look_grading"]++;
        else Counters["map_look_images_failed"]++;
        G.Rgb = std::vector<float>();
    }
    // the probes' panoramas, those of one width stacked, as many as a 16384-texel high image holds
    std::map<uint32_t, std::vector<Look::ReflectionProbe*>> ByWidth;
    for (Look::ReflectionProbe& P : L.Probes)
        if (P.Width >= 2 && (P.Load || P.Rgb.size() == (size_t)P.Width * (P.Width / 2) * 3)) ByWidth[P.Width].push_back(&P);
    int Page = 0;
    for (auto& [Width, List] : ByWidth)
    {
        const size_t Texels = (size_t)Width * (Width / 2), Most = (std::max)((size_t)1, (size_t)(16384 / (Width / 2)));
        for (size_t Next = 0; Next < List.size();)
        {
            std::vector<Look::ReflectionProbe*> Held;
            for (; Next < List.size() && Held.size() < Most; Next++)
            {
                Look::ReflectionProbe& P = *List[Next];
                if (P.Load && (!P.Load(P) || P.Rgb.size() != Texels * 3)) Counters["map_look_images_failed"]++;
                else Held.push_back(&P);
                P.Load = nullptr;
            }
            const size_t Count = Held.size();
            if (Count == 0) break;
            std::vector<float> Rgba(Texels * Count * 4, 1.0f);
            for (size_t K = 0; K < Count; K++)
            {
                std::vector<float>& Rgb = Held[K]->Rgb;
                for (size_t T = 0; T < Texels; T++)
                    for (size_t C = 0; C < 3; C++) Rgba[(K * Texels + T) * 4 + C] = Rgb[T * 3 + C];
                Rgb = std::vector<float>();
            }
            std::filesystem::create_directories(Dir, Ec);
            const std::filesystem::path File = Dir / ExportNaming::SafeFileName(std::format("{}_probes{}.hdr", Map, Page++));
            if (!ExportWriters::WritePixels(Rgba.data(), Width, (uint32_t)(Width / 2 * Count), true, File.string()))
            {
                Counters["map_look_images_failed"]++;
                continue;
            }
            for (size_t K = 0; K < Count; K++)
            {
                Look::ReflectionProbe& P = *Held[K];
                P.File = File.string(), P.Layout = "panorama", P.Slice = (int)K, P.Slices = (int)Count;
            }
        }
    }
}

const ISceneWriter& LookWriter()
{
    static const LookSceneWriter Writer;
    return Writer;
}
}
