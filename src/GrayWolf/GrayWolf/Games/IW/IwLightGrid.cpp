#include "stdafx.h"

#include "Games/IW/IwLightGrid.h"

#include "ExportNaming.h"

#include <DirectXPackedVector.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace IwLightGrid
{
namespace
{
    using ExportNaming::At;
    using Coefs = std::array<float, 27>;   // nine a channel

    float Half(ByteView Z, int64_t P) { return DirectX::PackedVector::XMConvertHalfToFloat(At<uint16_t>(Z, P)); }

    // the bits a count of V bits takes (none for none)
    uint32_t BitsFor(uint32_t V) { return V == 0 ? 0 : 32 - (uint32_t)std::countl_zero((std::max)(V - 1, 1u)); }

    // A stream of bits, the lowest of a byte first; past its end, zeros
    class Bits
    {
    public:
        Bits(const uint8_t* Data, size_t Size) : Data(Data), Size(Size) {}
        uint32_t Read(uint32_t N)
        {
            uint32_t Out = 0;
            for (uint32_t K = 0; K < N; K++, Place++)
                if (const size_t Byte = Place >> 3; Byte < Size && (Data[Byte] >> (Place & 7) & 1)) Out |= 1u << K;
            return Out;
        }
        void Align() { Place = (Place + 7) & ~(size_t)7; }
        void Skip(size_t Bytes) { Place += Bytes * 8; }

    private:
        const uint8_t* Data;
        size_t Size, Place = 0;
    };

    constexpr uint8_t Quads[16][4] = { { 0, 1, 4, 5 }, { 2, 3, 6, 7 }, { 8, 9, 12, 13 }, { 10, 11, 14, 15 }, { 0, 2, 8, 10 }, { 1, 3, 9, 11 },
                                       { 4, 6, 12, 14 }, { 5, 7, 13, 15 }, { 0, 1, 2, 3 }, { 1, 4, 3, 6 }, { 4, 5, 6, 7 }, { 2, 3, 8, 9 },
                                       { 6, 7, 12, 13 }, { 8, 9, 10, 11 }, { 9, 12, 11, 14 }, { 12, 13, 14, 15 } };

    // which of a block's sixteen points a run fills
    uint32_t RunMask(Bits& B)
    {
        if (B.Read(1) == 0) return B.Read(16);
        const uint8_t* Quad = Quads[B.Read(4)];
        const bool Others = B.Read(1) != 0;
        const uint32_t Of = B.Read(4);
        uint32_t Out = 0;
        for (uint32_t K = 0; K < 4; K++)
            if (Of >> K & 1) Out |= 1u << Quad[K];
        return Others ? ~Out & 0xffff : Out;
    }

    // What a tree's leaf says of its values for all its blocks
    struct Head
    {
        uint32_t Base = 0, Width = 0, First = 0;
        std::vector<uint32_t> List;
        uint32_t Of(uint32_t V) const { return V ? Base - 1 + V : 0; }
    };
    Head ReadHead(Bits& B, uint32_t Flags, uint32_t IndexBits, uint32_t Width)
    {
        Head H;
        H.Width = Width;
        if (Flags & 1) H.Base = B.Read(IndexBits), H.Width = B.Read(BitsFor(IndexBits)) + 1;
        if (Flags & 2) H.First = B.Read(H.Width);
        if (Flags & 4)
        {
            H.List.assign(B.Read(4) + 1, 0);
            for (size_t K = 1; K < H.List.size(); K++) H.List[K] = B.Read(H.Width);
        }
        return H;
    }
    // a block's sixteen values
    void ReadBlock(Bits& B, uint32_t Flags, const Head& H, uint32_t Out[16])
    {
        const uint32_t ListBits = BitsFor((uint32_t)H.List.size());
        uint32_t From = H.Base ? 1 : 0, Width = H.Width, Value = 0;
        const bool Listed = !(Flags & 1) && ListBits != 0;
        if (Flags & 1) From = B.Read(H.Width), Width = B.Read(BitsFor(H.Width)) + 1;
        else if (Listed) From = 1, Width = ListBits;
        if (Flags & 2) Value = B.Read(Width);
        else if (Listed) Value = H.First;
        else if (const uint32_t First = H.List.empty() ? H.Of(H.First) : H.Of(H.List[(std::min)((size_t)H.First, H.List.size() - 1)]); First)
            Value = First - H.Of(From) + 1;
        std::fill(Out, Out + 16, Value);
        for (uint32_t More = Flags & 4, Runs = 0; More && Runs < 64; Runs++)
        {
            const uint32_t Kind = B.Read(2);
            if (Kind == 0 || Kind == 2)   // a value a point
            {
                const uint32_t Mask = Kind == 0 ? 0xffff : RunMask(B);
                for (uint32_t K = 0; K < 16; K++)
                    if (Mask >> K & 1) Out[K] = B.Read(Width);
                break;
            }
            uint32_t Mask = 0;
            if (Kind == 1)
                for (uint32_t K = B.Read(1) + 2; K > 0; K--) Mask |= 1u << B.Read(4);
            else
                Mask = RunMask(B);
            const uint32_t Same = B.Read(Width);
            More = B.Read(1);
            for (uint32_t K = 0; K < 16; K++)
                if (Mask >> K & 1) Out[K] = Same;
        }
        for (uint32_t K = 0; K < 16; K++)
            if (ListBits && ListBits <= Width) Out[K] = Out[K] < H.List.size() ? H.Of(H.List[Out[K]]) : 0;
            else Out[K] = Out[K] ? Out[K] - 1 + H.Of(From) : 0;
    }

    class Light final : public Maps::BakedLight
    {
    public:
        struct Kept   // a static model's own: a palette entry, its coefficients, or one light on every side
        {
            uint32_t Entry = 0;
            bool Flat = false, Own = false;
            float Rgb[3] = {};
            Coefs C{};
        };
        struct Probe
        {
            float At[3];
            Coefs C;
        };
        std::vector<Probe> Probes;

        std::string Title;
        int8_t Byte = 0, Twelve = 0;                  // the largest exponents kept in 8 and 12 bits
        std::vector<int32_t> Addresses;
        std::vector<uint8_t> Stream, Leaves;
        std::vector<uint32_t> Nodes;
        int32_t Depth = 0, Min[3] = {}, Max[3] = {};
        uint32_t IndexBits = 0, SizeBits = 7;
        std::unordered_map<int64_t, Kept> Models;
        size_t Points = 0;

        bool Load(std::string&) override { return true; }
        bool ModelsOnly() const override { return true; }
        std::string Describe() const override
        {
            return nlohmann::json{ { "source", Title + (Probes.empty() ? " light grid" : " light probes") + " (second-order spherical harmonics) and the static models' own light" },
                                   { "models_only", true }, { "instance_extra", "baked_light_cube" }, { "linear", true },
                                   { "points", Probes.empty() ? Addresses.size() : Probes.size() } }
                .dump();
        }
        size_t WriteRaw(const std::string&, std::map<std::string, size_t>&) const override { return 0; }

        // the palette entry of a point (grid units), 0: none
        uint32_t EntryAt(const int32_t G[3]) const
        {
            if (Nodes.empty()) return 0;
            for (int K = 0; K < 3; K++)
                if (G[K] < Min[K] || G[K] > Max[K]) return 0;
            const uint32_t X = (uint32_t)(G[0] - Min[0]) >> 2, Y = (uint32_t)(G[1] - Min[1]) >> 2, Z = (uint32_t)(G[2] - Min[2]);
            uint32_t Node = 0;
            for (int32_t D = 0; D <= Depth; D++)
            {
                const uint32_t Bit = 1u << (Depth - D), Child = (Z & Bit ? 4 : 0) | (Y & Bit ? 2 : 0) | (X & Bit ? 1 : 0);
                if (Node >= Nodes.size()) return 0;
                const uint32_t N = Nodes[Node], Children = N >> 24, To = N & 0xffffff;
                if (!(Children >> Child & 1)) return 0;
                const uint32_t Before = (uint32_t)std::popcount(Children & ((1u << Child) - 1));
                if (D < Depth)
                {
                    Node = To + Before;
                    continue;
                }
                if (To >= Leaves.size()) return 0;
                // a leaf's head for all its blocks, their sizes, then the blocks
                Bits B(Leaves.data() + To, Leaves.size() - To);
                const uint32_t Flags = B.Read(8);
                uint32_t Sizes[8] = {}, Skip = 0;
                for (int K = 0; K < std::popcount(Children); K++) Sizes[K] = B.Read(SizeBits);
                const Head H = ReadHead(B, Flags, IndexBits, 16);
                // (the light environments' head follows: only its length matters, and a block's colours come first)
                SkipLights(B, Flags);
                B.Align();
                for (uint32_t K = 0; K < Before; K++) Skip += Sizes[K];
                B.Skip(Skip);
                uint32_t Out[16];
                ReadBlock(B, Sizes[Before] ? B.Read(8) : 0, H, Out);
                static constexpr uint8_t Cells[16] = { 0, 1, 4, 5, 2, 3, 6, 7, 8, 9, 12, 13, 10, 11, 14, 15 };
                const uint32_t Entry = Out[Cells[(G[0] & 3) + 4 * (G[1] & 3)]];
                return Entry < Addresses.size() ? Entry : 0;
            }
            return 0;
        }

        // an entry's coefficients (r, g, b, nine each)
        Coefs Read(uint32_t Entry) const
        {
            Coefs C{};
            const size_t Start = Entry < Addresses.size() && Addresses[Entry] >= 0 ? (size_t)Addresses[Entry] : Stream.size();
            const auto U8 = [&](size_t P) { return Start + P < Stream.size() ? (uint32_t)Stream[Start + P] : 0u; };
            const auto U16 = [&](size_t P) { return U8(P) | U8(P + 1) << 8; };
            const uint32_t Ranges = U16(0);
            size_t P = 2;
            for (size_t Ch = 0; Ch < 3; Ch++)
            {
                const int32_t E = (int32_t)(Ranges >> (10 - 5 * Ch) & 31) - 8;
                const float R = std::ldexp(1.0f, E);
                float* Out = &C[Ch * 9];
                if (E <= Byte)
                {
                    Out[0] = (float)U8(P) * R / 256;
                    for (size_t K = 1; K < 9; K++) Out[K] = (float)U8(P + K) * 2 * R / 256 - R;
                    P += 9;
                    continue;
                }
                P += P & 1;
                Out[0] = (float)U16(P) * R / 65536;
                if (E <= Twelve)
                {
                    // the high bytes at 2 to 9; the low halves from 10, two a byte (the first's is lost: written over)
                    for (size_t K = 1; K < 9; K++)
                    {
                        const uint32_t Low = K == 1 ? 8 : K % 2 ? U8(P + 10 + (K - 2) / 2) >> 4 : U8(P + 10 + (K - 2) / 2) & 15;
                        Out[K] = (float)(U8(P + 1 + K) * 16 + Low) * 2 * R / 4096 - R;
                    }
                    P += 14;
                }
                else
                {
                    for (size_t K = 1; K < 9; K++) Out[K] = (float)U16(P + K * 2) * 2 * R / 65536 - R;
                    P += 18;
                }
            }
            return C;
        }
        static void Toward(const Coefs& C, const float N[3], float Rgb[3])
        {
            const float X = N[0], Y = N[1], Z = N[2], B[9] = { 1, X, Y, Z, X * Z, Y * Z, X * Y, 3 * Z * Z - 1, X * X - Y * Y };
            for (size_t Ch = 0; Ch < 3; Ch++)
            {
                float Sum = 0;
                for (size_t K = 0; K < 9; K++) Sum += C[Ch * 9 + K] * B[K];
                Rgb[Ch] = (std::max)(Sum, 0.0f);
            }
        }

        // the four probes nearest to P, by their squared distance (a choice: the game picks them by the tetrahedron P is in,
        // and by what each sees of it)
        Coefs Near(const float P[3]) const
        {
            std::array<std::pair<float, size_t>, 4> Best;
            Best.fill({ 1e30f, 0 });
            for (size_t K = 0; K < Probes.size(); K++)
            {
                const float A = Probes[K].At[0] - P[0], B = Probes[K].At[1] - P[1], C = Probes[K].At[2] - P[2], D = A * A + B * B + C * C;
                if (D >= Best[3].first) continue;
                Best[3] = { D, K };
                for (size_t J = 3; J > 0 && Best[J].first < Best[J - 1].first; J--) std::swap(Best[J], Best[J - 1]);
            }
            Coefs Out{};
            float Weight = 0;
            for (const auto& [D, K] : Best)
            {
                if (D >= 1e30f) continue;
                const float W = 1 / (D + 1);
                for (size_t J = 0; J < Out.size(); J++) Out[J] += Probes[K].C[J] * W;
                Weight += W;
            }
            for (float& V : Out) V = Weight > 0 ? V / Weight : 0;
            return Out;
        }

        // the points around P, by their distance; else the nearest within three
        Coefs Around(const float P[3]) const
        {
            if (!Probes.empty()) return Near(P);
            const float G[3] = { P[0] / 32 + 4096, P[1] / 32 + 4096, P[2] / 64 + 2048 };
            const int32_t B[3] = { (int32_t)std::floor(G[0]), (int32_t)std::floor(G[1]), (int32_t)std::floor(G[2]) };
            Coefs Out{};
            float Weight = 0;
            for (int C = 0; C < 8; C++)
            {
                const int32_t I[3] = { B[0] + (C & 1), B[1] + (C >> 1 & 1), B[2] + (C >> 2 & 1) };
                float W = 1;
                for (int K = 0; K < 3; K++) W *= 1 - std::fabs(G[K] - (float)I[K]);
                const uint32_t Entry = W > 1e-3f ? EntryAt(I) : 0;
                if (!Entry) continue;
                const Coefs One = Read(Entry);
                for (size_t K = 0; K < Out.size(); K++) Out[K] += One[K] * W;
                Weight += W;
            }
            if (Weight > 0)
            {
                for (float& V : Out) V /= Weight;
                return Out;
            }
            float Best = 1e9f;
            uint32_t Nearest = 0;
            for (int32_t Dz = -3; Dz <= 4; Dz++)
                for (int32_t Dy = -3; Dy <= 4; Dy++)
                    for (int32_t Dx = -3; Dx <= 4; Dx++)
                    {
                        const int32_t I[3] = { B[0] + Dx, B[1] + Dy, B[2] + Dz };
                        const float A = (float)I[0] - G[0], Bb = (float)I[1] - G[1], Cc = 2 * ((float)I[2] - G[2]), D = A * A + Bb * Bb + Cc * Cc;
                        if (D >= Best) continue;
                        if (const uint32_t Entry = EntryAt(I)) Best = D, Nearest = Entry;
                    }
            return Nearest ? Read(Nearest) : Outside;
        }
        void Irradiance(const float P[3], const float N[3], float Rgb[3]) const override { Toward(Around(P), N, Rgb); }

        bool InstanceCube(const Maps::Instance& In, const float Centre[3], const float[3], float Cube[18]) const override
        {
            const auto It = In.LightIndex < 0 ? Models.end() : Models.find(In.LightIndex);
            if (It != Models.end() && It->second.Flat)
            {
                for (int K = 0; K < 18; K++) Cube[K] = It->second.Rgb[K % 3];
                return true;
            }
            const Coefs C = It == Models.end() ? Around(Centre) : It->second.Own ? It->second.C : Read(It->second.Entry);
            for (int F = 0; F < 6; F++)
            {
                float N[3] = { 0, 0, 0 };
                N[F / 2] = F % 2 ? -1.0f : 1.0f;
                Toward(C, N, Cube + F * 3);
            }
            return true;
        }

        Coefs Outside{};   // past the grid: the mean of the palette's entries the static models name (a choice)
        uint32_t LightBits = 0;

    private:
        void SkipLights(Bits& B, uint32_t Flags) const { ReadHead(B, Flags >> 3, LightBits, 1); }
    };

    // A probe (nine coefficients of the incoming light a channel, the D3DX signs) as the light it gives a face: each band times
    // its cosine lobe's share (1, 2/3, 1/4), in the palette's order. Infinite Warfare's lprobe_* (vertex shader e2a9dc02e251330a)
    Coefs OfProbe(ByteView Z, int64_t P)
    {
        constexpr float First = 0.282095f, Second = 0.488603f * 2 / 3, Third = 1.092548f / 4;
        Coefs Out{};
        for (size_t Ch = 0; Ch < 3; Ch++)
        {
            float S[9];
            for (int K = 0; K < 9; K++)
            {
                S[K] = Half(Z, P + ((int64_t)Ch * 9 + K) * 2);
                if (!std::isfinite(S[K])) return {};
            }
            const float C[9] = { First * S[0],  -Second * S[3], -Second * S[1],          Second * S[2],          -Third * S[7],
                                 -Third * S[5], Third * S[4],   0.315392f / 4 * S[6], 0.546274f / 4 * S[8] };
            std::copy(C, C + 9, Out.begin() + (std::ptrdiff_t)(Ch * 9));
        }
        return Out;
    }
    constexpr int64_t ProbeSize = 64;

    // WWII's and Infinite Warfare's probes, and those of each static model; false when there are none
    bool ReadProbes(const Source& S, const Layout& L, Light& Out)
    {
        const auto& Z = S.Zone;
        const int64_t List = S.World + L.Probes, Data = S.Target(List + L.ProbeData), Places = S.Target(List + L.ProbePlaces);
        const uint32_t Count = At<uint32_t>(Z, List + L.ProbeCount);
        const auto Holds = [&Z](int64_t P, uint64_t N, int64_t Size) { return P >= 0 && N != 0 && (uint64_t)P + N * (uint64_t)Size <= Z.size(); };
        if (!Holds(Data, Count, ProbeSize) || !Holds(Places, Count, 12)) return false;
        Out.Probes.resize(Count);
        for (uint32_t K = 0; K < Count; K++)
        {
            Out.Probes[K].C = OfProbe(Z, Data + K * ProbeSize);
            for (int J = 0; J < 3; J++) Out.Probes[K].At[J] = At<float>(Z, Places + (int64_t)K * 12 + J * 4);
        }
        const int64_t Own = L.OwnProbe < 0 ? -1 : S.Target(List + L.OwnData);
        const uint32_t OwnCount = L.OwnProbe < 0 ? 0 : At<uint32_t>(Z, List + L.OwnCount);
        const int64_t Boxes = L.Boxes < 0 ? -1 : S.Target(List + L.Boxes + 8), Held = L.Boxes < 0 ? -1 : S.Target(List + L.BoxProbes + 8);
        const uint32_t BoxCount = L.Boxes < 0 ? 0 : At<uint32_t>(Z, List + L.Boxes), HeldCount = L.Boxes < 0 ? 0 : At<uint32_t>(Z, List + L.BoxProbes);
        const int64_t Lit = L.Light < 0 ? -1 : S.Target(S.World + L.Light);
        for (uint32_t K = 0; S.Models >= 0 && K < S.ModelCount; K++)
        {
            const int64_t Rec = S.Models + (int64_t)K * S.ModelSize;
            Light::Kept M;
            M.Own = true;
            if (Holds(Own, OwnCount, ProbeSize))
            {
                const uint32_t Number = At<uint32_t>(Z, Rec + L.OwnProbe);
                if (Number >= OwnCount) continue;
                M.C = OfProbe(Z, Own + (int64_t)Number * ProbeSize);
            }
            else if (Holds(Boxes, BoxCount, 64) && Holds(Held, HeldCount, ProbeSize) && Lit >= 0 && (At<uint16_t>(Z, Rec + L.Flags) & 0x40))
            {
                const uint32_t Number = At<uint32_t>(Z, Lit + (int64_t)K * 0x18);
                if (Number >= BoxCount) continue;
                const int64_t Box = Boxes + (int64_t)Number * 64;
                const uint32_t First = At<uint32_t>(Z, Box);
                const uint64_t Many = (uint64_t)At<uint16_t>(Z, Box + 4) * At<uint16_t>(Z, Box + 6) * At<uint32_t>(Z, Box + 8);
                if (Many == 0 || First + Many > HeldCount) continue;
                // the mean of the box's (a simplification: the game takes them at each point of the model)
                for (uint64_t J = 0; J < Many; J++)
                {
                    const Coefs One = OfProbe(Z, Held + (int64_t)(First + J) * ProbeSize);
                    for (size_t C = 0; C < One.size(); C++) M.C[C] += One[C] / (float)Many;
                }
            }
            else continue;
            Out.Models.emplace(K, M);
            S.Count("map_light_models_probe", 1);
        }
        return true;
    }

    template <class T>
    bool Copy(const Source& S, int64_t Field, uint64_t N, std::vector<T>& Out)
    {
        const int64_t From = S.Target(Field);
        if (From < 0 || N == 0 || (uint64_t)From + N * sizeof(T) > S.Zone.size()) return false;
        Out.resize(N);
        std::memcpy(Out.data(), S.Zone.data() + From, N * sizeof(T));
        return true;
    }

    // a static model's part of a lightmap page: the mean of its lit texels' light on a face of the page's own normal
    bool PageMean(const Maps::MapScene& Scene, uint32_t Page, const float Rect[4], float Rgb[3])
    {
        for (const Maps::Lightmap& L : Scene.Lightmaps)
        {
            if (L.Index != (int)Page || L.Ambient.size() != (size_t)L.Width * L.Height * 3 || L.Slope.size() != (size_t)L.Width * L.Height * 2) continue;
            const auto Clip = [](float V, uint32_t N) { return (uint32_t)std::clamp(V * (float)N, 0.0f, (float)(N - 1)); };
            double Sum[3] = {};
            size_t Lit = 0;
            for (uint32_t Y = Clip(Rect[1], L.Height); Y <= Clip(Rect[1] + Rect[3], L.Height); Y++)
                for (uint32_t X = Clip(Rect[0], L.Width); X <= Clip(Rect[0] + Rect[2], L.Width); X++)
                {
                    const size_t K = (size_t)Y * L.Width + X;
                    const float *A = &L.Ambient[K * 3], *B = &L.Highlight[K * 3];
                    if (A[0] + A[1] + A[2] + B[0] + B[1] + B[2] <= 0) continue;
                    const float Dx = (float)L.Slope[K * 2] / 127.5f - 1, Dy = (float)L.Slope[K * 2 + 1] / 127.5f - 1;
                    const float Dz = std::sqrt((std::max)(0.0f, 1 - Dx * Dx - Dy * Dy));
                    for (int C = 0; C < 3; C++) Sum[C] += A[C] + B[C] * Dz;
                    Lit++;
                }
            for (int C = 0; C < 3 && Lit; C++) Rgb[C] = (float)(Sum[C] / (double)Lit);
            return Lit != 0;
        }
        return false;
    }
}

std::shared_ptr<Maps::BakedLight> Read(const Source& S, const Layout& L, Maps::MapScene& Scene)
{
    if ((L.Grid < 0 && L.Probes < 0) || S.World < 0) return nullptr;
    const auto& Z = S.Zone;
    const int64_t G = S.World + L.Grid, T = G + L.Tree;
    auto Out = std::make_shared<Light>();
    Out->Title = S.Title;
    if (L.Probes >= 0) return ReadProbes(S, L, *Out) ? Out : nullptr;
    Out->Byte = At<int8_t>(Z, G + L.Limits), Out->Twelve = At<int8_t>(Z, G + L.Limits + 1);
    if (!Copy(S, G + L.Addresses, At<uint32_t>(Z, G + L.Entries), Out->Addresses) || !Copy(S, G + L.Stream, At<uint32_t>(Z, G + L.StreamSize), Out->Stream))
        return nullptr;
    // GfxLightGridTree: its depth (after the stage's number), node count 4, bounds 0xc and 0x18, the index bits of
    // colours 0x30 and lights 0x34, nodes 0x38, leaf bytes 0x40, leaves 0x48
    Out->Depth = At<uint8_t>(Z, T + (L.Older ? 0 : 1)), Out->SizeBits = L.Older ? 6 : 7;
    for (int K = 0; K < 3; K++) Out->Min[K] = At<int32_t>(Z, T + 0xc + K * 4), Out->Max[K] = At<int32_t>(Z, T + 0x18 + K * 4);
    Out->IndexBits = At<uint32_t>(Z, T + 0x30), Out->LightBits = At<uint32_t>(Z, T + 0x34);
    if (Out->Depth > 20 || Out->IndexBits > 32 || Out->LightBits > 32 || !Copy(S, T + 0x38, At<uint32_t>(Z, T + 4), Out->Nodes) ||
        !Copy(S, T + 0x48, At<uint32_t>(Z, T + 0x40), Out->Leaves))
    {
        Out->Nodes.clear();
        S.Count("map_light_tree_unread", 1);
    }

    std::unordered_map<int64_t, std::vector<float>> Vertices;
    double Mean[27] = {};
    size_t Named = 0;
    const int64_t Kept = L.Light < 0 ? -1 : S.Target(S.World + L.Light);
    for (uint32_t K = 0; Kept >= 0 && S.Models >= 0 && K < S.ModelCount; K++)
    {
        const uint16_t Flags = At<uint16_t>(Z, S.Models + (int64_t)K * S.ModelSize + L.Flags);
        const int64_t P = Kept + (int64_t)K * 0x18;
        Light::Kept M;
        if (Flags & 0x40)   // the grid's: {.., its palette entry 8, what the sun reaches of it 0xc}
        {
            M.Entry = At<uint32_t>(Z, P + 8);
            if (M.Entry == 0 || M.Entry >= Out->Addresses.size()) continue;
            const Coefs C = Out->Read(M.Entry);
            for (size_t J = 0; J < C.size(); J++) Mean[J] += C[J];
            Named++;
            S.Count("map_light_models_grid", 1);
        }
        else if (Flags & 0x80)   // each vertex's, 20 bytes: what lights reach it, the ambient and the highlight, the tangent-space
        {                        // direction's x and y in their alphas
            const int64_t V = S.Target(P);
            const uint32_t Count = At<uint32_t>(Z, P + 0x10);
            if (V < 0 || Count == 0 || (uint64_t)V + (uint64_t)Count * 20 > Z.size()) continue;
            std::vector<float>& Own = Vertices[K];
            Own.resize((size_t)Count * 3);
            for (uint32_t J = 0; J < Count; J++)
            {
                const int64_t A = V + (int64_t)J * 20 + 4, B = A + 8;
                const float Dx = Half(Z, A + 6), Dy = Half(Z, B + 6), Dz = std::sqrt((std::max)(0.0f, 1 - Dx * Dx - Dy * Dy));
                for (int C = 0; C < 3; C++) Own[(size_t)J * 3 + C] = (std::max)(0.0f, Half(Z, A + C * 2) + Half(Z, B + C * 2) * Dz);
            }
            S.Count("map_light_models_vertex", 1);
            continue;
        }
        else if (Flags & 0x100)   // a part of a lightmap page: offset, scale, page
        {
            float Rect[4];
            for (int C = 0; C < 4; C++) Rect[C] = At<float>(Z, P + C * 4);
            M.Flat = PageMean(Scene, At<uint32_t>(Z, P + 0x10), Rect, M.Rgb);
            if (!M.Flat) continue;
            S.Count("map_light_models_lightmap", 1);
        }
        else if (Flags & 0x20)   // the ground's, one light
        {
            for (int C = 0; C < 3; C++) M.Rgb[C] = (std::max)(0.0f, Half(Z, P + C * 2));
            M.Flat = true;
            S.Count("map_light_models_ground", 1);
        }
        else continue;
        Out->Models.emplace(K, M);
    }
    for (size_t J = 0; J < 27 && Named; J++) Out->Outside[J] = (float)(Mean[J] / (double)Named);
    for (Maps::Instance& In : Scene.StaticInstances)
        if (const auto It = Vertices.find(In.LightIndex); It != Vertices.end()) In.VertexLight = It->second;
    return Out;
}
}
