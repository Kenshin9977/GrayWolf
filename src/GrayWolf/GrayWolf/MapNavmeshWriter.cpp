#include "stdafx.h"

#include "MapNavmeshWriter.h"

#include "Games/Common/HavokPackfile.h"
#include "Games/Common/HavokTagfile.h"
#include "MapSceneWriter.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <numeric>
#include <optional>
#include <string>
#include <vector>

namespace Maps
{
namespace
{
    using Havok::Packfile;
    using Havok::Tagfile;

    void Text(std::string& Out, const std::string& S)
    {
        Out += '"';
        for (const unsigned char C : S)
        {
            if (C == '"' || C == '\\') Out += '\\', Out += (char)C;
            else if (C < 0x20) Out += std::format("\\u{:04x}", C);
            else Out += (char)C;
        }
        Out += '"';
    }

    // a number to the thousandth (of an inch for a position), as short as it reads back
    void Number(std::string& Out, double V)
    {
        if (!std::isfinite(V)) V = 0;
        V = std::round(V * 1000) / 1000;
        Out += std::format("{}", V == 0 ? 0.0 : V);
    }

    void Point(std::string& Out, const float P[3])
    {
        Out += '[';
        for (int J = 0; J < 3; J++)
        {
            if (J) Out += ',';
            Number(Out, P[J]);
        }
        Out += ']';
    }

    // Havok's packed keys (hkaiPackedKey): a section in the top 10 bits, an index below; all ones none
    constexpr uint32_t NoKey = 0xffffffffu;
    int64_t KeyIndex(uint32_t Key) { return Key == NoKey ? -1 : (int64_t)(Key & 0x3fffff); }
    int64_t KeySection(uint32_t Key) { return Key == NoKey ? -1 : (int64_t)(Key >> 22); }

    // ---- what the writers read, whichever file it comes from: a tagfile's DATA (its own types say
    // where) or a packfile's contents (the SDK's layout, known here)
    struct Bytes
    {
        const uint8_t* P = nullptr;
        size_t N = 0;
        template <class T>
        T Read(size_t At) const
        {
            T V{};
            if (At + sizeof(T) <= N) std::memcpy(&V, P + At, sizeof(T));
            return V;
        }
    };

    // a scalar member: where in its record, its size and kind
    struct Num
    {
        enum Kinds : uint8_t { Signed, Unsigned, Float, Half };
        int64_t Off = -1;
        uint8_t Size = 4;
        uint8_t Kind = Signed;
        explicit operator bool() const { return Off >= 0; }
    };
    Num Field(int64_t Off, uint8_t Size, uint8_t Kind = Num::Signed)
    {
        Num F;
        F.Off = Off, F.Size = Size, F.Kind = Kind;
        return F;
    }

    double Value(const Bytes& D, size_t At, const Num& F)
    {
        if (!F) return 0;
        At += (size_t)F.Off;
        switch (F.Kind)
        {
        case Num::Half:
        {
            const uint32_t Bits = (uint32_t)D.Read<uint16_t>(At) << 16;
            float V;
            std::memcpy(&V, &Bits, 4);
            return V;
        }
        case Num::Float: return F.Size == 8 ? D.Read<double>(At) : (double)D.Read<float>(At);
        case Num::Unsigned:
            return F.Size == 1 ? D.Read<uint8_t>(At) : F.Size == 2 ? D.Read<uint16_t>(At) : F.Size == 8 ? (double)D.Read<uint64_t>(At) : D.Read<uint32_t>(At);
        default:
            return F.Size == 1 ? D.Read<int8_t>(At) : F.Size == 2 ? D.Read<int16_t>(At) : F.Size == 8 ? (double)D.Read<int64_t>(At) : D.Read<int32_t>(At);
        }
    }

    // a run of records in the bytes
    struct Table
    {
        size_t Offset = 0;
        uint32_t Count = 0, Stride = 0;
        size_t At(uint32_t K) const { return Offset + (size_t)K * Stride; }
    };

    struct MeshView
    {
        Bytes D;
        std::string Sdk;
        Table Faces, Edges, Vertices, FaceData, EdgeData;
        uint32_t FaceStride = 0, EdgeStride = 0, Flags = 0;
        float Box[2][3] = {};
        Num FStart, FCount, FUser, FUserCount, FCluster, EA, EB, EOppEdge, EOppFace, EFlags, ECost;
        std::string StreamingSets;   // the JSON array's contents
    };
    struct GraphView
    {
        Bytes D;
        Table Positions, Nodes, Edges;
        Num First, Count, Target, Cost, Flags;
    };
    struct VolumeView
    {
        Bytes D;
        std::string Sdk;
        Table Cells, Edges;
        float QScale[3] = {}, QOffset[3] = {}, Box[2][3] = {};
        Num Min, Max, Start, Count, Data, Opposite;   // Min, Max: three u16
    };

