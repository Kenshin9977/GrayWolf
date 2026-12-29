#include "stdafx.h"

#include "MapSceneExport.h"

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "MapMaterials.h"
#include "MapSceneWriter.h"
#include "MapSky.h"
#include "MaterialDescription.h"
#include "ModToolsTree.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <execution>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

namespace Maps
{
namespace
{
    // A placed model's own light at its vertices (Instance::VertexLight) as its ambient cube: each side
    // the mean of the vertices facing it, by the square of their normal's cosine; the mean of all for a side none
    // faces, or when the vertices are not M's. The black vertices are left out, a choice: they are
    // the buried ones (40% of mp_castaway's rocks'), and halved the light of the sides in view
    void CubeOfVertexLight(Instance& In, const Mesh* M)
    {
        double Sum[7][3] = {}, Weight[7] = {};   // the six sides, all
        size_t Vertices = 0, At = 0;
        for (size_t S = 0; M && S < M->Surfaces.size(); S++) Vertices += M->Surfaces[S].Vertices.size();
        const size_t Count = In.VertexLight.size() / 3;
        const auto Add = [&](int Side, double W, const float* Rgb) {
            constexpr float Black = 0.02f;   // a choice: the lit vertices' median is 1 to 2.2
            if ((std::max)({ Rgb[0], Rgb[1], Rgb[2] }) < Black) return;
            Weight[Side] += W;
            for (int K = 0; K < 3; K++) Sum[Side][K] += W * Rgb[K];
        };
        for (size_t V = 0; V < Count; V++) Add(6, 1, &In.VertexLight[V * 3]);
        for (size_t S = 0; Vertices == Count && S < M->Surfaces.size(); S++)
            for (const Vertex& X : M->Surfaces[S].Vertices)
            {
                const float* Rgb = &In.VertexLight[At++ * 3];
                for (int A = 0; A < 3; A++)
                {
                    double N = 0;
                    for (int K = 0; K < 3; K++) N += (double)X.Normal[K] * In.Axis[K * 3 + A];
                    if (N != 0) Add(A * 2 + (N < 0), N * N, Rgb);
                }
            }
        In.LightCube.resize(18);
        for (int F = 0; F < 6; F++)
        {
            const int From = Weight[F] > 1e-3 ? F : 6;
            for (int K = 0; K < 3; K++) In.LightCube[F * 3 + K] = Weight[From] > 0 ? (float)(Sum[From][K] / Weight[From]) : 0.0f;
        }
    }

