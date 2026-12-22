#include "stdafx.h"
#include "ByteView.h"

// Cold War's terraingfx: a surface's grid point (c, r)
// is at its origin + (c, r) * cell along its two axes (a surface may be turned: mp_cartel's, by a quarter), its height the heightmap's sample (bilinear) on the grid of the
// surface owning the heightmap (the largest cells among those sharing it), offset - translation z
// + sample / 65535 * range; the visibility bitmap gives the cells drawn (8 x 4 per texel).

#include "Terrain.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace
{
    // terraingfx: surface count u32 at 8, surfaces at 0x10. A surface: translation 0x50, origin
    // 0xe8 (its first point, in the world), its axes in the world (three floats each) 0x8c, 0x98, cell 0xf0, height offset 0xf4 and range 0xf8, grid size u16 0x100; images: heightmap
    // 0x168 (R16_UNORM), visibility 0x170 (R32_UINT), colour map 0x198 (one texel per point)
    constexpr int64_t SurfaceCount = 8, Surfaces = 0x10, SurfaceSize = 0x1d8;
    constexpr int64_t Translation = 0x50, AxisColumn = 0x8c, AxisRow = 0x98, Origin = 0xe8, Cell = 0xf0, HeightOffset = 0xf4, HeightRange = 0xf8, GridSize = 0x100;
    constexpr int64_t HeightMap = 0x168, Visibility = 0x170, ColorMap = 0x198;
    // the layers it is laid with: their count (u64) and records, and the index map (R8_UINT, a texel per point: the
    // layer on top there). A record (0x130): its material 0, the world's x, y, 1 to its u (three floats at 0x10) and
    // its v (at 0x20), its flags 0x60 (read as the forward terrain shader reads terrainLayerDataBuffer: 4, the
    // tint is whole and not by the colour map's alpha), its tint 0x94
    constexpr int64_t LayerCount = 0x108, Layers = 0x110, IndexMap = 0x190;
    constexpr int64_t LayerSize = 0x130, LayerMaterial = 0, LayerU = 0x10, LayerV = 0x20, LayerFlags = 0x60, LayerTint = 0x94;
    constexpr float TileUnit = 128.0f;   // the mesh's second UV set is the world's (x, -y) over this

    template <typename T> T At(ByteView Buf, int64_t Pos)
    {
        T V{};
        if (Pos >= 0 && (uint64_t)Pos + sizeof(T) <= Buf.size()) std::memcpy(&V, Buf.data() + Pos, sizeof(T));
        return V;
    }

    struct Surface
    {
        int64_t Pos = -1, HeightImage = -1;
        float OriginX = 0, OriginY = 0, CellSize = 0, Base = 0, Range = 0;
        float Along[2][2] = { { 1, 0 }, { 0, 1 } };   // where a column, a row goes in the world

        // a world point's column and row (K 0, 1), in cells
        float Cells(int K, float X, float Y) const { return (((X - OriginX) * Along[K][0]) + ((Y - OriginY) * Along[K][1])) / CellSize; }
        uint32_t Size = 0;
    };

    struct Grid
    {
        const Surface* S = nullptr;
        const Surface* Owner = nullptr;   // whose grid the heightmap's samples follow
        const std::vector<uint8_t>* Heights = nullptr;
        uint32_t HeightSize = 0;
        std::vector<uint8_t> Visible;   // the bitmap's texels; empty: all drawn

        float Height(float X, float Y) const
        {
            // (the map spans the grid, whatever its samples a cell: one on wz_forest, four on mp_cartel)
            const float PerCell = (float)(HeightSize - 1) / (float)(Owner->Size - 1);
            const float U = std::clamp(Owner->Cells(0, X, Y) * PerCell, 0.0f, (float)(HeightSize - 1));
            const float V = std::clamp(Owner->Cells(1, X, Y) * PerCell, 0.0f, (float)(HeightSize - 1));
            const uint32_t U0 = (uint32_t)U, V0 = (uint32_t)V, U1 = std::min(U0 + 1, HeightSize - 1), V1 = std::min(V0 + 1, HeightSize - 1);
            const float Fu = U - (float)U0, Fv = V - (float)V0;
            const auto H = [&](uint32_t Col, uint32_t Row) { return (float)At<uint16_t>(*Heights, ((int64_t)Row * HeightSize + Col) * 2); };
            const float Sample = H(U0, V0) * (1 - Fu) * (1 - Fv) + H(U1, V0) * Fu * (1 - Fv) + H(U0, V1) * (1 - Fu) * Fv + H(U1, V1) * Fu * Fv;
            return S->Base + Sample / 65535.0f * S->Range;
        }
        bool Drawn(uint32_t Row, uint32_t Col) const
        {
            if (Visible.empty()) return true;
            const int64_t Texel = (int64_t)(Row / 4) * (S->Size / 8) + Col / 8;
            return (At<uint32_t>(Visible, Texel * 4) >> ((Row % 4) * 8 + Col % 8)) & 1;
        }
        // every cell of [Row, Row + Step) x [Col, Col + Step) drawn
        bool QuadDrawn(uint32_t Row, uint32_t Col, uint32_t Step) const
        {
            for (uint32_t R = Row; R < std::min(Row + Step, S->Size - 1); R++)
                for (uint32_t C = Col; C < std::min(Col + Step, S->Size - 1); C++)
                    if (!Drawn(R, C)) return false;
            return true;
        }
    };

    struct Ground
    {
        std::vector<Maps::GroundLayer> Layers;   // by number; one without a material is not drawn
        std::vector<uint8_t> Index;
        uint32_t Size = 0;

        // how much of each layer the texels around a point (Row, Col of the grid, Reach texels each way) show
        void Shares(uint32_t Row, uint32_t Col, uint32_t Reach, uint32_t Grid, std::array<uint16_t, 64>& Out) const
        {
            Out.fill(0);
            const auto Texel = [&](uint32_t K) { return (int64_t)K * Size / Grid; };
            const int64_t R0 = std::max<int64_t>(Texel(Row) - Reach, 0), R1 = std::min<int64_t>(Texel(Row) + Reach, (int64_t)Size - 1);
            const int64_t C0 = std::max<int64_t>(Texel(Col) - Reach, 0), C1 = std::min<int64_t>(Texel(Col) + Reach, (int64_t)Size - 1);
            for (int64_t R = R0; R <= R1; R++)
                for (int64_t C = C0; C <= C1; C++)
                    if (const uint8_t L = Index[(size_t)(R * Size + C)]; L < Layers.size() && L < 64 && !Layers[L].Material.empty()) Out[L]++;
        }
    };

    uint32_t StepFor(uint32_t Size, uint32_t MaxQuads)
    {
        uint32_t Step = 1;
        while ((uint64_t)((Size - 1) / Step) * ((Size - 1) / Step) > MaxQuads) Step *= 2;
        return Step;
    }

    // The grid's points every Step samples (the last row and column at the edge), each drawn quad
    // as two triangles Emit(a, b, c), counter-clockwise seen from above
    template <class FPoint, class FTri>
    void Walk(const Grid& G, uint32_t Step, FPoint Point, FTri Emit)
    {
        const uint32_t N = G.S->Size;
        std::vector<uint32_t> Coords;
        for (uint32_t K = 0; K < N - 1; K += Step) Coords.push_back(K);
        Coords.push_back(N - 1);
        const uint32_t M = (uint32_t)Coords.size();
        std::vector<int64_t> Number((size_t)M * M, -1);
        const auto Id = [&](uint32_t I, uint32_t J) {
            int64_t& Slot = Number[(size_t)I * M + J];
            if (Slot < 0) Slot = Point(Coords[I], Coords[J]);
            return (uint32_t)Slot;
        };
        for (uint32_t I = 0; I + 1 < M; I++)
            for (uint32_t J = 0; J + 1 < M; J++)
            {
                if (!G.QuadDrawn(Coords[I], Coords[J], Coords[J + 1] - Coords[J])) continue;
                const uint32_t A = Id(I, J), B = Id(I, J + 1), C = Id(I + 1, J), D = Id(I + 1, J + 1);
                Emit(A, B, D);
                Emit(A, D, C);
            }
    }
}

