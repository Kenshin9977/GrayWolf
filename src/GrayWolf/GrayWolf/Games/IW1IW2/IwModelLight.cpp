#include "stdafx.h"

#include "IwModelLight.h"

#include "ExportNaming.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <unordered_map>

namespace IW12
{
namespace
{
    // both games light on display values; Blender's light is linear
    float Linear(float V) { return std::pow((std::max)(0.0f, V), 2.2f); }

    // Call of Duty 2's light grid as its renderer reads it (gfx_d3d_mp_x86_s.dll): the cells' corners
    // 32 x 32 x 64 units apart from -131072 (0x10036850), each with eight colours a direction
    // (0x100365b0), blended by the eight corners round the point.
    class Grid final : public Maps::BakedLight
    {
    public:
        Grid(const BspFile& Bsp, const float Dir[3], const float Color[3]) : Corners(Bsp.GridPoints), Colors(Bsp.GridColors)
        {
            std::copy(Dir, Dir + 3, SunDir);
            std::copy(Color, Color + 3, Sun);
        }

        bool Load(std::string& Why) override
        {
            Points.clear();
            for (const auto& C : Corners)
            {
                if (((size_t)C.Colors + 1) * 24 > Colors.size()) continue;
                // the key's bits: x and y without their low two, z / 4; those two by two in Low (0x10036460)
                const int X = (int)(C.Key >> 21 << 2 | C.Low >> 6), Y = (int)((C.Key >> 10 & 0x7ff) << 2 | (C.Low >> 4 & 3)),
                          Z = (int)((C.Key & 0x3ff) << 2 | (C.Low >> 2 & 3));
                Points[Key(X, Y, Z)] = { C.Colors, C.Walls, (C.Low & 1) != 0 };
            }
            Counters["map_light_grid_points"] = Points.size();
            std::array<double, 3> Total{};
            for (size_t I = 0; I < Colors.size(); I++) Total[I / 8 % 3] += Colors[I];
            for (size_t K = 0; K < 3 && !Colors.empty(); K++) Mean[K] = (float)(Total[K] * 3 / (double)Colors.size() / 255);
            if (Points.empty()) Why = "no light grid";
            return !Points.empty();
        }

        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override
        {
            constexpr float Step[3] = { 32, 32, 64 };
            float G[3];
            int B[3];
            for (int A = 0; A < 3; A++) G[A] = (P[A] + 131072.0f) / Step[A], B[A] = (int)std::floor(G[A]);
            // The game leaves out a corner a wall hides from the point: it traces to those the grid
            // marks. No trace here: the marked ones only count when no other is there, a choice.
            Sum Open, All;
            for (int C = 0; C < 8; C++)
            {
                const int I[3] = { B[0] + (C & 1), B[1] + (C >> 1 & 1), B[2] + (C >> 2 & 1) };
                const auto It = Points.find(Key(I[0], I[1], I[2]));
                if (It == Points.end()) continue;
                float W = 1;
                for (int A = 0; A < 3; A++) W *= 1 - std::fabs(G[A] - (float)I[A]);
                Add(All, It->second, W, N);
                if (!(It->second.Walls >> C & 1)) Add(Open, It->second, W, N);
            }
            const Sum* S = Open.Weight > 1e-3f ? &Open : &All;
            Sum Near;
            if (S->Weight <= 1e-3f)   // past the grid: the nearest within a few corners (the game: the next of its list)
            {
                float Best = 1e9f;
                const Point* At = nullptr;
                for (int Z = -4; Z <= 5; Z++)
                    for (int Y = -4; Y <= 5; Y++)
                        for (int X = -4; X <= 5; X++)
                        {
                            const auto It = Points.find(Key(B[0] + X, B[1] + Y, B[2] + Z));
                            if (It == Points.end()) continue;
                            const float D[3] = { (float)(B[0] + X) - G[0], (float)(B[1] + Y) - G[1], 2 * ((float)(B[2] + Z) - G[2]) };
                            const float L = D[0] * D[0] + D[1] * D[1] + D[2] * D[2];
                            if (L < Best) Best = L, At = &It->second;
                        }
                // the models round the level, past any corner: in the sun, with the grid's mean light
                if (At) Add(Near, *At, 1, N);
                else Near = { { Mean[0], Mean[1], Mean[2] }, 1, 1 };
                S = &Near;
            }
            const float Facing = (std::max)(0.0f, N[0] * SunDir[0] + N[1] * SunDir[1] + N[2] * SunDir[2]);
            // lib/lightprobe_sm.hlsl: the probe's light plus the sun's by its visibility
            for (int K = 0; K < 3; K++) Rgb[K] = Linear((S->Rgb[K] + S->Sun * Facing * Sun[K]) / S->Weight);
        }

