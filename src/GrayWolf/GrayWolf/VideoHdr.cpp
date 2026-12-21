#include "stdafx.h"

#include "VideoHdr.h"
#include "VideoRefs.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <cstring>
#include <numeric>

namespace Video::Hdr
{
    namespace
    {
        // SMPTE ST 2084: signal [0, 1] -> nits
        double PqEotf(double E)
        {
            constexpr double M1 = 2610.0 / 16384, M2 = 2523.0 / 32, C1 = 3424.0 / 4096, C2 = 2413.0 / 128, C3 = 2392.0 / 128;
            const double P = std::pow(std::clamp(E, 0.0, 1.0), 1 / M2);
            return 10000 * std::pow(std::max(P - C1, 0.0) / (C2 - C3 * P), 1 / M1);
        }

        using M3 = std::array<std::array<double, 3>, 3>;
        M3 Mul(const M3& A, const M3& B)
        {
            M3 R{};
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 3; J++)
                    for (int K = 0; K < 3; K++) R[I][J] += A[I][K] * B[K][J];
            return R;
        }
        M3 Inverse(const M3& A)
        {
            const double D = A[0][0] * (A[1][1] * A[2][2] - A[1][2] * A[2][1]) - A[0][1] * (A[1][0] * A[2][2] - A[1][2] * A[2][0])
                           + A[0][2] * (A[1][0] * A[2][1] - A[1][1] * A[2][0]);
            M3 R{};
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 3; J++)
                {
                    const int I1 = (J + 1) % 3, I2 = (J + 2) % 3, J1 = (I + 1) % 3, J2 = (I + 2) % 3;
                    R[I][J] = (A[I1][J1] * A[I2][J2] - A[I1][J2] * A[I2][J1]) / D;
                }
            return R;
        }

        // BT.2100: linear BT.2020 RGB -> LMS, L'M'S' -> ICtCp; ITU-R BT.2087: linear BT.2020 -> BT.709
        constexpr M3 kLmsFrom2020{ { { 1688 / 4096.0, 2146 / 4096.0, 262 / 4096.0 }, { 683 / 4096.0, 2951 / 4096.0, 462 / 4096.0 }, { 99 / 4096.0, 309 / 4096.0, 3688 / 4096.0 } } };
        constexpr M3 kIctcpFromLmsp{ { { 0.5, 0.5, 0 }, { 6610 / 4096.0, -13613 / 4096.0, 7003 / 4096.0 }, { 17933 / 4096.0, -17390 / 4096.0, -543 / 4096.0 } } };
        constexpr M3 k709From2020{ { { 1.6605, -0.5876, -0.0728 }, { -0.1246, 1.1329, -0.0083 }, { -0.0182, -0.1006, 1.1187 } } };

        // The chroma codes' scale: 192 codes a unit of Ct/Cp (fitted on the hospital pair; 176..224 alike)
        constexpr double kChromaScale = 192;
        // SDR white in nits (BT.2408's HDR reference white)
        constexpr double kWhite = 203;
        constexpr int kPqSize = 16384, kEncodeSize = 16384;
        // The chroma codes around grey the cube holds (each way); outside it a pixel is computed
        constexpr int kCube = 128;

        // Hable's filmic curve (Uncharted 2), exposure 2, white at the film's peak
        double Hable(double X)
        {
            constexpr double A = 0.15, B = 0.50, C = 0.10, D = 0.20, E = 0.02, F = 0.30;
            return (X * (A * X + C * B) + D * E) / (X * (A * X + B) + D * F) - E / F;
        }
        double ToneMap(double X, double White) { return Hable(2 * X) / Hable(2 * White); }

        M3 Lms709;   // L M S -> linear BT.709 (built once)
        M3 Rgb2020FromLms;   // LMS -> linear BT.2020 (built once)
        float LmspFrom[3][2];   // L' = I + a Ct + b Cp, M' = I + c Ct + d Cp, S' = I + e Ct + f Cp

        // the matrices above, built once (any thread)
        void Matrices()
        {
            static const bool Once = [] {
                const M3 Lmsp = Inverse(kIctcpFromLmsp);
                for (int R = 0; R < 3; R++) { LmspFrom[R][0] = (float)Lmsp[R][1]; LmspFrom[R][1] = (float)Lmsp[R][2]; }
                Lms709 = Mul(k709From2020, Inverse(kLmsFrom2020));
                Rgb2020FromLms = Inverse(kLmsFrom2020);
                return true;
            }();
            (void)Once;
        }

    }

    // What the rows read (Mapper::Rows)
    struct Tables
    {
        const float* Pq; const uint8_t* Encode; const float* Intensity; const float* Gain; const float* Ct; const float* Cp;
        float M[9];      // LMS -> linear BT.709
        float Lmsp[6];   // Ct, Cp weights of L', M', S'
        const uint32_t* Cube; int Ct0, Cp0;   // RGB by [Ct - Ct0][Cp - Cp0][luma], kCube chroma codes each way
    };

    namespace
    {

        // One pixel: I, the chroma's share of L'M'S', its alpha -> RGBA (bytes R, G, B, A)
        inline uint32_t Pixel(const Tables& T, uint8_t Yc, float DL, float DM, float DS, uint32_t A)
        {
            const float I = T.Intensity[Yc];
            const auto Pq = [&](float E) { return T.Pq[(int)(std::min(std::max(E, 0.0f), 1.0f) * kPqSize + 0.5f)]; };
            const float L = Pq(I + DL), M = Pq(I + DM), S = Pq(I + DS);
            const float G = T.Gain[Yc];
            const float R = std::max(0.0f, G * (T.M[0] * L + T.M[1] * M + T.M[2] * S));
            const float Gr = std::max(0.0f, G * (T.M[3] * L + T.M[4] * M + T.M[5] * S));
            const float B = std::max(0.0f, G * (T.M[6] * L + T.M[7] * M + T.M[8] * S));
            // over white: scaled down whole (the hue kept)
            const float Max = std::max(R, std::max(Gr, B));
            const float K = Max > 1 ? kEncodeSize / Max : (float)kEncodeSize;
            return T.Encode[(int)(R * K + 0.5f)] | (uint32_t)T.Encode[(int)(Gr * K + 0.5f)] << 8 | (uint32_t)T.Encode[(int)(B * K + 0.5f)] << 16 | A << 24;
        }

        void Row(const Tables T, const uint8_t* __restrict Yr, const uint8_t* __restrict Tr, const uint8_t* __restrict Pr, const uint8_t* __restrict Ar,
                 int Width, uint32_t* __restrict Out)
        {
            for (int X = 0; X < Width; X += 2)
            {
                const unsigned Ci = (unsigned)(Tr[X / 2] - T.Ct0), Pi = (unsigned)(Pr[X / 2] - T.Cp0);
                if (Ci < (unsigned)kCube && Pi < (unsigned)kCube)
                {
                    const uint32_t* L = T.Cube + ((size_t)(Ci * kCube + Pi) << 8);
                    const uint32_t P0 = L[Yr[X]] | (Ar ? (uint32_t)Ar[X] : 255u) << 24;
                    std::memcpy(Out + X, &P0, 4);
                    if (X + 1 < Width)
                    {
                        const uint32_t P1 = L[Yr[X + 1]] | (Ar ? (uint32_t)Ar[X + 1] : 255u) << 24;
                        std::memcpy(Out + X + 1, &P1, 4);
                    }
                    continue;
                }
                // the chroma sample's share, for its two pixels
                const float Ct = T.Ct[Tr[X / 2]], Cp = T.Cp[Pr[X / 2]];
                const float DL = T.Lmsp[0] * Ct + T.Lmsp[1] * Cp, DM = T.Lmsp[2] * Ct + T.Lmsp[3] * Cp, DS = T.Lmsp[4] * Ct + T.Lmsp[5] * Cp;
                const uint32_t P0 = Pixel(T, Yr[X], DL, DM, DS, Ar ? Ar[X] : 255u);
                std::memcpy(Out + X, &P0, 4);
                if (X + 1 < Width)
                {
                    const uint32_t P1 = Pixel(T, Yr[X + 1], DL, DM, DS, Ar ? Ar[X + 1] : 255u);
                    std::memcpy(Out + X + 1, &P1, 4);
                }
            }
        }
    }

    bool ReadBink(const Source& Src, Film& Out)
    {
        uint8_t H[0x38] = {};
        SourceReader From(Src);
        if (From.Read(0, H, sizeof(H)) != sizeof(H)) return false;
        if (H[0] != 'K' || H[1] != 'B' || H[2] != '2') return false;
        const uint32_t Flags = H[0x24] | H[0x25] << 8 | H[0x26] << 16 | (uint32_t)H[0x27] << 24;
        if (!(Flags & 4)) return false;
        Out.Flag4 = true;
        // 12 bytes at 0x2c, the same in every film but the last u16 (1000 or 10000)
        const int Peak = H[0x36] | H[0x37] << 8;
        Out.Peak = Peak >= 100 ? Peak : 10000;
        return true;
    }

    void DefaultNeutral(double Peak, double& Ct, double& Cp)
    {
        // black of the hospital film (header 10000): Cp-plane 101, Ct-plane 148; the films saying 1000: 97-99 / 145-147
        if (Peak >= 5000) { Ct = 148; Cp = 101; }
        else { Ct = 146; Cp = 98; }
    }

    bool MeasureNeutral(const uint8_t* const Planes[3], const int Strides[3], int Width, int Height, bool Swapped, double& Ct, double& Cp)
    {
        uint32_t H1[256] = {}, H2[256] = {};
        uint32_t N = 0;
        const int Cw = Width / 2, Ch = Height / 2;
        for (int Y = 0; Y < Ch; Y++)
        {
            const uint8_t* R0 = Planes[0] + (ptrdiff_t)(2 * Y) * Strides[0];
            const uint8_t* R1 = R0 + Strides[0];
            const uint8_t* U = Planes[1] + (ptrdiff_t)Y * Strides[1];
            const uint8_t* V = Planes[2] + (ptrdiff_t)Y * Strides[2];
            for (int X = 0; X < Cw; X++)
                if (std::max({ R0[2 * X], R0[2 * X + 1], R1[2 * X], R1[2 * X + 1] }) <= 2) { H1[U[X]]++; H2[V[X]]++; N++; }
        }
        // a few thousand black blocks (0.1 % of a 1080p picture's)
        if (N < 500 || N < (uint32_t)Cw * Ch / 1000) return false;
        const auto Median = [N](const uint32_t* H) {
            uint32_t Sum = 0;
            for (int I = 0; I < 256; I++)
            {
                if ((Sum += H[I]) * 2 >= N)   // between this code and the next when exactly half
                    return I + (Sum * 2 == N ? 0.5 : 0.0);
            }
            return 128.0;
        };
        const double M1 = Median(H1), M2 = Median(H2);
        Ct = Swapped ? M2 : M1;
        Cp = Swapped ? M1 : M2;
        return true;
    }

    void Mapper::Build(const Signal& S)
    {
        Matrices();
        For = S;
        const double Scale = S.Peak / 10000.0;
        Pq.resize(kPqSize + 1);
        for (int I = 0; I <= kPqSize; I++) Pq[I] = (float)(PqEotf((double)I / kPqSize) * Scale / kWhite);
        const double White = S.Peak / kWhite;
        for (int C = 0; C < 256; C++)
        {
            Intensity[C] = C / 255.0f;
            const double X = std::max(PqEotf(C / 255.0) * Scale / kWhite, 1e-7);
            Gain[C] = (float)(ToneMap(X, White) / X);
            Ct[C] = (float)((C - S.NeutralCt) / kChromaScale);
            Cp[C] = (float)((C - S.NeutralCp) / kChromaScale);
        }
        Encode.resize(kEncodeSize + 1);
        for (int I = 0; I <= kEncodeSize; I++)
        {
            const double L = (double)I / kEncodeSize;
            const double E = L <= 0.0031308 ? 12.92 * L : 1.055 * std::pow(L, 1 / 2.4) - 0.055;
            Encode[I] = (uint8_t)std::lround(std::clamp(E, 0.0, 1.0) * 255);
        }
        // every pixel whose chroma is near grey, by its three codes (16 MB, built on all cores)
        Ct0 = std::clamp((int)std::lround(S.NeutralCt) - kCube / 2, 0, 256 - kCube);
        Cp0 = std::clamp((int)std::lround(S.NeutralCp) - kCube / 2, 0, 256 - kCube);
        Cube.resize((size_t)kCube * kCube * 256);
        const Tables T = Rows();
        std::vector<int> Cts(kCube);
        std::iota(Cts.begin(), Cts.end(), 0);
        std::for_each(std::execution::par, Cts.begin(), Cts.end(), [&](int Ci) {
            for (int Pi = 0; Pi < kCube; Pi++)
            {
                const float C1 = Ct[Ct0 + Ci], C2 = Cp[Cp0 + Pi];
                const float DL = T.Lmsp[0] * C1 + T.Lmsp[1] * C2, DM = T.Lmsp[2] * C1 + T.Lmsp[3] * C2, DS = T.Lmsp[4] * C1 + T.Lmsp[5] * C2;
                uint32_t* L = Cube.data() + ((size_t)(Ci * kCube + Pi) << 8);
                for (int Yc = 0; Yc < 256; Yc++) L[Yc] = Pixel(T, (uint8_t)Yc, DL, DM, DS, 0);
            }
        });
        Built = true;
    }

    // everything the rows read, as one value (the output's bytes alias nothing then)
    Tables Mapper::Rows() const
    {
        float M[3][3];
        for (int R = 0; R < 3; R++)
            for (int C = 0; C < 3; C++) M[R][C] = (float)Lms709[R][C];
        return Tables{ Pq.data(), Encode.data(), Intensity.data(), Gain.data(), Ct.data(), Cp.data(),
                       { M[0][0], M[0][1], M[0][2], M[1][0], M[1][1], M[1][2], M[2][0], M[2][1], M[2][2] },
                       { LmspFrom[0][0], LmspFrom[0][1], LmspFrom[1][0], LmspFrom[1][1], LmspFrom[2][0], LmspFrom[2][1] },
                       Cube.data(), Ct0, Cp0 };
    }

    namespace
    {
        // SMPTE ST 2084: light / 10000 nits [0, 1] -> signal [0, 1]
        double PqOetf(double Y)
        {
            constexpr double M1 = 2610.0 / 16384, M2 = 2523.0 / 32, C1 = 3424.0 / 4096, C2 = 2413.0 / 128, C3 = 2392.0 / 128;
            const double P = std::pow(std::clamp(Y, 0.0, 1.0), M1);
            return std::pow((C1 + C2 * P) / (1 + C3 * P), M2);
        }
        constexpr int kHdrPq = 16384, kHdrOetf = 65536;
        // BT.2020 non-constant luminance
        constexpr double kKr = 0.2627, kKb = 0.0593;

        inline float Lerp(const float* T, int Size, float X)
        {
            const float F = std::min(std::max(X, 0.0f), 1.0f) * Size;
            const int I = std::min((int)F, Size - 1);
            return T[I] + (T[I + 1] - T[I]) * (F - I);
        }
    }

    void Hdr10::Build(const Signal& S)
    {
        Matrices();
        For = S;
        const double Scale = S.Peak / 10000.0;
        Pq.resize(kHdrPq + 2);
        for (int I = 0; I <= kHdrPq; I++) Pq[I] = (float)(PqEotf((double)I / kHdrPq) * Scale / 10000);
        Pq[kHdrPq + 1] = Pq[kHdrPq];
        Oetf.resize(kHdrOetf + 2);
        for (int I = 0; I <= kHdrOetf; I++) Oetf[I] = (float)PqOetf(std::pow((double)I / kHdrOetf, 4));
        Oetf[kHdrOetf + 1] = Oetf[kHdrOetf];
        for (int C = 0; C < 256; C++)
        {
            Intensity[C] = C / 255.0f;
            Ct[C] = (float)((C - S.NeutralCt) / kChromaScale);
            Cp[C] = (float)((C - S.NeutralCp) / kChromaScale);
        }
        Built = true;
    }

    void Hdr10::RgbOf(int Y, int Cb, int Cr, double& R, double& G, double& B)
    {
        const double Yp = (Y - 64) / 876.0, Pb = (Cb - 512) / 896.0, Pr = (Cr - 512) / 896.0;
        R = Yp + 2 * (1 - kKr) * Pr;
        B = Yp + 2 * (1 - kKb) * Pb;
        G = (Yp - kKr * R - kKb * B) / (1 - kKr - kKb);
    }

    void Hdr10::ToYuv(const Signal& S, const uint8_t* const Planes[3], const int Strides[3], int Width, int Height,
                      uint16_t* const Out[3], const int OutStrides[3])
    {
        if (!Built || !(S == For)) Build(S);
        const int Ctp = S.Swapped ? 2 : 1, Cpp = S.Swapped ? 1 : 2;
        float M[9];
        for (int R = 0; R < 3; R++)
            for (int C = 0; C < 3; C++) M[R * 3 + C] = (float)Rgb2020FromLms[R][C];
        float W[6];
        for (int R = 0; R < 3; R++) { W[R * 2] = LmspFrom[R][0]; W[R * 2 + 1] = LmspFrom[R][1]; }
        const float* PqT = Pq.data();
        const float* OeT = Oetf.data();
        // one pixel: its PQ R'G'B'
        const auto Rgb = [&](float I, float DL, float DM, float DS, float& Rp, float& Gp, float& Bp) {
            const float L = Lerp(PqT, kHdrPq, I + DL), Mm = Lerp(PqT, kHdrPq, I + DM), Sh = Lerp(PqT, kHdrPq, I + DS);
            const auto Enc = [&](float V) { return Lerp(OeT, kHdrOetf, std::sqrt(std::sqrt(std::min(std::max(V, 0.0f), 1.0f)))); };
            Rp = Enc(M[0] * L + M[1] * Mm + M[2] * Sh);
            Gp = Enc(M[3] * L + M[4] * Mm + M[5] * Sh);
            Bp = Enc(M[6] * L + M[7] * Mm + M[8] * Sh);
        };
        const auto Code = [](double V, double Lo, double Span, int Max) { return (uint16_t)std::clamp((int)std::lround(Lo + Span * V), 0, Max); };
        const int Ch = (Height + 1) / 2;
        std::vector<int> Rows(Ch);
        std::iota(Rows.begin(), Rows.end(), 0);
        std::for_each(std::execution::par, Rows.begin(), Rows.end(), [&](int Cy) {
            const uint8_t* Tr = Planes[Ctp] + (ptrdiff_t)Cy * Strides[Ctp];
            const uint8_t* Pr = Planes[Cpp] + (ptrdiff_t)Cy * Strides[Cpp];
            uint16_t* Cb = Out[1] + (ptrdiff_t)Cy * OutStrides[1];
            uint16_t* Cr = Out[2] + (ptrdiff_t)Cy * OutStrides[2];
            for (int Cx = 0; Cx < (Width + 1) / 2; Cx++)
            {
                const float C1 = Ct[Tr[Cx]], C2 = Cp[Pr[Cx]];
                const float DL = W[0] * C1 + W[1] * C2, DM = W[2] * C1 + W[3] * C2, DS = W[4] * C1 + W[5] * C2;
                double SumB = 0, SumR = 0;
                int N = 0;
                for (int Dy = 0; Dy < 2; Dy++)
                {
                    const int Y = 2 * Cy + Dy;
                    if (Y >= Height) break;
                    const uint8_t* Yr = Planes[0] + (ptrdiff_t)Y * Strides[0];
                    uint16_t* Yo = Out[0] + (ptrdiff_t)Y * OutStrides[0];
                    for (int Dx = 0; Dx < 2; Dx++)
                    {
                        const int X = 2 * Cx + Dx;
                        if (X >= Width) break;
                        float Rp, Gp, Bp;
                        Rgb(Intensity[Yr[X]], DL, DM, DS, Rp, Gp, Bp);
                        const double Yp = kKr * Rp + (1 - kKr - kKb) * Gp + kKb * Bp;
                        Yo[X] = Code(Yp, 64, 876, 1023);
                        SumB += (Bp - Yp) / (2 * (1 - kKb));
                        SumR += (Rp - Yp) / (2 * (1 - kKr));
                        N++;
                    }
                }
                Cb[Cx] = Code(SumB / N, 512, 896, 1023);
                Cr[Cx] = Code(SumR / N, 512, 896, 1023);
            }
        });
    }

    void Mapper::ToRgba(const Signal& S, const uint8_t* const Planes[4], const int Strides[4], int Width, int Height, uint8_t* Out, int OutStride)
    {
        if (!Built || !(S == For)) Build(S);
        const int Ctp = S.Swapped ? 2 : 1, Cpp = S.Swapped ? 1 : 2;   // the planes holding Ct and Cp
        // bands of rows on all cores
        const int Band = 32;
        std::vector<int> Bands((Height + Band - 1) / Band);
        std::iota(Bands.begin(), Bands.end(), 0);
        const Tables T = Rows();
        std::for_each(std::execution::par, Bands.begin(), Bands.end(), [&](int B) {
            for (int Y = B * Band; Y < std::min(Height, (B + 1) * Band); Y++)
                Row(T, Planes[0] + (ptrdiff_t)Y * Strides[0], Planes[Ctp] + (ptrdiff_t)(Y / 2) * Strides[Ctp], Planes[Cpp] + (ptrdiff_t)(Y / 2) * Strides[Cpp],
                    Planes[3] ? Planes[3] + (ptrdiff_t)Y * Strides[3] : nullptr, Width, reinterpret_cast<uint32_t*>(Out + (ptrdiff_t)Y * OutStride));
        });
    }
}