namespace ColdWar
{
    namespace
    {
        bool ReadGround(const TerrainSource& Src, int64_t Surface, int64_t List, Ground& Out)
        {
            const auto& Img = *Src.Image;
            const uint64_t Count = At<uint64_t>(Img, Surface + LayerCount);
            const int64_t Index = Src.Off(At<uint64_t>(Img, Surface + IndexMap));
            if (const int64_t Shared = Src.Off(At<uint64_t>(Img, Surface + Layers)); Shared >= 0) List = Shared;
            if (Count == 0 || Count > 64 || List < 0 || Index < 0 || List + (int64_t)Count * LayerSize > (int64_t)Img.size()) return false;
            uint32_t W = 0, H = 0;
            if (!Src.Pixels(Index, Out.Index, W, H) || W != H || W < 2 || Out.Index.size() < (size_t)W * H) return false;
            Out.Size = W;
            for (uint64_t K = 0; K < Count; K++)
            {
                const int64_t L = List + (int64_t)K * LayerSize;
                Maps::GroundLayer G;
                const float A = At<float>(Img, L + LayerU), B = At<float>(Img, L + LayerU + 4);
                const float Scale = std::sqrt((A * A) + (B * B));
                if (Scale > 0 && std::isfinite(Scale))
                {
                    G.Material = Src.Material(At<uint64_t>(Img, L + LayerMaterial));
                    G.Scale = Scale * TileUnit, G.Turn = std::atan2(B, A);
                    for (int J = 0; J < 3; J++) G.Tint[J] = std::max(At<float>(Img, L + LayerTint + J * 4), 0.0f);
                    G.Whole = (At<uint32_t>(Img, L + LayerFlags) & 4) != 0;
                }
                Out.Layers.push_back(std::move(G));
            }
            return true;
        }