    // map_lighting: the level's baked light (MapScene::Lighting) at each world vertex (its position
    // and normal) and, for each placed model, as an ambient cube at its bounds' centre, with the
    // probes' exposure there when the game has one; raw: the game's data also written under
    // RawDir. False when it could not be read (a warning)
    bool BakeLight(MapScene& Scene, const std::string& RawDir, const std::string& Zone, DiskGame::Totals& T,
                   std::map<std::string, size_t>& Counters)
    {
        const auto Start = std::chrono::steady_clock::now();
        std::string Why;
        if (!Scene.Lighting->Load(Why))
        {
            T.Warnings.push_back(Zone + ": map " + Scene.Name + " baked lighting not read: " + Why);
            Counters["map_light_unread"]++;
            return false;
        }
        const BakedLight& L = *Scene.Lighting;
        // the probes' exposure beside the light, when the game gives one (BakedLight::Exposure)
        const float Origin[3] = { 0, 0, 0 };
        const bool Exposed = L.Exposure(Origin) > 0;
        std::vector<Surface*> Surfaces;
        if (!L.ModelsOnly())   // a light for the models only leaves the world's surfaces their own
            for (Mesh& M : Scene.Objects)
                for (Surface& Sf : M.Surfaces) Surfaces.push_back(&Sf);
        std::for_each(std::execution::par, Surfaces.begin(), Surfaces.end(), [&](Surface* Sf) {
            Sf->Light.resize(Sf->Vertices.size() * 3);
            if (Exposed) Sf->Exposure.resize(Sf->Vertices.size());
            else Sf->Exposure.clear();
            for (size_t V = 0; V < Sf->Vertices.size(); V++)
            {
                const Vertex& X = Sf->Vertices[V];
                float N[3] = { X.Normal[0], X.Normal[1], X.Normal[2] };
                const float Len = std::sqrt(N[0] * N[0] + N[1] * N[1] + N[2] * N[2]);
                if (Len > 0) for (float& C : N) C /= Len;
                L.Irradiance(X.Pos, N, &Sf->Light[V * 3]);
                if (Exposed) Sf->Exposure[V] = L.Exposure(X.Pos);
            }
        });
        for (const Surface* Sf : Surfaces) Counters["map_light_vertices"] += Sf->Vertices.size();

        // a model's centre and half size (its bounds', in its own space), once each
        std::map<std::string, std::array<float, 6>> Bounds;
        for (const auto& [Name, M] : Scene.Models)
        {
            float Lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, Hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            for (const Surface& Sf : M.Surfaces)
                for (const Vertex& X : Sf.Vertices)
                    for (int A = 0; A < 3; A++) Lo[A] = (std::min)(Lo[A], X.Pos[A]), Hi[A] = (std::max)(Hi[A], X.Pos[A]);
            if (Lo[0] <= Hi[0]) Bounds[Name] = { (Lo[0] + Hi[0]) / 2, (Lo[1] + Hi[1]) / 2, (Lo[2] + Hi[2]) / 2,
                                                   (Hi[0] - Lo[0]) / 2, (Hi[1] - Lo[1]) / 2, (Hi[2] - Lo[2]) / 2 };
        }
        std::vector<Instance*> Placed;
        for (auto* List : { &Scene.StaticInstances, &Scene.DynamicInstances, &Scene.SplinedInstances })
            for (Instance& In : *List) Placed.push_back(&In);
        std::for_each(std::execution::par, Placed.begin(), Placed.end(), [&](Instance* In) {
            if (!In->VertexLight.empty())
            {
                const auto Model = Scene.Models.find(In->Model);
                CubeOfVertexLight(*In, Model == Scene.Models.end() ? nullptr : &Model->second);
                return;
            }
            float P[3] = { In->Origin[0], In->Origin[1], In->Origin[2] }, Half[3] = { 0, 0, 0 };
            if (const auto It = Bounds.find(In->Model); It != Bounds.end())
                for (int A = 0; A < 3; A++)
                    for (int K = 0; K < 3; K++)
                    {
                        P[A] += It->second[K] * In->Scale * In->Axis[K * 3 + A];
                        Half[A] += It->second[3 + K] * std::abs(In->Scale * In->Axis[K * 3 + A]);
                    }
            if (In->LightAt.size() == 3) std::copy(In->LightAt.begin(), In->LightAt.end(), P);
            In->LightCube.resize(18);
            if (L.InstanceCube(*In, P, Half, In->LightCube.data())) return;
            if (const float Sun = L.SunAt(P); Sun >= 0) In->Extra = { Sun, 0, 0 };
            for (int F = 0; F < 6; F++)
            {
                float N[3] = { 0, 0, 0 };
                N[F / 2] = F % 2 ? -1.0f : 1.0f;
                L.Irradiance(P, N, &In->LightCube[F * 3]);
            }
            if (Exposed) In->LightExposure = { L.Exposure(P), P[0], P[1], P[2] };
            else In->LightExposure.clear();
        });
        Counters["map_light_instances"] += Placed.size();
        if (!RawDir.empty()) Scene.Lighting->WriteRaw(RawDir, Counters);
        for (const auto& [Key, N] : L.Counters) Counters[Key] = N;
        Counters["map_light_ms"] += (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Start).count();
        return true;
    }

