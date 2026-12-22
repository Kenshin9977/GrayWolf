#include "stdafx.h"

#include "Games/Treyarch/TreyarchLevel.h"

#include "ExportNaming.h"
#include "GameReaders.h"
#include "HuskyMath.h"
#include "MapLive.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace
{
    // A layered material's vertex record in Level32Layout::LayerData: its size, each later layer's
    // UV within it
    struct LayerRecord
    {
        uint32_t Size = 0;
        uint32_t Uv[3] = {};
        int Layers = 0;
    };

    // The record a technique set lays out ("lit_sm_r0c0n0x0_b1c1n1s1_b2c2": a token per layer, its
    // op then the layer's number, then its maps each with the number): the UVs (UvBytes each) of the
    // layers after the first, then a tangent for each such layer normal mapped while the vertex's
    // own tangent is another's
    LayerRecord LayersOf(const std::string& Techset, uint32_t UvBytes)
    {
        bool Has[4] = {}, Normal[4] = {};
        for (size_t At = 0; At < Techset.size();)
        {
            const size_t End = (std::min)(Techset.find('_', At), Techset.size());
            const std::string T = Techset.substr(At, End - At);
            At = End + 1;
            if (T.size() < 2 || T[0] < 'a' || T[0] > 'z' || T[1] < '0' || T[1] > '3') continue;
            if (T.size() > 2 && (T[2] < 'a' || T[2] > 'z')) continue;
            const int K = T[1] - '0';
            Has[K] = true;
            if (T.find(std::string("n") + T[1], 2) != std::string::npos) Normal[K] = true;
        }
        LayerRecord R;
        bool TangentTaken = Normal[0];
        for (int K = 1; K <= 3 && Has[K]; K++)
        {
            R.Uv[R.Layers++] = R.Size;
            R.Size += UvBytes;
        }
        for (int K = 1; K <= R.Layers; K++)
        {
            if (!Normal[K]) continue;
            if (TangentTaken) R.Size += 4;
            TangentTaken = true;
        }
        return R;
    }
}

