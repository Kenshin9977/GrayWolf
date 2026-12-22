#include "stdafx.h"

#include "IwSplines.h"

#include "MapLive.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace IwSplines
{
    using Maps::SplineBend;
    using Maps::SplineSegment;

    namespace
    {
        template <class T> T Get(ByteView Img, int64_t At)
        {
            T V{};
            if (At >= 0 && (uint64_t)At + sizeof(T) <= Img.size()) std::memcpy(&V, Img.data() + At, sizeof(T));
            return V;
        }
        uint32_t Field(ByteView Img, int64_t Record, Bits B)
        {
            if (B.Width == 0) return 0;
            const uint32_t W = Get<uint32_t>(Img, Record + B.Word * 4) >> B.Shift;
            return B.Width >= 32 ? W : W & ((1u << B.Width) - 1);
        }
        float Share(ByteView Img, int64_t Record, Bits B) { return (float)((double)Field(Img, Record, B) / (double)((1ull << B.Width) - 1)); }

        // A quaternion's three smaller components (each over [-1, 1] / sqrt 2) and which one is left out
        void Quaternion(uint32_t Largest, float A, float B, float C, float Q[4])
        {
            const float M = std::sqrt((std::max)(0.0f, 1.0f - A * A - B * B - C * C));
            switch (Largest)
            {
            case 0: Q[0] = M, Q[1] = A, Q[2] = C, Q[3] = B; break;
            case 1: Q[0] = A, Q[1] = M, Q[2] = C, Q[3] = B; break;
            case 2: Q[0] = A, Q[1] = B, Q[2] = M, Q[3] = C; break;
            default: Q[0] = A, Q[1] = B, Q[2] = C, Q[3] = M; break;
            }
        }
        float Part(uint32_t V, float Most) { return ((float)V / Most * 2.0f - 1.0f) * 0.70710677f; }

        // Black Ops 6's; the others are it with what they moved
        Packing BlackOps6Packing()
        {
            Packing P;
            P.InstanceSize = 20, P.SegmentSize = 88, P.TableSize = 0x5310;
            P.Along = 0x2000, P.Scale = 0x4000, P.Up = 0x4200, P.Left = 0x4600, P.Angles = 0x4e00, P.Ranges = 0x5208;
            P.Instance = { .Axis = { 1, 23, 3 }, .Scale = { 1, 0, 7 }, .Left = { 0, 0, 9 }, .Up = { 1, 7, 8 }, .Along = { 4, 11, 11 }, .Stretch = { 0, 9, 20 },
                           .Start = { 3, 5, 20 }, .First = { 2, 0, 17 }, .Count = { 1, 26, 6 }, .Fixed = { 4, 22, 1 }, .Angles = { 3, 0, 5 }, .Table = { 4, 24, 8 } };
            P.Segment = { .Start = { 15, 0, 20 }, .Length = { 1, 0, 20 },
                          .Curve = { { 8, 16, 6 }, { 8, 22, 5 }, { 8, 27, 5 }, { 2, 0, 19 }, { 0, 16, 16 }, { 3, 0, 16 },
                                     { 3, 16, 16 }, { 4, 0, 16 }, { 4, 16, 16 }, { 20, 0, 16 }, { 5, 0, 16 }, { 20, 16, 16 } },
                          .Tangent = { { 5, 16, 16 }, { 6, 0, 16 }, { 6, 16, 16 }, { 7, 0, 16 }, { 7, 16, 16 }, { 8, 0, 16 }, { 9, 0, 20 }, { 10, 0, 20 }, { 11, 0, 18 } },
                          .Bank = { { 16, 0, 16 }, { 16, 16, 16 }, { 21, 0, 16 }, { 21, 16, 16 } }, .Aligned = 19, .Turn = { 17, 18 } };
            return P;
        }
        // Black Ops 6's campaign: 8 bits for the sideways offset (9 in multiplayer), Modern Warfare III's segments. Its zones hold no
        // shader: read from the values, checked by the bounds the game keeps for each of its bent models
        Packing BlackOps6CampaignPacking()
        {
            Packing P = BlackOps6Packing();
            P.SegmentSize = 84, P.TableSize = 0x4f10, P.Angles = 0x4a00, P.Ranges = 0x4e08;
            P.Instance.Left = { 0, 0, 8 }, P.Instance.Stretch = { 0, 8, 20 };
            const Bits Bank[4] = { { 9, 20, 12 }, { 10, 20, 12 }, { 11, 18, 14 }, { 15, 20, 12 } };
            std::copy(Bank, Bank + 4, P.Segment.Bank);
            return P;
        }
        Packing BlackOps7Packing()
        {
            Packing P = BlackOps6Packing();
            P.TableSize = 0x5520, P.Ranges = 0x5410;
            P.Instance = { .Axis = { 1, 22, 3 }, .Scale = { 1, 25, 7 }, .Left = { 2, 11, 9 }, .Up = { 1, 6, 8 }, .Along = { 0, 0, 11 }, .Stretch = { 0, 11, 20 },
                           .Start = { 3, 0, 20 }, .First = { 4, 0, 18 }, .Count = { 4, 18, 6 }, .Fixed = { 0, 31, 1 }, .Angles = { 1, 0, 6 }, .Table = { 4, 24, 8 } };
            P.Segment.Curve[0] = { 1, 20, 6 }, P.Segment.Curve[1] = { 1, 26, 5 }, P.Segment.Curve[2] = { 2, 19, 5 };
            P.Segment.Tangent[3] = { 7, 0, 17 }, P.Segment.Tangent[4] = { 8, 16, 16 };
            return P;
        }
        Packing ModernWarfare4Packing()
        {
            Packing P = BlackOps7Packing();
            P.TableSize = 0x5720, P.Ranges = 0x5610;
            return P;
        }
        Packing ModernWarfareIIIPacking()
        {
            Packing P = BlackOps6Packing();
            P.SegmentSize = 84, P.TableSize = 0x2d00;
            P.Along = 0x1000, P.Scale = 0x2000, P.Up = 0x2200, P.Left = 0x2400, P.Angles = 0x2800, P.Ranges = 0x2c08;
            P.Instance = { .Axis = { 1, 22, 3 }, .Scale = { 1, 0, 7 }, .Left = { 0, 0, 8 }, .Up = { 1, 7, 7 }, .Along = { 4, 10, 10 }, .Stretch = { 0, 8, 16 },
                           .Start = { 3, 6, 20 }, .First = { 2, 0, 16 }, .Count = { 1, 25, 6 }, .Fixed = { 3, 0, 1 }, .Angles = { 3, 1, 5 }, .Table = { 4, 20, 12 } };
            const Bits Bank[4] = { { 9, 20, 12 }, { 10, 20, 12 }, { 11, 18, 14 }, { 15, 20, 12 } };
            std::copy(Bank, Bank + 4, P.Segment.Bank);
            return P;
        }
        Packing ModernWarfareIIPacking()
        {
            Packing P = ModernWarfareIIIPacking();
            P.InstanceSize = 16, P.SegmentSize = 80, P.TableSize = 0x1200;
            P.Along = 0x400, P.Scale = 0x800, P.Up = 0x900, P.Left = 0xb00, P.Angles = 0xf00, P.Ranges = 0x1108;
            P.Instance = { .Axis = { 1, 21, 3 }, .Scale = { 1, 0, 6 }, .Left = { 1, 13, 8 }, .Up = { 1, 6, 7 }, .Along = { 0, 24, 8 }, .Stretch = { 0, 8, 16 },
                           .Start = { 3, 5, 20 }, .First = { 2, 0, 16 }, .Count = { 1, 24, 6 }, .Fixed = { 3, 0, 1 }, .Angles = { 3, 1, 4 } };
            P.Segment.Curve[9] = { 1, 20, 12 }, P.Segment.Curve[11] = { 2, 19, 13 };
            return P;
        }
    }

    const Layout& ModernWarfare2019()
    {
        static const Layout L{ .FloatInstanceSize = 48, .FloatSegmentSize = 192, .InstanceCount = 0x24, .SegmentCount = 0x28, .Instances = 0x400, .Segments = 0x448,
                               .Bounds = 0x490, .Placed = 0x78, .PlacedSize = 8, .PlacedAt = 4, .PlacedMask = 0xffff };
        return L;
    }
    const Layout& Vanguard()
    {
        static const Layout L{ .FloatInstanceSize = 64, .FloatSegmentSize = 224, .InstanceCount = 0x3c, .SegmentCount = 0x40, .Instances = 0x448, .Segments = 0x490,
                               .Bounds = 0x4d8, .Placed = 0xa0, .PlacedSize = 8, .PlacedAt = 4, .PlacedMask = 0xffff };
        return L;
    }
    const Layout& ModernWarfareII()
    {
        static const Packing P = ModernWarfareIIPacking();
        static const Layout L{ .Packed = &P, .InstanceCount = 0x20, .SegmentCount = 0x28, .Instances = 0x1330, .Segments = 0x1350, .Bounds = 0x1360, .Table = 0x12c,
                               .TableInline = true, .Placed = 0x98, .PlacedSize = 8, .PlacedAt = 4, .PlacedMask = 0xffff };
        return L;
    }
    const Layout& ModernWarfareIII()
    {
        static const Packing P = ModernWarfareIIIPacking();
        static const Layout L{ .Packed = &P, .InstanceCount = 0x20, .SegmentCount = 0x28, .Instances = 0x140, .Segments = 0x160, .Bounds = 0x170, .Table = 0x130,
                               .Placed = 0x98, .PlacedSize = 8, .PlacedAt = 4, .PlacedMask = 0xffff };
        return L;
    }
    const Layout& BlackOps6()
    {
        static const Packing P = BlackOps6Packing();
        static const Layout L{ .Packed = &P, .InstanceCount = 0x24, .SegmentCount = 0x2c, .Instances = 0x5490, .Segments = 0x54b0, .Bounds = 0x54c0, .Table = 0x170,
                               .Placed = 0xc8, .PlacedSize = 12, .PlacedAt = 4, .PlacedMask = 0xfffff };
        return L;
    }
    const Layout& BlackOps6Campaign()
    {
        static const Layout L = [] {
            static const Packing P = BlackOps6CampaignPacking();
            Layout C = BlackOps6();
            C.Packed = &P;
            C.Instances = 0x5078, C.Segments = 0x5098, C.Bounds = 0x50a8, C.Table = 0x158, C.Placed = 0xb0;
            return C;
        }();
        return L;
    }
    // (a placement's number counts from the first spline placement: BO7Family's ReadMap)
    const Layout& BlackOps7()
    {
        static const Packing P = BlackOps7Packing();
        static const Layout L{ .Packed = &P, .InstanceCount = 0x38, .SegmentCount = 0x40, .Instances = 0x5720, .Segments = 0x5740, .Bounds = 0x5750, .Table = 0x1f0,
                               .Placed = 0xf8, .PlacedSize = 4, .PlacedAt = 0, .PlacedMask = 0xffffffff };
        return L;
    }
    const Layout& ModernWarfare4()
    {
        static const Packing P = ModernWarfare4Packing();
        static const Layout L{ .Packed = &P, .InstanceCount = 0x38, .SegmentCount = 0x40, .Instances = 0x5920, .Segments = 0x5940, .Bounds = 0x5950, .Table = 0x1f0,
                               .Placed = 0xf8, .PlacedSize = 4, .PlacedAt = 0, .PlacedMask = 0xffffffff };
        return L;
    }

    Reader::Reader(ByteView Image, int64_t Dpvs, const Layout& Where, const std::function<int64_t(int64_t)>& Follow, int64_t Shift) : Img(Image), L(Where)
    {
        const uint64_t InSize = (uint64_t)(L.Packed ? L.Packed->InstanceSize : L.FloatInstanceSize), SgSize = (uint64_t)(L.Packed ? L.Packed->SegmentSize : L.FloatSegmentSize);
        const uint32_t N = Get<uint32_t>(Img, Dpvs + L.InstanceCount), M = Get<uint32_t>(Img, Dpvs + L.SegmentCount);
        Dpvs += Shift;
        InstanceAt = Follow(Dpvs + L.Instances), SegmentAt = Follow(Dpvs + L.Segments), BoundsAt = Follow(Dpvs + L.Bounds), PlacedAt = Follow(Dpvs + L.Placed);
        TableAt = L.Packed == nullptr ? 0 : L.TableInline ? Dpvs + L.Table : Follow(Dpvs + L.Table);
        const auto Holds = [&](int64_t At, uint64_t Bytes) { return At >= 0 && (uint64_t)At + Bytes <= Img.size(); };
        // (record 0 stands for none)
        if (N < 2 || M == 0 || !Holds(InstanceAt, N * InSize) || !Holds(SegmentAt, M * SgSize) || !Holds(TableAt, L.Packed ? (uint64_t)L.Packed->TableSize : 0)) return;
        Instances = N, SegmentCount = M;
        if (!Holds(BoundsAt, (uint64_t)N * 24)) BoundsAt = -1;
    }

    uint32_t Reader::InstanceOf(uint32_t Placement) const
    {
        if (Instances == 0 || PlacedAt < 0) return 0;
        const uint32_t N = Get<uint32_t>(Img, PlacedAt + (int64_t)Placement * L.PlacedSize + L.PlacedAt) & L.PlacedMask;
        return N < Instances ? N : 0;
    }

    void Reader::Add(Maps::MapScene& Scene, Maps::Instance In, uint32_t Placement) const
    {
        const uint32_t N = InstanceOf(Placement);
        if (N != 0) In.Bend = Bend(N);
        (N != 0 ? Scene.SplinedInstances : Scene.StaticInstances).push_back(std::move(In));
    }

    bool Reader::ReadSegment(uint32_t N, SplineSegment& Out) const
    {
        const Packing& K = *L.Packed;
        const auto& F = K.Segment;
        const int64_t P = SegmentAt + (int64_t)N * K.SegmentSize, R = TableAt + K.Ranges;
        const auto Ranged = [&](int64_t Pair, Bits B) { return Get<float>(Img, R + Pair) + Share(Img, P, B) * Get<float>(Img, R + Pair + 4); };
        Out.Start = Share(Img, P, F.Start) * Get<float>(Img, R + 8), Out.Length = Share(Img, P, F.Length) * Get<float>(Img, R + 12);
        for (int I = 0; I < 12; I++) Out.Curve[I / 3][I % 3] = Ranged(16 + I * 8, F.Curve[I]);
        for (int I = 0; I < 9; I++) Out.Tangent[I / 3][I % 3] = Ranged(112 + I * 8, F.Tangent[I]);
        for (int I = 0; I < 4; I++) Out.Bank[I] = Ranged(184 + I * 8, F.Bank[I]);
        for (int I = 0; I < 2; I++)
        {
            const uint32_t W = Get<uint32_t>(Img, P + F.Turn[I] * 4);
            Quaternion(W & 3, Part(W >> 2 & 0x3ff, 1022), Part(W >> 12 & 0x3ff, 1022), Part(W >> 22, 1022), Out.Turn[I]);
        }
        float Q[4];
        const uint32_t W = Get<uint32_t>(Img, P + F.Aligned * 4);
        Quaternion(W & 3, Part(W >> 2 & 0x7fff, 32766), Part(W >> 17, 32766), Part(Get<uint16_t>(Img, P), 65534), Q);
        Maps::AxisFromQuat(Q, Out.ToAligned);
        for (int I = 0; I < 9; I++) Out.ToWorld[I] = Out.ToAligned[I % 3 * 3 + I / 3];
        for (int I = 0; I < 3; I++) Out.Origin[I] = Get<float>(Img, P + 48 + I * 4);
        return Out.Length > 0;
    }

    std::shared_ptr<const SplineBend> Reader::Bend(uint32_t N) const
    {
        if (N == 0 || N >= Instances) return nullptr;
        std::shared_ptr<SplineBend> Out;
        if (L.Packed == nullptr)
            Out = Maps::SplineBuffers{ L.FloatInstanceSize, L.FloatSegmentSize, Img, InstanceAt, SegmentAt, Instances, SegmentCount }.Bend(N);
        else
            Out = Unpacked(N);
        if (Out && BoundsAt >= 0)
            for (int K = 0; K < 3; K++)
                Out->Centre[K] = Get<float>(Img, BoundsAt + (int64_t)N * 24 + K * 4), Out->Half[K] = Get<float>(Img, BoundsAt + (int64_t)N * 24 + 12 + K * 4);
        return Out;
    }

    std::shared_ptr<SplineBend> Reader::Unpacked(uint32_t N) const
    {
        const Packing& K = *L.Packed;
        const auto& F = K.Instance;
        const int64_t P = InstanceAt + (int64_t)N * K.InstanceSize, R = TableAt + K.Ranges;
        const auto Named = [&](int64_t Table, Bits B) { return Get<float>(Img, TableAt + Table + (int64_t)Field(Img, P, B) * 4); };
        if (Field(Img, P, F.Table) != 0) return nullptr;   // another zone's ranges
        auto Out = std::make_shared<SplineBend>();
        Out->Number = (int)N;
        Out->Axis = (int)Field(Img, P, F.Axis), Out->Scale = Named(K.Scale, F.Scale);
        Out->Offset[0] = -Named(K.Along, F.Along), Out->Offset[1] = Named(K.Left, F.Left), Out->Offset[2] = Named(K.Up, F.Up);
        Out->Stretch = Get<float>(Img, R) + Share(Img, P, F.Stretch) * Get<float>(Img, R + 4);
        Out->Start = Share(Img, P, F.Start) * Get<float>(Img, R + 8);
        const uint32_t First = Field(Img, P, F.First), End = First + (std::max)(Field(Img, P, F.Count), 1u);
        Out->UpFrom = Field(Img, P, F.Fixed) ? SplineBend::Up::Fixed : SplineBend::Up::Turned;
        const int64_t A = TableAt + K.Angles + (int64_t)Field(Img, P, F.Angles) * K.AngleSize;
        for (int I = 0; I < 3; I++) Out->Angles[I] = Get<float>(Img, A + I * 4);
        if (End > SegmentCount) return nullptr;
        Out->Segments.resize(End - First);
        for (uint32_t I = First; I < End; I++)
            if (!ReadSegment(I, Out->Segments[I - First])) return nullptr;
        return Out;
    }
}
