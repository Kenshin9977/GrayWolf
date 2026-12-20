#include "stdafx.h"

#include "IwImages.h"

#include "CoDAssetType.h"

#include "DirectXTex.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace IW12
{
namespace
{
    constexpr size_t DdsHeader = 128, Dx10Header = 148;

    // a DXT5 alpha block: two endpoints, then 16 indices of 3 bits. Inverted, the endpoints change
    // places so that the first stays the greater (or not): the block keeps its mode, 8 steps
    // between them (first > second) or 6 and the values 0 and 255
    void InvertDxt5(uint8_t* B)
    {
        const uint8_t First = B[0], Second = B[1];
        B[0] = (uint8_t)(255 - Second), B[1] = (uint8_t)(255 - First);
        const bool Eight = First > Second;
        uint64_t Bits = 0, Out = 0;
        for (int K = 0; K < 6; K++) Bits |= (uint64_t)B[2 + K] << (8 * K);
        for (int T = 0; T < 16; T++)
        {
            const uint64_t I = (Bits >> (3 * T)) & 7;
            // 0 and 1 are the endpoints, the steps run from the first to the second; 6 and 7 are 0
            // and 255 in the other mode
            const uint64_t N = I < 2 ? 1 - I : Eight ? 9 - I : I < 6 ? 7 - I : 13 - I;
            Out |= N << (3 * T);
        }
        for (int K = 0; K < 6; K++) B[2 + K] = (uint8_t)(Out >> (8 * K));
    }
}

bool InvertAlpha(XImageDDS& Dds)
{
    uint8_t* D = reinterpret_cast<uint8_t*>(Dds.DataBuffer);
    const size_t Size = Dds.DataSize;
    if (D == nullptr || Size < DdsHeader || std::memcmp(D, "DDS ", 4) != 0) return false;
    // DDS_PIXELFORMAT at 76: flags 80, FourCC 84, bits 88, alpha mask 104; a DX10 header's DXGI format at 128
    uint32_t Flags = 0, Bits = 0, AlphaMask = 0, Dxgi = 0;
    std::memcpy(&Flags, D + 80, 4);
    std::memcpy(&Bits, D + 88, 4);
    std::memcpy(&AlphaMask, D + 104, 4);
    const auto FourCC = [&](const char* C) { return (Flags & 0x4) != 0 && std::memcmp(D + 84, C, 4) == 0; };
    size_t At = DdsHeader;
    if (FourCC("DX10"))
    {
        if (Size < Dx10Header) return false;
        std::memcpy(&Dxgi, D + 128, 4);
        At = Dx10Header;
    }
    if (FourCC("DXT3") || Dxgi == DXGI_FORMAT_BC2_UNORM || Dxgi == DXGI_FORMAT_BC2_UNORM_SRGB)
    {
        for (; At + 16 <= Size; At += 16)   // 16 alphas of 4 bits, then the colour block
            for (int K = 0; K < 8; K++) D[At + K] = (uint8_t)~D[At + K];
        return true;
    }
    if (FourCC("DXT5") || Dxgi == DXGI_FORMAT_BC3_UNORM || Dxgi == DXGI_FORMAT_BC3_UNORM_SRGB)
    {
        for (; At + 16 <= Size; At += 16) InvertDxt5(D + At);
        return true;
    }
    if (((Flags & 0x4) == 0 && Bits == 32 && AlphaMask == 0xFF000000u) || Dxgi == DXGI_FORMAT_R8G8B8A8_UNORM ||
        Dxgi == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || Dxgi == DXGI_FORMAT_B8G8R8A8_UNORM || Dxgi == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB)
    {
        for (; At + 4 <= Size; At += 4) D[At + 3] = (uint8_t)(255 - D[At + 3]);
        return true;
    }
    return false;
}

bool SkyBoxCube(const std::array<const XImageDDS*, 6>& Faces, std::vector<uint8_t>& Dds, std::string& Error)
{
    using namespace DirectX;
    std::array<ScratchImage, 6> Rgba;
    size_t Side = 0;
    for (size_t F = 0; F < 6; F++)
    {
        TexMetadata Meta;
        ScratchImage Stored;
        if (Faces[F] == nullptr || FAILED(LoadFromDDSMemory(reinterpret_cast<const uint8_t*>(Faces[F]->DataBuffer), Faces[F]->DataSize, DDS_FLAGS_NONE, &Meta, Stored)))
        {
            Error = std::string(SkyBoxFaces[F]) + " does not decode";
            return false;
        }
        // the bytes as stored, whatever the file says of their curve: no conversion between curves
        if (IsSRGB(Meta.format)) Stored.OverrideFormat(MakeLinear(Meta.format));
        const DirectX::Image* Top = Stored.GetImage(0, 0, 0);
        HRESULT Hr = S_OK;
        if (Top != nullptr && IsCompressed(Top->format)) Hr = Decompress(*Top, DXGI_FORMAT_R8G8B8A8_UNORM, Rgba[F]);
        else if (Top != nullptr && Top->format == DXGI_FORMAT_R8G8B8A8_UNORM) Hr = Rgba[F].InitializeFromImage(*Top);
        else if (Top != nullptr)
            Hr = Convert(*Top, DXGI_FORMAT_R8G8B8A8_UNORM, TEX_FILTER_DEFAULT | TEX_FILTER_FORCE_NON_WIC, TEX_THRESHOLD_DEFAULT, Rgba[F]);
        if (Top == nullptr || FAILED(Hr))
        {
            Error = std::string(SkyBoxFaces[F]) + " does not convert";
            return false;
        }
        const TexMetadata& M = Rgba[F].GetMetadata();
        if (M.width != M.height || M.width == 0)
        {
            Error = std::string(SkyBoxFaces[F]) + " is " + std::to_string(M.width) + " x " + std::to_string(M.height) + ", not a square";
            return false;
        }
        Side = (std::max)(Side, M.width);
    }
    ScratchImage Cube;
    if (FAILED(Cube.InitializeCube(DXGI_FORMAT_R8G8B8A8_UNORM, Side, Side, 1, 1)))
    {
        Error = "no memory for the cube";
        return false;
    }
    for (size_t F = 0; F < 6; F++)
    {
        // the same axis on both sides (+X, -X, +Y, -Y, +Z, -Z), another way up: D3D's s, t toward a
        // view (MapSky's Lookup) undone into that view, then Quake 3's s, t of it (t up)
        const DirectX::Image& From = *Rgba[F].GetImage(0, 0, 0);
        const DirectX::Image& To = *Cube.GetImage(0, F, 0);
        for (size_t Y = 0; Y < Side; Y++)
            for (size_t X = 0; X < Side; X++)
            {
                const float U = (float)(2 * X + 1) / (float)Side - 1, V = (float)(2 * Y + 1) / (float)Side - 1;
                float S = 0, T = 0;
                switch (F)
                {
                case 1: S = -V, T = U; break;    // view (-1, -V,  U): s = y, t = z
                case 2: S = U, T = V; break;     // view ( U,  1,  V): s = x, t = z
                case 3: S = -U, T = -V; break;   // view ( U, -1, -V): s = -x, t = z
                // view (1, -V, -U): s = -y, t = z; (U, -V, 1): s = -y, t = -x; (-U, -V, -1): s = -y, t = x
                default: S = V, T = -U; break;
                }
                const size_t Fx = (std::min)((size_t)((S + 1) * 0.5f * (float)From.width), From.width - 1);
                const size_t Fy = (std::min)((size_t)((1 - T) * 0.5f * (float)From.height), From.height - 1);
                std::memcpy(To.pixels + Y * To.rowPitch + X * 4, From.pixels + Fy * From.rowPitch + Fx * 4, 4);
            }
    }
    Blob Out;
    if (FAILED(SaveToDDSMemory(Cube.GetImages(), Cube.GetImageCount(), Cube.GetMetadata(), DDS_FLAGS_NONE, Out)))
    {
        Error = "the cube does not save";
        return false;
    }
    const uint8_t* P = reinterpret_cast<const uint8_t*>(Out.GetBufferPointer());
    Dds.assign(P, P + Out.GetBufferSize());
    return true;
}

std::vector<float> LightmapLight(const uint8_t* Page)
{
    std::array<float, 256> Light;
    for (size_t V = 0; V < Light.size(); V++) Light[V] = std::pow((float)V / 255.0f * LightmapOverbright, 2.2f);
    std::vector<float> Out(LightmapBytes);
    for (size_t K = 0; K < Out.size(); K++) Out[K] = Light[Page[K]];
    return Out;
}

uint32_t BasisColumns(size_t Count)
{
    uint32_t N = 1;
    while ((size_t)N * N < Count) N++;
    return N;
}

void BasisLightmap(const uint8_t* Pages, size_t Count, uint32_t Columns, const float Sun[3], Maps::Lightmap& Out)
{
    constexpr size_t Side = LightmapSide, SunSide = BasisSunSide, Colour = Side * Side * 4;
    const size_t Rows = (Count + Columns - 1) / Columns, Width = Side * Columns, SunWidth = SunSide * Columns;
    Out.Width = (uint32_t)Width, Out.Height = (uint32_t)(Side * Rows);
    Out.SunWidth = (uint32_t)SunWidth, Out.SunHeight = (uint32_t)(SunSide * Rows);
    Out.Ambient.assign(Width * Side * Rows * 3, 0.0f);
    Out.SunVisibility.assign(SunWidth * SunSide * Rows, 0);
    for (auto& B : Out.Basis) B.assign(Width * Side * Rows * 4, 0);
    std::array<float, 256> Light;
    for (size_t V = 0; V < Light.size(); V++) Light[V] = std::pow((float)V / 255.0f, 2.2f);
    for (size_t I = 0; I < Count; I++)
    {
        const uint8_t* Page = Pages + I * BasisPageBytes;
        const size_t X0 = I % Columns, Y0 = I / Columns;
        for (size_t C = 0; C < 3; C++)
            for (size_t Y = 0; Y < Side; Y++)
            {
                const uint8_t* From = Page + C * Colour + Y * Side * 4;
                const size_t To = (Y0 * Side + Y) * Width + X0 * Side;
                std::memcpy(Out.Basis[C].data() + To * 4, From, Side * 4);
                for (size_t X = 0; X < Side; X++) Out.Ambient[(To + X) * 3 + C] = Light[From[X * 4]];
            }
        for (size_t Y = 0; Y < SunSide; Y++)
            std::memcpy(Out.SunVisibility.data() + (Y0 * SunSide + Y) * SunWidth + X0 * SunSide, Page + 3 * Colour + Y * SunSide, SunSide);
    }
    for (int C = 0; C < 3; C++) Out.BasisSun[C] = Sun[C];
}

void BasisSunLamp(const Maps::Lightmap& From, const float Sun[3], float Light[3])
{
    for (size_t C = 0; C < 3; C++)
    {
        double Sum = 0;
        size_t Lit = 0;
        for (size_t K = 0; K < From.Basis[C].size(); K += 4)
            if (const uint8_t V = From.Basis[C][K]; V != 0) Sum += V, Lit++;   // black: no surface there
        const float Mean = Lit ? (float)(Sum / (double)Lit / 255.0) : 0.0f;
        Light[C] = std::pow(Mean + Sun[C], 2.2f) - std::pow(Mean, 2.2f);
    }
}
}
