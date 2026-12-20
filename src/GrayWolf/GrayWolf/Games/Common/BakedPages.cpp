#include "stdafx.h"

#include "BakedPages.h"

#include "DirectXTex.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace
{
    using BakedPages::Image;

    // Every texel of an image (its slices in a row) as four floats
    bool Decode(const Image& In, std::vector<float>& Out, std::string& Why)
    {
        const auto Format = (DXGI_FORMAT)In.Format;
        size_t Row = 0, Slice = 0;
        if (!In.Pixels || !In.Width || !In.Height || !In.Depth || FAILED(DirectX::ComputePitch(Format, In.Width, In.Height, Row, Slice)) ||
            Slice * In.Depth > In.Size)
        {
            Why = "an image of " + std::to_string(In.Width) + " x " + std::to_string(In.Height) + " x " + std::to_string(In.Depth) + ", format " +
                  std::to_string(In.Format) + ", in " + std::to_string(In.Size) + " bytes";
            return false;
        }
        constexpr DXGI_FORMAT Floats = DXGI_FORMAT_R32G32B32A32_FLOAT;
        Out.resize((size_t)In.Width * In.Height * In.Depth * 4);
        for (uint32_t Z = 0; Z < In.Depth; Z++)
        {
            const DirectX::Image From{ In.Width, In.Height, Format, Row, Slice, const_cast<uint8_t*>(In.Pixels) + Z * Slice };
            DirectX::ScratchImage To;
            const HRESULT Got = DirectX::IsCompressed(Format) ? DirectX::Decompress(From, Floats, To)
                                                              : DirectX::Convert(From, Floats, DirectX::TEX_FILTER_DEFAULT, 0.0f, To);
            const DirectX::Image* O = SUCCEEDED(Got) ? To.GetImage(0, 0, 0) : nullptr;
            if (!O)
            {
                Why = "an image of format " + std::to_string(In.Format) + " not decoded";
                return false;
            }
            for (uint32_t Y = 0; Y < In.Height; Y++)
                std::memcpy(&Out[((size_t)Z * In.Height + Y) * In.Width * 4], O->pixels + Y * O->rowPitch, (size_t)In.Width * 16);
        }
        return true;
    }

    // The light reaching a surface facing N out of a channel's first two bands (C0; C1 in the order y, z,
    // x, y and x negated): the non-linear fit the models' pixel shader evaluates (proven: read in Modern Warfare II's)
    float Irradiance(float C0, const float C1[3], const float N[3])
    {
        const float V[3] = { -C1[2], -C1[0], C1[1] };
        const float Len = std::sqrt(V[0] * V[0] + V[1] * V[1] + V[2] * V[2]);
        if (!(C0 > 0)) return 0;
        if (!(Len > 0)) return C0 * 0.2820948f;
        const float T = (V[0] * N[0] + V[1] * N[1] + V[2] * N[2]) / Len;
        const float Ratio = (std::min)(Len / C0, 1.7147303f);
        const float B = (std::max)(Ratio, 1.2990380f), Q = B * 1.1547005f - 1;
        const float E = std::clamp(Ratio * 0.7698004f, 0.0f, 1.0f) * C0 / (3.5449077f - B * 2.0466535f);
        const float K1 = E * 0.9435748f * (1 - Q * Q), K2 = (B * 0.4186679f - 0.3625771f) * E * (1 - Q * Q);
        return (std::max)(K1 * 0.4886025f * T + C0 * 0.2820948f + (T * T * 0.9461747f - 0.3153916f) * K2, 0.0f);
    }

    class ModelLight final : public Maps::BakedLight
    {
    public:
        struct Zone
        {
            uint32_t Count = 0, Size[3] = {};
            std::vector<float> Colour, Direction;        // the atlas, four floats a texel; the second 2 x 3 tiles of it
            std::vector<std::array<float, 8>> Places;    // scale xyz, bias xyz at 4
            std::vector<std::array<float, 16>> Boxes;    // three rows world -> box
            std::vector<bool> Dark;                      // a box whose light is zero at its middle
        };

        std::map<uint32_t, Zone> Zones;
        std::vector<BakedPages::Placement> Placed, LitModels;   // LitModels: those whose own box has light
        std::string Title;

        bool Load(std::string&) override { return true; }
        bool ModelsOnly() const override { return true; }
        std::string Describe() const override
        {
            size_t Volumes = 0;
            for (const auto& [Number, Z] : Zones) Volumes += Z.Count;
            return nlohmann::json{ { "source", Title + " light volumes (each placed model's own box of two-band spherical harmonics, one value a side)" },
                                   { "models_only", true }, { "instance_extra", "baked_light_cube" }, { "linear", true }, { "points", Volumes } }
                .dump();
        }
        size_t WriteRaw(const std::string&, std::map<std::string, size_t>&) const override { return 0; }

        // a box with no light in it stands for no box: 14 541 of mp_jup_afghan_v2's 27 295 models share one, 18 of
        // mp_shipment_iw9's 4 576 have one (inferred: what lights them in the game is not read)
        static bool Lit(const Zone& Z, uint32_t Volume) { return Volume < Z.Count && !Z.Dark[Volume]; }

        // a model the game gives no box (an entity's): the smallest box holding P, else that of the
        // nearest placed model (a choice: the game lights it from a grid not read here)
        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override
        {
            Rgb[0] = Rgb[1] = Rgb[2] = 0;
            uint32_t Number = 0, Volume = 0;
            if (Near(P, Number, Volume)) Light(Zones.at(Number), Volume, P, N, Rgb);
        }

        // the light at the middle of each side of the model's bounds: the game takes it at each vertex
        // (a simplification; 7 boxes in 10 hold one value anyway)
        bool InstanceCube(const Maps::Instance& In, const float Centre[3], const float Half[3], float Cube[18]) const override
        {
            uint32_t Number = 0, Volume = 0;
            bool Own = false;
            if (In.LightIndex >= 0 && In.LightIndex < (int64_t)Placed.size())
            {
                const auto& P = Placed[(size_t)In.LightIndex];
                if (const auto Z = Zones.find(P.Zone); Z != Zones.end() && Lit(Z->second, P.Volume)) Number = P.Zone, Volume = P.Volume, Own = true;
            }
            if (!Own && !Near(Centre, Number, Volume)) return false;
            const Zone& Z = Zones.at(Number);
            for (int F = 0; F < 6; F++)
            {
                float N[3] = { 0, 0, 0 }, P[3] = { Centre[0], Centre[1], Centre[2] };
                N[F / 2] = F % 2 ? -1.0f : 1.0f;
                P[F / 2] += N[F / 2] * Half[F / 2];
                Light(Z, Volume, P, N, Cube + F * 3);
            }
            return true;
        }

        void FindDark()
        {
            for (auto& [Number, Z] : Zones)
                for (const auto& P : Z.Places)
                {
                    const float U[3] = { P[4] + P[0] / 2, P[5] + P[1] / 2, P[6] + P[2] / 2 };
                    float C[4];
                    Sample(Z.Colour, Z.Size, U, C);
                    Z.Dark.push_back(!((std::max)({ C[0], C[1], C[2] }) > 1e-5f));
                }
            for (const auto& P : Placed)
                if (const auto Z = Zones.find(P.Zone); Z != Zones.end() && Lit(Z->second, P.Volume)) LitModels.push_back(P);
        }

        // placed models whose own box has no light
        size_t Unlit() const
        {
            return (size_t)std::count_if(Placed.begin(), Placed.end(), [&](const auto& P) {
                const auto Z = Zones.find(P.Zone);
                return Z != Zones.end() && P.Volume < Z->second.Count && Z->second.Dark[P.Volume];
            });
        }

        // how many placed models' origins their own box holds (the reading's check)
        size_t InTheirBox() const
        {
            size_t Held = 0;
            for (const auto& P : Placed)
                if (const auto Z = Zones.find(P.Zone); Z != Zones.end() && P.Volume < Z->second.Count)
                {
                    float C[3];
                    InBox(Z->second.Boxes[P.Volume], P.Origin, C);
                    Held += std::all_of(C, C + 3, [](float X) { return X > -0.05f && X < 1.05f; });
                }
            return Held;
        }

    private:
        static void InBox(const std::array<float, 16>& M, const float P[3], float C[3])
        {
            for (int A = 0; A < 3; A++) C[A] = M[A * 4] * P[0] + M[A * 4 + 1] * P[1] + M[A * 4 + 2] * P[2] + M[A * 4 + 3];
        }

        bool Near(const float P[3], uint32_t& Number, uint32_t& Volume) const
        {
            float Finest = 0;   // a box's world -> box determinant: the larger, the smaller the box
            for (const auto& [N, Z] : Zones)
                for (uint32_t V = 0; V < Z.Count; V++)
                {
                    if (Z.Dark[V]) continue;
                    const auto& M = Z.Boxes[V];
                    float C[3];
                    InBox(M, P, C);
                    if (!std::all_of(C, C + 3, [](float X) { return X >= 0 && X <= 1; })) continue;
                    const float Det = std::abs(M[0] * (M[5] * M[10] - M[6] * M[9]) - M[1] * (M[4] * M[10] - M[6] * M[8]) +
                                               M[2] * (M[4] * M[9] - M[5] * M[8]));
                    if (Det > Finest) Finest = Det, Number = N, Volume = V;
                }
            if (Finest > 0) return true;
            float Best = FLT_MAX;
            for (const auto& X : LitModels)
            {
                float D = 0;
                for (int A = 0; A < 3; A++) D += (X.Origin[A] - P[A]) * (X.Origin[A] - P[A]);
                if (D < Best) Best = D, Number = X.Zone, Volume = X.Volume;
            }
            return Best < FLT_MAX;
        }

        // four channels of a 3D image at U (0 to 1), trilinear, clamped
        static void Sample(const std::vector<float>& T, const uint32_t Size[3], const float U[3], float Out[4])
        {
            int Lo[3];
            float F[3];
            for (int A = 0; A < 3; A++)
            {
                const float X = U[A] * (float)Size[A] - 0.5f;
                Lo[A] = (int)std::floor(X), F[A] = X - (float)Lo[A];
            }
            Out[0] = Out[1] = Out[2] = Out[3] = 0;
            for (int C = 0; C < 8; C++)
            {
                float W = 1;
                size_t I[3];
                for (int A = 0; A < 3; A++)
                {
                    const int B = C >> A & 1;
                    W *= B ? F[A] : 1 - F[A];
                    I[A] = (size_t)std::clamp(Lo[A] + B, 0, (int)Size[A] - 1);
                }
                const float* Px = &T[((I[2] * Size[1] + I[1]) * Size[0] + I[0]) * 4];
                for (int K = 0; K < 4; K++) Out[K] += W * Px[K];
            }
        }

        // the models' vertex shader (proven, Modern Warfare II): the box's place in the atlas, the colour
        // there and nine ratios out of the directional atlas' tiles (0, 0), (1, 0) and (0, 1)
        static void Light(const Zone& Z, uint32_t Volume, const float P[3], const float N[3], float Rgb[3])
        {
            float C[3];
            InBox(Z.Boxes[Volume], P, C);
            const auto& Place = Z.Places[Volume];
            for (int A = 0; A < 3; A++) C[A] = std::clamp(C[A], 0.0f, 1.0f) * Place[A] + Place[4 + A];
            float Colour[4], T[3][4];
            Sample(Z.Colour, Z.Size, C, Colour);
            const uint32_t Tiled[3] = { Z.Size[0] * 2, Z.Size[1] * 3, Z.Size[2] };
            static constexpr float At[3][2] = { { 0, 0 }, { 0.5f, 0 }, { 0, 1.0f / 3 } };
            for (int K = 0; K < 3; K++)
            {
                const float U[3] = { C[0] * 0.5f + At[K][0], C[1] / 3 + At[K][1], C[2] };
                Sample(Z.Direction, Tiled, U, T[K]);
                for (float& V : T[K]) V = V * 3.4641016f - 1.7320508f;
            }
            const float Ratio[3][3] = { { T[1][2], T[0][0], T[2][1] }, { T[1][3], T[0][1], T[2][2] }, { T[2][0], T[0][2], T[2][3] } };
            for (int K = 0; K < 3; K++)
            {
                const float C1[3] = { Ratio[K][0] * Colour[K], Ratio[K][1] * Colour[K], Ratio[K][2] * Colour[K] };
                Rgb[K] = ::Irradiance(Colour[K], C1, N);
            }
        }
    };
}

