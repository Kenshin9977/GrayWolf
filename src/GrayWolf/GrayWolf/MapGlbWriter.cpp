#include "stdafx.h"

#include "MapGlbWriter.h"

#include "GltfSceneWriter.h"
#include "MapImportScript.h"
#include "MapMaterials.h"
#include "MapSceneWriter.h"
#include "MaterialDescription.h"
#include "PreviewTextures.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <thread>
#include <map>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace Maps
{
namespace
{
    // COLOR_0 is the vertex's tint (white for a material's layer weights: MapScene's Tint)
    GltfSceneWriter::Vertex ToGltf(const Vertex& V, bool Weights)
    {
        GltfSceneWriter::Vertex O;
        for (int K = 0; K < 3; K++)
        {
            O.pos[K] = V.Pos[K];
            O.normal[K] = V.Normal[K];
        }
        O.uv[0] = V.Uv[0];
        O.uv[1] = V.Uv[1];
        for (int K = 0; K < 4; K++) O.color[K] = Tint(V, Weights)[K];
        return O;
    }

    // A surface whose triangles sample several baked lightmaps (Surface::Lightmaps, a triangle's
    // its first vertex's) as one surface per lightmap, in the order they first appear, each with
    // its vertices only; empty when it samples one (or none): the surface is drawn as it is
    std::vector<Surface> ByLightmap(const Surface& Sf)
    {
        const size_t Nv = Sf.Vertices.size();
        if (Sf.Lightmaps.size() != Nv || Sf.LightmapUvs.size() != Nv * 2) return {};
        std::vector<int16_t> Order;
        for (size_t T = 0; T + 2 < Sf.Indices.size(); T += 3)
            if (Sf.Indices[T] < Nv && std::find(Order.begin(), Order.end(), Sf.Lightmaps[Sf.Indices[T]]) == Order.end())
                Order.push_back(Sf.Lightmaps[Sf.Indices[T]]);
        if (Order.size() < 2) return {};
        const uint32_t More = Sf.UvSets > 1 && Sf.MoreUvs.size() == Nv * (Sf.UvSets - 1) * 2 ? Sf.UvSets - 1 : 0;
        std::vector<Surface> Out;
        for (const int16_t L : Order)
        {
            Surface S;
            S.Material = Sf.Material;
            S.UvSets = More ? Sf.UvSets : 1;
            std::vector<uint32_t> Local(Nv, UINT32_MAX);
            for (size_t T = 0; T + 2 < Sf.Indices.size(); T += 3)
            {
                if (Sf.Indices[T] >= Nv || Sf.Indices[T + 1] >= Nv || Sf.Indices[T + 2] >= Nv || Sf.Lightmaps[Sf.Indices[T]] != L) continue;
                for (int K = 0; K < 3; K++)
                {
                    const uint32_t I = Sf.Indices[T + K];
                    if (Local[I] == UINT32_MAX)
                    {
                        Local[I] = (uint32_t)S.Vertices.size();
                        S.Vertices.push_back(Sf.Vertices[I]);
                        S.Lightmaps.push_back(L);
                        S.LightmapUvs.insert(S.LightmapUvs.end(), Sf.LightmapUvs.begin() + I * 2, Sf.LightmapUvs.begin() + I * 2 + 2);
                        if (More) S.MoreUvs.insert(S.MoreUvs.end(), Sf.MoreUvs.begin() + I * More * 2, Sf.MoreUvs.begin() + (I + 1) * More * 2);
                        if (Sf.MoreWeights.size() == Nv * 4)
                            S.MoreWeights.insert(S.MoreWeights.end(), Sf.MoreWeights.begin() + I * 4, Sf.MoreWeights.begin() + I * 4 + 4);
                        if (Sf.Light.size() == Nv * 3) S.Light.insert(S.Light.end(), Sf.Light.begin() + I * 3, Sf.Light.begin() + I * 3 + 3);
                        if (Sf.Exposure.size() == Nv) S.Exposure.push_back(Sf.Exposure[I]);
                    }
                    S.Indices.push_back(Local[I]);
                }
            }
            Out.push_back(std::move(S));
        }
        return Out;
    }

    // The scene's extras: the baked lightmaps (MapScene's Lightmap: the pages written, how the
    // game decodes them; a primitive's extras.lightmap and _LIGHTMAP_UV name one) and the
    // reflection probes (their origin, game space, and cube file); "" when the scene has neither
    std::string BakedLighting(const MapScene& Scene, const fs::path& Dir)
    {
        const auto FileOf = [&](const std::string& Image) {
            const auto It = Scene.Images.find(Image);
            return It == Scene.Images.end() || It->second.File.empty() ? std::string() : RelativeTo(It->second.File, Dir);
        };
        nlohmann::json Extras = nlohmann::json::object();
        if (!Scene.Lightmaps.empty())
        {
            nlohmann::json Maps = nlohmann::json::array();
            for (const Lightmap& L : Scene.Lightmaps)
            {
                nlohmann::json J = { { "index", L.Index }, { "source", L.Source }, { "width", L.Width }, { "height", L.Height } };
                for (const auto& [Page, File] : L.Files) J[Page] = RelativeTo(File, Dir);
                if ((L.TangentSlope || L.Octahedral) && L.Files.count("direction")) J["direction_space"] = L.Octahedral ? "tangent_octahedral" : "tangent_slope";
                if (L.Files.count("basis_r"))
                {
                    J["sun_light"] = { L.BasisSun[0], L.BasisSun[1], L.BasisSun[2] };
                    J["diffuse"] = "(dot(basis_<channel>, w) + sun_visibility * sun_light * max(0, dot(toward the sun, normal))) ^ 2.2; with (x, y) the "
                                   "normal map's slope, z = sqrt(1 - x^2 - y^2), w.r = saturate(1 - 1.04677 acos(z)), and (1 - w.r) shared by g, b, a "
                                   "between the two nearest of 90, 210, 330 degrees to atan2(y, x). ambient: a flat normal's, no sun";
                }
                if (L.Display)
                {
                    J["light_space"] = "display";
                    J["sun_light"] = { L.BasisSun[0], L.BasisSun[1], L.BasisSun[2] };
                    J["diffuse"] = "(the tangent_slope sum of the pages + sun_visibility * sun_light * max(0, dot(toward the sun, normal))) ^ 2.2, "
                                   "no sun over a primitive whose extras hold primary_light false";
                }
                Maps.push_back(J);
            }
            Extras["lightmaps"] = {
                { "uv", "_LIGHTMAP_UV" },
                { "primitive", "extras.lightmap" },
                { "pages", { { "ambient", "HDR colour, linear (the game's rgb / a)" },
                             { "highlight", "HDR colour, linear (the game's rgb / a)" },
                             { "direction", "the dominant light's direction, world space (Z up): rgb * 2 - 1; a map's "
                                            "direction_space \"tangent_slope\": a tangent-space slope d = rg * 4 - 2" } } },
                { "diffuse", "ambient + highlight * saturate(dot(direction, normal)); tangent_slope (n the normal map's slope): "
                             "ambient * (0.4 + 0.6 exp(-|n|^2)) + highlight * saturate(w (1 + dot(d, n))), "
                             "w = (0.4 + 0.6 exp(-|d|^2)) (0.4 + 0.6 exp(-|n|^2))" },
                { "shading", "colour = albedo (linear) * diffuse * exposure (the game's hdrControl0.x, not stored in the map)" },
                { "maps", Maps } };
            // Modern Warfare II and III (written for them only)
            if (std::any_of(Scene.Lightmaps.begin(), Scene.Lightmaps.end(), [](const Lightmap& L) { return L.Octahedral; }))
                Extras["lightmaps"]["diffuse"] = "tangent_octahedral (n the tangent-space normal, d = direction.rg * 2 - 1, "
                                                 "l = normalize(x = (d.x + d.y) / 2, y = (d.x - d.y) / 2, max(0.0341, 1 - |x| - |y|))): "
                                                 "ambient * (1 + n.z) / 2 + highlight * saturate(dot(n, l))";
            if (const Sky& S = Scene.Sky; S.HasLight)
                Extras["lightmaps"]["sun"] = {
                    { "light", { S.SunColor[0] * S.SunLight, S.SunColor[1] * S.SunLight, S.SunColor[2] * S.SunLight } },
                    { "toward", { S.Sun[0], S.Sun[1], S.Sun[2] } },
                    { "exposure", S.Exposure },
                    { "formula", S.SunLive ? "diffuse += light * saturate(dot(toward, normal)) where the sun reaches (its shadow is drawn live)" : Scene.Lightmaps.front().Files.count("basis_r") ? "a lamp's, for what no lightmap covers; the lightmaps' own: their diffuse"
                                 : "diffuse += the direction page's alpha * light * saturate(dot(toward, normal)); shown: colour * 2^-exposure" } };
            if (Scene.Sky.HasLight && Scene.Sky.SunLive) Extras["lightmaps"]["sun"]["live"] = true;
            if (std::any_of(Scene.Lightmaps.begin(), Scene.Lightmaps.end(), [](const Lightmap& L) { return L.Files.count("primary") != 0; }))
                Extras["lightmaps"]["pages"]["primary"] = "HDR colour, linear: the light the game's primary lights add at run time, "
                                                         "added to diffuse; not over a primitive whose extras hold primary_light false";
            for (nlohmann::json& J : Extras["lightmaps"]["maps"])   // (World at War's: its lamps alone, the sun's beside)
                if (J.is_object() && J.contains("primary") && J.value("light_space", "") == "display")
                    Extras["lightmaps"]["pages"]["primary"] = "HDR colour, display values: the light the game's lamps add at run time, added to diffuse";
        }
        if (!Scene.Probes.empty())
        {
            nlohmann::json Probes = nlohmann::json::array();
            for (const ReflectionProbe& P : Scene.Probes)
                Probes.push_back({ { "origin", { P.Origin[0], P.Origin[1], P.Origin[2] } }, { "image", P.Image }, { "file", FileOf(P.Image) } });
            Extras["reflection_probes"] = Probes;
        }
        if (Scene.Fog.Set && Scene.Fog.Display)
        {
            const Fog& F = Scene.Fog;
            auto& J = Extras["fog"] = { { "space", "display" }, { "color", { F.Color[0], F.Color[1], F.Color[2] } },
                                        { "units", "game units, the scene's own (before the root's scale)" } };
            if (F.End > 0)
                J["start"] = F.Start, J["end"] = F.End, J["opacity"] = "sat((distance - start) / (end - start)), drawn on the lit display values; not on the sky";
            else if (F.Start > 0 || F.HalfHeight > 0)
            {
                J["start"] = F.Start, J["half_distance"] = F.HalfDistance;
                if (F.HalfHeight > 0) J["half_height"] = F.HalfHeight, J["base_height"] = F.BaseHeight;
                J["opacity"] = F.HalfHeight > 0 ? "1 - min(1, 2^(start / half_distance - ln 2 * distance / half_distance * mean density)), the density "
                                                  "2^-((height - base_height) / half_height) along the view ray; drawn on the lit display values; not on the sky"
                                                : "1 - 2^-(max(0, distance - start) / half_distance), drawn on the lit display values; not on the sky";
            }
            else J["half_distance"] = F.HalfDistance, J["opacity"] = "1 - 2^-(distance / half_distance), drawn on the lit display values; not on the sky";
        }
        else if (Scene.Fog.Set)
        {
            const Fog& F = Scene.Fog;
            Extras["fog"] = { { "start", F.Start }, { "half_distance", F.HalfDistance }, { "half_height", F.HalfHeight },
                              { "base_height", F.BaseHeight }, { "color", { F.Color[0], F.Color[1], F.Color[2] } }, { "max_opacity", F.Opacity },
                              { "units", "game units, the scene's own (before the root's scale)" },
                              { "opacity", "max_opacity * (1 - 2^-(max(0, distance - start) / half_distance * mean density)), the density "
                                           "2^-((height - base_height) / half_height) along the view ray; color as the game's script gives it (gamma)" } };
            if (F.Linear)
                Extras["fog"]["linear"] = { { "color", std::vector<float>(F.LinearColor, F.LinearColor + 3) },
                                            { "sun_color", std::vector<float>(F.SunColor, F.SunColor + 3) },
                                            { "sun_dir", std::vector<float>(F.SunDir, F.SunDir + 3) }, { "sun_cos", { F.SunCos[0], F.SunCos[1] } },
                                            { "formula", "the game's own, in linear light (in place of opacity and color above): opacity = max_opacity * "
                                                         "(1 - min(1, 2^(start / half_distance - ln 2 * distance / half_distance * mean density))), "
                                                         "colour = lerp(color, sun_color, sat((view . sun_dir - sun_cos[1]) / (sun_cos[0] - sun_cos[1]))), "
                                                         "equal sun_cos: color; the sky is fogged too, at an infinite distance, without max_opacity" } };
        }
        if (!Scene.Vision.Dvars.empty())
        {
            Extras["vision"] = { { "name", Scene.Vision.Name }, { "dvars", Scene.Vision.Dvars } };
            if (Scene.Vision.HasExposure) Extras["vision"]["exposure"] = Scene.Vision.Exposure;
            if (const auto& P = Scene.Vision.Film; P.Set)
            {
                auto& J = Extras["vision"]["post"];
                if (P.Tone)
                    J["tone"] = { { "curve", std::vector<float>(P.Curve, P.Curve + 6) }, { "white", P.White }, { "scale", P.Scale },
                                  { "formula", "y = sat(white * h(scale * x)), h(v) = (v(Av+CB)+DE)/(v(Av+B)+DF) - E/F, x linear" } };
                if (P.Ramp)
                    J["film"] = { { "contrast", P.Contrast }, { "desaturation", P.Desaturation }, { "bias", P.Bias },
                                  { "dark", std::vector<float>(P.Dark, P.Dark + 3) }, { "light", std::vector<float>(P.Light, P.Light + 3) },
                                  { "luma", std::vector<float>(P.Luma, P.Luma + 3) },
                                  { "formula", "on display y (the scene's linear light ^ (1 / 2.2)): l = luma.y, "
                                               "out = sat(contrast * lerp(y, l, desaturation) * lerp(dark, light, l) + bias)" } };
                nlohmann::json Rows = nlohmann::json::array();
                for (const auto& Z : P.Rows)
                {
                    nlohmann::json R = nlohmann::json::array();
                    for (const auto& K : Z) R.push_back(std::vector<float>(K, K + 4));
                    Rows.push_back(R);
                }
                if (!P.Ramp)
                    J["film"] = { { "rows", Rows }, { "bleach", std::vector<float>(P.Bleach, P.Bleach + 3) },
                              { "zones", std::vector<float>(P.Zones, P.Zones + 4) }, { "luma", std::vector<float>(P.Luma, P.Luma + 3) },
                              { "formula", "on display y: l = luma.y, c = lerp(y, 1 - l, bleach[z]), zone z = sat(rows[z][k].(c, 1)), "
                                           "out = lerp(lerp(dark, mid, sat(l zones[0] + zones[1])), light, sat(l zones[2] + zones[3]))" } };
                if (P.Bloom)
                    J["bloom"] = { { "input", P.Input }, { "break", std::vector<float>(P.Break, P.Break + 3) },
                                   { "lo_power", std::vector<float>(P.LoPower, P.LoPower + 3) }, { "hi_power", std::vector<float>(P.HiPower, P.HiPower + 3) },
                                   { "gain", std::vector<float>(P.Gain, P.Gain + 3) }, { "sigma", P.Sigma }, { "pre_sigma", P.PreSigma },
                                   { "formula", "added to the tone's x (scale * linear): v = sat(blur_pre(x) input), r = break sat(v / break)^lo_power + "
                                                "(1 - break) sat((v - break) / (1 - break))^hi_power, x += gain blur(r); blurs Gaussian, sigma "
                                                "a fraction of the frame's height" } };
            }
        }
        if (!Scene.ViewTransform.empty()) Extras["view_transform"] = Scene.ViewTransform;
        if (Scene.LampUnit > 0.0f)
            Extras["light_units"] = { { "sun", Scene.Sky.SunBrightness },
                                      { "formula", "KHR_lights_punctual intensities are the game's: a lamp lights a surface by intensity / metres^2, the "
                                                   "sun by its own intensity, both as the game's shaders add them (sun: the map's, 0 unknown)" } };
        return Extras.empty() ? std::string() : Extras.dump();
    }

    // File as the .glb (in Dir) names it: relative, forward slashes
    // Text: newlines as the platform writes them (the import script); else the bytes as they are
    bool WriteFile(const fs::path& Path, const std::string& Text, bool AsText = false)
    {
        std::ofstream O(Path, AsText ? std::ios::trunc : std::ios::binary | std::ios::trunc);
        O.write(Text.data(), (std::streamsize)Text.size());
        return (bool)O;
    }

}

bool WriteGlb(const MapScene& Scene, const std::string& GlbPath, const Materials::IAdapter* Adapter,
              WriteStats& Stats, std::string& Error)
{
    const fs::path Dir = fs::path(GlbPath).parent_path();
    const std::string Stem = fs::path(GlbPath).stem().string();
    std::error_code Ec;
    fs::create_directories(Dir, Ec);

    GltfSceneWriter W;
    // the scene root converts CoD (Z up, inches) to glTF (Y up, metres): instancing is kept
    constexpr float S = 0.0254f;
    W.SetSceneRoot({ S, 0, 0, 0, 0, 0, -S, 0, 0, S, 0, 0, 0, 0, 0, 1 }, "cod_to_gltf");

    std::unordered_map<std::string, int> ImageIndex;
    const auto ImageOf = [&](const std::string& Name) -> int {
        if (Name.empty()) return -1;
        if (const auto It = ImageIndex.find(Name); It != ImageIndex.end()) return It->second;
        int Idx = -1;
        if (const auto It = Scene.Images.find(Name); It != Scene.Images.end())
        {
            if (!It->second.Png.empty()) Idx = W.AddImagePng(Name, It->second.Png);
            else if (!It->second.Gltf.empty()) Idx = W.AddImageUri(Name, RelativeTo(It->second.Gltf, Dir));
            else if (!It->second.File.empty()) Idx = W.AddImageUri(Name, RelativeTo(It->second.File, Dir));
        }
        if (Idx >= 0) Stats.Images++;
        ImageIndex.emplace(Name, Idx);
        return Idx;
    };

    // each material described once by the game's adapter: the sidecar, and the .glb's alpha mode
    const Materials::IAdapter& A = Adapter ? *Adapter : Materials::DefaultAdapter();
    std::map<std::string, std::pair<Materials::Source, Materials::Description>> Described;
    const auto DescriptionOf = [&](const std::string& Name) -> const Materials::Description& {
        if (const auto It = Described.find(Name); It != Described.end()) return It->second.second;
        return Described.emplace(Name, DescribeMaterial(Scene, Name, A, Dir)).first->second.second;
    };

    // The alpha mode: the description's; Auto (cutout when the colour map's alpha masks) judged on
    // the colour map now when its pixels are here, else after the run (ResolveAlpha).
    using GltfAlpha = GltfSceneWriter::Alpha;
    std::map<std::string, int> AlphaUsed;   // by colour map: 1 masks, 0 does not, -1 not written yet
    const auto AlphaOf = [&](const std::string& Name, const std::string& Color, float& Cutoff) {
        const Materials::Description& D = DescriptionOf(Name);
        Cutoff = D.AlphaCutoff;
        if (D.Alpha == Materials::AlphaMode::Cutout) return GltfAlpha::Mask;
        if (D.Alpha == Materials::AlphaMode::Blend) return GltfAlpha::Blend;
        const auto Img = Scene.Images.find(Color);
        if (D.Alpha != Materials::AlphaMode::Auto || Img == Scene.Images.end()) return GltfAlpha::Opaque;
        const std::string& File = !Img->second.File.empty() ? Img->second.File : Img->second.Gltf;
        auto Known = AlphaUsed.find(Color);
        if (Known == AlphaUsed.end())
        {
            bool Used = false;
            const bool Read = !Img->second.Png.empty() ? ColorMapAlphaUsed(Img->second.Png, ".png", Used)
                                                       : fs::exists(File, Ec) && ColorMapAlphaUsed(File, Used);
            Known = AlphaUsed.emplace(Color, Read ? (int)Used : -1).first;
        }
        if (Known->second < 0) Stats.AlphaLater.push_back({ Name, File, D.AlphaCutoff });
        return Known->second > 0 ? GltfAlpha::Mask : GltfAlpha::Opaque;
    };

    // one glTF material per scene material, on first use
    std::unordered_map<std::string, int> MaterialIndex;
    std::set<std::string> Missing;
    const auto MaterialOf = [&](const std::string& Name, bool& Textured) -> int {
        const auto Found = Scene.Materials.find(Name);
        const std::string Color = Found != Scene.Materials.end() ? Found->second.ColorMap : std::string();
        const int Img = ImageOf(Color);
        Textured = Img >= 0;
        if (const auto It = MaterialIndex.find(Name); It != MaterialIndex.end()) return It->second;
        if (Img < 0 && !Color.empty()) Missing.insert(Color);
        const float G = Img >= 0 ? 1.0f : 0.75f;   // white under a texture, else neutral grey
        float Cutoff = 0.5f;
        const GltfAlpha Alpha = Img >= 0 ? AlphaOf(Name, Color, Cutoff) : GltfAlpha::Opaque;
        float Rgb[3];   // times the material's colour tint (a white colour map's whole colour)
        Materials::BaseColorFactor(DescriptionOf(Name), Rgb);
        // a decal that writes no colour is drawn as nothing: cut out whole
        const int Idx = DescriptionOf(Name).NormalOnly ? W.AddMaterial(Name, Img, Rgb[0], Rgb[1], Rgb[2], 0.0f, GltfAlpha::Mask, 0.5f)
                      : W.AddMaterial(Name.empty() ? "material" : Name, Img, G * Rgb[0], G * Rgb[1], G * Rgb[2], 1.0f, Alpha, Cutoff);
        MaterialIndex.emplace(Name, Idx);
        Stats.Materials++;
        Stats.AlphaMasked += Alpha == GltfAlpha::Mask;
        Stats.AlphaBlended += Alpha == GltfAlpha::Blend;
        return Idx;
    };

    // A surface as glTF data, its winding reversed (the game's front face is glTF's back).
    struct Part
    {
        std::vector<GltfSceneWriter::Vertex> V;
        std::vector<uint32_t> I;
        int Material = -1;
        std::vector<uint8_t> Weights;   // a layered material's: its vertices' colours (_LAYER_WEIGHTS)
    };
    size_t Triangles = 0;
    bool Textured = false;
    const auto Convert = [&](const Surface& Sf) {
        Part P;
        const bool Weights = Scene.LayerWeights(Sf.Material);
        P.V.reserve(Sf.Vertices.size());
        for (const auto& X : Sf.Vertices) P.V.push_back(ToGltf(X, Weights));
        if (Weights)
        {
            P.Weights.reserve(Sf.Vertices.size() * 4);
            for (const auto& X : Sf.Vertices) P.Weights.insert(P.Weights.end(), X.Color, X.Color + 4);
            Stats.LayerWeightSurfaces++;
        }
        P.I.reserve(Sf.Indices.size());
        Triangles = 0;
        for (size_t T = 0; T + 2 < Sf.Indices.size(); T += 3)
        {
            const uint32_t A = Sf.Indices[T], B = Sf.Indices[T + 1], C = Sf.Indices[T + 2];
            if (A >= P.V.size() || B >= P.V.size() || C >= P.V.size()) continue;
            P.I.push_back(A);
            P.I.push_back(C);
            P.I.push_back(B);
            Triangles++;
        }
        P.Material = MaterialOf(Sf.Material, Textured);
        return P;
    };
    // a world surface: one primitive, or one per baked lightmap its triangles sample (each with
    // its _LIGHTMAP_UV and extras.lightmap; a triangle's lightmap its first vertex's)
    const auto AddSurface = [&](const std::string& MeshName, const Surface& Sf) -> int {
        const std::vector<Surface> Pieces = ByLightmap(Sf);
        const auto Piece = [&](size_t K) -> const Surface& { return Pieces.empty() ? Sf : Pieces[K]; };
        const size_t N = Pieces.empty() ? 1 : Pieces.size();
        std::vector<Part> Parts;
        size_t All = 0;
        for (size_t K = 0; K < N; K++)
        {
            Parts.push_back(Convert(Piece(K)));
            All += Triangles;
        }
        Triangles = All;
        if (N > 1 && Scene.LayerWeights(Sf.Material)) Stats.LayerWeightSurfaces -= N - 1;   // one surface
        std::vector<GltfSceneWriter::Part> Refs;
        for (size_t K = 0; K < N; K++)
        {
            const Surface& S = Piece(K);
            const Part& P = Parts[K];
            const bool More = S.UvSets > 1 && S.MoreUvs.size() == S.Vertices.size() * (S.UvSets - 1) * 2;
            const int Page = S.Lightmaps.empty() ? -1 : S.Lightmaps.front();
            const bool Primary = Page < Surface::NoPrimary;
            const int Lightmap = Primary ? Page : Page - Surface::NoPrimary;
            const bool Lit = Lightmap >= 0 && S.LightmapUvs.size() == S.Vertices.size() * 2;
            Stats.LightmappedSurfaces += Lit;
            Refs.push_back({ &P.V, &P.I, P.Material, More ? &S.MoreUvs : nullptr, More ? S.UvSets - 1 : 0,
                             P.Weights.empty() ? nullptr : &P.Weights, Lit ? &S.LightmapUvs : nullptr, Lit ? Lightmap : -1,
                             S.Light.empty() ? nullptr : &S.Light, S.Exposure.empty() ? nullptr : &S.Exposure });
            if (!P.Weights.empty() && S.MoreWeights.size() == S.Vertices.size() * 4) Refs.back().layerWeights1 = &S.MoreWeights;
            Refs.back().primaryLight = !Lit || Primary;
        }
        return W.AddMesh(MeshName, Refs);
    };

    const auto Kind = [&](const char* K) { return Scene.NodeKinds ? std::string(K) : std::string(); };
    const auto AddObject = [&](const Mesh& M, int Parent) {
        for (const Surface& Sf : M.Surfaces)
        {
            const std::string Name = M.Surfaces.size() == 1 ? M.Name : M.Name + "/" + Sf.Material;
            const int Idx = AddSurface(Name, Sf);
            if (Idx < 0) continue;
            // extras.kind (geometry-only exports): the level ("world") or a brush model (doors, movers)
            W.AddNode(Name, Idx, GltfSceneWriter::Identity(), Kind(M.Name.rfind("brushmodel_", 0) == 0 ? "brushmodel" : "world"), Parent);
            Stats.WorldMeshes++;
            Stats.WorldTriangles += Triangles;
            if (Textured) Stats.WorldSurfacesTextured++;
        }
    };
    for (const Mesh& M : Scene.Objects)
        if (M.Group < 0) AddObject(M, -1);

    // Models, each converted once as one glTF mesh (a primitive per surface), then placed by
    // one node per placement: the import script turns a mesh several nodes share into one Blender
    // collection, instanced
    std::unordered_map<std::string, int> ModelMesh;
    const auto MeshOf = [&](const std::string& Model) -> int {
        if (const auto It = ModelMesh.find(Model); It != ModelMesh.end()) return It->second;
        int Idx = -1;
        if (const auto It = Scene.Models.find(Model); It != Scene.Models.end())
        {
            std::vector<Part> Parts;
            for (const Surface& Sf : It->second.Surfaces) Parts.push_back(Convert(Sf));
            std::vector<GltfSceneWriter::Part> Refs;
            for (const Part& P : Parts) Refs.push_back({ &P.V, &P.I, P.Material, nullptr, 0, P.Weights.empty() ? nullptr : &P.Weights });
            Idx = W.AddMesh(It->second.Name, Refs);
            if (Idx >= 0)
            {
                Stats.Models++;
                for (const Part& P : Parts) Stats.ModelMeshes += !P.V.empty() && !P.I.empty();
            }
        }
        return ModelMesh.emplace(Model, Idx).first->second;
    };
    // the groups (a scriptable, its states): a node each, its children placed relative to it; a
    // hidden one's extras.hidden (the import script hides its collection)
    std::vector<int> GroupNode(Scene.Groups.size(), -1);
    for (size_t G = 0; G < Scene.Groups.size(); G++)
    {
        const Group& Gr = Scene.Groups[G];
        float Axis[9], Origin[3];
        std::copy(Gr.Axis, Gr.Axis + 9, Axis);
        std::copy(Gr.Origin, Gr.Origin + 3, Origin);
        const int Parent = Gr.Parent >= 0 && Gr.Parent < (int)G ? GroupNode[Gr.Parent] : -1;
        if (Parent >= 0) Relative(Scene.Groups[Gr.Parent].Axis, Scene.Groups[Gr.Parent].Origin, Gr.Axis, Gr.Origin, Axis, Origin);
        GroupNode[G] = W.AddNode(Gr.Name, -1, GltfSceneWriter::MatrixFromAxis(Axis, Origin, 1.0f), Gr.Kind, Parent);
        if (Gr.Hidden) W.SetHidden(GroupNode[G]);
        Stats.Groups++;
    }
    for (const Mesh& M : Scene.Objects)   // (a group of world geometry stands at the origin)
        if (M.Group >= 0 && M.Group < (int)GroupNode.size()) AddObject(M, GroupNode[M.Group]);
    for (const auto* Placed : { &Scene.StaticInstances, &Scene.DynamicInstances, &Scene.SplinedInstances })
        for (const Instance& In : *Placed)
        {
            const bool Grouped = In.Group >= 0 && In.Group < (int)Scene.Groups.size();
            float Axis[9], Origin[3];
            std::copy(In.Axis, In.Axis + 9, Axis);
            std::copy(In.Origin, In.Origin + 3, Origin);
            if (Grouped) Relative(Scene.Groups[In.Group].Axis, Scene.Groups[In.Group].Origin, In.Axis, In.Origin, Axis, Origin);
            const int Parent = Grouped ? GroupNode[In.Group] : -1;
            const auto Matrix = GltfSceneWriter::MatrixFromAxis(Axis, Origin, In.Scale);
            const int Mesh = MeshOf(In.Model);
            if (Mesh < 0)
            {
                // an empty at the spot, named after the model: what is missing and where
                W.AddNode(In.Model.empty() ? In.Name : In.Model, -1, Matrix, Kind("model"), Parent);
                Stats.InstancesWithoutModel++;
                continue;
            }
            const int Node = W.AddNode(In.Name, Mesh, Matrix, Kind("model"), Parent);
            // map_lighting: its ambient cube (+X, -X, +Y, -Y, +Z, -Z, game axes, linear RGB)
            if (!In.LightCube.empty()) W.SetNodeFloats(Node, "baked_light_cube", In.LightCube);
            // and the probes' exposure there, where it was taken (game space)
            if (!In.LightExposure.empty()) W.SetNodeFloats(Node, "baked_light_exposure", In.LightExposure);
            Stats.InstanceNodes++;
            Stats.Instances++;
        }

    // Sky: a model at the origin, or a texture for the import script
    if (!Scene.Sky.Model.empty())
        if (const int Mesh = MeshOf(Scene.Sky.Model); Mesh >= 0)
            W.AddNode("sky_" + std::to_string(Stats.SkyMeshes++), Mesh, GltfSceneWriter::Identity(), Kind("sky"));
    // the import script, and the sky texture: its PNG bytes written beside the .glb, or the file
    // it names
    // (the background: the cube's panorama, else that image; a sky model's own cube is shown by
    // the model when no panorama is made)
    std::string SkyPath;
    if (const auto It = Scene.Images.find(Scene.Sky.Image); It != Scene.Images.end() && !Scene.Sky.Look.OfModel)
    {
        const Image& I = It->second;
        if (!I.Png.empty() && WriteFile(Dir / (Stem + "_sky.png"), std::string(I.Png.begin(), I.Png.end())))
            SkyPath = Stem + "_sky.png";
        else if (!I.File.empty())   // Blender reads DDS too
            SkyPath = RelativeTo(I.File, Dir);
    }
    const std::string Panorama = Scene.Sky.Panorama.empty() ? std::string() : RelativeTo(Scene.Sky.Panorama, Dir);
    bool AnyFile = false;   // a sidecar names files: none when every image is embedded
    for (const auto& [Name, I] : Scene.Images) AnyFile = AnyFile || !I.File.empty();
    const bool Sidecar = !MaterialIndex.empty() && AnyFile;
    WriteFile(Dir / (Stem + "_import.py"),
              ImportScript({ Stem + ".glb", Sidecar ? Stem + ".materials.json" : std::string(), Panorama, SkyPath,
                             !Panorama.empty() && Scene.Sky.Look.OfModel,
                             Scene.Sky.Sun[0] || Scene.Sky.Sun[1] || Scene.Sky.Sun[2] ? Scene.Sky.Sun : nullptr,
                             Scene.Sky.Atmosphere, Scene.Sky.SunColor }), true);

    // Lights: the colour's brightness as the intensity, its hue as the colour: in the game's own unit
    // where its reader knows it (LampUnit), else rough values, tuned in Blender. KHR_lights_punctual's units do not
    // follow the root's scale: the range in metres (the game's inches times S); the intensity
    // (candela, lux for the sun) needs none
    const float Lamp = Scene.LampUnit > 0.0f ? Scene.LampUnit : 2000.0f, Lux = Scene.LampUnit > 0.0f ? 1.0f : 4.0f;
    for (size_t I = 0; I < Scene.Lights.size(); I++)
    {
        const Light& L = Scene.Lights[I];
        const float At = Scene.LampUnit > 0.0f ? L.GivenAt * L.GivenAt : 1.0f;
        float Br = std::max(L.Color[0], std::max(L.Color[1], L.Color[2]));
        const float Inv = Br > 1e-4f ? 1.0f / Br : 1.0f;
        // the hue linear, as glTF wants it
        const auto Hue = [&](float C) { return LinearHue(Scene, C * Inv); };
        const float R = Hue(L.Color[0]), G = Hue(L.Color[1]), B = Hue(L.Color[2]);
        const std::string Name = "light_" + std::to_string(I);
        const float Ident[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        const float Shines[3] = { -L.Dir[0], -L.Dir[1], -L.Dir[2] };   // Light::Dir: toward the light
        const int Node =
            L.Kind == Light::Type::Sun
                ? W.AddLightNode(Name, GltfSceneWriter::LightType::Directional, R, G, B, Br * Lux, 0.0f,
                                 GltfSceneWriter::MatrixLookDir(L.Origin, Shines))
            : L.Kind == Light::Type::Spot
                ? W.AddLightNode(Name, GltfSceneWriter::LightType::Spot, R, G, B, Br * Lamp * At, L.Radius * S,
                                 GltfSceneWriter::MatrixLookDir(L.Origin, Shines), L.OuterHalfAngle(), L.InnerHalfAngle())
                : W.AddLightNode(Name, GltfSceneWriter::LightType::Point, R, G, B, Br * Lamp * At, L.Radius * S,
                                 GltfSceneWriter::MatrixFromAxis(Ident, L.Origin, 1.0f));
        if (L.Shadows >= 0) W.SetLightShadows(Node, L.Shadows != 0);
        // an effect's light (map_effects): its colour as the game adds it over the baked light, linear,
        // and its radius in game units (the import script adds it to the lightmap's light, as the game's
        // omni light pass: colour x (1 - d^2/r^2)^2 x n.l)
        if (L.Effect) W.SetLightFloats(Node, "effect", { L.Color[0], L.Color[1], L.Color[2], L.Radius, (float)L.Effect });
        // Black Ops II's distance fade, in game units as <map>_lights.json gives it (the import
        // script draws it in Cycles' light nodes: game_falloff)
        if (L.HasFalloff && L.Kind != Light::Type::Sun)
        {
            W.SetLightFloats(Node, "falloff", { L.Falloff[0], L.Falloff[1], L.Falloff[2], L.Falloff[3] });
            W.SetLightFloats(Node, "d_attenuation", { L.Attenuation });
        }
        Stats.Lights++;
    }
    Stats.MissingTextures = Missing.size();
    // map_lighting: what the baked light is (the scene's extras.baked_light)
    if (Scene.Lighting) W.SetSceneExtra("baked_light", Scene.Lighting->Describe());
    W.SetSceneExtras(BakedLighting(Scene, Dir));

    if (!W.WriteGlb(GlbPath))
    {
        Error = "cannot write " + GlbPath;
        return false;
    }

    // The materials, described by the game's adapter (a sidecar names files: none when every
    // image is embedded)
    if (Sidecar)
    {
        Materials::Sidecar Side;
        Side.Game = Scene.Game;
        Side.Adapter = A.Name();
        for (const auto& [Name, Unused] : MaterialIndex)
        {
            DescriptionOf(Name);
            auto& [Src, D] = Described.at(Name);
            Side.Materials.push_back(D);
            Side.Sources.push_back(Src);
        }
        Materials::WriteSidecar((Dir / (Stem + ".materials.json")).string(), Side);
    }
    if (!Scene.MapEnts.empty()) WriteFile(Dir / (Stem + ".map_ents"), Scene.MapEnts);
    return true;
}

size_t ResolveAlpha(const std::string& GlbPath, const std::vector<WriteStats::LaterAlpha>& Later)
{
    // each colour map once, on a few threads
    std::map<std::string, bool> Files;
    for (const auto& L : Later) Files[L.ColorMap] = false;
    std::vector<std::pair<const std::string, bool>*> Work;
    for (auto& F : Files) Work.push_back(&F);
    std::atomic<size_t> Next{ 0 };
    std::vector<std::thread> Pool;
    for (unsigned K = 0; K < std::max(1u, std::min(8u, std::thread::hardware_concurrency())); K++)
        Pool.emplace_back([&]() {
            for (size_t I; (I = Next++) < Work.size();)
                if (!ColorMapAlphaUsed(Work[I]->first, Work[I]->second)) Work[I]->second = false;
        });
    for (auto& P : Pool) P.join();
    std::map<std::string, float> Masked;
    for (const auto& L : Later)
        if (Files[L.ColorMap]) Masked[L.Material] = L.Cutoff;
    if (Masked.empty()) return 0;
    // a .glb: 12-byte header, the JSON chunk (length, type, text), the binary chunk as it is
    std::ifstream In(GlbPath, std::ios::binary | std::ios::ate);
    std::string Bytes(In ? (size_t)In.tellg() : 0, '\0');
    In.seekg(0);
    In.read(Bytes.data(), (std::streamsize)Bytes.size());
    In.close();
    if (Bytes.size() < 20) return 0;
    uint32_t JsonLen = 0;
    std::memcpy(&JsonLen, Bytes.data() + 12, 4);
    if (20 + (size_t)JsonLen > Bytes.size()) return 0;
    nlohmann::json Doc = nlohmann::json::parse(Bytes.begin() + 20, Bytes.begin() + 20 + JsonLen, nullptr, false);
    if (Doc.is_discarded() || !Doc.contains("materials")) return 0;
    size_t Changed = 0;
    for (auto& M : Doc["materials"])
        if (const auto It = Masked.find(M.value("name", std::string())); It != Masked.end())
        {
            M["alphaMode"] = "MASK";
            M["alphaCutoff"] = It->second;
            Changed++;
        }
    std::string Text = Doc.dump();
    while (Text.size() % 4) Text += ' ';
    const std::string Rest = Bytes.substr(20 + JsonLen);
    uint32_t Header[5] = { 0x46546C67, 2, (uint32_t)(20 + Text.size() + Rest.size()), (uint32_t)Text.size(), 0x4E4F534A };
    std::ofstream Out(GlbPath, std::ios::binary | std::ios::trunc);
    Out.write(reinterpret_cast<const char*>(Header), sizeof(Header));
    Out.write(Text.data(), (std::streamsize)Text.size());
    Out.write(Rest.data(), (std::streamsize)Rest.size());
    return Out ? Changed : 0;
}

std::string Describe(const WriteStats& S)
{
    std::ostringstream Os;
    Os << "world_meshes=" << S.WorldMeshes << "\nworld_triangles=" << S.WorldTriangles
       << "\nworld_surfaces_textured=" << S.WorldSurfacesTextured << "\nmodels=" << S.Models
       << "\nmodel_meshes=" << S.ModelMeshes << "\ninstances=" << S.Instances << "\ninstance_nodes=" << S.InstanceNodes
       << "\ninstances_without_model=" << S.InstancesWithoutModel << "\nsky_meshes=" << S.SkyMeshes
       << "\nlights=" << S.Lights << "\nmaterials=" << S.Materials << "\nimages=" << S.Images
       << "\nmissing_textures=" << S.MissingTextures << "\nalpha_masked=" << S.AlphaMasked
       << "\nalpha_blended=" << S.AlphaBlended << "\nlayer_weight_surfaces=" << S.LayerWeightSurfaces << "\n";
    if (S.Groups) Os << "groups=" << S.Groups << "\n";
    if (S.LightmappedSurfaces) Os << "lightmapped_surfaces=" << S.LightmappedSurfaces << "\n";
    return Os.str();
}

namespace
{
    class GlbSceneWriter final : public ISceneWriter
    {
    public:
        const char* Extension() const override { return ".glb"; }
        bool Write(const MapScene& Scene, const std::string& Path, const Materials::IAdapter& Adapter,
                   SceneWriteResult& Result, std::string& Error, const WriteProgress&) const override
        {
            WriteStats Stats;
            if (!WriteGlb(Scene, Path, &Adapter, Stats, Error)) return false;
            Result.Counters = { { "map_alpha_masked", Stats.AlphaMasked }, { "map_world_meshes", Stats.WorldMeshes },
                                { "map_world_triangles", Stats.WorldTriangles }, { "map_models", Stats.Models },
                                { "map_instances", Stats.Instances },
                                { "map_instances_without_model", Stats.InstancesWithoutModel },
                                { "map_lights", Stats.Lights }, { "map_materials", Stats.Materials },
                                { "map_images", Stats.Images }, { "map_missing_textures", Stats.MissingTextures },
                                { "map_layer_weight_surfaces", Stats.LayerWeightSurfaces } };
            if (Stats.LightmappedSurfaces) Result.Counters.push_back({ "map_lightmapped_surfaces", Stats.LightmappedSurfaces });
            // Auto alpha on colour maps a dependency writes: judged once they are
            if (!Stats.AlphaLater.empty())
            {
                Result.Later = [Path, Later = Stats.AlphaLater]() { return ResolveAlpha(Path, Later); };
                Result.LaterCounter = "map_alpha_masked_later";
            }
            return true;
        }
    };
}

const ISceneWriter& GlbWriter()
{
    static const GlbSceneWriter Writer;
    return Writer;
}
}