    // ---- tagfiles (SDK 2017.2, Black Ops 4): members by name
    Num NumOf(const Tagfile& H, uint32_t T, std::string_view Path)
    {
        const auto F = H.FieldOf(T, Path);
        if (!F) return {};
        int64_t Off = F->Offset;
        uint32_t B = H.Body(F->Type);
        // a record wrapping one scalar (hkFlags, hkEnum): its member
        for (int Depth = 0; Depth < 4 && B != 0 && B < H.Types.size() && H.Types[B].Name != "hkHalf16" && (H.Types[B].SubType & 0xf) != 2 &&
                            (H.Types[B].SubType & 0xf) != 4 && (H.Types[B].SubType & 0xf) != 5 && H.Types[B].Members.size() == 1;
             Depth++)
            Off += H.Types[B].Members[0].Offset, B = H.Body(H.Types[B].Members[0].Type);
        if (B == 0 || B >= H.Types.size()) return {};
        const Havok::Type& Y = H.Types[B];
        const uint8_t Kind = Y.Name == "hkHalf16" ? Num::Half : (Y.SubType & 0xf) == 5 ? Num::Float : (Y.SubType & 0x200) ? Num::Signed : Num::Unsigned;
        return Field(Off, (uint8_t)Y.Size, Kind);
    }
    Table TableOf(const Havok::Run& R) { return { R.Offset, R.Count, R.Stride }; }
    // the first single object of a type, 0 when none
    uint32_t ItemOf(const Tagfile& H, const char* Name)
    {
        const uint32_t T = H.TypeNamed(Name);
        for (uint32_t K = 1; T != 0 && K < H.Items.size(); K++)
            if (H.Items[K].Type == T && (H.Items[K].Flags & 0x10)) return K;
        return 0;
    }
    Havok::Run ArrayOf(const Tagfile& H, uint32_t Item, std::string_view Path) { return H.Array(H.Items[Item].Offset, H.Items[Item].Type, Path); }
    void BoxOf(const Tagfile& H, size_t At, uint32_t T, float Box[2][3])
    {
        float B[2][4];
        H.Scalars(At, T, "aabb.min", B[0], 4);
        H.Scalars(At, T, "aabb.max", B[1], 4);
        for (int K = 0; K < 2; K++)
            for (int J = 0; J < 3; J++) Box[K][J] = B[K][J];
    }

    MeshView MeshOf(const Tagfile& H, uint32_t Item)
    {
        MeshView M;
        M.D = { H.Data, H.DataSize };
        M.Sdk = H.Sdk;
        const size_t At = H.Items[Item].Offset;
        const uint32_t T = H.Items[Item].Type;
        const Havok::Run Faces = ArrayOf(H, Item, "faces"), Edges = ArrayOf(H, Item, "edges"), Sets = ArrayOf(H, Item, "streamingSets");
        M.Faces = TableOf(Faces), M.Edges = TableOf(Edges), M.Vertices = TableOf(ArrayOf(H, Item, "vertices"));
        M.FaceData = TableOf(ArrayOf(H, Item, "faceData")), M.EdgeData = TableOf(ArrayOf(H, Item, "edgeData"));
        M.FaceStride = (uint32_t)std::max(0.0, H.Number(At, T, "faceDataStriding"));
        M.EdgeStride = (uint32_t)std::max(0.0, H.Number(At, T, "edgeDataStriding"));
        M.Flags = (uint32_t)H.Number(At, T, "flags");
        BoxOf(H, At, T, M.Box);
        M.FStart = NumOf(H, Faces.Type, "startEdgeIndex"), M.FCount = NumOf(H, Faces.Type, "numEdges");
        M.FUser = NumOf(H, Faces.Type, "startUserEdgeIndex"), M.FUserCount = NumOf(H, Faces.Type, "numUserEdges");
        M.FCluster = NumOf(H, Faces.Type, "clusterIndex");
        M.EA = NumOf(H, Edges.Type, "a"), M.EB = NumOf(H, Edges.Type, "b");
        M.EOppEdge = NumOf(H, Edges.Type, "oppositeEdge"), M.EOppFace = NumOf(H, Edges.Type, "oppositeFace");
        M.EFlags = NumOf(H, Edges.Type, "flags"), M.ECost = NumOf(H, Edges.Type, "userEdgeCost");
        // the streaming sets: how this mesh joins its neighbours (sections) when the level has several
        const auto Set = H.FieldOf(Sets.Type, "streamingSet");
        const Num Side = NumOf(H, Sets.Type, "side");
        for (uint32_t K = 0; K < Sets.Count; K++)
        {
            std::string& Out = M.StreamingSets;
            Out += K ? ",\n{" : "\n{";
            Out += std::format("\"side\":{}", (int64_t)Value(M.D, Sets.At(K), Side));
            const Havok::Run S = Set ? H.Target(Sets.At(K) + Set->Offset) : Havok::Run{};
            if (S.Count)
            {
                Out += std::format(",\"a_section\":{},\"b_section\":{},\"mesh_connections\":[", (uint32_t)H.Number(S.Offset, S.Type, "aSectionUid"),
                                   (uint32_t)H.Number(S.Offset, S.Type, "bSectionUid"));
                const Havok::Run Links = H.Array(S.Offset, S.Type, "meshConnections");
                for (uint32_t L = 0; L < Links.Count; L++)
                    Out += std::format("{}[{},{},{},{}]", L ? "," : "", (int64_t)H.Number(Links.At(L), Links.Type, "aFaceEdgeIndex.faceIndex"),
                                       (int64_t)H.Number(Links.At(L), Links.Type, "aFaceEdgeIndex.edgeIndex"),
                                       (int64_t)H.Number(Links.At(L), Links.Type, "bFaceEdgeIndex.faceIndex"),
                                       (int64_t)H.Number(Links.At(L), Links.Type, "bFaceEdgeIndex.edgeIndex"));
                Out += ']';
            }
            Out += '}';
        }
        return M;
    }

