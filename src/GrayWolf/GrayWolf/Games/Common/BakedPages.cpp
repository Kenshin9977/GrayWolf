#include "stdafx.h"

#include "BakedPages.h"

#include "Games/IW/IwLook.h"
#include "HalfFloats.h"
#include "MapLive.h"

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
                                                              : DirectX::Convert(From, Floats, Format == DXGI_FORMAT_R16G16B16A16_FLOAT ? DirectX::TEX_FILTER_FORCE_NON_WIC
                                                                                                                                       : DirectX::TEX_FILTER_DEFAULT,
                                                                                 0.0f, To);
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

bool BakedPages::Texels(const Image& In, std::vector<float>& Out, std::string& Why) { return Decode(In, Out, Why); }

bool BakedPages::ReadLightmap(const Image& Share, const Image& Colour, const Image& Direction, bool Flat, Maps::Lightmap& Out, std::string& Why)
{
    std::vector<float> S, C, D;
    // Vanguard's share page is one texel: its share is the direction page's blue (proven: its world pixel shader)
    const bool ShareInDirection = Share.Width == 1 && Share.Height == 1 && Colour.Width > 1 && Direction.Format == DXGI_FORMAT_R8G8B8A8_UNORM;
    if ((!ShareInDirection && !Decode(Share, S, Why)) || !Decode(Colour, C, Why) || !Decode(Direction, D, Why)) return false;
    if ((S.size() != C.size() && !ShareInDirection) || D.size() != C.size())
    {
        Why = "its three images differ in size";
        return false;
    }
    Out.Width = Colour.Width, Out.Height = Colour.Height, Out.Octahedral = !Flat, Out.Unit = Flat;
    const size_t Texels = C.size() / 4;
    std::vector<float> Lit;
    Out.Ambient.resize(Texels * 3), Out.Highlight.resize(Texels * 3), Out.Slope.resize(Texels * 2);
    for (size_t I = 0; I < Texels; I++)
    {
        // the pixel shader's light (proven, Modern Warfare II): colour (a (1 + n.z) / 2 + (1 - a) sat(n.l) / l.z)
        const float Dx = D[I * 4] * 2 - 1, Dy = D[I * 4 + 1] * 2 - 1, X = (Dx + Dy) / 2, Y = (Dx - Dy) / 2;
        const float Z = (std::max)(0.0341f, 1 - std::abs(X) - std::abs(Y));
        const float Lz = Z / std::sqrt(X * X + Y * Y + Z * Z), A = ShareInDirection ? D[I * 4 + 2] : S[I * 4];
        for (int K = 0; K < 3; K++) Out.Ambient[I * 3 + K] = C[I * 4 + K] * A, Out.Highlight[I * 3 + K] = C[I * 4 + K] * (1 - A) / Lz;
        const float Unit[2] = { X / Z * Lz * 0.5f + 0.5f, Y / Z * Lz * 0.5f + 0.5f };
        for (int K = 0; K < 2; K++) Out.Slope[I * 2 + K] = (uint8_t)std::lround(std::clamp(Flat ? Unit[K] : D[I * 4 + K], 0.0f, 1.0f) * 255);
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
        Z.Count = (uint32_t)V.Boxes.size(), Z.Size[0] = V.Colour.Width, Z.Size[1] = V.Colour.Height, Z.Size[2] = V.Colour.Depth;
        if (!Decode(V.Colour, Z.Colour, Why) || !Decode(V.Direction, Z.Direction, Why)) return nullptr;
        if (V.Direction.Width != V.Colour.Width * 2 || V.Direction.Height != V.Colour.Height * 3 || V.Direction.Depth != V.Colour.Depth)
        {
            Why = "the directional atlas does not fit the colour's";
            return nullptr;
        }
        Z.Places = V.Places, Z.Boxes = V.Boxes;
        Out->Counters["map_light_volumes"] += V.Boxes.size();
    }
    if (Out->Zones.empty()) return nullptr;
    Out->FindDark();
    Out->Counters["map_light_models"] = Out->Placed.size();
    Out->Counters["map_light_models_in_an_unlit_box"] = Out->Unlit();
    Out->Counters["map_light_models_in_their_box"] = Out->InTheirBox();
    return Out;
}

