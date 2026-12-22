// Built optimised in every configuration (GrayWolf.vcxproj): the Dev exe exports maps too, and these
// loops are ten times slower unoptimised.
#include "BlockEncoder.h"

#include <emmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace BlockEncoder
{
namespace
{
    // the 16 texels of a block, a channel per lane (0..255)
    struct Block
    {
        __m128 T[16];
    };

    float Lane(__m128 V, int K)
    {
        alignas(16) float F[4];
        _mm_store_ps(F, V);
        return F[K];
    }

    float Dot(__m128 A, __m128 B)
    {
        const __m128 M = _mm_mul_ps(A, B);
        const __m128 S = _mm_add_ps(M, _mm_movehl_ps(M, M));
        return _mm_cvtss_f32(_mm_add_ss(S, _mm_shuffle_ps(S, S, 1)));
    }

    __m128 Clamped(__m128 V) { return _mm_min_ps(_mm_max_ps(V, _mm_setzero_ps()), _mm_set1_ps(255.0f)); }

    // The line the texels lie along: their mean and their main direction (power iterations on the
    // covariance), then the ends of their projections. Count texels of B.T.
    void Line(const Block& B, int Count, __m128& Low, __m128& High)
    {
        __m128 Mean = _mm_setzero_ps(), Min = _mm_set1_ps(255.0f), Max = _mm_setzero_ps();
        for (int K = 0; K < Count; K++)
        {
            Mean = _mm_add_ps(Mean, B.T[K]);
            Min = _mm_min_ps(Min, B.T[K]);
            Max = _mm_max_ps(Max, B.T[K]);
        }
        Mean = _mm_mul_ps(Mean, _mm_set1_ps(1.0f / (float)Count));
        __m128 C[4] = { _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps(), _mm_setzero_ps() };
        for (int K = 0; K < Count; K++)
        {
            const __m128 D = _mm_sub_ps(B.T[K], Mean);
            C[0] = _mm_add_ps(C[0], _mm_mul_ps(D, _mm_shuffle_ps(D, D, 0x00)));
            C[1] = _mm_add_ps(C[1], _mm_mul_ps(D, _mm_shuffle_ps(D, D, 0x55)));
            C[2] = _mm_add_ps(C[2], _mm_mul_ps(D, _mm_shuffle_ps(D, D, 0xAA)));
            C[3] = _mm_add_ps(C[3], _mm_mul_ps(D, _mm_shuffle_ps(D, D, 0xFF)));
        }
        // from the covariance row of the widest channel: channels that fall as others rise keep their sign
        const __m128 Range = _mm_sub_ps(Max, Min);
        int Widest = 0;
        for (int K = 1; K < 4; K++)
            if (Lane(Range, K) > Lane(Range, Widest)) Widest = K;
        __m128 Dir = C[Widest];
        for (int Turn = 0; Turn < 4; Turn++)
        {
            __m128 Next = _mm_mul_ps(C[0], _mm_shuffle_ps(Dir, Dir, 0x00));
            Next = _mm_add_ps(Next, _mm_mul_ps(C[1], _mm_shuffle_ps(Dir, Dir, 0x55)));
            Next = _mm_add_ps(Next, _mm_mul_ps(C[2], _mm_shuffle_ps(Dir, Dir, 0xAA)));
            Next = _mm_add_ps(Next, _mm_mul_ps(C[3], _mm_shuffle_ps(Dir, Dir, 0xFF)));
            const float Length = Dot(Next, Next);
            if (Length < 1e-6f) break;
            Dir = _mm_mul_ps(Next, _mm_set1_ps(1.0f / std::sqrt(Length)));
        }
        const float Length = Dot(Dir, Dir);
        if (Length < 1e-6f)
        {
            Low = High = Mean;
            return;
        }
        Dir = _mm_mul_ps(Dir, _mm_set1_ps(1.0f / std::sqrt(Length)));
        float From = 1e9f, To = -1e9f;
        for (int K = 0; K < Count; K++)
        {
            const float P = Dot(_mm_sub_ps(B.T[K], Mean), Dir);
            From = std::min(From, P);
            To = std::max(To, P);
        }
        Low = Clamped(_mm_add_ps(Mean, _mm_mul_ps(Dir, _mm_set1_ps(From))));
        High = Clamped(_mm_add_ps(Mean, _mm_mul_ps(Dir, _mm_set1_ps(To))));
    }

    // The ends that fit the texels best (least squares), W[k] the share of High in texel k; false
    // when the texels do not fix both
    bool Refit(const Block& B, int Count, const float* W, __m128& Low, __m128& High)
    {
        float Aa = 0, Ab = 0, Bb = 0;
        __m128 X = _mm_setzero_ps(), Y = _mm_setzero_ps();
        for (int K = 0; K < Count; K++)
        {
            const float V = W[K], U = 1.0f - V;
            Aa += U * U, Ab += U * V, Bb += V * V;
            X = _mm_add_ps(X, _mm_mul_ps(B.T[K], _mm_set1_ps(U)));
            Y = _mm_add_ps(Y, _mm_mul_ps(B.T[K], _mm_set1_ps(V)));
        }
        const float Det = Aa * Bb - Ab * Ab;
        if (Det < 1e-4f) return false;
        const float Inv = 1.0f / Det;
        Low = Clamped(_mm_mul_ps(_mm_sub_ps(_mm_mul_ps(X, _mm_set1_ps(Bb)), _mm_mul_ps(Y, _mm_set1_ps(Ab))), _mm_set1_ps(Inv)));
        High = Clamped(_mm_mul_ps(_mm_sub_ps(_mm_mul_ps(Y, _mm_set1_ps(Aa)), _mm_mul_ps(X, _mm_set1_ps(Ab))), _mm_set1_ps(Inv)));
        return true;
    }

    // Each texel's nearest of the Steps + 1 colours from A to B (Share[i] of B in the i-th); the error
    float Nearest(const Block& Src, int Count, __m128 A, __m128 B, int Steps, const float* Share, int* Index)
    {
        const __m128 D = _mm_sub_ps(B, A);
        const float Length = Dot(D, D);
        const float Scale = Length > 0 ? (float)Steps / Length : 0.0f;
        float Error = 0;
        for (int K = 0; K < Count; K++)
        {
            const __m128 From = _mm_sub_ps(Src.T[K], A);
            const int I = std::clamp((int)(Dot(From, D) * Scale + 0.5f), 0, Steps);
            const __m128 E = _mm_sub_ps(From, _mm_mul_ps(D, _mm_set1_ps(Share[I])));
            Error += Dot(E, E);
            Index[K] = I;
        }
        return Error;
    }

    // ---- BC7, mode 6: 7 bits a channel and a shared low bit an end, 16 colours; mode 5 where one
    // channel does not follow the others (a gloss packed beside a normal): that channel alone, 8 bits
    // an end and 4 values, the three others 7 bits an end and 4 colours

    constexpr int Weights7[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

    struct End7
    {
        int C[4] = {};   // 7 bits
        int P = 0;
    };

    __m128 Quantised7(const End7& E)
    {
        return _mm_set_ps((float)(E.C[3] * 2 + E.P), (float)(E.C[2] * 2 + E.P), (float)(E.C[1] * 2 + E.P), (float)(E.C[0] * 2 + E.P));
    }

    // The end nearest V; Opaque: alpha held at 255
    __m128 Quantise7(__m128 V, bool Opaque, End7& Out)
    {
        alignas(16) float F[4];
        _mm_store_ps(F, V);
        float Best = 1e9f;
        for (int P = Opaque ? 1 : 0; P < 2; P++)
        {
            End7 E;
            E.P = P;
            float Error = 0;
            for (int K = 0; K < 4; K++)
            {
                E.C[K] = std::clamp((int)((F[K] - (float)P) * 0.5f + 0.5f), 0, 127);
                const float D = (float)(E.C[K] * 2 + P) - F[K];
                Error += D * D;
            }
            if (Error < Best) Best = Error, Out = E;
        }
        if (Opaque) Out.C[3] = 127;
        return Quantised7(Out);
    }

    struct Bits
    {
        uint64_t W[2] = {};
        int At = 0;
        void Put(uint64_t V, int N)
        {
            W[At >> 6] |= V << (At & 63);
            if ((At & 63) + N > 64) W[(At >> 6) + 1] |= V >> (64 - (At & 63));
            At += N;
        }
    };

    // The end nearest V in mode 5: 7 bits widened to 8
    __m128 Quantise5(__m128 V, int* C)
    {
        alignas(16) float F[4], As[4] = {};
        _mm_store_ps(F, V);
        for (int K = 0; K < 3; K++)
        {
            C[K] = std::clamp((int)(F[K] * (127.0f / 255.0f) + 0.5f), 0, 127);
            As[K] = (float)((C[K] << 1) | (C[K] >> 6));
        }
        return _mm_load_ps(As);
    }

    // B in mode 5, Channel (0 to 3) apart, when its error is under Most
    void Encode5(const Block& B, int Channel, float& Most, uint8_t* Out)
    {
        static constexpr int Weights[4] = { 0, 21, 43, 64 };
        static constexpr float Share[4] = { 0.0f, 21.0f / 64.0f, 43.0f / 64.0f, 1.0f };
        Block Colour;
        float Apart[16], Min = 255.0f, Max = 0.0f;
        for (int K = 0; K < 16; K++)
        {
            alignas(16) float F[4];
            _mm_store_ps(F, B.T[K]);
            std::swap(F[Channel], F[3]);
            Apart[K] = F[3];
            Min = std::min(Min, F[3]), Max = std::max(Max, F[3]);
            F[3] = 0.0f;
            Colour.T[K] = _mm_load_ps(F);
        }
        const int A0 = (int)Min, A1 = (int)Max;
        int AIndex[16], Index[16], Again[16];
        float AError = 0;
        for (int K = 0; K < 16; K++)
        {
            AIndex[K] = A1 == A0 ? 0 : std::clamp((int)((Apart[K] - Min) * 3.0f / (Max - Min) + 0.5f), 0, 3);
            const float E = Apart[K] - (float)(((64 - Weights[AIndex[K]]) * A0 + Weights[AIndex[K]] * A1 + 32) >> 6);
            AError += E * E;
        }
        if (AError >= Most) return;
        __m128 Low, High;
        Line(Colour, 16, Low, High);
        int C0[3], C1[3], R0[3], R1[3];
        float Error = Nearest(Colour, 16, Quantise5(Low, C0), Quantise5(High, C1), 3, Share, Index);
        float W[16];
        for (int K = 0; K < 16; K++) W[K] = Share[Index[K]];
        if (Error > 0 && Refit(Colour, 16, W, Low, High))
            if (const float Other = Nearest(Colour, 16, Quantise5(Low, R0), Quantise5(High, R1), 3, Share, Again); Other < Error)
            {
                Error = Other;
                std::memcpy(C0, R0, sizeof(C0));
                std::memcpy(C1, R1, sizeof(C1));
                std::memcpy(Index, Again, sizeof(Index));
            }
        if (Error + AError >= Most) return;
        Most = Error + AError;
        int E0 = A0, E1 = A1;
        if (Index[0] >= 2)   // both lists' first index is written without its high bit
        {
            for (int K = 0; K < 3; K++) std::swap(C0[K], C1[K]);
            for (int& I : Index) I = 3 - I;
        }
        if (AIndex[0] >= 2)
        {
            std::swap(E0, E1);
            for (int& I : AIndex) I = 3 - I;
        }
        Bits O;
        O.Put(1u << 5, 6);
        O.Put(Channel == 3 ? 0u : (uint64_t)Channel + 1, 2);
        for (int K = 0; K < 3; K++) O.Put((uint64_t)C0[K], 7), O.Put((uint64_t)C1[K], 7);
        O.Put((uint64_t)E0, 8), O.Put((uint64_t)E1, 8);
        for (int K = 0; K < 16; K++) O.Put((uint64_t)Index[K], K == 0 ? 1 : 2);
        for (int K = 0; K < 16; K++) O.Put((uint64_t)AIndex[K], K == 0 ? 1 : 2);
        std::memcpy(Out, O.W, 16);
    }

    void Encode7(const Block& B, uint8_t* Out)
    {
        static const float* const Share = [] {
            static float S[16];
            for (int K = 0; K < 16; K++) S[K] = (float)Weights7[K] / 64.0f;
            return S;
        }();
        bool Opaque = true;
        for (int K = 0; K < 16 && Opaque; K++) Opaque = Lane(B.T[K], 3) >= 255.0f;
        __m128 Low, High;
        Line(B, 16, Low, High);
        End7 E0, E1, R0, R1;
        int Index[16], Again[16];
        __m128 A = Quantise7(Low, Opaque, E0), Z = Quantise7(High, Opaque, E1);
        float Error = Nearest(B, 16, A, Z, 15, Share, Index);
        if (Error > 0)
        {
            float W[16];
            for (int K = 0; K < 16; K++) W[K] = Share[Index[K]];
            if (Refit(B, 16, W, Low, High))
            {
                A = Quantise7(Low, Opaque, R0), Z = Quantise7(High, Opaque, R1);
                if (const float Other = Nearest(B, 16, A, Z, 15, Share, Again); Other < Error)
                {
                    Error = Other;
                    E0 = R0, E1 = R1;
                    std::memcpy(Index, Again, sizeof(Index));
                }
            }
        }
        if (Index[0] >= 8)   // the first index is written without its high bit
        {
            std::swap(E0, E1);
            for (int& I : Index) I = 15 - I;
        }
        Bits O;
        O.Put(1u << 6, 7);
        for (int K = 0; K < 4; K++) O.Put((uint64_t)E0.C[K], 7), O.Put((uint64_t)E1.C[K], 7);
        O.Put((uint64_t)E0.P, 1), O.Put((uint64_t)E1.P, 1);
        O.Put((uint64_t)Index[0], 3);
        for (int K = 1; K < 16; K++) O.Put((uint64_t)Index[K], 4);
        std::memcpy(Out, O.W, 16);
        if (Error <= 64.0f) return;   // a mean squared error of 4, the channels summed
        // the channel the line leaves the furthest off, apart
        A = Quantised7(E0), Z = Quantised7(E1);
        __m128 Off = _mm_setzero_ps();
        for (int K = 0; K < 16; K++)
        {
            const __m128 E = _mm_sub_ps(B.T[K], _mm_add_ps(A, _mm_mul_ps(_mm_sub_ps(Z, A), _mm_set1_ps(Share[Index[K]]))));
            Off = _mm_add_ps(Off, _mm_mul_ps(E, E));
        }
        alignas(16) float Each[4];
        _mm_store_ps(Each, Off);
        Encode5(B, (int)(std::max_element(Each, Each + 4) - Each), Error, Out);
    }

    // ---- BC1's colours: 5:6:5 ends, 4 colours; 3 and a clear one for a block with clear texels

    uint16_t Quantise565(__m128 V, __m128& As)
    {
        alignas(16) float F[4];
        _mm_store_ps(F, V);
        const int R = (int)(F[0] * (31.0f / 255.0f) + 0.5f), G = (int)(F[1] * (63.0f / 255.0f) + 0.5f), B = (int)(F[2] * (31.0f / 255.0f) + 0.5f);
        As = _mm_set_ps(0.0f, (float)((B << 3) | (B >> 2)), (float)((G << 2) | (G >> 4)), (float)((R << 3) | (R >> 2)));
        return (uint16_t)((R << 11) | (G << 5) | B);
    }

    void EncodeColour(const Block& Whole, bool ClearTexels, uint8_t* Out)
    {
        static constexpr float Four[4] = { 0.0f, 1.0f / 3.0f, 2.0f / 3.0f, 1.0f }, Three[3] = { 0.0f, 0.5f, 1.0f };
        Block B;
        int Where[16], Count = 0;
        const __m128 Rgb = _mm_castsi128_ps(_mm_set_epi32(0, -1, -1, -1));
        for (int K = 0; K < 16; K++)
        {
            if (ClearTexels && Lane(Whole.T[K], 3) < 128.0f) continue;
            B.T[Count] = _mm_and_ps(Whole.T[K], Rgb);
            Where[Count++] = K;
        }
        const bool Clear = Count < 16;
        const int Steps = Clear ? 2 : 3;
        const float* Share = Clear ? Three : Four;
        uint16_t C0 = 0, C1 = 0;
        int Index[16] = {};
        if (Count > 0)
        {
            __m128 Low, High, A, Z;
            Line(B, Count, Low, High);
            C0 = Quantise565(Low, A), C1 = Quantise565(High, Z);
            const float Error = Nearest(B, Count, A, Z, Steps, Share, Index);
            float W[16];
            for (int K = 0; K < Count; K++) W[K] = Share[Index[K]];
            if (Error > 0 && Refit(B, Count, W, Low, High))
            {
                int Again[16];
                const uint16_t R0 = Quantise565(Low, A), R1 = Quantise565(High, Z);
                if (Nearest(B, Count, A, Z, Steps, Share, Again) < Error)
                {
                    C0 = R0, C1 = R1;
                    std::memcpy(Index, Again, sizeof(Index));
                }
            }
        }
        // four colours when the first end is the larger, three and a clear one otherwise
        if (Clear ? C0 > C1 : C0 < C1)
        {
            std::swap(C0, C1);
            for (int K = 0; K < Count; K++) Index[K] = Steps - Index[K];
        }
        static constexpr uint32_t Code4[4] = { 0, 2, 3, 1 }, Code3[3] = { 0, 2, 1 };
        uint32_t Codes = Clear ? 0xFFFFFFFFu : 0;
        // (equal ends mean the three colours: index 0 for all is then the end itself)
        for (int K = 0; K < Count; K++)
        {
            const uint32_t Code = Clear ? Code3[Index[K]] : C0 == C1 ? 0 : Code4[Index[K]];
            Codes = (Codes & ~(3u << (2 * Where[K]))) | (Code << (2 * Where[K]));
        }
        std::memcpy(Out, &C0, 2);
        std::memcpy(Out + 2, &C1, 2);
        std::memcpy(Out + 4, &Codes, 4);
    }

    // ---- BC4's channel: 8-bit ends, 8 values

    void EncodeChannel(const uint8_t* V, uint8_t* Out)
    {
        int Min = 255, Max = 0;
        for (int K = 0; K < 16; K++) Min = std::min<int>(Min, V[K]), Max = std::max<int>(Max, V[K]);
        const auto Fit = [&](int High, int Low, int* Index) {   // Index: sevenths of High
            int Error = 0;
            const int D = High - Low;
            for (int K = 0; K < 16; K++)
            {
                Index[K] = D == 0 ? 7 : std::clamp(((V[K] - Low) * 14 + D) / (2 * D), 0, 7);
                const int E = 7 * V[K] - (Index[K] * High + (7 - Index[K]) * Low);
                Error += E * E;
            }
            return Error;
        };
        int Index[16];
        const int Error = Fit(Max, Min, Index);
        if (Error > 0)
        {
            // the ends refitted once (least squares), as the colours'
            float Aa = 0, Ab = 0, Bb = 0, X = 0, Y = 0;
            for (int K = 0; K < 16; K++)
            {
                const float W = (float)Index[K] / 7.0f, U = 1.0f - W;
                Aa += U * U, Ab += U * W, Bb += W * W, X += U * (float)V[K], Y += W * (float)V[K];
            }
            if (const float Det = Aa * Bb - Ab * Ab; Det > 1e-4f)
            {
                const int Low = std::clamp((int)((X * Bb - Y * Ab) / Det + 0.5f), 0, 255), High = std::clamp((int)((Y * Aa - X * Ab) / Det + 0.5f), 0, 255);
                int Again[16];
                if (High > Low && Fit(High, Low, Again) < Error)
                {
                    Max = High, Min = Low;
                    std::memcpy(Index, Again, sizeof(Index));
                }
            }
        }
        // the first end the larger: eight values, 0 it, 1 the other, 2 to 7 from the first to the other
        uint64_t Codes = 0;
        for (int K = 0; K < 16 && Max > Min; K++) Codes |= (uint64_t)(Index[K] == 7 ? 0 : Index[K] == 0 ? 1 : 8 - Index[K]) << (3 * K);
        const uint64_t All = (uint64_t)Max | ((uint64_t)Min << 8) | (Codes << 16);
        std::memcpy(Out, &All, 8);
    }
}

size_t BlockBytes(Format F) { return F == Format::Bc1 || F == Format::Bc4 ? 8 : 16; }

size_t TexelBytes(Format F) { return F == Format::Bc4 ? 1 : F == Format::Bc5 ? 2 : 4; }

void Encode(Format F, const uint8_t* Pixels, size_t Width, size_t Height, size_t Pitch, uint8_t* Out)
{
    const size_t Texel = TexelBytes(F), Bytes = BlockBytes(F);
    for (size_t Y = 0; Y < Height; Y += 4)
        for (size_t X = 0; X < Width; X += 4, Out += Bytes)
        {
            uint8_t T[16][4] = {};
            for (size_t K = 0; K < 16; K++)
            {
                const size_t Px = std::min(X + (K & 3), Width - 1), Py = std::min(Y + (K >> 2), Height - 1);
                std::memcpy(T[K], Pixels + Py * Pitch + Px * Texel, Texel);
            }
            if (F == Format::Bc4 || F == Format::Bc5 || F == Format::Bc3)
            {
                uint8_t V[16];
                for (size_t Channel = F == Format::Bc3 ? 3 : 0, N = 0; N < (F == Format::Bc5 ? 2u : 1u); Channel++, N++)
                {
                    for (size_t K = 0; K < 16; K++) V[K] = T[K][Channel];
                    EncodeChannel(V, Out + 8 * N);
                }
                if (F != Format::Bc3) continue;
            }
            Block B;
            for (size_t K = 0; K < 16; K++)
            {
                int Four = 0;
                std::memcpy(&Four, T[K], 4);
                const __m128i Zero = _mm_setzero_si128();
                B.T[K] = _mm_cvtepi32_ps(_mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128(Four), Zero), Zero));
            }
            if (F == Format::Bc7) Encode7(B, Out);
            else EncodeColour(B, F == Format::Bc1, F == Format::Bc3 ? Out + 8 : Out);
        }
}
}
