#include "stdafx.h"

#include "LightGrid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unordered_map>

namespace T5LightGrid
{
namespace
{
    class Grid final : public Maps::BakedLight
    {
    public:
        explicit Grid(Raw R) : In(std::move(R)) {}

        bool Load(std::string& Why) override
        {
            Points.clear();
            Columns.clear();
            SunPoints = 0;
            const size_t Sets = Harmonics() ? In.Coeffs.size() / 27 : In.Colors.size() / 168;
            if (!Sets || In.RowAxis > 2 || In.ColAxis > 2 || In.RowAxis == In.ColAxis)
            {
                Why = "no light grid";
                return false;
            }
            Mean.assign(Sets, {});
            for (size_t S = 0; Harmonics() && S < Sets; S++)   // the mean over the directions: c0
                for (int K = 0; K < 3; K++) Mean[S][K] = Coefficient(S, 0, K);
            for (size_t S = 0; !Harmonics() && S < Sets; S++)
            {
                std::array<float, 3> Sum = {};
                for (int K = 0; K < 56; K++)
                {
                    const uint8_t* B = &In.Colors[S * 168 + K * 3];
                    for (int Ch = 0; In.Display && Ch < 3; Ch++) Sum[Ch] += B[Ch] / 127.5f;
                    if (In.Display) continue;
                    const uint32_t V = B[0] | (B[1] << 8) | (B[2] << 16);
                    const float C = (V >> 12) / 4095.0f, L = C * C * 31.875f;
                    const float A = (V & 63) / 63.0f, Bc = ((V >> 6) & 63) / 63.0f;
                    const float Rgb[3] = { L * 4 * Bc, L * 2 * (1 - A - Bc), L * 4 * A };
                    for (int Ch = 0; Ch < 3; Ch++)
                        Sum[Ch] += In.Intensity == 1 && In.Contrast == 0 ? Rgb[Ch] : std::pow((std::max)(0.0f, Rgb[Ch]) * In.Intensity, 1 + In.Contrast);
                }
                for (float& X : Sum) X /= 56;
                Mean[S] = Sum;
            }
            const size_t Entries = In.Entries.size() / 4;
            size_t Bad = 0;
            for (size_t Row = 0; Row < In.RowStart.size(); Row++)
            {
                if (In.RowStart[Row] == 0xffff) continue;
                size_t P = (size_t)In.RowStart[Row] * 4;
                if (P + 12 > In.Rows.size()) { Bad++; continue; }
                uint16_t ColStart, ColCount, ZStart;
                uint32_t Entry;
                std::memcpy(&ColStart, &In.Rows[P], 2), std::memcpy(&ColCount, &In.Rows[P + 2], 2), std::memcpy(&ZStart, &In.Rows[P + 4], 2);
                std::memcpy(&Entry, &In.Rows[P + 8], 4);
                P += 12;
                for (uint32_t Col = 0; Col < ColCount;)
                {
                    if (P + 2 > In.Rows.size()) { Bad++; break; }
                    const uint8_t Run = In.Rows[P], ZCount = In.Rows[P + 1];
                    P += 2;
                    if (ZCount)
                    {
                        if (P >= In.Rows.size()) { Bad++; break; }
                        const uint8_t ZOff = In.Rows[P++];
                        for (uint32_t K = 0; Harmonics() && K < Run; K++) Columns.emplace(Key(In.Mins[In.RowAxis] + (int)Row, ColStart + (int)(Col + K), 0), ZStart + ZOff);
                        for (uint32_t K = 0; K < Run; K++)
                            for (uint32_t Z = 0; Z < ZCount; Z++, Entry++)
                                if (Entry < Entries)
                                {
                                    const uint16_t Set = (uint16_t)(In.Entries[Entry * 4] | (In.Entries[Entry * 4 + 1] << 8));
                                    if (Set >= Sets || (!Set && !Harmonics())) continue;   // (Black Ops II blends its set 0 too)
                                    const bool Sun = In.Entries[Entry * 4 + 2] == 1;
                                    Points[Key(In.Mins[In.RowAxis] + (int)Row, ColStart + (int)(Col + K), ZStart + ZOff + (int)Z)] = Set | (Sun ? Sunlit : 0) |
                                        (In.Lamp ? (uint32_t)In.Entries[Entry * 4 + 2] << LampShift : 0);
                                    SunPoints += Sun;
                                }
                    }
                    if (!Run) { Bad++; break; }
                    Col += Run;
                }
            }
            Counters["map_light_grid_points"] = Points.size();
            Counters["map_light_grid_sets"] = Sets;
            Counters["map_light_grid_sun_points"] = SunPoints;
            if (!In.Boxes.empty()) Counters["map_light_grid_boxes"] = In.Boxes.size() / 0x28;
            if (Bad) Counters["map_light_grid_bad_rows"] = Bad;
            if (Points.empty()) Why = "the light grid holds no lit point";
            return !Points.empty();
        }

        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override
        {
            const int Z = 3 - In.RowAxis - In.ColAxis;
            const float Spacing[3] = { 32, 32, 64 }, Origin[3] = { 4096, 4096, 2048 };
            float G[3];   // row, column, z in grid units
            const int Axes[3] = { (int)In.RowAxis, (int)In.ColAxis, Z };
            for (int A = 0; A < 3; A++) G[A] = P[Axes[A]] / Spacing[Axes[A]] + Origin[Axes[A]];
            const int B[3] = { (int)std::floor(G[0]), (int)std::floor(G[1]), (int)std::floor(G[2]) };
            float Sum[3] = {}, W = 0, Sun = 0, M[3] = {};
            const auto Lit = [&](uint32_t Point, float Weight) {   // its lamp's light over its set's
                float L[3];
                if (const uint32_t Lamp = Point >> LampShift; Lamp > 1 && In.Lamp && In.Lamp(Lamp, P, N, L))
                    for (int K = 0; K < 3; K++) Sum[K] += L[K] * Weight;
            };
            for (int C = 0; C < 8; C++)
            {
                const int I[3] = { B[0] + (C & 1), B[1] + ((C >> 1) & 1), B[2] + ((C >> 2) & 1) };
                const auto It = Points.find(Key(I[0], I[1], I[2]));
                if (It == Points.end()) continue;
                float Wc = 1;
                for (int A = 0; A < 3; A++) Wc *= 1 - std::fabs(G[A] - I[A]);
                if (Harmonics() && Wc <= 0.001f) continue;   // (its exe's, 0x44dfe0)
                Toward(It->second & SetBits, N, M);
                for (int K = 0; K < 3; K++) Sum[K] += M[K] * Wc;
                Lit(It->second, Wc);
                if (It->second & Sunlit) Sun += Wc;
                W += Wc;
            }
            if (W <= 1e-4f && !Harmonics())   // no lit point around: the nearest within two points
            {
                float Best = 1e9f;
                uint32_t Nearest = 0;
                for (int Dz = -2; Dz <= 3; Dz++)
                    for (int Dy = -2; Dy <= 3; Dy++)
                        for (int Dx = -2; Dx <= 3; Dx++)
                        {
                            const auto It = Points.find(Key(B[0] + Dx, B[1] + Dy, B[2] + Dz));
                            if (It == Points.end()) continue;
                            const float D = (B[0] + Dx - G[0]) * (B[0] + Dx - G[0]) + (B[1] + Dy - G[1]) * (B[1] + Dy - G[1]) +
                                            4 * (B[2] + Dz - G[2]) * (B[2] + Dz - G[2]);
                            if (D >= Best) continue;
                            Toward(It->second & SetBits, N, M);
                            Best = D, Nearest = It->second, Sum[0] = M[0], Sum[1] = M[1], Sum[2] = M[2], W = 1, Sun = It->second & Sunlit ? 1.0f : 0.0f;
                        }
                Lit(Nearest, 1);
            }
            const float Facing = (std::max)(0.0f, N[0] * In.SunDir[0] + N[1] * In.SunDir[1] + N[2] * In.SunDir[2]);
            // past the grid (the trees round a map): its set 0, what the grid itself stores for the
            // points outside the level; none left them black
            M[0] = M[1] = M[2] = 0;
            if (!(W > 0) && !Mean.empty()) Toward(Outside(P, B), N, M);
            for (int K = 0; K < 3; K++)
                Rgb[K] = W > 0 ? (Sum[K] + In.Sun[K] * Facing * Sun) / W : M[K];
            for (int K = 0; In.Display && K < 3; K++) Rgb[K] = std::pow((std::max)(0.0f, Rgb[K]), 2.2f);
        }