// ---- the records a map's zones keep them in
namespace
{
    using namespace BakedPages;

    constexpr int64_t ImageSize = 0x28, LightmapPages = 32;
    constexpr uint32_t BoxBits = 21, NoBox = (1u << BoxBits) - 1;

    template <typename T> T Get(const uint8_t* P)
    {
        T V;
        std::memcpy(&V, P, sizeof(T));
        return V;
    }

    // The image at P; its pixels nullptr when the zone holds none
    Image ImageAt(const Layout& L, const Locate& At, const uint8_t* P)
    {
        Image Out;
        const uint32_t Format = Get<uint32_t>(P);
        Out.Format = Format == 1                   ? DXGI_FORMAT_R8_UNORM
                     : Format == 4                 ? DXGI_FORMAT_R8G8_UNORM
                     : Format == 6                 ? DXGI_FORMAT_R8G8B8A8_UNORM
                     : Format == L.R11G11B10       ? DXGI_FORMAT_R11G11B10_FLOAT
                     : Format == L.R11G11B10 + 7   ? DXGI_FORMAT_BC4_UNORM
                     : Format == L.R11G11B10 + 8   ? DXGI_FORMAT_BC5_UNORM
                     : Format == L.R11G11B10 + 10  ? DXGI_FORMAT_BC6H_UF16
                                                   : DXGI_FORMAT_UNKNOWN;
        Out.Size = Get<uint32_t>(P + 8);
        Out.Width = Get<uint16_t>(P + 0xc), Out.Height = Get<uint16_t>(P + 0xe), Out.Depth = (std::max)(Get<uint16_t>(P + 0x10), (uint16_t)1);
        if (Out.Size != 0) Out.Pixels = At(Get<uint64_t>(P + 0x20), Out.Size);
        return Out;
    }

    // The light boxes at Address; false when the zone holds none
    bool BoxesAt(const Layout& L, const Locate& At, uint32_t Zone, uint64_t Address, Volumes& Out)
    {
        const uint8_t* R = Address ? At(Address, (uint64_t)(std::max)(L.Boxes, L.Places) + 8) : nullptr;
        const uint32_t Count = R ? Get<uint32_t>(R + 8) : 0;
        if (Count == 0) return false;
        const uint8_t* Places = At(Get<uint64_t>(R + L.Places), (uint64_t)Count * (L.Packed ? 8 : 32));
        const uint8_t* Boxes = At(Get<uint64_t>(R + L.Boxes), (uint64_t)Count * (L.Packed ? 32 : 64));
        if (!Places || !Boxes) return false;
        Out.Zone = Zone, Out.Colour = ImageAt(L, At, R + L.Atlas), Out.Direction = ImageAt(L, At, R + L.Atlas + ImageSize);
        Out.Places.resize(Count), Out.Boxes.resize(Count);
        if (!L.Packed)
        {
            std::memcpy(Out.Places.data(), Places, (size_t)Count * 32);
            std::memcpy(Out.Boxes.data(), Boxes, (size_t)Count * 64);
            return true;
        }
        const float Size[3] = { (float)Out.Colour.Width, (float)Out.Colour.Height, (float)Out.Colour.Depth };
        for (uint32_t K = 0; K < Count; K++)
        {
            const uint32_t First = Get<uint32_t>(Places + K * 8), Span = Get<uint32_t>(Places + K * 8 + 4);
            const uint32_t F[3] = { First & 63, First >> 6 & 63, First >> 12 }, N[3] = { Span & 63, Span >> 6 & 63, Span >> 12 };
            auto& P = Out.Places[K];
            auto& M = Out.Boxes[K];
            P.fill(0), M.fill(0);
            for (int A = 0; A < 3; A++)
            {
                P[A] = (float)N[A] / Size[A], P[4 + A] = ((float)F[A] + 0.5f) / Size[A];
                M[A * 4 + 3] = Get<float>(Boxes + K * 32 + A * 4);
                for (int B = 0; B < 3; B++) M[A * 4 + B] = HalfFloats::ToFloat(Get<uint16_t>(Boxes + K * 32 + 12 + (A * 3 + B) * 2));
            }
        }
        return true;
    }
}