    GraphView GraphOf(const Tagfile& H, uint32_t Item)
    {
        GraphView G;
        G.D = { H.Data, H.DataSize };
        const Havok::Run Nodes = ArrayOf(H, Item, "nodes"), Edges = ArrayOf(H, Item, "edges");
        G.Positions = TableOf(ArrayOf(H, Item, "positions")), G.Nodes = TableOf(Nodes), G.Edges = TableOf(Edges);
        G.First = NumOf(H, Nodes.Type, "startEdgeIndex"), G.Count = NumOf(H, Nodes.Type, "numEdges");
        G.Target = NumOf(H, Edges.Type, "target"), G.Cost = NumOf(H, Edges.Type, "cost"), G.Flags = NumOf(H, Edges.Type, "flags");
        return G;
    }

    VolumeView VolumeOf(const Tagfile& H, uint32_t Item)
    {
        VolumeView V;
        V.D = { H.Data, H.DataSize };
        V.Sdk = H.Sdk;
        const size_t At = H.Items[Item].Offset;
        const uint32_t T = H.Items[Item].Type;
        float Q[4];
        H.Scalars(At, T, "quantizationScale", Q, 4);
        std::copy(Q, Q + 3, V.QScale);
        H.Scalars(At, T, "quantizationOffset", Q, 4);
        std::copy(Q, Q + 3, V.QOffset);
        BoxOf(H, At, T, V.Box);
        const Havok::Run Cells = ArrayOf(H, Item, "cells"), Edges = ArrayOf(H, Item, "edges");
        V.Cells = TableOf(Cells), V.Edges = TableOf(Edges);
        const auto Min = H.FieldOf(Cells.Type, "min"), Max = H.FieldOf(Cells.Type, "max");
        if (Min) V.Min = Field(Min->Offset, 2, Num::Unsigned);
        if (Max) V.Max = Field(Max->Offset, 2, Num::Unsigned);
        V.Start = NumOf(H, Cells.Type, "startEdgeIndex"), V.Count = NumOf(H, Cells.Type, "numEdges"), V.Data = NumOf(H, Cells.Type, "data");
        V.Opposite = NumOf(H, Edges.Type, "oppositeCell");
        return V;
    }

    // ---- packfiles (hk_2014.2, Black Ops III): the SDK's 64-bit layouts, the same records as 2017's
    // (hkaiNavMesh::Face 16 bytes, ::Edge 20, hkaiNavVolume::Cell 24...) behind a smaller object
    // header (hkReferencedObject 0x10, no property bag)
    Table PackTable(const Packfile& P, int64_t At, uint32_t Stride)
    {
        const auto [Data, Count] = P.Array(At);
        if (Data < 0 || !P.Has(Data, (int64_t)Count * Stride)) return {};
        return { (size_t)Data, (uint32_t)Count, Stride };
    }
    void PackFloats(const Packfile& P, int64_t At, float* Out, int N)
    {
        for (int K = 0; K < N; K++) Out[K] = P.At<float>(At + K * 4);
    }