        bool ModelsOnly() const override { return true; }

        std::string Describe() const override
        {
            // normal "stored": none of the game's 176 791 pixel shaders (191 zones) reads which side of a face it draws
            if (Harmonics())
                return "{\"source\":\"Black Ops II light grid (each point's nine spherical harmonics toward the face, trilinear, without the sun)\","
                       "\"models_only\":true,\"instance_extra\":\"baked_light_cube\",\"linear\":true,\"normal\":\"stored\",\"points\":" +
                       std::to_string(Points.size()) + "}";
            if (In.Display)
                return "{\"source\":\"World at War light grid (the mean of each point's 56 samples, trilinear, and its primary light where a point sees it)\",\"models_only\":true,"
                       "\"whole\":true,\"instance_extra\":\"baked_light_cube\",\"linear\":true,\"points\":" +
                       std::to_string(Points.size()) + "}";
            return "{\"source\":\"Black Ops light grid (the mean of each point's 56 samples, trilinear, and the sun where a point sees it)\",\"models_only\":true,"
                   "\"instance_extra\":\"baked_light_cube\",\"linear\":true,\"points\":" +
                   std::to_string(Points.size()) + "}";
        }

        size_t WriteRaw(const std::string& Dir, std::map<std::string, size_t>& Out) const override
        {
            namespace fs = std::filesystem;
            std::error_code Ec;
            fs::create_directories(Dir, Ec);
            size_t Written = 0;
            const auto Put = [&](const char* Name, const void* Data, size_t Size) {
                FILE* F = nullptr;
                if (fopen_s(&F, (fs::path(Dir) / Name).string().c_str(), "wb") != 0 || !F) return;
                std::fwrite(Data, 1, Size, F);
                std::fclose(F);
                Written++;
            };
            Put("light_grid_rows.bin", In.Rows.data(), In.Rows.size());
            Put("light_grid_row_start.bin", In.RowStart.data(), In.RowStart.size() * 2);
            Put("light_grid_entries.bin", In.Entries.data(), In.Entries.size());
            if (Harmonics()) Put("light_grid_coeffs.bin", In.Coeffs.data(), In.Coeffs.size() * 2);
            else Put("light_grid_colors.bin", In.Colors.data(), In.Colors.size());
            Out["map_light_raw_files"] += Written;
            return Written;
        }