        bool ModelsOnly() const override { return true; }

        std::string Describe() const override
        {
            return R"j({"source":"Call of Duty 2 light grid (eight colours a point, trilinear, and the sun where a point sees it)",)j"
                   R"j("models_only":true,"whole":true,"instance_extra":"baked_light_cube","linear":true,"points":)j" +
                   std::to_string(Points.size()) + "}";
        }

        size_t WriteRaw(const std::string&, std::map<std::string, size_t>&) const override { return 0; }

    private:
        struct Point
        {
            uint16_t Colors;
            uint8_t Walls;
            bool Sunlit;
        };
        struct Sum
        {
            float Rgb[3] = { 0, 0, 0 };
            float Sun = 0, Weight = 0;
        };

        static uint64_t Key(int X, int Y, int Z) { return (uint64_t)(uint32_t)X << 40 | (uint64_t)((uint32_t)Y & 0xfffff) << 20 | ((uint32_t)Z & 0xfffff); }

        // a point's light toward N, the renderer's $lightgridweights (0x100104c0): N along the axes of
        // a cube stood on a corner, over the longest, each side by a smooth step
        void Add(Sum& To, const Point& From, float W, const float N[3]) const
        {
            float A[3] = { 0.816497f * N[0] + 0.57735f * N[2], -0.408248f * N[0] + 0.707107f * N[1] + 0.57735f * N[2],
                           -0.408248f * N[0] - 0.707107f * N[1] + 0.57735f * N[2] };
            const float Long = (std::max)({ std::fabs(A[0]), std::fabs(A[1]), std::fabs(A[2]), 1e-6f });
            for (float& X : A)
            {
                const float T = (X / Long + 1) / 2;
                X = T * T * (3 - 2 * T);
            }
            const uint8_t* C = &Colors[(size_t)From.Colors * 24];
            for (int I = 0; I < 8; I++)
            {
                const float Side = (I & 1 ? A[0] : 1 - A[0]) * (I & 2 ? A[1] : 1 - A[1]) * (I & 4 ? A[2] : 1 - A[2]);
                for (int K = 0; K < 3; K++) To.Rgb[K] += W * Side * (float)C[K * 8 + I] / 255.0f;
            }
            To.Weight += W;
            if (From.Sunlit) To.Sun += W;
        }

        std::vector<BspFile::GridPoint> Corners;
        std::vector<uint8_t> Colors;
        std::unordered_map<uint64_t, Point> Points;
        std::array<float, 3> Mean{};
        float SunDir[3], Sun[3];
    };

    float Dot(const float A[3], const float B[3]) { return A[0] * B[0] + A[1] * B[1] + A[2] * B[2]; }

    // the world's drawn triangles but the sky's and the tools', as what stops light
    class Walls
    {
    public:
        explicit Walls(const BspFile& Bsp)
        {
            for (const auto& S : Bsp.Soups)
            {
                const std::string Name = ExportNaming::Lower(Bsp.Materials[S.Material].Name);
                if (Name.find("sky") != std::string::npos || Name.find("common/") != std::string::npos) continue;
                for (uint32_t I = 0; I + 2 < S.IndexCount; I += 3)
                {
                    Triangle T;
                    for (int K = 0; K < 3; K++)
                        std::copy_n(Bsp.Vertices[S.FirstVertex + Bsp.Indices[S.FirstIndex + I + K]].Pos, 3, T.P[K]);
                    Triangles.push_back(T);
                }
            }
            if (!Triangles.empty()) Build(0, Triangles.size());
        }