    // hkaiNavMesh: faces 0x10, edges 0x20, vertices 0x30, streaming sets 0x40, face data 0x50,
    // edge data 0x60, their strides 0x70/0x74, flags 0x78, aabb 0x80
    MeshView MeshOf(const Packfile& P, int64_t O, std::map<std::string, size_t>& Counters)
    {
        MeshView M;
        M.D = { P.Contents(), P.ContentsSize() };
        M.Sdk = P.Sdk();
        M.Faces = PackTable(P, O + 0x10, 16), M.Edges = PackTable(P, O + 0x20, 20), M.Vertices = PackTable(P, O + 0x30, 16);
        M.FaceData = PackTable(P, O + 0x50, 4), M.EdgeData = PackTable(P, O + 0x60, 4);
        M.FaceStride = (uint32_t)std::max(0, P.At<int32_t>(O + 0x70)), M.EdgeStride = (uint32_t)std::max(0, P.At<int32_t>(O + 0x74));
        M.Flags = P.At<uint8_t>(O + 0x78);
        PackFloats(P, O + 0x80, M.Box[0], 3);
        PackFloats(P, O + 0x90, M.Box[1], 3);
        M.FStart = Field(0, 4), M.FUser = Field(4, 4), M.FCount = Field(8, 2), M.FUserCount = Field(10, 2), M.FCluster = Field(12, 2);
        M.EA = Field(0, 4), M.EB = Field(4, 4), M.EOppEdge = Field(8, 4, Num::Unsigned), M.EOppFace = Field(12, 4, Num::Unsigned);
        M.EFlags = Field(16, 1, Num::Unsigned), M.ECost = Field(18, 2, Num::Half);
        if (P.Array(O + 0x40).second > 0) Counters["map_navmesh_streaming_sets_unread"] += P.Array(O + 0x40).second;
        return M;
    }

    // hkaiDirectedGraphExplicitCost: positions 0x10, nodes 0x20 {start, count}, edges 0x30 {half cost, u16 flags, target}
    GraphView GraphOf(const Packfile& P, int64_t O)
    {
        GraphView G;
        G.D = { P.Contents(), P.ContentsSize() };
        G.Positions = PackTable(P, O + 0x10, 16), G.Nodes = PackTable(P, O + 0x20, 8), G.Edges = PackTable(P, O + 0x30, 8);
        G.First = Field(0, 4), G.Count = Field(4, 4);
        G.Cost = Field(0, 2, Num::Half), G.Flags = Field(2, 2, Num::Unsigned), G.Target = Field(4, 4, Num::Unsigned);
        return G;
    }

    // hkaiNavVolume: cells 0x10 {u16 min[3], u16 edge count, u16 max[3], start 16, data 20}, edges
    // 0x20 (opposite cell at 4), aabb 0x60, quantization scale 0x80 and offset 0x90
    VolumeView VolumeOf(const Packfile& P, int64_t O)
    {
        VolumeView V;
        V.D = { P.Contents(), P.ContentsSize() };
        V.Sdk = P.Sdk();
        V.Cells = PackTable(P, O + 0x10, 24), V.Edges = PackTable(P, O + 0x20, 8);
        PackFloats(P, O + 0x60, V.Box[0], 3);
        PackFloats(P, O + 0x70, V.Box[1], 3);
        PackFloats(P, O + 0x80, V.QScale, 3);
        PackFloats(P, O + 0x90, V.QOffset, 3);
        V.Min = Field(0, 2, Num::Unsigned), V.Count = Field(6, 2, Num::Unsigned), V.Max = Field(8, 2, Num::Unsigned);
        V.Start = Field(16, 4), V.Data = Field(20, 4), V.Opposite = Field(4, 4, Num::Unsigned);
        return V;
    }

    // hkaiUserEdgePairArray (Black Ops III: the traversals, added to the mesh when the game loads
    // it): pairs at 0x10, 80 bytes each: the four points' x, y, z (16 bytes each: the edge on face
    // A, then the one on face B), face A 56, face B 60, their data 64/68, the cost 72, the direction 76
    std::string UserEdgePairs(const Packfile& P, int64_t O, float Scale, std::map<std::string, size_t>& Counters)
    {
        const Table T = PackTable(P, O + 0x10, 80);
        std::string Out;
        for (uint32_t K = 0; K < T.Count; K++)
        {
            const int64_t R = (int64_t)T.At(K);
            float Pts[4][3];
            for (int I = 0; I < 4; I++)
                for (int J = 0; J < 3; J++) Pts[I][J] = P.At<float>(R + J * 16 + I * 4) * Scale;
            Out += K ? ",\n{\"a\":[" : "\n{\"a\":[";
            Point(Out, Pts[0]);
            Out += ',';
            Point(Out, Pts[1]);
            Out += "],\"b\":[";
            Point(Out, Pts[2]);
            Out += ',';
            Point(Out, Pts[3]);
            Out += std::format("],\"face_a\":{},\"face_b\":{},\"data\":[{},{}],\"cost\":", P.At<int32_t>(R + 56), P.At<int32_t>(R + 60),
                               P.At<int32_t>(R + 64), P.At<int32_t>(R + 68));
            Number(Out, P.At<float>(R + 72) * Scale);
            Out += std::format(",\"direction\":{}}}", P.At<int32_t>(R + 76));
        }
        Counters["map_navmesh_user_edge_pairs"] += T.Count;
        return Out;
    }