        // The grid Whole cut by what lies on it: squares of 32 quads a side, a material for each set of layers one
        // shows (the eight it shows the most of), its layers' weights at the vertices. The game lays each layer over
        // those before it by a weight it makes of the index map: here the share of the texels around the point
        bool LayGround(Maps::MapScene& Scene, const Ground& Laid, const Maps::Material& Base, const Maps::Surface& Whole, uint32_t Grid, uint32_t Step,
                       std::vector<Maps::Surface>& Out)
        {
            constexpr uint32_t Square = 32, Most = 8;
            const size_t Points = Whole.Vertices.size();
            std::vector<std::array<uint16_t, 64>> Shares(Points);
            const auto Place = [&](const Maps::Vertex& V, int K) { return (uint32_t)std::lround((V.Uv[K] * (float)Grid) - 0.5f); };   // its column, its row
            for (size_t I = 0; I < Points; I++) Laid.Shares(Place(Whole.Vertices[I], 1), Place(Whole.Vertices[I], 0), std::max(Step / 2, 1u), Grid, Shares[I]);
            std::map<std::pair<uint32_t, uint32_t>, std::vector<size_t>> Squares;   // their triangles
            for (size_t T = 0; T + 2 < Whole.Indices.size(); T += 3)
            {
                uint32_t C = UINT32_MAX, R = UINT32_MAX;
                for (int K = 0; K < 3; K++) C = std::min(C, Place(Whole.Vertices[Whole.Indices[T + K]], 0)), R = std::min(R, Place(Whole.Vertices[Whole.Indices[T + K]], 1));
                Squares[{ R / (Square * Step), C / (Square * Step) }].push_back(T);
            }
            std::map<std::vector<uint8_t>, size_t> Made;   // the surface of each set of layers
            std::vector<Maps::Surface> Parts;
            bool Bare = false;
            for (const auto& [At, Triangles] : Squares)
            {
                std::array<uint64_t, 64> Sum{};
                for (size_t T : Triangles)
                    for (int K = 0; K < 3; K++)
                        for (int L = 0; L < 64; L++) Sum[L] += Shares[Whole.Indices[T + K]][L];
                std::vector<uint8_t> Set;
                for (int L = 0; L < 64; L++)
                    if (Sum[L] != 0) Set.push_back((uint8_t)L);
                std::stable_sort(Set.begin(), Set.end(), [&](uint8_t A, uint8_t B) { return Sum[A] > Sum[B]; });
                if (Set.size() > Most) Set.resize(Most);
                std::sort(Set.begin(), Set.end());
                if (Set.empty()) Bare = true;   // no layer named there: the colour map, as it was
                const auto [It, New] = Made.emplace(Set, Parts.size());
                if (New && Set.empty()) Parts.emplace_back().Material = Base.Name;
                else if (New)
                {
                    Maps::Surface& Part = Parts.emplace_back();
                    Part.Material = std::format("{}_{}", Base.Name, It->second);
                    Part.UvSets = 2;
                    Maps::Material Mat = Base;
                    Mat.Name = Part.Material;
                    Mat.Colors = Maps::VertexColors::LayerWeights;
                    for (uint8_t L : Set) Mat.Ground.push_back(Laid.Layers[L]);
                    Scene.Materials[Part.Material] = std::move(Mat);
                }
                Maps::Surface& Part = Parts[It->second];
                std::map<uint32_t, uint32_t> Number;
                for (size_t T : Triangles)
                    for (int K = 0; K < 3; K++)
                    {
                        const uint32_t From = Whole.Indices[T + K];
                        const auto [N, Fresh] = Number.emplace(From, (uint32_t)Part.Vertices.size());
                        if (Fresh)
                        {
                            Maps::Vertex V = Whole.Vertices[From];
                            // each layer's part of what it and those under it show: laid in order, the shares come out
                            float Below = 0;
                            uint8_t W[8] = {};
                            for (size_t L = 0; L < Set.size(); L++)
                            {
                                const float Here = Shares[From][Set[L]];
                                Below += Here;
                                W[L] = Below > 0 ? (uint8_t)std::lround(Here / Below * 255) : 0;
                            }
                            std::copy_n(W, 4, V.Color);
                            Part.Vertices.push_back(V);
                            Part.MoreUvs.push_back(V.Pos[0] / TileUnit), Part.MoreUvs.push_back(-V.Pos[1] / TileUnit);
                            Part.MoreWeights.insert(Part.MoreWeights.end(), W + 4, W + 8);
                        }
                        Part.Indices.push_back(N->second);
                    }
            }
            const std::string Gone = Base.Name;   // (Base is that entry)
            if (!Bare) Scene.Materials.erase(Gone);
            for (auto& Part : Parts)
            {
                bool More = false;
                for (uint8_t W : Part.MoreWeights) More = More || W != 0;
                if (!More) Part.MoreWeights.clear();
                Out.push_back(std::move(Part));
            }
            return true;
        }
    }