void BakedPages::AddLightmaps(Maps::MapScene& Scene, const Layout& L, const Locate& At, const std::vector<Records>& Zones, std::map<uint32_t, int>& Index,
                              const Counters& Count)
{
    for (const Records& Z : Zones)
    {
        const uint8_t* Record = Z.Lightmap ? At(Z.Lightmap, (uint64_t)(L.Page + LightmapPages * 3 * ImageSize)) : nullptr;
        for (int64_t Page = 0; Record && Page < LightmapPages; Page++)
        {
            const uint8_t* P = Record + L.Page + Page * 3 * ImageSize;
            const Image Colour = ImageAt(L, At, P + ImageSize);
            if (Colour.Size == 0) continue;
            if (Index.count(Z.Zone))
            {
                Count("map_lightmaps_past_the_first") += 1;
                continue;
            }
            Maps::Lightmap Lm;
            std::string Why;
            if (!ReadLightmap(ImageAt(L, At, P), Colour, ImageAt(L, At, P + 2 * ImageSize), L.Flat, Lm, Why))
            {
                Count("map_lightmaps_unread") += 1;
                if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap of transient zone %u not read: %s\n", Z.Zone, Why.c_str());
                continue;
            }
            Lm.Index = (int)Scene.Lightmaps.size();
            Lm.Source = "gfx_map_trzone " + std::to_string(Z.Zone);
            Index[Z.Zone] = Lm.Index;
            if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] lightmap of transient zone %u: %u x %u, median %g\n", Z.Zone, Lm.Width, Lm.Height, Lm.Median);
            Scene.Lightmaps.push_back(std::move(Lm));
            Count("map_lightmaps") += 1;
        }
    }
}

void BakedPages::AddModelLight(Maps::MapScene& Scene, const Layout& L, const Locate& At, const std::vector<Records>& Zones, uint32_t Held, uint64_t Places,
                               uint64_t Lights, bool Scaled, const std::string& Title, const Counters& Count)
{
    std::vector<Volumes> Boxes;
    for (const Records& Z : Zones)
        if (Volumes V; BoxesAt(L, At, Z.Zone, Z.Boxes, V)) Boxes.push_back(std::move(V));
    const uint8_t *Place = Held ? At(Places, (uint64_t)Held * 24) : nullptr, *Light = Held ? At(Lights, (uint64_t)Held * L.LightSize) : nullptr;
    if (Boxes.empty() || !Place || !Light)
    {
        if (Held != 0) Count("map_light_unread") += 1;
        return;
    }
    // the same number in both arrays: a placement and its light (proven: map_light_models_in_their_box)
    // (the array is longer than what the map places: its end is zeros, a quaternion no placement has)
    while (Held > 0 && Get<uint64_t>(Place + (size_t)(Held - 1) * 24 + 12) == 0) Held--;
    std::vector<Placement> Placed(Held);
    const ByteView All(Place, (size_t)Held * 24);
    for (uint32_t K = 0; K < Held; K++)
    {
        const uint8_t* R = Light + (size_t)K * L.LightSize;
        Placed[K].Volume = Get<uint32_t>(R) & NoBox;
        Placed[K].Zone = L.ZoneAt < 0 ? Get<uint32_t>(R) >> BoxBits : Get<uint16_t>(R + L.ZoneAt);
        const Maps::Instance In = Maps::PackedPlacement(All, (int64_t)K * 24, Scaled);
        std::copy(In.Origin, In.Origin + 3, Placed[K].Origin);
    }
    std::string Why;
    Scene.Lighting = ModelLight(Boxes, std::move(Placed), Title, Why);
    if (!Scene.Lighting) Count("map_light_unread") += 1;
    if (FILE* Dbg = Maps::DebugFile()) std::fprintf(Dbg, "[map] light boxes: transient zones %zu, %s\n", Boxes.size(), Scene.Lighting ? "read" : Why.c_str());
}