    // ---- the JSON, from the views
    void Box(std::string& Out, const float B[2][3], float Scale)
    {
        float Min[3], Max[3];
        for (int J = 0; J < 3; J++) Min[J] = B[0][J] * Scale, Max[J] = B[1][J] * Scale;
        Out += ",\n\"aabb\":[";
        Point(Out, Min);
        Out += ',';
        Point(Out, Max);
        Out += ']';
    }

    // hkaiNavMeshGenerationUtilsSettings (tagfiles): the sizes the mesh was built for, in world units
    void WriteSettings(std::string& Out, const Tagfile& H, uint32_t Item, float Scale)
    {
        const size_t At = H.Items[Item].Offset;
        const uint32_t T = H.Items[Item].Type;
        Out += ",\n\"settings\":{\"character_height\":";
        Number(Out, H.Number(At, T, "characterHeight") * Scale);
        Out += ",\"max_step_height\":";
        Number(Out, H.Number(At, T, "edgeMatchingParams.maxStepHeight") * Scale);
        Out += ",\"max_walkable_slope_deg\":";
        Number(Out, H.Number(At, T, "maxWalkableSlope") * 57.29577951308232);
        Out += ",\"min_character_width\":";
        Number(Out, H.Number(At, T, "minCharacterWidth") * Scale);
        Out += ",\"max_character_width\":";
        Number(Out, H.Number(At, T, "maxCharacterWidth") * Scale);
        Out += '}';
    }

    // the clusters the faces name (Face::clusterIndex), each a position, and the edges between
    // them [from, to, cost (a length), flags]
    void WriteGraph(std::string& Out, const GraphView& G, float Scale, std::map<std::string, size_t>& Counters)
    {
        Out += ",\n\"clusters\":{\"positions\":[";
        for (uint32_t K = 0; K < G.Positions.Count; K++)
        {
            float P[3];
            for (int J = 0; J < 3; J++) P[J] = G.D.Read<float>(G.Positions.At(K) + J * 4) * Scale;
            if (K) Out += ',';
            Point(Out, P);
        }
        Out += "],\n\"edges\":[";
        size_t Written = 0;
        for (uint32_t K = 0; G.First && G.Count && G.Target && K < G.Nodes.Count; K++)
        {
            const int64_t E0 = (int64_t)Value(G.D, G.Nodes.At(K), G.First), En = (int64_t)Value(G.D, G.Nodes.At(K), G.Count);
            for (int64_t E = E0; E >= 0 && E < E0 + En && E < (int64_t)G.Edges.Count; E++)
            {
                const size_t R = G.Edges.At((uint32_t)E);
                Out += Written++ ? "," : "";
                Out += std::format("[{},{},", K, KeyIndex((uint32_t)Value(G.D, R, G.Target)));
                Number(Out, Value(G.D, R, G.Cost) * Scale);
                Out += std::format(",{}]", (uint32_t)Value(G.D, R, G.Flags));
            }
        }
        Out += "]}";
        Counters["map_navmesh_clusters"] += G.Positions.Count;
    }