    bool ReadTerrain(Maps::MapScene& Scene, const TerrainSource& Src, int64_t Terrain, const TerrainOptions& Options,
                     std::map<std::string, size_t>& Counters)
    {
        const auto& Img = *Src.Image;
        const uint32_t Count = At<uint32_t>(Img, Terrain + SurfaceCount);
        const int64_t Array = Src.Off(At<uint64_t>(Img, Terrain + Surfaces));
        if (Count == 0 || Array < 0) return false;

        std::vector<Surface> List(Count);
        for (uint32_t K = 0; K < Count; K++)
        {
            Surface& S = List[K];
            S.Pos = Array + (int64_t)K * SurfaceSize;
            S.OriginX = At<float>(Img, S.Pos + Origin);
            S.OriginY = At<float>(Img, S.Pos + Origin + 4);
            S.CellSize = At<float>(Img, S.Pos + Cell);
            const float C[2] = { At<float>(Img, S.Pos + AxisColumn), At<float>(Img, S.Pos + AxisColumn + 4) }, R[2] = { At<float>(Img, S.Pos + AxisRow), At<float>(Img, S.Pos + AxisRow + 4) };
            // (flat turns alone: two unit axes, a right angle the same way round)
            if (std::abs((C[0] * R[1]) - (C[1] * R[0]) - 1) < 1e-3f && std::abs((C[0] * C[0]) + (C[1] * C[1]) - 1) < 1e-3f)
            {
                std::copy_n(C, 2, S.Along[0]), std::copy_n(R, 2, S.Along[1]);
                if (std::abs(C[0] - 1) > 1e-3f) Counters["terrain_surfaces_turned"]++;
            }
            S.Base = At<float>(Img, S.Pos + HeightOffset) - At<float>(Img, S.Pos + Translation + 8);
            S.Range = At<float>(Img, S.Pos + HeightRange);
            S.Size = At<uint16_t>(Img, S.Pos + GridSize);
            S.HeightImage = Src.Off(At<uint64_t>(Img, S.Pos + HeightMap));
        }
        std::map<int64_t, std::vector<uint8_t>> Heights;   // by image
        std::map<int64_t, uint32_t> HeightSizes;
        bool Any = false;
        std::map<int64_t, size_t> Taken;   // the inline layer lists met, by size: they follow in the surfaces' order
        for (uint32_t K = 0; K < Count; K++)
        {
            const Surface& S = List[K];
            int64_t LayerList = -1;
            if (const int64_t Bytes = (int64_t)At<uint64_t>(Img, S.Pos + LayerCount) * LayerSize; Bytes > 0 && Src.Inline && At<uint64_t>(Img, S.Pos + Layers) == UINT64_MAX)
                if (const auto Found = Src.Inline(Terrain, Bytes); Taken[Bytes] < Found.size()) LayerList = Found[Taken[Bytes]++];
            Grid G;
            G.S = &S;
            G.Owner = &S;
            for (const Surface& O : List)
                if (O.HeightImage == S.HeightImage && O.CellSize > G.Owner->CellSize) G.Owner = &O;
            if (G.Owner != &S) Counters["terrain_heightmap_shared"]++;
            if (S.HeightImage >= 0 && !Heights.count(S.HeightImage))
            {
                std::vector<uint8_t> Pixels;
                uint32_t W = 0, H = 0;
                if (Src.Pixels(S.HeightImage, Pixels, W, H) && W == H && W > 1 && Pixels.size() >= (size_t)W * H * 2)
                {
                    Heights[S.HeightImage] = std::move(Pixels);
                    HeightSizes[S.HeightImage] = W;
                }
            }
            const auto Found = Heights.find(S.HeightImage);
            if (S.Size < 2 || S.Size % 8 != 0 || S.CellSize <= 0 || Found == Heights.end())
            {
                Counters["terrain_surfaces_unread"]++;
                continue;
            }
            G.Heights = &Found->second;
            G.HeightSize = HeightSizes[S.HeightImage];
            if (const int64_t VisImage = Src.Off(At<uint64_t>(Img, S.Pos + Visibility)); VisImage >= 0)
            {
                uint32_t W = 0, H = 0;
                if (!Src.Pixels(VisImage, G.Visible, W, H) || W * 8 != S.Size || H * 4 != S.Size || G.Visible.size() < (size_t)W * H * 4)
                {
                    G.Visible.clear();
                    Counters["terrain_visibility_unread"]++;
                }
            }
            const auto Position = [&](uint32_t Row, uint32_t Col, float P[3]) {
                for (int J = 0; J < 2; J++) P[J] = (J == 0 ? S.OriginX : S.OriginY) + ((((float)Col * S.Along[0][J]) + ((float)Row * S.Along[1][J])) * S.CellSize);
                P[2] = G.Height(P[0], P[1]);
            };

            // drawn: the colour map over the grid, normals from the heights around a point
            Maps::Mesh Mesh;
            Mesh.Name = std::format("terrain_{}", K);
            Maps::Surface Sf;
            Sf.Material = std::format("terrain_{}_{}", Scene.Name, K);
            const uint32_t Step = StepFor(S.Size, Options.MaxDrawnQuads);
            const float D = S.CellSize * (float)Step;
            Walk(G, Step,
                 [&](uint32_t Row, uint32_t Col) {
                     Maps::Vertex V;
                     Position(Row, Col, V.Pos);
                     const float Dx = G.Height(V.Pos[0] + D, V.Pos[1]) - G.Height(V.Pos[0] - D, V.Pos[1]);
                     const float Dy = G.Height(V.Pos[0], V.Pos[1] + D) - G.Height(V.Pos[0], V.Pos[1] - D);
                     const float Nx = -Dx / (2 * D), Ny = -Dy / (2 * D), L = std::sqrt(Nx * Nx + Ny * Ny + 1.0f);
                     V.Normal[0] = Nx / L, V.Normal[1] = Ny / L, V.Normal[2] = 1.0f / L;
                     V.Uv[0] = ((float)Col + 0.5f) / (float)S.Size;
                     V.Uv[1] = ((float)Row + 0.5f) / (float)S.Size;
                     Sf.Vertices.push_back(V);
                     return (int64_t)Sf.Vertices.size() - 1;
                 },
                 // the game's front face is clockwise (Maps::Surface keeps the game's winding)
                 [&](uint32_t A, uint32_t B, uint32_t C) { Sf.Indices.insert(Sf.Indices.end(), { A, C, B }); });
            if (Sf.Indices.empty()) continue;
            Counters["terrain_triangles"] += Sf.Triangles();
            Counters["terrain_surfaces"]++;
            Any = true;
            Maps::Material& Mat = Scene.Materials[Sf.Material];
            Mat.Name = Sf.Material;
            if (const int64_t Color = Src.Off(At<uint64_t>(Img, S.Pos + ColorMap)); Color >= 0)
                if (const std::string Name = Src.ImageName(Color); !Name.empty())
                {
                    Mat.ColorMap = Name;
                    Mat.Textures.push_back({ 0, Name });
                    Scene.Images[Name];
                }
            Ground Laid;
            if (Src.Material && ReadGround(Src, S.Pos, LayerList, Laid) && LayGround(Scene, Laid, Mat, Sf, S.Size, Step, Mesh.Surfaces)) Counters["terrain_surfaces_layered"]++;
            else Mesh.Surfaces.push_back(std::move(Sf)), Counters["terrain_surfaces_without_layers"]++;
            Scene.Objects.push_back(std::move(Mesh));

            // collision: the same grid, coarser, facing up
            auto& Out = Scene.Collision;
            const size_t Before = Out.Triangles.size() / 3;
            Walk(G, StepFor(S.Size, Options.MaxCollisionQuads),
                 [&](uint32_t Row, uint32_t Col) {
                     float P[3];
                     Position(Row, Col, P);
                     Out.Vertices.insert(Out.Vertices.end(), { P[0], P[1], P[2] });
                     return (int64_t)(Out.Vertices.size() / 3) - 1;
                 },
                 [&](uint32_t A, uint32_t B, uint32_t C) { Out.Triangles.insert(Out.Triangles.end(), { A, B, C }); });
            Counters["terrain_collision_triangles"] += Out.Triangles.size() / 3 - Before;
        }
        return Any;
    }
}