bool TreyarchLevelZone::ReadLevel(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const Level32Layout& L,
                                  const std::function<XMaterial_t(uint64_t)>& Material)
{
    const int64_t World = Root("gfx_map");
    if (World < 0) return false;
    const auto& Img = Image();
    FILE* Dbg = Maps::DebugFile();
    Scene.Name = StringAt(PointerAt(World + L.BaseName));
    if (Scene.Name.empty()) Scene.Name = StringAt(PointerAt(World));
    if (Scene.Name.empty()) Scene.Name = Name();

    // ---- the world: its surfaces through the brush models
    const uint32_t VertexCount = At<uint32_t>(Img, World + L.VertexCount);
    const int64_t Vertices = Off(PointerAt(World + L.Vertices));
    const bool Packed = L.Format == VertexFormat::Packed;
    const uint64_t Bytes = Packed ? At<uint32_t>(Img, World + L.VertexBytes) : (uint64_t)VertexCount * 44;
    const uint32_t Stride = Packed ? (VertexCount ? (uint32_t)(Bytes / VertexCount) : 0) : 44;
    Maps::WorldLayout W;
    W.Image = &Img;
    W.PointerSize = 4;
    W.Surfaces = Off(PointerAt(World + L.Surfaces));
    W.SurfaceCount = At<uint32_t>(Img, World + L.SurfaceCount);
    W.Brushes = Off(PointerAt(World + L.Brushes));
    W.BrushCount = At<uint32_t>(Img, World + L.BrushCount);
    W.Indices = Off(PointerAt(World + L.Indices));
    W.IndexCount = At<uint32_t>(Img, World + L.IndexCount);
    W.SurfaceSize = L.SurfaceSize, W.FirstVertex = L.SurfaceFirstVertex, W.TriCount = L.SurfaceTris, W.BaseIndex = L.SurfaceBaseIndex;
    W.Material = L.SurfaceMaterial;
    W.VertexBytes = Packed ? Stride : 0;   // a packed surface's first vertex is a byte offset
    W.BrushSize = L.BrushSize, W.FirstSurface = L.BrushFirstSurface, W.SurfaceCountAt = L.BrushSurfaceCount;
    if (Dbg)
        std::fprintf(Dbg, "[map] %s vertices %u (%llu bytes, stride %u) at %llx indices %u surfaces %u brushes %u\n", Scene.Name.c_str(),
                     VertexCount, (unsigned long long)Bytes, Stride, (long long)Vertices, W.IndexCount, W.SurfaceCount, W.BrushCount);
    // a record by its index, a packed vertex by its byte offset in the block
    const auto Read = [Img, Vertices, VertexCount, Bytes, Stride, Packed](uint32_t Key, Maps::Vertex& Out) {
        if (Vertices < 0 || (Packed ? (uint64_t)Key + Stride > Bytes : Key >= VertexCount)) return false;
        const int64_t V = Vertices + (Packed ? (int64_t)Key : (int64_t)Key * Stride);
        if (V + Stride > (int64_t)Img.size()) return false;
        for (int K = 0; K < 3; K++) Out.Pos[K] = At<float>(Img, V + K * 4);
        // Black Ops' is a D3DCOLOR (its exe's stream table), so a layered material's third layer, weighed by
        // the shaders' v0.z, is the first byte; Black Ops II's is an R8G8B8A8 (its exe's: DXGI format 28)
        if (Packed) std::memcpy(Out.Color, &Img[(size_t)(V + 16)], 4);
        else Out.SetD3dColor(At<uint32_t>(Img, V + 16));
        if (!Packed)
        {
            Out.Uv[0] = At<float>(Img, V + 20), Out.Uv[1] = At<float>(Img, V + 24);
            const float Scale = ((float)Img[(size_t)(V + 39)] + 192.0f) / 32385.0f;
            for (int K = 0; K < 3; K++) Out.Normal[K] = ((float)Img[(size_t)(V + 36 + K)] - 127.0f) * Scale;
            return true;
        }
        Out.Uv[0] = HuskyMath::HalfToFloat(At<uint16_t>(Img, V + 20));
        Out.Uv[1] = HuskyMath::HalfToFloat(At<uint16_t>(Img, V + 22));
        // each 10-bit field as the low bits of the float 3.0's pattern, sign-folded, less 3 (the
        // normal at 24; 28 is the tangent, which read as the normal lay along the surface)
        const uint32_t N = At<uint32_t>(Img, V + 24);
        for (int K = 0; K < 3; K++)
        {
            const uint32_t B = (N >> (10 * K)) & 0x3ff;
            const uint32_t U = B - 2 * (B & 0x200) + 0x40400000u;
            float F = 0;
            std::memcpy(&F, &U, 4);
            Out.Normal[K] = (F - 3.0f) * 8208.0312f;
        }
        return true;
    };
    // A world surface's material may be a composite the map compiler merged from layered patches,
    // "*<ids>(<path>:<path>...)": its name kept whole (the file part of the last path would name
    // different composites alike), and its vertices' colours are its layers' weights, not a
    // colour (mp_village, mp_nuked: G the second layer's, B the third's, A the fourth's); its
    // layers' UVs (Level32Layout::LayerData) by its material, as its technique set lays them out
    const int64_t LayerData = L.LayerData >= 0 && L.SurfaceLayerData >= 0 ? Off(PointerAt(World + L.LayerData)) : -1;
    const uint64_t LayerBytes = L.LayerDataSize >= 0 ? At<uint32_t>(Img, World + L.LayerDataSize) : 0;
    const uint32_t UvBytes = Packed ? 4 : 8;   // two halves, two floats
    std::map<uint64_t, LayerRecord> Records;
    const auto MaterialOf = [&](uint64_t Address) {
        if (Off(Address) < 0) return std::string();
        XMaterial_t X = Material(Address);
        const std::string Raw = StringAt(PointerAt(Off(Address)));
        const bool Layered = !Raw.empty() && Raw[0] == '*';
        if (Layered) X.MaterialName = ExportNaming::SafeFileName(Raw);
        const std::string Name = Maps::AddMaterial(Scene, X);
        if (Layered)
        {
            Scene.Materials[Name].Colors = Maps::VertexColors::LayerWeights;
            if (const LayerRecord R = LayersOf(X.TechsetName, UvBytes); R.Layers && LayerData >= 0) Records.emplace(Address, R);
        }
        return Name;
    };
    // the baked lightmaps: each surface's (a u8), each packed vertex's UV in it
    // (packed: two UNORM16; Records44: two floats)
    if (L.SurfaceLightmap >= 0 && L.VertexLightmapUv >= 0)
    {
        W.Lightmap = L.SurfaceLightmap, W.NoLightmap = L.NoLightmap, W.PrimaryLight = L.SurfacePrimaryLight;
        W.LightmapUv = [&Img, Vertices, Bytes, Stride, Packed, VertexCount, &L](uint32_t Key, float* Out) {
            if (Vertices < 0 || (Packed ? (uint64_t)Key + Stride > Bytes : Key >= VertexCount)) return false;
            const int64_t V = Vertices + (Packed ? (int64_t)Key : (int64_t)Key * Stride);
            if (V + Stride > (int64_t)Img.size()) return false;
            for (int K = 0; K < 2; K++)
                Out[K] = Packed ? (float)At<uint16_t>(Img, V + L.VertexLightmapUv + K * 2) / 65535.0f : At<float>(Img, V + L.VertexLightmapUv + K * 4);
            return true;
        };
    }
    W.Probe = L.SurfaceProbe;
    if (LayerData >= 0)
        W.MoreUvs =[&](int64_t Sf, uint32_t Local, float* Out, uint32_t Max) -> uint32_t {
            const auto It = Records.find(At<uint32_t>(Img, Sf + L.SurfaceMaterial));
            if (It == Records.end()) return 0;
            const LayerRecord& R = It->second;
            const uint64_t At0 = (uint64_t)At<uint32_t>(Img, Sf + L.SurfaceLayerData) + (uint64_t)Local * R.Size;
            if (At0 + R.Size > LayerBytes || LayerData + (int64_t)(At0 + R.Size) > (int64_t)Img.size()) return 0;
            const uint32_t N = (std::min)((uint32_t)R.Layers, Max);
            for (uint32_t K = 0; K < N; K++)
                for (int J = 0; J < 2; J++)
                {
                    const int64_t P = LayerData + (int64_t)(At0 + R.Uv[K]) + J * (UvBytes / 2);
                    Out[K * 2 + J] = Packed ? HuskyMath::HalfToFloat(At<uint16_t>(Img, P)) : At<float>(Img, P);
                }
            return N;
        };
    // the surfaces whose material the renderer never draws in the scene (no technique of the drawn
    // types: Level32Layout::MaterialTechniques, or the nodraw flag: MaterialGameFlags)
    std::unordered_set<uint32_t> Undrawn;
    if ((L.MaterialTechniques >= 0 || L.MaterialGameFlags >= 0) && W.Surfaces >= 0)
    {
        std::map<uint32_t, bool> Drawn;
        for (uint32_t S = 0; S < W.SurfaceCount; S++)
        {
            const uint32_t Address = At<uint32_t>(Img, W.Surfaces + (int64_t)S * L.SurfaceSize + L.SurfaceMaterial);
            auto It = Drawn.find(Address);
            if (It == Drawn.end())
            {
                const int64_t M = Off(Address);
                bool Any = M < 0 || L.MaterialTechniques < 0;   // a material not in the zone: kept
                for (int T = L.DrawnTechniqueFirst; !Any && T < L.DrawnTechniqueEnd; T++)
                    Any = M + L.MaterialTechniques + T < (int64_t)Img.size() && Img[(size_t)(M + L.MaterialTechniques + T)] != 0xff;
                if (M >= 0 && L.MaterialGameFlags >= 0 && GameReaders::NoDrawGameFlags(At<uint32_t>(Img, M + L.MaterialGameFlags))) Any = false;
                It = Drawn.emplace(Address, Any).first;
            }
            if (!It->second) Undrawn.insert(S);
        }
        if (!Undrawn.empty())
        {
            W.Skip = &Undrawn;
            Counter("map_surfaces_undrawn") += Undrawn.size();
        }
    }
    if (const size_t Bad = Maps::AddWorld(Scene, W, Read, MaterialOf)) Counter("map_triangles_unread") += Bad;
    if (!Records.empty()) Counter("map_layer_uv_materials") += Records.size();

    // ---- the baked lightmaps (their secondary images: three pages, MapScene's Lightmap) and the
    // reflection probes (their cubes written by the image kind)
    if (L.LightmapCount >= 0 && L.Lightmaps >= 0 && (L.LightmapPixels || L.LightmapRead))
    {
        const int64_t Arrays = Off(PointerAt(World + L.Lightmaps));
        const int32_t Count = At<int32_t>(Img, World + L.LightmapCount);
        for (int32_t K = 0; Arrays >= 0 && K < Count && K < 64; K++)
        {
            const int64_t Entry = Arrays + (int64_t)K * L.LightmapArraySize;
            const int64_t Secondary = Off(PointerAt(Entry + 4));
            Maps::Lightmap Lm;
            Lm.Index = K;
            if (L.LightmapRead)
            {
                Lm.Source = Secondary >= 0 ? AssetName(DiskGame::Kind::Image, Secondary) : std::string();
                if (L.LightmapRead(Entry, Lm)) Scene.Lightmaps.push_back(std::move(Lm));
                else Counter("map_lightmaps_unread")++;
                continue;
            }
            Lm.Source = Secondary >= 0 ? AssetName(DiskGame::Kind::Image, Secondary) : std::string();
            uint32_t Wd = 0, Ht = 0;
            if (Secondary < 0 || !L.LightmapPixels(Secondary, Wd, Ht, Lm.Rgba) || Ht % 3 != 0 || Lm.Rgba.size() != (size_t)Wd * Ht * 4)
            {
                Counter("map_lightmaps_unread")++;
                continue;
            }
            Lm.Width = Wd, Lm.Height = Ht / 3;
            Scene.Lightmaps.push_back(std::move(Lm));
        }
        if (!Scene.Lightmaps.empty()) Counter("map_lightmaps") += Scene.Lightmaps.size();
        if (Dbg)
            for (const auto& Lm : Scene.Lightmaps)
                std::fprintf(Dbg, "[map] lightmap %d %s page %ux%u\n", Lm.Index, Lm.Source.c_str(), Lm.Width, Lm.Height);
    }
    if (L.ProbeCount >= 0 && L.Probes >= 0)
    {
        const int64_t Probes = Off(PointerAt(World + L.Probes));
        const uint32_t Count = At<uint32_t>(Img, World + L.ProbeCount);
        for (uint32_t K = 0; Probes >= 0 && K < Count && K < 4096; K++)
        {
            const int64_t P = Probes + (int64_t)K * L.ProbeSize;
            const int64_t Cube = Off(PointerAt(P + L.ProbeImage));
            Maps::ReflectionProbe Probe;
            for (int J = 0; J < 3; J++) Probe.Origin[J] = At<float>(Img, P + J * 4);
            Probe.Image = Cube >= 0 ? AssetName(DiskGame::Kind::Image, Cube) : std::string();
            if (Probe.Image.empty() || Probe.Image[0] == '$') continue;
            Scene.Images[Probe.Image];   // written by the image kind with the textures
            Scene.Probes.push_back(Probe);
        }
    }
    AddStaticModels(Scene, Models, Off(PointerAt(World + L.SModels)), At<uint32_t>(Img, World + L.SModelCount), L.SModelSize,
                    L.SModelModel, L.SModelPlacement);
    if (L.SModelProbe >= 0) NameModelProbes(Scene, Off(PointerAt(World + L.SModels)), L.SModelSize, L.SModelProbe);

    // ---- the primary lights
    if (const int64_t Com = Root("com_map"); Com >= 0)
    {
        const int64_t Lights = Off(PointerAt(Com + L.Lights));
        const uint32_t N = At<uint32_t>(Img, Com + L.LightCount);
        for (uint32_t K = 0; Lights >= 0 && K < N; K++)
        {
            const int64_t P = Lights + (int64_t)K * L.LightSize;
            const uint8_t Type = Img[(size_t)P];
            if (Type == 0) continue;
            Maps::Light Li;
            Li.Kind = Type == 1 ? Maps::Light::Type::Sun : Type == 2 ? Maps::Light::Type::Spot : Maps::Light::Type::Point;
            for (int J = 0; J < 3; J++)
            {
                Li.Color[J] = At<float>(Img, P + 8 + J * 4);
                Li.Dir[J] = At<float>(Img, P + 0x14 + J * 4);
                Li.Origin[J] = At<float>(Img, P + 0x20 + J * 4);
            }
            Li.Radius = At<float>(Img, P + 0x2c);
            Li.CosHalfFovOuter = At<float>(Img, P + 0x30);
            // OAT's T5/T6 ComPrimaryLight: canUseShadowMap 1, cosHalfFovInner 0x34, defName last
            Li.CosHalfFovInner = At<float>(Img, P + 0x34);
            Li.Shadows = Img[(size_t)P + 1] != 0;
            Li.Def = StringAt(PointerAt(P + L.LightSize - 4));
            if (L.LightAttenuation >= 0 && L.LightFalloff >= 0 && Li.Kind != Maps::Light::Type::Sun)
            {
                Li.HasFalloff = true;
                Li.Attenuation = At<float>(Img, P + L.LightAttenuation);
                for (int J = 0; J < 4; J++) Li.Falloff[J] = At<float>(Img, P + L.LightFalloff + J * 4);
            }
            Scene.Lights.push_back(Li);
        }
    }
    AddMapEnts(Scene);
    if (std::vector<Maps::Entity> Ents; L.PlaceBrushModels && !Scene.MapEnts.empty())
    {
        if (!Maps::ParseEntities(Scene.MapEnts, Ents)) Counter("map_ents_unparsed")++;
        if (const auto Unplaced = Maps::PlaceBrushModels(Scene, Ents); !Unplaced.empty()) Counter("map_brushmodels_unplaced") += Unplaced.size();
    }
    if (L.Clip.BrushSize) AddCollision(Scene, { "col_map_mp", "col_map_sp" }, L.Clip);

    // ---- the vehicles the entity string places (BO2's zm_transit bus): their models
    AddVehicleModels(Scene, Models);
    if (L.PlaceDestructibles) AddDestructibles(Scene, Models);

    // ---- the sky: a model the world names (skyBoxModel) when the zone holds it, else its image
    const std::string SkyModel = L.SkyModel >= 0 ? StringAt(PointerAt(World + L.SkyModel)) : std::string();
    if (!SkyModel.empty())
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && OwnerIs(I, ModelType()) && ModelAt(Live().Origin() + I.Pos) == SkyModel)
            {
                Scene.Sky.Model = SkyModel;
                Models.emplace(SkyModel, Live().Origin() + I.Pos);
                break;
            }
    if (Scene.Sky.Model.empty() && L.SkyImage >= 0)
        if (const int64_t Sky = Off(PointerAt(World + L.SkyImage)); Sky >= 0)
        {
            const std::string SkyName = AssetName(DiskGame::Kind::Image, Sky);
            if (!SkyName.empty() && SkyName[0] != '$')
            {
                Scene.Sky.Image = SkyName;
                Scene.Images[SkyName];   // written by the image kind with the textures
            }
        }
    return true;
}