    // vertices, faces (their polygons, neighbours, island and data), every edge
    bool WriteMesh(std::string& Out, const MeshView& M, float Scale, std::map<std::string, size_t>& Counters)
    {
        const Bytes& D = M.D;
        if (!M.FStart || !M.FCount || !M.EA || !M.EB || !M.EOppFace || !M.EOppEdge || M.Vertices.Stride < 12) return false;
        Box(Out, M.Box, Scale);
        Out += std::format(",\"flags\":{},\"face_data_stride\":{},\"edge_data_stride\":{}", M.Flags, M.FaceStride, M.EdgeStride);

        Out += ",\n\"vertices\":[";
        for (uint32_t K = 0; K < M.Vertices.Count; K++)
        {
            float P[3];
            for (int J = 0; J < 3; J++) P[J] = D.Read<float>(M.Vertices.At(K) + J * 4) * Scale;
            Out += K ? (K % 8 ? "," : ",\n") : "";
            Point(Out, P);
        }
        Out += ']';

        // each edge's face (the faces' runs of edges, ordinary then user), and the islands: the
        // faces joined by ordinary shared edges (a user edge, a traversal, joins none)
        const uint32_t FaceCount = M.Faces.Count, EdgeCount = M.Edges.Count;
        const auto EdgeRange = [&](uint32_t F, const Num& Start, const Num& Count) {
            const int64_t E0 = (int64_t)Value(D, M.Faces.At(F), Start), En = Count ? (int64_t)Value(D, M.Faces.At(F), Count) : 0;
            const int64_t From = std::clamp<int64_t>(E0, 0, EdgeCount);
            return std::pair<int64_t, int64_t>{ From, std::clamp<int64_t>(E0 + En, From, EdgeCount) };
        };
        const auto OppFace = [&](int64_t E) { return (uint32_t)Value(D, M.Edges.At((uint32_t)E), M.EOppFace); };
        std::vector<int64_t> Owner(EdgeCount, -1);
        std::vector<uint32_t> Parent(FaceCount);
        std::iota(Parent.begin(), Parent.end(), 0u);
        const auto Root = [&](uint32_t F) {
            while (Parent[F] != F) F = Parent[F] = Parent[Parent[F]];
            return F;
        };
        for (uint32_t F = 0; F < FaceCount; F++)
        {
            if (M.FUser && M.FUserCount)
            {
                const auto [U0, U1] = EdgeRange(F, M.FUser, M.FUserCount);
                for (int64_t E = U0; E < U1; E++) Owner[(size_t)E] = F;
            }
            const auto [E0, E1] = EdgeRange(F, M.FStart, M.FCount);
            for (int64_t E = E0; E < E1; E++)
            {
                Owner[(size_t)E] = F;
                const uint32_t Key = OppFace(E);
                const int64_t Other = KeyIndex(Key);
                if (Other >= 0 && Other < FaceCount && KeySection(Key) == 0) Parent[Root(F)] = Root((uint32_t)Other);
            }
        }
        std::vector<int64_t> IslandOf(FaceCount, -1);
        std::vector<size_t> IslandFaces;
        for (uint32_t F = 0; F < FaceCount; F++)
        {
            const uint32_t R = Root(F);
            if (IslandOf[R] < 0) IslandOf[R] = (int64_t)IslandFaces.size(), IslandFaces.push_back(0);
            IslandFaces[(size_t)IslandOf[R]]++;
        }

        Out += ",\n\"faces\":[";
        for (uint32_t F = 0; F < FaceCount; F++)
        {
            Out += F ? ",\n{\"v\":[" : "\n{\"v\":[";
            const auto [E0, E1] = EdgeRange(F, M.FStart, M.FCount);
            std::string Neighbours;
            for (int64_t E = E0; E < E1; E++)
            {
                const uint32_t Key = OppFace(E);
                Out += std::format("{}{}", E > E0 ? "," : "", (int64_t)Value(D, M.Edges.At((uint32_t)E), M.EA));
                // another section's face: -2 (the edge's own row says which)
                Neighbours += std::format("{}{}", E > E0 ? "," : "", KeySection(Key) == 0 || Key == NoKey ? KeyIndex(Key) : -2);
            }
            Out += "],\"n\":[" + Neighbours + std::format("],\"e\":{},\"island\":{}", E0, IslandOf[Root(F)]);
            if (M.FCluster) Out += std::format(",\"cluster\":{}", (int64_t)Value(D, M.Faces.At(F), M.FCluster));
            if (M.FaceStride && (uint64_t)(F + 1) * M.FaceStride <= M.FaceData.Count)
            {
                Out += ",\"data\":[";
                for (uint32_t J = 0; J < M.FaceStride; J++) Out += std::format("{}{}", J ? "," : "", D.Read<int32_t>(M.FaceData.At(F * M.FaceStride + J)));
                Out += ']';
            }
            if (M.FUser && M.FUserCount)
                if (const auto [U0, U1] = EdgeRange(F, M.FUser, M.FUserCount); U1 > U0)
                {
                    Out += ",\"user_edges\":[";
                    for (int64_t E = U0; E < U1; E++) Out += std::format("{}{}", E > U0 ? "," : "", E);
                    Out += ']';
                }
            Out += '}';
        }

        Out += "],\n\"islands\":[";
        for (size_t K = 0; K < IslandFaces.size(); K++) Out += std::format("{}{}", K ? "," : "", IslandFaces[K]);
        Out += "],\n\"edges\":{\"fields\":[\"a\",\"b\",\"face\",\"opposite_edge\",\"opposite_face\",\"opposite_section\",\"flags\",\"cost\",\"data\"],\"rows\":[";
        size_t UserEdges = 0;
        for (uint32_t E = 0; E < EdgeCount; E++)
        {
            const size_t R = M.Edges.At(E);
            const uint32_t Opp = OppFace(E), OppEdge = (uint32_t)Value(D, R, M.EOppEdge);
            const uint32_t Flags = (uint32_t)Value(D, R, M.EFlags);
            if (Flags & 0x10) UserEdges++;
            Out += E ? (E % 4 ? "," : ",\n") : "\n";
            Out += std::format("[{},{},{},{},{},{},{},", (int64_t)Value(D, R, M.EA), (int64_t)Value(D, R, M.EB), Owner[E], KeyIndex(OppEdge),
                               KeyIndex(Opp), KeySection(Opp), Flags);
            Number(Out, Value(D, R, M.ECost) * Scale);   // a length
            Out += ",[";
            for (uint32_t J = 0; M.EdgeStride && J < M.EdgeStride && (uint64_t)(E + 1) * M.EdgeStride <= M.EdgeData.Count; J++)
                Out += std::format("{}{}", J ? "," : "", D.Read<int32_t>(M.EdgeData.At(E * M.EdgeStride + J)));
            Out += "]]";
        }
        Out += "]},\n\"streaming_sets\":[" + M.StreamingSets + "]";
        Counters["map_navmesh_faces"] += FaceCount;
        Counters["map_navmesh_edges"] += EdgeCount;
        Counters["map_navmesh_user_edges"] += UserEdges;
        Counters["map_navmesh_islands"] += IslandFaces.size();
        return true;
    }