    // Each baked lightmap's three pages (MapScene's Lightmap) as images in Dir, <map>_lightmap<N>_
    // <page>: the ambient and highlight colours decoded as the game's shader does (rgb / (a +
    // 1e-6)) into a Radiance .hdr (linear, HDR), the direction as it is stored (rgb: direction *
    // 0.5 + 0.5, alpha opaque: the shader reads no alpha there) into a PNG; a lightmap its reader
    // decoded (Ambient, Highlight, Slope) the same three pages, the direction its slope bytes in r, g.
    // Lightmap::Files names them.
    // The sky's panorama (MapSky.h): made as an image sink wrote the cube (WatchSky), else from its
    // DDS file (an image no sink rewrote: an earlier run's), now or once the run's dependencies are
    // written (the zone that defines the image). Counted: map_sky_panorama (hdr: from a float
    // image), map_sky_unfit (not what the game's mapping reads: the image left as the background),
    // map_sky_panorama_missing; and
    // map_sky_sun_offset_deg, the angle between the panorama's brightest region and the sun
    // (worldspawn's sundirection, else the scene's sun), the check of its orientation.
    void MakeSkyPanorama(MapScene& Scene, const std::function<std::string(const std::string&)>& FileOf, const DiskGame::Context& C,
                     DiskGame::Totals& T, std::map<std::string, size_t>& Counters)
    {
        if (Scene.Sky.Panorama.empty()) return;
        const std::string Out = Scene.Sky.Panorama, File = FileOf ? FileOf(Scene.Sky.Image) : std::string();
        const SkyLook Look = Scene.Sky.Look;
        const WorldspawnSky Ws = SkyOfWorldspawn(Scene);
        std::array<float, 3> Sun = { Ws.Sun[0], Ws.Sun[1], Ws.Sun[2] };
        if (!Ws.HasSun) Sun = { Scene.Sky.Sun[0], Scene.Sky.Sun[1], Scene.Sky.Sun[2] };
        if (!Sun[0] && !Sun[1] && !Sun[2])   // else the first sun light's (SunFromLights: its Dir toward it)
        {
            MapScene Lit;
            Lit.Lights = Scene.Lights;
            SunFromLights(Lit);
            Sun = { Lit.Sky.Sun[0], Lit.Sky.Sun[1], Lit.Sky.Sun[2] };
        }
        const auto Count = [Sun](const Maps::SkyPanorama& R, std::map<std::string, size_t>& K) {
            if (!R.Seen) K["map_sky_panorama_missing"]++;
            else if (!R.Fits) K["map_sky_unfit"]++;
            else if (!R.Written) K["map_sky_panorama_missing"]++;
            if (!R.Written) return;
            K["map_sky_panorama"]++;
            if (R.Hdr) K["map_sky_panorama_hdr"]++;
            if (Sun[0] || Sun[1] || Sun[2])
            {
                const float Dot = R.Bright[0] * Sun[0] + R.Bright[1] * Sun[1] + R.Bright[2] * Sun[2];
                K["map_sky_sun_offset_deg"] += (size_t)std::lround(std::acos(std::clamp(Dot, -1.0f, 1.0f)) * 180 / 3.14159265f);
            }
        };
        Maps::SkyPanorama R = SkyResult(Out);
        if (!R.Seen) R = SkyFromFile(File, Out, Look);
        if (R.Seen)
        {
            Count(R, Counters);
            if (!R.Written) Scene.Sky.Panorama.clear();   // the import script shows the image
            return;
        }
        // not written yet: the zone that defines it writes it with the run's dependencies
        C.After([Out, File, Look, Count, &T]() {
            Maps::SkyPanorama Later = SkyResult(Out);
            if (!Later.Seen) Later = SkyFromFile(File, Out, Look);
            Count(Later, T.Counters);
        }, "the sky's panorama");
    }

