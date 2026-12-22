#include "stdafx.h"

#include "MWIIIFamily.h"

#include "CoDAssets.h"
#include "MapLive.h"
#include "Strings.h"

#include "Games/IW/IwSky.h"
#include "Games/Common/BakedPages.h"
#include "Games/Common/HavokTagfile.h"
#include "Games/Common/MeshDecode.h"
#include "Games/IW/IwctxReaders.h"
#include "Games/IW/IwVision.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <unordered_map>

// The level of Modern Warfare II and III (C2M's ModernWarfare5.cs and ModernWarfare6.cs, their offsets
// checked against the builds' tables): what both keep alike here, what each moved in its Spec (LevelLayout),
// its faces, entities and terrain from its own zone class.
namespace MWIIIFamily
{
    using DiskGame::Kind;

    // GfxWorld (gfx_map): name 8; its surfaces' struct inline (LevelLayout::Surfaces): count u32 0, brush
    // models 0x58 (count u32 0x10, 56 bytes: first surface u32 48, end 52)
    constexpr int64_t WorldName = 8, SurfCount = 0, BrushCount = 0x10, Brushes = 0x58;
    constexpr int64_t BrushSize = 56, BrushFirst = 48, BrushEnd = 52;
    // A surface: vertex record u32 12, material u32 16, triangle count u16 20, vertex count u16 24
    constexpr int64_t SfData = 12, SfMaterial = 16, SfTris = 20, SfVertices = 24;
    // A vertex record (128): offset x y z and scale (floats), its transient zone u32 16, uv layers u32 28
    constexpr int64_t DataSize = 128, DtScale = 12, DtZone = 16, DtLayers = 28;
    // (the lightmap's uv, two floats a vertex, its offset 8 bytes before the uvs' in both titles: proven, 0.95 to
    // 0.97 of the vertices on a lit texel, 0.40 to 0.67 with it flipped or turned)
    constexpr int64_t DtLightmapBeforeUvs = 8;
    // gfx_map_trzone: its number u32 0x14, buffer size u32 0x18, the buffer 0x28
    constexpr int64_t TrNumber = 0x14, TrBufferSize = 0x18, TrBuffer = 0x28;
    // GfxWorldDpvsStatic: model count u32 4 (16-byte models at 0x58), collection count u32 8 (16 bytes at
    // 0x68: first i32, count i32, model u16), placement count u32 0xc (24 bytes at 0xa8: origin 3 x i32 /
    // 4096, rotation 4 x u16 over [-1, 1] x y z w, scale half 20); the arrays LevelLayout::StaticShift on
    constexpr int64_t DpModelCount = 4, DpModels = 0x58, DpColCount = 8, DpCols = 0x68, DpInstCount = 0xc, DpInsts = 0xa8;
    std::function<const uint8_t*(uint64_t, uint64_t)> FamilyZone::Locate() const
    {
        return [this](uint64_t A, uint64_t N) -> const uint8_t* {
            const int64_t P = Off(A);
            return P >= 0 && (uint64_t)P + N <= Image().size() ? Image().data() + P : nullptr;
        };
    }