bool BakedPages::ReadLightmap(const Image& Share, const Image& Colour, const Image& Direction, Maps::Lightmap& Out, std::string& Why)
{
    std::vector<float> S, C, D;
    if (!Decode(Share, S, Why) || !Decode(Colour, C, Why) || !Decode(Direction, D, Why)) return false;
    if (S.size() != C.size() || D.size() != C.size())
    {
        Why = "its three images differ in size";
        return false;
    }
    Out.Width = Colour.Width, Out.Height = Colour.Height, Out.Octahedral = true;
    const size_t Texels = C.size() / 4;
    std::vector<float> Lit;
    Out.Ambient.resize(Texels * 3), Out.Highlight.resize(Texels * 3), Out.Slope.resize(Texels * 2);
    for (size_t I = 0; I < Texels; I++)
    {
        // the pixel shader's light (proven, Modern Warfare II): colour (a (1 + n.z) / 2 + (1 - a) sat(n.l) / l.z)
        const float Dx = D[I * 4] * 2 - 1, Dy = D[I * 4 + 1] * 2 - 1, X = (Dx + Dy) / 2, Y = (Dx - Dy) / 2;
        const float Z = (std::max)(0.0341f, 1 - std::abs(X) - std::abs(Y));
        const float Lz = Z / std::sqrt(X * X + Y * Y + Z * Z), A = S[I * 4];
        for (int K = 0; K < 3; K++) Out.Ambient[I * 3 + K] = C[I * 4 + K] * A, Out.Highlight[I * 3 + K] = C[I * 4 + K] * (1 - A) / Lz;
        for (int K = 0; K < 2; K++) Out.Slope[I * 2 + K] = (uint8_t)std::lround(std::clamp(D[I * 4 + K], 0.0f, 1.0f) * 255);
        if (const float L = C[I * 4] * 0.2126f + C[I * 4 + 1] * 0.7152f + C[I * 4 + 2] * 0.0722f; L > 1e-6f) Lit.push_back(L);
    }
    if (!Lit.empty())
    {
        std::nth_element(Lit.begin(), Lit.begin() + Lit.size() / 2, Lit.end());
        Out.Median = Lit[Lit.size() / 2];
    }
    return true;
}