    // a nav volume's cells (boxes of its quantized grid) and their neighbours
    void WriteVolume(std::string& Out, const VolumeView& V, float Scale, std::map<std::string, size_t>& Counters)
    {
        Box(Out, V.Box, Scale);
        Out += ",\n\"cells\":[";
        for (uint32_t K = 0; K < V.Cells.Count; K++)
        {
            const size_t C = V.Cells.At(K);
            float Min[3], Max[3];
            for (int J = 0; J < 3; J++)
            {
                Min[J] = (float)((V.QOffset[J] + V.D.Read<uint16_t>(C + (size_t)V.Min.Off + J * 2) * V.QScale[J]) * Scale);
                Max[J] = (float)((V.QOffset[J] + V.D.Read<uint16_t>(C + (size_t)V.Max.Off + J * 2) * V.QScale[J]) * Scale);
            }
            Out += K ? ",\n{\"min\":" : "\n{\"min\":";
            Point(Out, Min);
            Out += ",\"max\":";
            Point(Out, Max);
            Out += ",\"n\":[";
            const int64_t E0 = V.Start ? (int64_t)Value(V.D, C, V.Start) : -1, En = (int64_t)Value(V.D, C, V.Count);
            for (int64_t E = E0; V.Opposite && E >= 0 && E < E0 + En && E < (int64_t)V.Edges.Count; E++)
                Out += std::format("{}{}", E > E0 ? "," : "", KeyIndex((uint32_t)Value(V.D, V.Edges.At((uint32_t)E), V.Opposite)));
            Out += std::format("],\"data\":{}}}", (int64_t)Value(V.D, C, V.Data));
        }
        Out += ']';
        Counters["map_navmesh_volume_cells"] += V.Cells.Count;
    }

    std::string Header(const NavBuffer& B, const std::string& Sdk)
    {
        std::string Out = "\n{\"asset\":";
        Text(Out, B.Asset);
        Out += std::format(",\"instance\":{},\"buffer\":{}", B.Instance, B.Field);
        if (!Sdk.empty())
        {
            Out += ",\"havok_sdk\":";
            Text(Out, Sdk);
        }
        return Out;
    }