        // whether a triangle crosses the segment from A to A + D
        bool Hit(const float A[3], const float D[3]) const
        {
            size_t Stack[64], Top = 0;
            if (!Nodes.empty()) Stack[Top++] = 0;
            while (Top)
            {
                const Node& N = Nodes[Stack[--Top]];
                float Near = 0, Far = 1;
                for (int K = 0; K < 3 && Near <= Far; K++)
                {
                    if (std::fabs(D[K]) < 1e-9f)
                    {
                        if (A[K] < N.Low[K] || A[K] > N.High[K]) Far = -1;
                        continue;
                    }
                    const float X = (N.Low[K] - A[K]) / D[K], Y = (N.High[K] - A[K]) / D[K];
                    Near = (std::max)(Near, (std::min)(X, Y)), Far = (std::min)(Far, (std::max)(X, Y));
                }
                if (Near > Far) continue;
                if (N.Right)
                {
                    Stack[Top++] = (size_t)(&N - Nodes.data()) + 1;
                    Stack[Top++] = N.Right;
                    continue;
                }
                for (size_t I = N.First; I < N.First + N.Count; I++)
                    if (Crosses(Triangles[I], A, D)) return true;
            }
            return false;
        }

    private:
        struct Triangle
        {
            float P[3][3];
        };
        // its left child follows it; a leaf has no Right
        struct Node
        {
            float Low[3], High[3];
            size_t Right = 0, First = 0, Count = 0;
        };

        // halves by the middle triangle of the longest side: the depth stays near log2 of their number
        size_t Build(size_t First, size_t Count)
        {
            const size_t Me = Nodes.size();
            Node N;
            std::fill_n(N.Low, 3, 1e30f), std::fill_n(N.High, 3, -1e30f);
            for (size_t I = First; I < First + Count; I++)
                for (const auto& V : Triangles[I].P)
                    for (int K = 0; K < 3; K++) N.Low[K] = (std::min)(N.Low[K], V[K]), N.High[K] = (std::max)(N.High[K], V[K]);
            N.First = First, N.Count = Count;
            Nodes.push_back(N);
            if (Count <= 8) return Me;
            int Side = 0;
            for (int K = 1; K < 3; K++)
                if (N.High[K] - N.Low[K] > N.High[Side] - N.Low[Side]) Side = K;
            const auto Begin = Triangles.begin() + (ptrdiff_t)First;
            std::nth_element(Begin, Begin + (ptrdiff_t)(Count / 2), Begin + (ptrdiff_t)Count, [Side](const Triangle& A, const Triangle& B) {
                return A.P[0][Side] + A.P[1][Side] + A.P[2][Side] < B.P[0][Side] + B.P[1][Side] + B.P[2][Side];
            });
            Build(First, Count / 2);
            const size_t Right = Build(First + Count / 2, Count - Count / 2);
            Nodes[Me].Right = Right;
            return Me;
        }

        static bool Crosses(const Triangle& T, const float A[3], const float D[3])
        {
            float E[3], F[3], S[3];
            for (int K = 0; K < 3; K++) E[K] = T.P[1][K] - T.P[0][K], F[K] = T.P[2][K] - T.P[0][K], S[K] = A[K] - T.P[0][K];
            const float H[3] = { D[1] * F[2] - D[2] * F[1], D[2] * F[0] - D[0] * F[2], D[0] * F[1] - D[1] * F[0] };
            const float Det = Dot(E, H);
            if (std::fabs(Det) < 1e-9f) return false;
            const float U = Dot(S, H) / Det;
            const float Q[3] = { S[1] * E[2] - S[2] * E[1], S[2] * E[0] - S[0] * E[2], S[0] * E[1] - S[1] * E[0] };
            const float V = Dot(D, Q) / Det, At = Dot(F, Q) / Det;
            return U >= 0 && V >= 0 && U + V <= 1 && At > 1e-4f && At < 0.999f;
        }

        std::vector<Triangle> Triangles;
        std::vector<Node> Nodes;
    };

    class Lamps final : public Maps::BakedLight
    {
    public:
        Lamps(const BspFile& Bsp, const float Least[3], const float Dome[3]) : Lights(Bsp.Lights), World(Bsp)
        {
            std::copy_n(Least, 3, Ambient);
            std::copy_n(Dome, 3, Sky);
            for (auto& L : Lights)
                for (int K = 0; K < 3 && L.Type == 1; K++) L.Color[K] = (std::max)(0.0f, L.Color[K] - Sky[K]);
        }