std::shared_ptr<Maps::BakedLight> BakedPages::ModelLight(const std::vector<Volumes>& Zones, std::vector<Placement> Placed,
                                                         const std::string& Title, std::string& Why)
{
    auto Out = std::make_shared<::ModelLight>();
    Out->Title = Title, Out->Placed = std::move(Placed);
    for (const Volumes& V : Zones)
    {
        auto& Z = Out->Zones[V.Zone];
        Z.Count = V.Count, Z.Size[0] = V.Colour.Width, Z.Size[1] = V.Colour.Height, Z.Size[2] = V.Colour.Depth;
        if (!Decode(V.Colour, Z.Colour, Why) || !Decode(V.Direction, Z.Direction, Why)) return nullptr;
        if (V.Direction.Width != V.Colour.Width * 2 || V.Direction.Height != V.Colour.Height * 3 || V.Direction.Depth != V.Colour.Depth)
        {
            Why = "the directional atlas does not fit the colour's";
            return nullptr;
        }
        Z.Places.resize(V.Count), Z.Boxes.resize(V.Count);
        std::memcpy(Z.Places.data(), V.Places, (size_t)V.Count * 32);
        std::memcpy(Z.Boxes.data(), V.Boxes, (size_t)V.Count * 64);
        Out->Counters["map_light_volumes"] += V.Count;
    }
    if (Out->Zones.empty()) return nullptr;
    Out->FindDark();
    Out->Counters["map_light_models"] = Out->Placed.size();
    Out->Counters["map_light_models_in_an_unlit_box"] = Out->Unlit();
    Out->Counters["map_light_models_in_their_box"] = Out->InTheirBox();
    return Out;
}