    class NavmeshSceneWriter final : public ISceneWriter
    {
    public:
        const char* Extension() const override { return "_navmesh.json"; }
        bool Write(const MapScene& Scene, const std::string& Path, const Materials::IAdapter&, SceneWriteResult& Result,
                   std::string& Error, const WriteProgress&) const override
        {
            // a level whose game keeps no navigation (or whose reader does not read it): not a failure
            if (Scene.Navigation.empty())
            {
                Result.Counters = { { "map_navmesh_empty", 1 } };
                return true;
            }
            std::map<std::string, size_t> Counters;
            if (!WriteNavmeshJson(Scene, Path, Counters, Error))
            {
                Error = "navmesh json: " + Error;
                return false;
            }
            Result.Counters.assign(Counters.begin(), Counters.end());
            return true;
        }
    };
}

bool WriteNavmeshJson(const MapScene& Scene, const std::string& Path, std::map<std::string, size_t>& Counters, std::string& Error)
{
    const float Scale = Scene.NavigationScale;
    std::string Meshes, Volumes, Others;
    // the buffers of one asset go together: its mesh with its settings, cluster graph, traversals and points
    std::map<std::pair<std::string, uint32_t>, std::vector<const NavBuffer*>> ByAsset;
    for (const NavBuffer& B : Scene.Navigation) ByAsset[{ B.Asset, B.Instance }].push_back(&B);
    for (const auto& [Key, Buffers] : ByAsset)
    {
        std::string Settings, Graph, Points, Strings, Pairs;
        std::vector<std::string> Mine;
        const auto AddMesh = [&](const NavBuffer& B, const MeshView& M) {
            std::string Out = Header(B, M.Sdk);
            if (WriteMesh(Out, M, Scale, Counters)) Mine.push_back(std::move(Out));
            else Counters["map_navmesh_buffers_unread"]++;
        };
        const auto AddVolume = [&](const NavBuffer& B, const VolumeView& V) {
            std::string Out = Header(B, V.Sdk);
            WriteVolume(Out, V, Scale, Counters);
            Volumes += (Volumes.empty() ? "" : ",") + Out + '}';
        };
        const auto AddString = [&](const std::string& S) {
            Strings += Strings.empty() ? "" : ",";
            Text(Strings, S);
        };
        for (const NavBuffer* B : Buffers)
        {
            if (B->Points)
            {
                Points += std::format("{}{{\"buffer\":{},\"points\":[", Points.empty() ? "" : ",", B->Field);
                for (size_t K = 0; K < B->Bytes.size() / 12; K++)
                {
                    float P[3];
                    std::memcpy(P, B->Bytes.data() + K * 12, 12);
                    Points += K ? (K % 8 ? "," : ",\n") : "\n";
                    Point(Points, P);
                }
                Points += "]}";
                Counters["map_navmesh_points"] += B->Bytes.size() / 12;
                continue;
            }
            // a tagfile that describes itself (Black Ops 4)
            Tagfile H;
            if (H.Open(B->Bytes.data(), B->Bytes.size()) && !H.Types.empty() && !H.Items.empty())
            {
                if (const uint32_t I = ItemOf(H, "hkaiNavMesh")) AddMesh(*B, MeshOf(H, I));
                else if (const uint32_t V = ItemOf(H, "hkaiNavVolume")) AddVolume(*B, VolumeOf(H, V));
                else if (const uint32_t S = ItemOf(H, "hkaiNavMeshGenerationUtilsSettings")) WriteSettings(Settings, H, S, Scale);
                else if (const uint32_t G = ItemOf(H, "hkaiDirectedGraphExplicitCost")) WriteGraph(Graph, GraphOf(H, G), Scale, Counters);
                else if (ItemOf(H, "hkStringObject"))
                {
                    // its text: the item of chars
                    for (uint32_t K = 1; K < H.Items.size(); K++)
                        if (H.Items[K].Type != 0 && H.Types[H.Items[K].Type].Name == "char")
                        {
                            AddString(H.Text(K));
                            break;
                        }
                }
                else
                    Counters["map_navmesh_buffers_other"]++;   // (a nav volume's generation settings)
                continue;
            }
            // a packfile (Black Ops III, hk_2014.2)
            Packfile P;
            if (P.Open(B->Bytes.data(), B->Bytes.size()) && P.Sdk().rfind("hk_2014", 0) == 0)
            {
                if (const int64_t O = P.ObjectOf("hkaiNavMesh"); O >= 0) AddMesh(*B, MeshOf(P, O, Counters));
                else if (const int64_t V = P.ObjectOf("hkaiNavVolume"); V >= 0) AddVolume(*B, VolumeOf(P, V));
                else if (const int64_t G = P.ObjectOf("hkaiDirectedGraphExplicitCost"); G >= 0) WriteGraph(Graph, GraphOf(P, G), Scale, Counters);
                else if (const int64_t U = P.ObjectOf("hkaiUserEdgePairArray"); U >= 0) Pairs += UserEdgePairs(P, U, Scale, Counters);
                else if (const int64_t S = P.ObjectOf("hkStringObject"); S >= 0) AddString(P.String(P.Ptr(S + 0x10)));
                else
                    Counters["map_navmesh_buffers_other"]++;   // (generation settings, clearance cache)
                continue;
            }
            Counters["map_navmesh_buffers_unread"]++;
        }
        // the asset's settings, graph, traversals, points and strings go with its (first) mesh
        std::string Extra = Settings + Graph;
        if (!Pairs.empty()) Extra += ",\n\"user_edge_pairs\":[" + Pairs + "]";
        Extra += ",\n\"points\":[" + Points + "],\n\"strings\":[" + Strings + "]";
        for (size_t K = 0; K < Mine.size(); K++) Meshes += (Meshes.empty() ? "" : ",") + Mine[K] + (K == 0 ? Extra : std::string()) + '}';
        if (Mine.empty() && (!Points.empty() || !Strings.empty() || !Settings.empty() || !Graph.empty() || !Pairs.empty()))
        {
            std::string O = "\n{\"asset\":";
            Text(O, Key.first);
            Others += (Others.empty() ? "" : ",") + O + std::format(",\"instance\":{}", Key.second) + Extra + '}';
        }
    }

    // nothing this reader knows: no file
    if (Meshes.empty() && Volumes.empty() && Others.empty())
    {
        Counters["map_navmesh_unread"]++;
        return true;
    }
    std::string Out = "{\"format\":\"graywolf-navmesh\",\"version\":1,\n\"map\":";
    Text(Out, Scene.Name);
    Out += std::format(",\"units_per_havok_unit\":{}", Scale);
    Out += ",\n\"meshes\":[" + Meshes + "],\n\"volumes\":[" + Volumes + "],\n\"other\":[" + Others + "]}\n";
    std::ofstream F(Path, std::ios::binary);
    if (!F) return Error = "cannot write " + Path, false;
    F.write(Out.data(), (std::streamsize)Out.size());
    if (!F) return Error = "cannot write " + Path, false;
    Counters["map_navmesh_maps"]++;
    return true;
}

const ISceneWriter& NavmeshWriter()
{
    static const NavmeshSceneWriter W;
    return W;
}
}