void BakedPages::LiveLights(Maps::MapScene& Scene, float SunScale, float LampScale)
{
    for (Maps::Light& L : Scene.Lights)
        if (L.Intensity > 0 && !L.IntensityInColor)
        {
            L.Intensity *= L.Kind == Maps::Light::Type::Sun ? SunScale : LampScale;
            for (float& C : L.Color) C *= L.Intensity;
            L.IntensityInColor = true;
        }
    Scene.LampUnit = Maps::CandelaAtOneInch, Scene.LampsLive = true;
    Maps::SunFromLights(Scene);
    if (!(Scene.Sky.SunBrightness > 0)) return;
    Scene.Sky.HasLight = Scene.Sky.SunLive = Scene.Sky.ExposureUnread = true;
    Scene.Sky.SunLight = Scene.Sky.SunBrightness;
}

void BakedPages::AddLightStateSun(Maps::MapScene& Scene, const uint8_t* P)
{
    if (!P || std::any_of(Scene.Lights.begin(), Scene.Lights.end(), [](const Maps::Light& L) { return L.Kind == Maps::Light::Type::Sun; })) return;
    constexpr float Pi = 3.14159265f, Rad = Pi / 180.0f;
    const float Illuminance = Get<float>(P + 0x24), Pitch = Get<float>(P + 0x2c) * Rad, Yaw = Get<float>(P + 0x30) * Rad;
    if (!(Illuminance > 0) || !(Illuminance < 1e6f) || !(std::abs(Pitch) < 7.0f)) return;
    Maps::Light Sun;
    Sun.Kind = Maps::Light::Type::Sun;
    for (int K = 0; K < 3; K++)
    {
        const float C = Get<float>(P + 0x18 + K * 4);
        Sun.Color[K] = C <= 0.04045f ? C / 12.92f : std::pow((C + 0.055f) / 1.055f, 2.4f);
    }
    const float Luminance = Sun.Color[0] * 0.2126f + Sun.Color[1] * 0.7152f + Sun.Color[2] * 0.0722f;
    if (!(Luminance > 0)) return;
    for (float& C : Sun.Color) C /= Luminance;
    Sun.Intensity = Illuminance / Pi;
    Sun.Dir[0] = std::cos(Pitch) * std::cos(Yaw), Sun.Dir[1] = std::cos(Pitch) * std::sin(Yaw), Sun.Dir[2] = -std::sin(Pitch);
    Scene.Lights.push_back(Sun);
}

void BakedPages::StandInExposure(Maps::MapScene& Scene, float Unit, const Counters& Count)
{
    if (Scene.Vision.Film.Meter) return;
    // the metering's lock (each frame at its own mean light, whatever it is) at mp_jup_trainingfacility's middle
    // adjustment: no EV of these maps is known, and another map's would leave them dark or white
    Maps::Vision Of;
    Of.Dvars = { { "tonemapdarkev", "6.15" }, { "tonemapmidev", "11.7" }, { "tonemaplightev", "16" }, { "tonemaplockautoexposureadjust", "1" },
                 { "tonemapautoexposureadjust", "-0.6" } };
    if (!IwLook::Exposure(Of, Unit == 1000.0f ? 0.0f : 1.0f / Unit)) return;
    Scene.Vision.Film = Of.Film;
    Scene.Vision.Film.Tints = Scene.Vision.Film.NoFilm = true;
    if (Scene.Vision.Name.empty()) Scene.Vision.Name = Scene.Name;
    Count("map_exposure_stand_in") += 1;
}
