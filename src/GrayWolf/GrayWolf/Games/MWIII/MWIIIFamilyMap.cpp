#include "stdafx.h"

#include "MWIIIFamily.h"

#include "CoDAssets.h"
#include "MapLive.h"
#include "Strings.h"

#include "Games/Common/BakedPages.h"
#include "Games/Common/HavokTagfile.h"
#include "Games/Common/MeshDecode.h"
#include "Games/IW/IwctxReaders.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <regex>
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
    // The baked light (graywolf-tools docs/games/IW9/lighting.md). An image: its format u32 0, size u32 8, width
    // u16 0xc, height 0xe, depth 0x10, pixels 0x20 (proven). The lightmap record: 32 pages of three images from
    // 0x10. The light boxes' record: count u32 8, the atlas' two images 0x10 and 0x38, places 0x60, boxes 0x70. A
    // placement's light: its box u32 0 (21 bits, all set: none), its transient zone u16 6
    constexpr int64_t PixelsAt = 0x20, PixelsSize = 0x28, LmPages = 32, LmFirst = 0x10;
    constexpr int64_t VolCount = 8, VolColour = 0x10, VolDirection = 0x38, VolPlaces = 0x60, VolBoxes = 0x70;
    constexpr uint32_t NoVolume = 0x1fffff;

    // The image formats the baked light comes in as DXGI_FORMAT (proven: the sizes fit, each decodes to light)
    static int PageFormat(uint32_t Format)
    {
        switch (Format)
        {
        case 1: return 61;      // R8
        case 4: return 49;      // R8G8
        case 6: return 28;      // R8G8B8A8
        case 0x23: return 26;   // R11G11B10 float
        case 0x2a: return 80;   // BC4
        case 0x2b: return 83;   // BC5
        case 0x2d: return 95;   // BC6H
        default: return 0;
        }
    }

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
        ReadModelLight(Scene, World + S.Level.Statics);
        ReadTerrain(Scene);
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
        ReadLightmaps(Scene, Pages);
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
                Scene.StaticInstances.push_back(In);
            }
        }
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] static models %u collections %u instances %u placed %zu\n", ModelCount, CollectionCount, InstanceCount,
                         Scene.StaticInstances.size());
    }

    // The baked light's image at P; its pixels nullptr when the zone holds none
    BakedPages::Image FamilyZone::PageAt(int64_t P) const
    {
        const auto& Img = Image();
        BakedPages::Image Out;
        Out.Format = PageFormat(At<uint32_t>(Img, P)), Out.Size = At<uint32_t>(Img, P + 8);
        Out.Width = At<uint16_t>(Img, P + 0xc), Out.Height = At<uint16_t>(Img, P + 0xe), Out.Depth = (std::max)(At<uint16_t>(Img, P + 0x10), (uint16_t)1);
        const int64_t Pixels = Off(PointerAt(P + PixelsAt));
        if (Out.Size != 0 && Pixels >= 0 && (uint64_t)Pixels + Out.Size <= Img.size()) Out.Pixels = Img.data() + Pixels;
        return Out;
    }

    // The world's lightmap: a page of three images in its transient zone's record. Every map read keeps at most
    // one; a vertex says its zone and not its page, so one past the first is counted and left out
    void FamilyZone::ReadLightmaps(Maps::MapScene& Scene, std::map<uint32_t, int>& Index)
    {
        const auto& Img = Image();
        if (S.Level.TrLightmap == 0) return;
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "gfx_map_trzone")) continue;
            const int64_t Record = Off(PointerAt(I.Pos + S.Level.TrLightmap));
            for (int64_t Page = 0; Record >= 0 && Page < LmPages; Page++)
            {
                const int64_t P = Record + LmFirst + Page * 3 * PixelsSize;
                const BakedPages::Image Colour = PageAt(P + PixelsSize);
                if (Colour.Size == 0) continue;
                const uint32_t Zone = At<uint32_t>(Img, I.Pos + TrNumber);
                if (Index.count(Zone))
                {
                    Counter("map_lightmaps_past_the_first") += 1;
                    continue;
                }
                Maps::Lightmap Lm;
                std::string Why;
                if (!BakedPages::ReadLightmap(PageAt(P), Colour, PageAt(P + 2 * PixelsSize), Lm, Why))
                {
                    Counter("map_lightmaps_unread") += 1;
                    if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap of transient zone %u not read: %s\n", Zone, Why.c_str());
                    continue;
                }
                Lm.Index = (int)Scene.Lightmaps.size();
                Lm.Source = "gfx_map_trzone " + std::to_string(Zone);
                Index[Zone] = Lm.Index;
                Scene.Lightmaps.push_back(std::move(Lm));
                Counter("map_lightmaps") += 1;
            }
        }
    }

    // The placed models' light: each placement's box, its boxes and their atlas in its transient zone
    void FamilyZone::ReadModelLight(Maps::MapScene& Scene, int64_t Dp)
    {
        const auto& Img = Image();
        if (S.Level.TrVolumes == 0) return;
        std::vector<BakedPages::Volumes> Zones;
        for (const auto& I : Walk().Instances)
        {
            if (!OwnerIs(I, "gfx_map_trzone")) continue;
            const int64_t R = Off(PointerAt(I.Pos + S.Level.TrVolumes));
            if (R < 0) continue;
            BakedPages::Volumes V;
            V.Zone = At<uint32_t>(Img, I.Pos + TrNumber), V.Count = At<uint32_t>(Img, R + VolCount);
            V.Colour = PageAt(R + VolColour), V.Direction = PageAt(R + VolDirection);
            const int64_t Places = Off(PointerAt(R + VolPlaces)), Boxes = Off(PointerAt(R + VolBoxes));
            if (V.Count == 0 || Places < 0 || Boxes < 0 || (uint64_t)Places + (uint64_t)V.Count * 32 > Img.size() ||
                (uint64_t)Boxes + (uint64_t)V.Count * 64 > Img.size())
                continue;
            V.Places = Img.data() + Places, V.Boxes = Img.data() + Boxes;
            Zones.push_back(V);
        }
        const uint32_t Held = At<uint32_t>(Img, Dp + DpInstCount);
        const int64_t Arrays = Dp + S.Level.StaticShift, Lights = Off(PointerAt(Arrays + S.Level.DpLights)), Places = Off(PointerAt(Arrays + DpInsts));
        if (Zones.empty() || Lights < 0 || Places < 0 || (uint64_t)Lights + (uint64_t)Held * 8 > Img.size() ||
            (uint64_t)Places + (uint64_t)Held * 24 > Img.size())
        {
            if (Held != 0) Counter("map_light_unread") += 1;
            return;
        }
        // the same number in both arrays: a placement and its light (proven: map_light_models_in_their_box)
        // (the array is longer than what the map places: its end is zeros, a quaternion no placement has)
        uint32_t Count = Held;
        while (Count > 0 && At<uint64_t>(Img, Places + (int64_t)(Count - 1) * 24 + 12) == 0) Count--;
        std::vector<BakedPages::Placement> Placed(Count);
        for (uint32_t K = 0; K < Count; K++)
        {
            Placed[K].Volume = At<uint32_t>(Img, Lights + (int64_t)K * 8) & NoVolume;
            Placed[K].Zone = At<uint16_t>(Img, Lights + (int64_t)K * 8 + 6);
            const Maps::Instance In = Maps::PackedPlacement(Img, Places + (int64_t)K * 24, true);
            std::copy(In.Origin, In.Origin + 3, Placed[K].Origin);
        }
        std::string Why;
        Scene.Lighting = BakedPages::ModelLight(Zones, std::move(Placed), S.Title, Why);
        if (!Scene.Lighting) Counter("map_light_unread") += 1;
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] light boxes: transient zones %zu, %s\n", Zones.size(), Scene.Lighting ? "read" : Why.c_str());
    }

    // The map's exposure: vision/<map>.vision (proven: the rawfile's hash is that path's; its lines #x0<FNV-1a 64 of
    // a dvar's name> "value")
    void FamilyZone::ReadVision(Maps::MapScene& Scene)
    {
        static constexpr const char* Known[] = {
            "tonemapmode", "tonemapauto", "tonemapautoexposureadjust", "tonemapautoexposureadjustcurve", "tonemapexposure", "tonemapexposureadjust",
            "tonemapmaxexposure", "tonemapadaptspeed", "tonemapdarkev", "tonemapmidev", "tonemaplightev", "tonemapdarkexposureadjust",
            "tonemapmidexposureadjust", "tonemaplightexposureadjust", "tonemapminexposureadjust", "tonemapmaxexposureadjust" };
        const uint64_t File = IwctxReaders::AssetHash("vision/" + Scene.Name + ".vision");
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "rawfile") || (At<uint64_t>(Image(), I.Pos) & HashMask) != (File & HashMask)) continue;
            std::vector<uint8_t> Bytes;
            if (!RawBytes(I.Pos, { 0x10, 0x18, 0xc }, Bytes)) continue;
            const std::string Text(Bytes.begin(), Bytes.end());
            static const std::regex Line(R"re(#x0([0-9a-f]{1,16})\s+"([^"]*)")re");
            for (auto It = std::sregex_iterator(Text.begin(), Text.end(), Line); It != std::sregex_iterator(); ++It)
            {
                const uint64_t Key = std::stoull((*It)[1].str(), nullptr, 16);
                std::string Name = "0x" + (*It)[1].str();
                for (const char* K : Known)
                    if (ExportNaming::Fnv1a(K) == Key) Name = K;
                Scene.Vision.Dvars[Name] = (*It)[2].str();
            }
            Scene.Vision.Name = Scene.Name;
            return;
        }
    }

    // The map's exposure and sun over its lightmap. The exposure: the middle of the range its auto-exposure meters
    // (EV100), what meters there (0.125 2^EV cd/m^2) shown at 0.18, the view's middle grey (a choice), then the game's
    // adjustment (added: inferred, its curve then keeps the exposure near one value over the range; taken away it
    // would double the adaptation). A baked light of 1 is 1 000 cd/m^2, or 1 on a map made in that unit (mp_bio_lab,
    // whose range is -1.5 to 3.5): the one that puts the map's median light on an albedo of 0.3 inside its own range
    // (inferred: the five maps read fit one each); neither does: no exposure from the file.
    // The sun: its intensity times its hue, on a white surface facing it, in the lightmap's unit (inferred:
    // mp_jup_afghan_v2's 22.28 on an albedo of 0.3 meters at EV 15.7, its middle EV being 15.75). No page holds it
    // or its shadow
    void FamilyZone::ReadExposureAndSun(Maps::MapScene& Scene)
    {
        if (Scene.Lightmaps.empty() || Scene.Lightmaps.front().Median <= 0) return;
        const auto Dvar = [&](const char* Name, float& Out) {
            const auto It = Scene.Vision.Dvars.find(Name);
            if (It == Scene.Vision.Dvars.end()) return false;
            Out = std::strtof(It->second.c_str(), nullptr);
            return true;
        };
        float Dark = 0, Mid = 0, Light = 0, Adjust = 0;
        if (!Dvar("tonemapdarkev", Dark) || !Dvar("tonemapmidev", Mid) || !Dvar("tonemaplightev", Light)) return;
        Dvar("tonemapmidexposureadjust", Adjust);
        for (const float Unit : { 1000.0f, 1.0f })
        {
            const float Meters = std::log2(Unit * Scene.Lightmaps.front().Median * 0.3f / 0.125f);
            if (Meters < Dark - 1 || Meters > Light + 1) continue;
            Scene.Vision.HasExposure = true, Scene.Vision.Exposure = std::log2(Unit * 0.18f / 0.125f) - Mid + Adjust;
            break;
        }
        if (!Scene.Vision.HasExposure)
        {
            Counter("map_exposure_out_of_its_range") += 1;
            return;
        }
        const auto Sun = std::find_if(Scene.Lights.begin(), Scene.Lights.end(), [](const Maps::Light& L) { return L.Kind == Maps::Light::Type::Sun; });
        if (Sun == Scene.Lights.end()) return;
        Maps::SunFromLights(Scene);
        Scene.Sky.HasLight = Scene.Sky.SunLive = true;
        Scene.Sky.SunLight = Sun->Intensity * (std::max)({ Sun->Color[0], Sun->Color[1], Sun->Color[2] });
        Scene.Sky.Exposure = -Scene.Vision.Exposure;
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