    void WriteLightmaps(MapScene& Scene, const std::filesystem::path& Dir, const std::string& Map, std::map<std::string, size_t>& Counters)
    {
        if (Scene.Lightmaps.empty()) return;
        std::error_code Ec;
        std::filesystem::create_directories(Dir, Ec);
        if (ReflectionAtlas& A = Scene.Reflections; A.Count() > 0)
        {
            std::vector<float> Hdr(A.Rgb.size() / 3 * 4, 1.0f);
            for (size_t K = 0; K < A.Rgb.size() / 3; K++)
                for (int C = 0; C < 3; C++) Hdr[K * 4 + C] = A.Rgb[K * 3 + C];
            // a model without a probe of its own (an entity's), the nearest: probe 0 is the games' stand-in, black or red
            for (auto* List : { &Scene.StaticInstances, &Scene.DynamicInstances, &Scene.SplinedInstances })
                for (Instance& In : *List)
                {
                    float Best = FLT_MAX;
                    for (size_t K = 1; In.Probe <= 0 && K < A.Count() && K * 3 + 2 < A.Origins.size(); K++)
                    {
                        float Far = 0;
                        for (int J = 0; J < 3; J++) Far += (In.Origin[J] - A.Origins[K * 3 + J]) * (In.Origin[J] - A.Origins[K * 3 + J]);
                        if (Far < Best) Best = Far, In.Probe = -(int)K - 1;
                    }
                    if (In.Probe < -1) In.Probe = -In.Probe - 1;
                }
            const std::filesystem::path File = Dir / ExportNaming::SafeFileName(Map + "_reflections.hdr");
            if (ExportWriters::WritePixels(Hdr.data(), A.Width, (uint32_t)(A.Height * A.Count()), true, File.string()))
                A.File = File.string(), Counters["map_reflection_probes"] = A.Count();
            else Counters["map_reflection_probes_failed"]++;
        }
        for (Lightmap& L : Scene.Lightmaps)
        {
            const size_t Texels = (size_t)L.Width * L.Height;
            const std::string Base = ExportNaming::SafeFileName(Map + "_lightmap" + std::to_string(L.Index) + "_");
            std::vector<float> Hdr(Texels * 4);
            if (Texels && L.Ambient.size() == Texels * 3)   // decoded by its reader (MapScene.h)
            {
                for (const auto& [Name, Page] : { std::pair<const char*, const std::vector<float>*>{ "ambient", &L.Ambient }, { "highlight", &L.Highlight },
                                                  { "primary", &L.Primary } })
                {
                    if (Page->size() != Texels * 3) continue;
                    for (size_t K = 0; K < Texels; K++)
                    {
                        for (int C = 0; C < 3; C++) Hdr[K * 4 + C] = (*Page)[K * 3 + C];
                        Hdr[K * 4 + 3] = 1.0f;
                    }
                    const std::filesystem::path File = Dir / (Base + Name + ".hdr");
                    if (ExportWriters::WritePixels(Hdr.data(), L.Width, L.Height, true, File.string())) L.Files[Name] = File.string();
                    else Counters["map_lightmap_pages_failed"]++;
                }
                if (L.Slope.size() == Texels * 2)   // the slope's (or octahedral direction's) bytes in r and g
                {
                    std::vector<uint8_t> Px(Texels * 4, 0);
                    for (size_t K = 0; K < Texels; K++) Px[K * 4] = L.Slope[K * 2], Px[K * 4 + 1] = L.Slope[K * 2 + 1], Px[K * 4 + 3] = 255;
                    const std::filesystem::path File = Dir / (Base + "direction.png");
                    if (ExportWriters::WritePixels(Px.data(), L.Width, L.Height, false, File.string(), "PNG")) L.Files["direction"] = File.string();
                    else Counters["map_lightmap_pages_failed"]++;
                }
                const auto Png = [&](const char* Name, const std::vector<uint8_t>& Px, uint32_t W, uint32_t H) {
                    const std::filesystem::path File = Dir / (Base + Name + ".png");
                    if (ExportWriters::WritePixels(Px.data(), W, H, false, File.string(), "PNG")) L.Files[Name] = File.string();
                    else Counters["map_lightmap_pages_failed"]++;
                };
                for (size_t C = 0; C < 3; C++)
                    if (L.Basis[C].size() == Texels * 4)
                    {
                        static constexpr const char* Names[3] = { "basis_r", "basis_g", "basis_b" };
                        Png(Names[C], L.Basis[C], L.Width, L.Height);
                        L.Basis[C] = std::vector<uint8_t>();
                    }
                if (const size_t N = (size_t)L.SunWidth * L.SunHeight; N && L.SunVisibility.size() == N)
                {
                    std::vector<uint8_t> Px(N * 4, 255);
                    for (size_t K = 0; K < N; K++) Px[K * 4] = Px[K * 4 + 1] = Px[K * 4 + 2] = L.SunVisibility[K];
                    Png("sun_visibility", Px, L.SunWidth, L.SunHeight);
                    L.SunVisibility = std::vector<uint8_t>();
                }
                Counters["map_lightmap_pages"] += L.Files.size();
                L.Ambient = std::vector<float>(), L.Highlight = std::vector<float>(), L.Primary = std::vector<float>();
                L.Slope = std::vector<uint8_t>();
                continue;
            }
            if (Texels == 0 || L.Rgba.size() != Texels * 3 * 4) continue;
            for (int Page = 0; Page < 2; Page++)
            {
                const uint8_t* From = L.Rgba.data() + (size_t)Page * Texels * 4;
                for (size_t K = 0; K < Texels; K++)
                {
                    const float A = (float)From[K * 4 + 3] / 255.0f + 1e-6f;
                    for (int C = 0; C < 3; C++) Hdr[K * 4 + C] = (float)From[K * 4 + C] / 255.0f / A;
                    Hdr[K * 4 + 3] = 1.0f;
                }
                const std::string Name = Page == 0 ? "ambient" : "highlight";
                const std::filesystem::path File = Dir / (Base + Name + ".hdr");
                if (ExportWriters::WritePixels(Hdr.data(), L.Width, L.Height, true, File.string())) L.Files[Name] = File.string();
                else Counters["map_lightmap_pages_failed"]++;
            }
            std::vector<uint8_t> Direction(L.Rgba.begin() + (std::ptrdiff_t)(Texels * 8), L.Rgba.end());
            const std::filesystem::path File = Dir / (Base + "direction.png");   // its alpha: the sun's visibility
            if (ExportWriters::WritePixels(Direction.data(), L.Width, L.Height, false, File.string(), "PNG")) L.Files["direction"] = File.string();
            else Counters["map_lightmap_pages_failed"]++;
            Counters["map_lightmap_pages"] += L.Files.size();
            L.Rgba = std::vector<uint8_t>();   // written: its texels are no longer needed
        }
    }
}

namespace
{
    // map_content materials: the .materials.json and the material GDT of an earlier export of the map, its
    // materials described again under the names they have there; no other file of it is touched
    bool WriteMapMaterials(MapScene& Scene, const std::set<std::string>& Names, const std::function<std::string(const std::string&)>& FileOf,
                           const std::string& Stem, const Materials::IAdapter& Adapter, const std::string& Zone, const DiskGame::Context& C,
                           DiskGame::Totals& T, std::map<std::string, size_t>& Counters)
    {
        const auto Fail = [&](const std::string& Why) {
            T.Fail(Zone, DiskGame::Kind::Map, Scene.Name, "materials again: " + Why);
            return false;
        };
        const std::string File = Stem + ".materials.json";
        Materials::Sidecar Was, Side;
        if (Names.empty()) return Fail("no texture to describe them with (map_textures none?)");
        if (!Materials::ReadSidecar(File, Was)) return Fail("no earlier export of the map here (" + File + ")");
        const std::filesystem::path MapDir = C.KindDir(DiskGame::Kind::Map);
        std::map<std::string, Maps::Image> Images;
        for (const std::string& Name : Names) Images[Name].File = FileOf(Name);
        for (const auto& [Name, I] : Scene.Images)   // those the reader made
            if (!I.Png.empty()) Images[Name].File = (MapDir / "textures" / (ExportNaming::SafeFileName(Name) + ".png")).string();
        Scene.Images = std::move(Images);
        Side.Game = Scene.Game, Side.Adapter = Adapter.Name();
        for (const Materials::Description& Before : Was.Materials)
        {
            if (!Scene.Materials.count(Before.Name)) continue;
            auto [Src, D] = DescribeMaterial(Scene, Before.Name, Adapter, std::filesystem::path(Stem).parent_path());
            Side.Materials.push_back(std::move(D)), Side.Sources.push_back(std::move(Src));
        }
        Counters["map_materials_again"] += Side.Materials.size();
        Counters["map_materials_gone"] += Was.Materials.size() - Side.Materials.size();
        Materials::KeepMeasures(Was, Side, File);
        if (!Materials::WriteSidecar(File, Side)) return Fail("cannot write " + File);
        if (DiskGame::MapRadiant.Of(C.Settings) != "on" || DiskGame::GdtMaterials.Of(C.Settings) != "on") return true;
        Maps::SceneWriteResult Result;
        std::string Error;
        if (!Maps::RadiantMaterials(Scene, Stem + ".map", ModToolsTree::RootOf(C), std::filesystem::path(C.OutRoot).filename().string(), Adapter, Result, Error))
            return Fail(Error);
        for (const auto& [Key, V] : Result.Counters) Counters[Key] += V;
        C.After([Later = Result.LaterCounters, &T]() { Later(T.Counters); }, Result.LaterWhat);
        return true;
    }
}

bool WriteMapFiles(MapScene& Scene, const std::set<std::string>& Names,
                   const std::function<std::string(const std::string&)>& FileOf, const std::string& Ext,
                   const std::string& Stem, const Materials::IAdapter& Adapter, const std::string& Zone,
                   const DiskGame::Context& C, DiskGame::Totals& T, std::map<std::string, size_t>& Counters)
{
    using DiskGame::Kind;
    if (DiskGame::MapContent.Of(C.Settings) == "materials") return WriteMapMaterials(Scene, Names, FileOf, Stem, Adapter, Zone, C, T, Counters);
    // map_textures none: the geometry alone. No image is named, made or copied; the materials keep
    // their names (untextured, grey), so no sidecar is written
    const bool Geometry = DiskGame::MapTextures.Of(C.Settings) == "none";
    if (Geometry)
    {
        Scene.NodeKinds = true;
        Scene.Images.clear();
        Scene.Sky.Image.clear();
        Scene.Sky.Panorama.clear();
        for (auto& [MatName, Mat] : Scene.Materials)
        {
            Mat.ColorMap.clear();
            Mat.Textures.clear();
        }
    }
    // map_lighting: the level's baked light into the scene (the writers carry it), when its game reads it;
    // map_lighting_state: which of its lighting states (all: the first here, the others after the
    // writers, each its own .glb <map>_state<n>)
    const std::string Lighting = DiskGame::MapLighting.Of(C.Settings);
    std::vector<int> MoreStates;
    if (Lighting != "off" && Scene.Lighting)
    {
        const std::vector<int> Real = Scene.Lighting->States();
        std::string RealText;
        for (const int S : Real) RealText += (RealText.empty() ? "" : ", ") + std::to_string(S);
        const std::string Want = DiskGame::MapLightingState.Of(C.Settings);
        if (Want == "all")
        {
            if (!Real.empty()) Scene.Lighting->Select(Real.front());
            MoreStates.assign(Real.begin() + (Real.empty() ? 0 : 1), Real.end());
            const size_t Dummies = 4 - (std::min)((size_t)4, Real.size());
            if (Dummies) Counters["map_light_states_dummy"] += Dummies;
        }
        else if (int S = std::atoi(Want.c_str()); !Scene.Lighting->Select(S))
            T.Warnings.push_back(Zone + ": map " + Scene.Name + " has no lighting state " + Want + " (its states with data: " + RealText +
                                 "): state " + std::to_string(Scene.Lighting->State()) + " exported");
        BakeLight(Scene, Lighting == "raw" ? Stem + "_lighting" : std::string(), Zone, T, Counters);
    }
    else
        Scene.Lighting.reset();
    // what the level's files say of its light, for that state
    if (Scene.LookOf) Scene.LookOf(Scene, Scene.Lighting ? Scene.Lighting->State() : -1, !Geometry);
    // The sidecar and the .glb name the image kind's files (the import script reads DDS). With the
    // map_png setting, the colour maps that are not PNG are also copied as PNG under maps/textures/
    // for other glTF tools, and the .glb names those.
    const bool Png = DiskGame::MapPng.Of(C.Settings) == "on";
    const std::filesystem::path MapDir = C.KindDir(Kind::Map);
    std::set<std::string> Colors = { Scene.Sky.Image };
    for (const auto& [MatName, Mat] : Scene.Materials)
        if (!Mat.ColorMap.empty()) Colors.insert(Mat.ColorMap);
    std::map<std::string, Maps::Image> Images;
    std::vector<std::pair<std::string, std::string>> Copies, Unsigned;
    for (const auto& Name : Names)
    {
        if (Geometry) break;
        const std::string Safe = ExportNaming::SafeFileName(Name);
        Maps::Image& I = Images[Name];
        I.File = FileOf(Name);
        // a signed DDS (Ghosts' BC5 normals) gets an unsigned copy the import script reads instead
        if (ExportNaming::Lower(Ext) == ".dds") Unsigned.emplace_back(I.File, (MapDir / "textures" / (Safe + Ext)).string());
        if (!Png || !Colors.count(Name) || ExportNaming::Lower(Ext) == ".png") continue;
        I.Gltf = (MapDir / "textures" / (Safe + ".png")).string();
        Copies.emplace_back(I.File, I.Gltf);
    }
    // the images the reader made (PNG bytes: a terrain's layer masks), written under maps/textures/
    for (auto& [Name, I] : Scene.Images)
    {
        if (I.Png.empty()) continue;
        const std::filesystem::path File = MapDir / "textures" / (ExportNaming::SafeFileName(Name) + ".png");
        std::error_code Ec;
        std::filesystem::create_directories(File.parent_path(), Ec);
        if (FILE* F = nullptr; fopen_s(&F, File.string().c_str(), "wb") == 0 && F != nullptr)
        {
            const bool Ok = std::fwrite(I.Png.data(), 1, I.Png.size(), F) == I.Png.size();
            std::fclose(F);
            if (!Ok) continue;
            Maps::Image& Out = Images[Name];
            Out.File = Out.Gltf = File.string();
            Counters["map_images_made"]++;
        }
    }
    Scene.Images = std::move(Images);
    MakeSkyPanorama(Scene, FileOf, C, T, Counters);
    if (Geometry) Scene.Lightmaps.clear();
    WriteLightmaps(Scene, MapDir / "textures", std::filesystem::path(Stem).filename().string(), Counters);
    // (no textures: the colour table alone, which is values)
    if (Geometry)
        for (Look::ReflectionProbe& P : Scene.Look.Probes) P.Width = 0, P.Load = nullptr;
    WriteLookImages(Scene.Look, MapDir / "textures", std::filesystem::path(Stem).filename().string(), Counters);
    if (!Unsigned.empty())
        C.After([Unsigned, &T]() {
            size_t Failed = 0;
            if (const size_t N = ExportWriters::UnsignedDdsCopies(Unsigned, Failed)) T.Counters["map_textures_unsigned"] += N;
        }, "the map's unsigned DDS copies");
    // map_textures: the textures above the size, copied smaller with mips (after the unsigned
    // copies, which they start from)
    const std::string Cap = DiskGame::MapTextures.Of(C.Settings);
    if (!Unsigned.empty() && Cap != "full" && !Geometry)
        C.After([Unsigned, Max = Cap == "1k" ? 1024u : 2048u, Fast = DiskGame::MapTexturesEncoder.Of(C.Settings) == "fast", &T]() {
            size_t Failed = 0;
            double Seconds = 0;
            bool Gpu = false;
            size_t Picked = 0, Cached = 0;
            T.Counters["map_textures_resized"] += ExportWriters::ResizedDdsCopies(Unsigned, Max, Fast, Failed, Seconds, Gpu, &Picked, &Cached);
            T.Counters["map_textures_resize_ms"] += (size_t)(Seconds * 1000);
            if (Picked) T.Counters["map_textures_mip_picked"] += Picked;
            if (Cached) T.Counters["map_textures_resize_cached"] += Cached;
            if (Gpu) T.Counters["map_textures_resize_gpu"] = 1;
            if (Failed) T.Counters["map_textures_resize_failed"] += Failed;
        }, "the map's textures made smaller");
    if (!Copies.empty())
        C.After([Copies, &T]() {
            size_t Failed = 0;
            T.Counters["map_textures_png"] += ExportWriters::PngCopies(Copies, Failed);
            if (Failed) T.Counters["map_textures_missing"] += Failed;
        }, "the map's textures as PNG for glTF");

    // The scene in each enabled format beside one another: the .glb always (the map's own file:
    // without it the map failed), the Cast scene with map_cast
    std::vector<const Maps::ISceneWriter*> Writers = { &Maps::GlbWriter() };
    if (DiskGame::MapCast.Of(C.Settings) == "on") Writers.push_back(&Maps::CastWriter());
    std::unique_ptr<Maps::ISceneWriter> Radiant;
    if (DiskGame::MapRadiant.Of(C.Settings) == "on")
    {
        Radiant = Maps::RadiantWriter(DiskGame::GdtMaterials.Of(C.Settings) == "on", ModToolsTree::RootOf(C),
                                      DiskGame::MapSurfaces.Of(C.Settings) == "patches",
                                      std::filesystem::path(C.OutRoot).filename().string(),   // <out>/<game id>
                                      DiskGame::MapProps.Of(C.Settings), DiskGame::MapFit.Of(C.Settings));
        Writers.push_back(Radiant.get());
    }
    if (DiskGame::MapCollision.Of(C.Settings) == "on") Writers.push_back(&Maps::CollisionWriter());
    if (DiskGame::MapNavmesh.Of(C.Settings) == "on") Writers.push_back(&Maps::NavmeshWriter());
    // the lights as JSON, always: the Cast scene has no light node, and other tools read them there
    Writers.push_back(&Maps::LightsWriter());
    Writers.push_back(&Maps::LookWriter());   // nothing written when the game's reader gives none
    bool Written = false;
    for (const Maps::ISceneWriter* W : Writers)
    {
        Maps::SceneWriteResult Result;
        std::string Error;
        // each writer's stages on the run's progress ("writing the .map: texturing brushes 12/7523")
        const std::string Writing = std::string("writing the ") + W->Extension();
        const Maps::WriteProgress Progress = [&](const std::string& Stage, size_t Done, size_t Count) {
            return C.Working(Stage.empty() ? Writing : Writing + ": " + Stage, Done, Count);
        };
        const auto Start = std::chrono::steady_clock::now();
        const bool Ok = Progress(std::string(), 0, 0) && W->Write(Scene, Stem + W->Extension(), Adapter, Result, Error, Progress);
        Counters[std::string("map_ms_write_") + (W->Extension() + 1)] +=
            (size_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - Start).count();
        C.Working(std::string());
        if (!Ok)
        {
            // stopped by the run's cancel: not a failure of the map's
            if (!C.Cancelled()) T.Fail(Zone, Kind::Map, Scene.Name, Error);
            if (W == Writers.front()) return false;
            continue;
        }
        if (W == Writers.front()) Written = true;
        for (const auto& [Key, V] : Result.Counters) Counters[Key] += V;
        for (const std::string& Warning : Result.Warnings) T.Warnings.push_back(Zone + ": map " + Scene.Name + " " + W->Extension() + ": " + Warning);
        const std::string LaterWhat = Writing + ": " + (Result.LaterWhat.empty() ? std::string("once the dependencies are written") : Result.LaterWhat);
        if (Result.Later) C.After([Later = Result.Later, Key = Result.LaterCounter, &T]() { T.Counters[Key] += Later(); }, LaterWhat);
        if (Result.LaterCounters) C.After([Later = Result.LaterCounters, &T]() { Later(T.Counters); }, LaterWhat);
    }
    // map_lighting_state all: each other lighting state with data baked again and written as its own
    // .glb (and import script), <map>_state<n>; the other formats carry no baked light
    for (const int S : MoreStates)
    {
        if (!Written || C.Cancelled() || !Scene.Lighting->Select(S)) break;
        const std::string StateStem = Stem + "_state" + std::to_string(S);
        if (!BakeLight(Scene, Lighting == "raw" ? StateStem + "_lighting" : std::string(), Zone, T, Counters)) continue;
        const Maps::ISceneWriter& W = Maps::GlbWriter();
        Maps::SceneWriteResult Result;
        std::string Error;
        const Maps::WriteProgress Progress = [&](const std::string& Stage, size_t Done, size_t Count) {
            return C.Working("writing lighting state " + std::to_string(S) + (Stage.empty() ? std::string() : ": " + Stage), Done, Count);
        };
        if (Scene.LookOf)
        {
            const std::filesystem::path To(StateStem);
            Scene.Look = Look();
            Scene.LookOf(Scene, S, !Geometry);
            if (!Geometry) WriteLookImages(Scene.Look, MapDir / "textures", To.filename().string(), Counters);
            Maps::SceneWriteResult Told;
            const Maps::ISceneWriter& Lw = Maps::LookWriter();
            if (std::string Unwritten; !Lw.Write(Scene, StateStem + Lw.Extension(), Adapter, Told, Unwritten, Maps::WriteProgress()))
                T.Warnings.push_back(Zone + ": map " + Scene.Name + ": " + Unwritten);
        }
        const bool Ok = W.Write(Scene, StateStem + W.Extension(), Adapter, Result, Error, Progress);
        C.Working(std::string());
        if (!Ok)
        {
            if (!C.Cancelled()) T.Fail(Zone, Kind::Map, Scene.Name + "_state" + std::to_string(S), Error);
            continue;
        }
        Counters["map_light_states_written"]++;   // the scene's own counters stay the first .glb's
        const std::string LaterWhat = "writing lighting state " + std::to_string(S);
        if (Result.Later) C.After([Later = Result.Later, Key = Result.LaterCounter, &T]() { T.Counters[Key] += Later(); }, LaterWhat);
        if (Result.LaterCounters) C.After([Later = Result.LaterCounters, &T]() { Later(T.Counters); }, LaterWhat);
    }
    return Written;
}
}