std::map<std::string, uint32_t> TreyarchLevelZone::MaterialProbes(const Level32Layout& L) const
{
    std::map<std::string, uint32_t> Out;
    const int64_t World = Root("gfx_map");
    if (World < 0) return Out;
    const auto& Z = Image();
    const int64_t Surfaces = Off(PointerAt(World + L.Surfaces));
    const uint32_t SurfaceCount = At<uint32_t>(Z, World + L.SurfaceCount);
    std::map<std::string, std::map<uint8_t, size_t>> Used;   // triangles by probe, by material
    std::map<int64_t, std::string> Names;
    for (uint32_t S = 0; Surfaces >= 0 && S < SurfaceCount; S++)
    {
        const int64_t Sf = Surfaces + (int64_t)S * L.SurfaceSize, M = Off(PointerAt(Sf + L.SurfaceMaterial));
        if (M < 0) continue;
        auto It = Names.find(M);
        if (It == Names.end())
        {
            std::string Name = AssetName(DiskGame::Kind::Material, M);
            Name.erase(0, Name.find_last_of('/') + 1);
            It = Names.emplace(M, std::move(Name)).first;
        }
        Used[It->second][At<uint8_t>(Z, Sf + 0x35)] += At<uint16_t>(Z, Sf + L.SurfaceTris);
    }
    for (const auto& [Name, Probes] : Used)
        Out[Name] = std::max_element(Probes.begin(), Probes.end(), [](const auto& A, const auto& B) { return A.second < B.second; })->first;
    return Out;
}