    private:
        bool Harmonics() const { return !In.Coeffs.empty(); }
        float Coefficient(size_t Set, int C, int Channel) const { return In.Coeffs[Set * 27 + C * 3 + Channel] / 2048.0f - 16.0f; }

        // the set's light toward the unit N
        void Toward(uint32_t Set, const float N[3], float Out[3]) const
        {
            if (!Harmonics())
            {
                for (int K = 0; K < 3; K++) Out[K] = Mean[Set][K];
                return;
            }
            const float X = N[0], Y = N[1], Z = N[2];
            const float Basis[9] = { 1, X, Y, Z, X * Z, Y * Z, X * Y, 3 * Z * Z - 1, X * X - Y * Y };
            for (int K = 0; K < 3; K++)
            {
                float V = 0;
                for (int C = 0; C < 9; C++) V += Coefficient(Set, C, K) * Basis[C];
                Out[K] = (std::max)(0.0f, V);
            }
        }

        // The set of a place (row, column, z) without a point around it. Black Ops: 0. Black Ops II's
        // exe: 1, the sky's (0x44dfe0), past the grid's columns (mp_castaway's palms on the far islets)
        // and over a column's points (mp_frostbite's roofs); 0 under its first one alone (0x44dc30)
        uint32_t Outside(const float P[3], const int B[3]) const
        {
            if (!Harmonics() || Mean.size() < 2) return 0;
            for (size_t K = 0; K + 0x28 <= In.Boxes.size(); K += 0x28)
            {
                float Box[6];
                uint16_t Set;
                std::memcpy(Box, &In.Boxes[K], sizeof(Box)), std::memcpy(&Set, &In.Boxes[K + 0x24], 2);
                bool Inside = Set < Mean.size();
                for (int A = 0; A < 3; A++) Inside = Inside && Box[A] <= P[A] && P[A] <= Box[A + 3];
                if (Inside) return Set;
            }
            const auto First = Columns.find(Key(B[0], B[1], 0));
            return First != Columns.end() && B[2] < First->second ? 0 : 1;
        }

        static uint64_t Key(int R, int C, int Z) { return ((uint64_t)(uint16_t)R << 32) | ((uint64_t)(uint16_t)C << 16) | (uint16_t)Z; }

        Raw In;
        std::vector<std::array<float, 3>> Mean;
        // a point: its set, Sunlit (its primary light is the sun), and with a Lamp that light's number
        static constexpr uint32_t SetBits = 0xffff, Sunlit = 0x10000, LampShift = 24;
        size_t SunPoints = 0;
        std::unordered_map<uint64_t, uint32_t> Points;   // its set, and Sunlit
        std::unordered_map<uint64_t, int> Columns;       // the columns that have points, the first one's z (Harmonics)
    };
}

std::shared_ptr<Maps::BakedLight> Make(Raw R)
{
    return std::make_shared<Grid>(std::move(R));
}
}