    bool FamilyZone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfx_map");
        if (World < 0) return false;
        Scene.Name = StringAt(PointerAt(World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();
        ReadVision(Scene);
        if (!ReadWorld(Scene, World)) return true;
        ReadStaticModels(Scene, Models, World + S.Level.Statics);
        if (const int64_t Dp = World + S.Level.Statics; S.Level.TrVolumes != 0)
            BakedPages::AddModelLight(Scene, BakedPages::ModernWarfareII, Locate(), LightRecords(), At<uint32_t>(Image(), Dp + DpInstCount),
                                      PointerAt(Dp + S.Level.StaticShift + DpInsts), PointerAt(Dp + S.Level.StaticShift + S.Level.DpLights), true, S.Title,
                                      [this](const std::string& N) -> size_t& { return Counter(N); });
        ReadTerrain(Scene);
        IwSky::OfZone(Scene, S.SkyImage, S.SkyLook, IwSky::Texels, [&](const auto& Take) {
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "material") && Take(S.Read.Material(Live().Origin() + I.Pos))) return;
        });
        ReadCollision(Scene);
        IWZone::LightLayout Lights = S.Level.Lights;
        Lights.Intensity = Lights.Color - 4;
        AddPrimaryLights(Scene, Lights);
        ReadExposureAndSun(Scene);
        PlaceEntityModels(Scene, Models, ReadEntities(Scene));
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] meshes %zu lights %zu materials %zu\n", Scene.Objects.size(), Scene.Lights.size(), Scene.Materials.size());
        return true;
    }

    // The world's surfaces; false when the zone holds none
    bool FamilyZone::ReadWorld(Maps::MapScene& Scene, int64_t World)
    {
        const LevelLayout& L = S.Level;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();

        // the transient zones here, by number
        struct TrZone
        {
            int64_t Pos = -1, Buffer = -1;
            uint32_t BufferSize = 0;
        };
        std::unordered_map<uint32_t, TrZone> Zones;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "gfx_map_trzone"))
                Zones[At<uint32_t>(Img, I.Pos + TrNumber)] = { I.Pos, Off(PointerAt(I.Pos + TrBuffer)), At<uint32_t>(Img, I.Pos + TrBufferSize) };

        const int64_t Ws = World + L.Surfaces;
        const uint32_t SurfaceCount = At<uint32_t>(Img, Ws + SurfCount), Brushcount = At<uint32_t>(Img, Ws + BrushCount);
        const int64_t Surfaces = Off(PointerAt(Ws + L.SurfArray)), Data = Off(PointerAt(Ws + L.SurfData));
        const int64_t Materials = Off(PointerAt(Ws + L.SurfMaterials)), BrushArray = Off(PointerAt(Ws + Brushes));
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] %s surfaces %u at %llx data %llx materials %llx brushes %u at %llx trzones %zu\n", Scene.Name.c_str(),
                         SurfaceCount, (long long)Surfaces, (long long)Data, (long long)Materials, Brushcount, (long long)BrushArray, Zones.size());
        if (Surfaces < 0 || Data < 0) return false;

        // a surface's material, nullopt when the game never draws it (caulk, a shadow caster): no surface then
        std::unordered_map<uint64_t, std::optional<std::string>> MaterialNames;
        const auto MaterialOf = [&](uint32_t Index) -> std::optional<std::string> {
            if (Materials < 0) return std::string();
            const uint64_t Address = PointerAt(Materials + (int64_t)Index * 8);
            auto Found = MaterialNames.find(Address);
            if (Found == MaterialNames.end())
            {
                std::optional<std::string> Name = std::string();
                if (Off(Address) >= 0)
                {
                    const XMaterial_t Mat = S.Read.Material(Address);
                    if (MaterialDrawn(Mat)) Name = Maps::AddMaterial(Scene, Mat);
                    else Name.reset();
                }
                Found = MaterialNames.emplace(Address, std::move(Name)).first;
            }
            return Found->second;
        };
        // a vertex key: its surface in the high bits, its index in the surface in the low 16; its
        // surface's vertex record and that record's transient zone
        std::vector<int64_t> Records(SurfaceCount, -1);
        const auto Place = [&](uint32_t Key, int64_t& Record) -> const TrZone* {
            const uint32_t Sf = Key >> 16;
            if (Sf >= SurfaceCount || Records[Sf] < 0) return nullptr;
            Record = Records[Sf];
            const auto Z = Zones.find(At<uint32_t>(Img, Record + DtZone));
            return Z == Zones.end() || Z->second.Buffer < 0 ? nullptr : &Z->second;
        };
        const Maps::WorldBuilder::Fetch Fetch = [&](uint32_t Key, Maps::Vertex& V) {
            int64_t D = 0;
            const TrZone* Z = Place(Key, D);
            if (Z == nullptr) return false;
            const uint32_t K = Key & 0xffff;
            const int64_t B = Z->Buffer, End = Z->BufferSize;
            const int64_t P = (int64_t)At<uint32_t>(Img, D + L.DtXyz) + K * 8;
            if (P + 8 > End) return false;
            const uint64_t Packed = At<uint64_t>(Img, B + P);
            const float Scale = At<float>(Img, D + DtScale);
            for (int A = 0; A < 3; A++) V.Pos[A] = (float)((Packed >> (21 * A)) & 0x1fffff) * Scale + At<float>(Img, D + A * 4);
            const int64_t N = (int64_t)At<uint32_t>(Img, D + L.DtNormals) + K * 4;
            if (N + 4 <= End)
            {
                const Vector3 Normal = MeshDecode::UnpackPackedQuat(At<uint32_t>(Img, B + N));
                V.Normal[0] = Normal.X, V.Normal[1] = Normal.Y, V.Normal[2] = Normal.Z;
            }
            const uint32_t Layers = std::max<uint32_t>(At<uint32_t>(Img, D + DtLayers), 1);
            const int64_t Uv = (int64_t)At<uint32_t>(Img, D + L.DtUvs) + K * 8 * Layers;
            if (Uv + 8 <= End)
            {
                V.Uv[0] = At<float>(Img, B + Uv);
                V.Uv[1] = At<float>(Img, B + Uv + 4);
            }
            const uint32_t Colors = At<uint32_t>(Img, D + L.DtColors);
            if (Colors != 0 && (int64_t)Colors + K * 4 + 4 <= End) std::memcpy(V.Color, Img.data() + B + Colors + K * 4, 4);
            return true;
        };
        // a blended surface's other UV sets: DtLayers pairs a vertex in a row, the first its Uv
        const Maps::WorldBuilder::FetchUvs MoreUvs = [&](uint32_t Key, float* Out, uint32_t Max) -> uint32_t {
            int64_t D = 0;
            const TrZone* Z = Place(Key, D);
            if (Z == nullptr) return 0;
            const uint32_t K = Key & 0xffff, Layers = std::max<uint32_t>(At<uint32_t>(Img, D + DtLayers), 1);
            const int64_t Uv = (int64_t)At<uint32_t>(Img, D + L.DtUvs) + K * 8 * Layers;
            const uint32_t N = std::min(Layers - 1, Max);
            for (uint32_t I = 0; I < N; I++)
                if (Uv + (I + 2) * 8 <= (int64_t)Z->BufferSize) std::memcpy(Out + I * 2, Img.data() + Z->Buffer + Uv + (I + 1) * 8, 8);
            return N;
        };
        // a vertex's lightmap uv, in the page of its transient zone
        std::map<uint32_t, int> Pages;
        BakedPages::AddLightmaps(Scene, BakedPages::ModernWarfareII, Locate(), LightRecords(), Pages, [this](const std::string& N) -> size_t& { return Counter(N); });
        const Maps::WorldBuilder::FetchLightmapUv LightmapUv = [&](uint32_t Key, float* Out) {
            int64_t D = 0;
            const TrZone* Z = Place(Key, D);
            if (Z == nullptr) return false;
            const int64_t Uv = (int64_t)At<uint32_t>(Img, D + L.DtUvs - DtLightmapBeforeUvs) + (int64_t)(Key & 0xffff) * 8;
            if (Uv + 8 > (int64_t)Z->BufferSize) return false;
            std::memcpy(Out, Img.data() + Z->Buffer + Uv, 8);
            return true;
        };
        // brush model 0 is the level, the others its movers (no brushes: every surface the level)
        const bool NoBrushes = BrushArray < 0 || Brushcount == 0;
        const auto Range = [&](uint32_t B) {
            if (NoBrushes) return std::make_pair(0u, SurfaceCount);
            const int64_t P = BrushArray + (int64_t)B * BrushSize;
            return std::make_pair(At<uint32_t>(Img, P + BrushFirst), At<uint32_t>(Img, P + BrushEnd));
        };
        std::vector<Face> Faces;
        Maps::BuildWorld(Scene, NoBrushes ? 1 : Brushcount, SurfaceCount, Range, Fetch, [&](uint32_t Sf, Maps::WorldBuilder& Mesh) {
            const int64_t P = Surfaces + (int64_t)Sf * L.SurfSize;
            const int64_t D = Data + (int64_t)At<uint32_t>(Img, P + SfData) * DataSize;
            if (D + DataSize > Size) return;
            Records[Sf] = D;
            const auto Z = Zones.find(At<uint32_t>(Img, D + DtZone));
            const uint16_t Tris = At<uint16_t>(Img, P + SfTris), Vertices = At<uint16_t>(Img, P + SfVertices);
            Faces.assign(Tris, Face{});
            if (Z == Zones.end() || !SurfaceFaces(Z->second.Pos, P, Faces))
            {
                Counter("map_surfaces_unread") += 1;
                return;
            }
            const std::optional<std::string> Material = MaterialOf(At<uint32_t>(Img, P + SfMaterial));
            if (!Material)
            {
                Counter("map_triangles_not_drawn") += Tris;
                return;
            }
            // in the game's order, as the models' (MeshDecode) and every other game's world: clockwise seen
            // from the front (Maps::Surface). Taken the other way round, every world triangle faced against
            // its normals and against the Havok collision lying on it
            const auto Page = Pages.find(At<uint32_t>(Img, D + DtZone));
            const int Lightmap = Page == Pages.end() || At<uint32_t>(Img, D + L.DtUvs - DtLightmapBeforeUvs) == 0 ? -1 : Page->second;
            if (!Pages.empty()) Counter(Lightmap < 0 ? "map_surfaces_without_lightmap" : "map_lightmapped_surfaces") += 1;
            for (const Face& X : Faces)
                if (X[0] >= Vertices || X[1] >= Vertices || X[2] >= Vertices ||
                    !Mesh.Triangle(*Material, Sf << 16 | X[0], Sf << 16 | X[1], Sf << 16 | X[2], Lightmap))
                    Counter("map_triangles_unread") += 1;
        }, MoreUvs, Pages.empty() ? Maps::WorldBuilder::FetchLightmapUv() : LightmapUv);
        return true;
    }

    // The static models (GfxWorldDpvsStatic at Dp): collections of placements of one model each
    void FamilyZone::ReadStaticModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, int64_t Dp)
    {
        const auto& Img = Image();
        const uint32_t ModelCount = At<uint32_t>(Img, Dp + DpModelCount), CollectionCount = At<uint32_t>(Img, Dp + DpColCount);
        const uint32_t InstanceCount = At<uint32_t>(Img, Dp + DpInstCount);
        const int64_t Arrays = Dp + S.Level.StaticShift;
        const int64_t SModels = Off(PointerAt(Arrays + DpModels)), Collections = Off(PointerAt(Arrays + DpCols)),
                      Instances = Off(PointerAt(Arrays + DpInsts));
        const IwSplines::Reader Splines(Img, Dp, *S.Level.Splines, [this](int64_t Field) { return Off(PointerAt(Field)); }, S.Level.StaticShift);
        for (uint32_t K = 0; SModels >= 0 && Collections >= 0 && Instances >= 0 && K < CollectionCount; K++)
        {
            const int64_t Col = Collections + (int64_t)K * 16;
            const int32_t First = At<int32_t>(Img, Col), Count = At<int32_t>(Img, Col + 4);
            const uint16_t Model = At<uint16_t>(Img, Col + 8);
            if (Model >= ModelCount || First < 0 || Count < 0) continue;
            const uint64_t Address = PointerAt(SModels + (int64_t)Model * 16);
            const std::string ModelName = ModelAt(Address);
            if (ModelName.empty()) continue;
            Models.emplace(ModelName, Address);
            for (int64_t J = First; J < (int64_t)First + Count && J < (int64_t)InstanceCount; J++)
            {
                Maps::Instance In = Maps::PackedPlacement(Img, Instances + J * 24, true);
                In.Name = "smodel_" + std::to_string(J);
                In.Model = ModelName;
                In.LightIndex = J;
                Splines.Add(Scene, std::move(In), (uint32_t)J);
            }
        }
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] static models %u collections %u instances %u placed %zu\n", ModelCount, CollectionCount, InstanceCount,
                         Scene.StaticInstances.size());
    }

    // The transient zones' records of the baked light (graywolf-tools docs/games/IW9/lighting.md)
    std::vector<BakedPages::Records> FamilyZone::LightRecords() const
    {
        std::vector<BakedPages::Records> Out;
        if (S.Level.TrLightmap == 0) return Out;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "gfx_map_trzone"))
                Out.push_back({ At<uint32_t>(Image(), I.Pos + TrNumber), PointerAt(I.Pos + S.Level.TrLightmap),
                                S.Level.TrVolumes ? PointerAt(I.Pos + S.Level.TrVolumes) : 0 });
        return Out;
    }

    // The map's exposure: vision/<map>.vision (proven: the rawfile's hash is that path's; its lines #x0<FNV-1a 64 of
    // a dvar's name> "value")
    void FamilyZone::ReadVision(Maps::MapScene& Scene)
    {
        const uint64_t File = IwctxReaders::AssetHash("vision/" + Scene.Name + ".vision");
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "rawfile") || (At<uint64_t>(Image(), I.Pos) & HashMask) != (File & HashMask)) continue;
            std::vector<uint8_t> Bytes;
            if (!RawBytes(I.Pos, { 0x10, 0x18, 0xc }, Bytes)) continue;
            IwVision::Parse(std::string(Bytes.begin(), Bytes.end()), Scene.Vision);
            Scene.Vision.Name = Scene.Name;
            return;
        }
    }

    // The map's metering (IwVision), its sun and lamps over its lightmap, which holds their bounce only: the sun's
    // intensity times its hue, on a white surface facing it, in the lightmap's unit; the lamps' in candela, a
    // thousandth of it (inferred: 2 500 lumens would light a wall seven times mp_jup_trainingfacility's day)
    void FamilyZone::ReadExposureAndSun(Maps::MapScene& Scene)
    {
        IwVision::Look(Scene, [this](const std::string& N) -> size_t& { return Counter(N); });
        if (!Scene.Lightmaps.empty()) BakedPages::LiveLights(Scene, 1.0f, 0.001f);
    }

    // The collision: Havok shapes (Games/Common/HavokTagfile.h): col_map's shape list, each collisiontile's
    // mesh and compound (0x50 / u32 0x48, 0x68 / u32 0x60)
    void FamilyZone::ReadCollision(Maps::MapScene& Scene)
    {
        const int64_t Clip = Root("col_map");
        if (Clip < 0) return;
        Havok::LevelSource Src;
        Src.Locate = Locate();
        Src.ClipMap = Live().Addr((uint64_t)Clip);
        Src.ShapeList = S.Level.ClipShapeList, Src.ShapeListSize = S.Level.ClipShapeListSize;
        Src.TileShapes = { { 0x50, 0x48 }, { 0x68, 0x60 } };
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "collisiontile")) Src.Tiles.push_back(Live().Addr((uint64_t)I.Pos));
        std::map<std::string, size_t> Read;
        Havok::ReadLevel(Scene.Collision, Src, 32.0f, Read);
        for (const auto& [K, N] : Read) Counter("map_" + K) += N;
    }

    // The entities naming a model this zone holds whole (script_model...), placed by their origin and angles
    void FamilyZone::PlaceEntityModels(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models, const std::vector<Maps::Entity>& Entities)
    {
        std::unordered_map<std::string, uint64_t> Held;
        for (const auto& I : Walk().Instances)
            if (OwnerIs(I, "xmodel"))
            {
                const std::string N = AssetName(Kind::Model, I.Pos);
                if (!IsReference(Kind::Model, N, I.Pos)) Held.emplace(N, Live().Addr((uint64_t)I.Pos));
            }
        size_t K = 0;
        for (const auto& E : Entities)
        {
            const auto M = E.find("model");
            if (M == E.end() || M->second.empty() || M->second[0] == '*') continue;
            const auto Found = Held.find(Strings::Replace(M->second, "::", "_"));
            if (Found == Held.end())
            {
                Counter("map_entity_models_elsewhere")++;
                continue;
            }
            Maps::Instance In;
            In.Name = "entity_" + std::to_string(K++);
            In.Model = Found->first;
            float Angles[3] = { 0, 0, 0 };
            Maps::EntityFloats(E, "origin", In.Origin, 3);
            if (Maps::EntityFloats(E, "angles", Angles, 3)) Maps::AnglesToAxis(Angles, In.Axis);
            Maps::EntityFloats(E, "modelscale", &In.Scale, 1);
            if (In.Scale != 1.0f) Counter("map_entity_models_scaled")++;
            Scene.DynamicInstances.push_back(In);
            Models.emplace(Found->first, Found->second);
        }
    }
}
