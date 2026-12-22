#include "stdafx.h"

#include "BlockEncoder.h"

#include <DirectXTex.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

namespace BlockEncoder
{
std::string SelfTest()
{
    struct Case
    {
        const char* Name;
        Format F;
        DXGI_FORMAT Blocks, Texels;
        double Most;   // the largest mean squared error of a channel
    };
    static const Case Cases[] = {
        { "BC1", Format::Bc1, DXGI_FORMAT_BC1_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 12 },
        { "BC3", Format::Bc3, DXGI_FORMAT_BC3_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 12 },
        { "BC4", Format::Bc4, DXGI_FORMAT_BC4_UNORM, DXGI_FORMAT_R8_UNORM, 1 },
        { "BC5", Format::Bc5, DXGI_FORMAT_BC5_UNORM, DXGI_FORMAT_R8G8_UNORM, 1 },
        { "BC7", Format::Bc7, DXGI_FORMAT_BC7_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, 4 },
    };
    std::string Failures;
    constexpr size_t W = 62, H = 34;   // no multiple of 4: the edge blocks
    for (const Case& C : Cases)
        for (int Kind = 0; Kind < 3; Kind++)   // one colour; red up, green down, alpha up; opaque with clear texels
        {
            const size_t Texel = TexelBytes(C.F);
            std::vector<uint8_t> Src(W * H * Texel);
            for (size_t Y = 0; Y < H; Y++)
                for (size_t X = 0; X < W; X++)
                {
                    const uint8_t Up = (uint8_t)(40 + 2 * X + Y);
                    const uint8_t Ramp[4] = { Up, (uint8_t)(255 - Up), (uint8_t)(Up / 2), C.F == Format::Bc1 ? (uint8_t)255 : Up };
                    const uint8_t Flat[4] = { 255, 128, 0, 255 }, Cut[4] = { 200, 100, 50, (uint8_t)((X / 2 + Y / 2) % 2 ? 255 : 0) };
                    std::copy_n(Kind == 0 ? Flat : Kind == 1 ? Ramp : Cut, Texel, Src.data() + (Y * W + X) * Texel);
                }
            const size_t Row = (W + 3) / 4 * BlockBytes(C.F);
            std::vector<uint8_t> Blocks(Row * ((H + 3) / 4));
            Encode(C.F, Src.data(), W, H, W * Texel, Blocks.data());
            const DirectX::Image In{ W, H, C.Blocks, Row, Blocks.size(), Blocks.data() };
            DirectX::ScratchImage Back;
            if (FAILED(DirectX::Decompress(In, C.Texels, Back)))
            {
                Failures += std::format("BlockEncoder {}: not decoded\n", C.Name);
                continue;
            }
            const DirectX::Image& I = *Back.GetImage(0, 0, 0);
            double Error[4] = {};
            for (size_t Y = 0; Y < H; Y++)
                for (size_t X = 0; X < W; X++)
                {
                    const uint8_t *A = Src.data() + (Y * W + X) * Texel, *B = I.pixels + Y * I.rowPitch + X * Texel;
                    // a clear BC1 texel has no colour of its own
                    const bool Clear = C.F == Format::Bc1 && A[3] == 0 && B[3] == 0;
                    for (size_t K = 0; K < Texel && !Clear; K++) Error[K] += std::pow((double)A[K] - B[K], 2) / (double)(W * H);
                }
            if (const double Worst = *std::max_element(Error, Error + 4); Worst > C.Most)
                Failures += std::format("BlockEncoder {}, image {}: error {:.2f}, at most {} expected\n", C.Name, Kind, Worst, C.Most);
        }
    return Failures;
}
}