        bool Load(std::string&) override
        {
            Counters["map_light_lights"] = Lights.size();
            return true;
        }

        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override
        {
            const float Open = Sky[0] + Sky[1] + Sky[2] > 0 ? SkySeen(P, N) : 0.0f;
            float Sum[3];
            for (int K = 0; K < 3; K++) Sum[K] = Ambient[K] + Open * Sky[K];
            for (const auto& L : Lights)
            {
                float To[3], Scale = 1;
                if (L.Type == 1)
                    for (int K = 0; K < 3; K++) To[K] = L.Dir[K];
                else
                    for (int K = 0; K < 3; K++) To[K] = L.Origin[K] - P[K];
                const float Length = std::sqrt(Dot(To, To));
                if (Length < 1e-6f) continue;
                for (float& X : To) X /= Length;
                const float Facing = Dot(N, To);
                if (Facing <= 0) continue;
                if (L.Type != 1) Scale = 1 / (std::max)(Length * Length, 1.0f);
                const float Most = (std::max)({ L.Color[0], L.Color[1], L.Color[2] }) * Scale;
                if (Most * Facing < 0.004f) continue;   // under a step of a byte
                // an edge without a fade: the game's own is not known
                if ((L.Type == 5 || L.Type == 7) && Dot(To, L.Dir) < (L.Type == 5 ? L.Cone5 : L.Cone7)) continue;
                const float Reach = L.Type == 1 ? 50000.0f : Length * 0.98f;   // a lamp's own glass hides nothing
                const float D[3] = { To[0] * Reach, To[1] * Reach, To[2] * Reach };
                if (World.Hit(P, D)) continue;
                for (int K = 0; K < 3; K++) Sum[K] += Facing * (std::min)(L.Color[K] * Scale, 2.0f);
            }
            for (int K = 0; K < 3; K++) Rgb[K] = Linear((std::min)(Sum[K], 2.0f));   // the lightmaps' ceiling
        }

        bool ModelsOnly() const override { return true; }

        std::string Describe() const override
        {
            return R"j({"source":"Call of Duty's lights (bsp lump 30), traced to each model","models_only":true,"whole":true,)j"
                   R"j("instance_extra":"baked_light_cube","linear":true,"lights":)j" +
                   std::to_string(Lights.size()) + "}";
        }

        size_t WriteRaw(const std::string&, std::map<std::string, size_t>&) const override { return 0; }

    private:
        // the part of the light of an even sky above the horizon that reaches P facing N: 64 rays
        // spread evenly by the cosine
        float SkySeen(const float P[3], const float N[3]) const
        {
            constexpr int Rays = 64;
            const float Up[3] = { std::fabs(N[2]) < 0.9f ? 0.0f : 1.0f, 0.0f, std::fabs(N[2]) < 0.9f ? 1.0f : 0.0f };
            float A[3] = { Up[1] * N[2] - Up[2] * N[1], Up[2] * N[0] - Up[0] * N[2], Up[0] * N[1] - Up[1] * N[0] };
            const float Length = std::sqrt(Dot(A, A));
            for (float& X : A) X /= Length;
            const float B[3] = { N[1] * A[2] - N[2] * A[1], N[2] * A[0] - N[0] * A[2], N[0] * A[1] - N[1] * A[0] };
            int Seen = 0;
            for (int I = 0; I < Rays; I++)
            {
                const float Part = ((float)I + 0.5f) / Rays, Turn = 2.3999632f * (float)I;   // the golden angle
                const float X = std::sqrt(Part) * std::cos(Turn), Y = std::sqrt(Part) * std::sin(Turn), Z = std::sqrt(1 - Part);
                float D[3];
                for (int K = 0; K < 3; K++) D[K] = 50000.0f * (X * A[K] + Y * B[K] + Z * N[K]);
                if (D[2] > 0 && !World.Hit(P, D)) Seen++;
            }
            return (float)Seen / Rays;
        }

        std::vector<BspFile::Light> Lights;
        Walls World;
        float Ambient[3], Sky[3];
    };
}

std::shared_ptr<Maps::BakedLight> GridModelLight(const BspFile& Bsp, const float SunDir[3], const float Sun[3])
{
    if (Bsp.GridPoints.empty()) return nullptr;
    return std::make_shared<Grid>(Bsp, SunDir, Sun);
}

std::shared_ptr<Maps::BakedLight> LumpModelLight(const BspFile& Bsp, const float Ambient[3], const float Sky[3])
{
    if (Bsp.Lights.empty()) return nullptr;
    return std::make_shared<Lamps>(Bsp, Ambient, Sky);
}
}
