#pragma once

#include <cstdint>
#include <memory>

#include "DirectXTex.h"

#include "BinaryWriter.h"

enum class ImageFormat
{
    Standard_BMP,
    Standard_GIF,
    Standard_JPEG,
    Standard_PNG,
    Standard_TGA,
    Standard_TIFF,
    Standard_EXR,

    // Use the InFormat ImageFormat for export, if InFormat is NoConversion conversion will fail
    NoConversion,

    // This is used only for InFormat, which will read the DDS format from the header in the stream
    DDS_WithHeader,

    DDS_BC1_TYPELESS,
    DDS_BC1_UNORM,
    DDS_BC1_SRGB,
    DDS_BC2_TYPELESS,
    DDS_BC2_UNORM,
    DDS_BC2_SRGB,
    DDS_BC3_TYPELESS,
    DDS_BC3_UNORM,
    DDS_BC3_SRGB,
    DDS_BC4_TYPELESS,
    DDS_BC4_UNORM,
    DDS_BC4_SNORM,
    DDS_BC5_TYPELESS,
    DDS_BC5_UNORM,
    DDS_BC5_SNORM,
    DDS_BC6_TYPELESS,
    DDS_BC6_UF16,
    DDS_BC6_SF16,
    DDS_BC7_TYPELESS,
    DDS_BC7_UNORM,
    DDS_BC7_SRGB,

    DDS_Standard_A8R8G8B8,
    DDS_Standard_A8R8G8B8_SRGB,
    DDS_Standard_R8G8B8A8,
    DDS_Standard_R8G8B8A8_SRGB,
    DDS_Standard_R8G8B8,
    DDS_Standard_R9G9B9E5,
    DDS_Standard_R16G16B16A16_UNORM,
    DDS_Standard_R16G16B16A16_FLOAT,
    DDS_Standard_R32G32B32A32_UNORM,
    DDS_Standard_R32G32B32A32_FLOAT,
    DDS_Standard_R10G10B10A2_UNORM,
    DDS_Standard_D16_UNORM,
    DDS_Standard_A8_UNORM,
    DDS_Standard_R8_UNORM,
    DDS_Standard_R8_UINT,
    DDS_Standard_R16G16_FLOAT,
    DDS_Standard_R16_UNORM,
    DDS_Standard_R16_FLOAT,
    DDS_Standard_R32_UINT,
    DDS_Standard_R11G11B10_FLOAT,
    DDS_Standard_R8G8_UNORM
};

enum class ImagePatch
{
    NoPatch,

    // Convert a yellow-scale, compressed normalmap to a regular normalmap
    Normal_Expand,
    // Convert a normal, gloss, and occlusion map to a regular normalmap (Call of Duty: Infinite Warfare)
    Normal_COD_NOG,
    // A normal map its game's shaders read as two slopes (NormalSlope.h) as a regular one: the unit
    // normalize(sx, sy, 1) in RGB, alpha 1.0. Iw: CoD4, World at War, MW2, Black Ops, MW3, CoD
    // Online (DXT5nm); Bo2: Black Ops II; Ghosts; Cod2: Call of Duty 2 (DXT5nm)
    Normal_Slope_Iw,
    Normal_Slope_Bo2,
    Normal_Slope_Ghosts,
    Normal_Slope_Cod2,

    // Removes the alpha channel from the colormap
    Color_StripAlpha
};

class Image
{
public:

    // MinSide: an image narrower or lower than this is repeated (nearest pixel) up to it, 0: as it is
    static bool ConvertImageMemory(int8_t* ImageBuffer, uint64_t ImageSize, ImageFormat InFormat, const std::string& OutputFile, ImageFormat OutFormat, ImagePatch Patch = ImagePatch::NoPatch, uint32_t MinSide = 0);

    static bool ConvertToFormat(std::unique_ptr<DirectX::ScratchImage>& Image, DirectX::TexMetadata ImageMetadata, const std::string& OutputFile, ImageFormat OutFormat, ImagePatch Patch = ImagePatch::NoPatch, uint32_t MinSide = 0);

    static void PatchNormalFromCompressed(std::unique_ptr<DirectX::ScratchImage>& Image);
    // the mean of blue^2 / 3 the last Normal_Expand of this thread found (the variance of the normals under a
    // texel, Black Ops III to Cold War) and forgets it; < 0: none since
    static float TakeNormalVariance();
    // Convert a (COD) NOG (Normal, ambientocc, gloss) map to a normalmap)
    static void PatchNormalCODFromNOG(std::unique_ptr<DirectX::ScratchImage>& Image);
    // A slope-encoded normal map (ImagePatch::Normal_Slope_*) as unit X, Y, Z
    static void PatchNormalFromSlope(std::unique_ptr<DirectX::ScratchImage>& Image, ImagePatch Patch);

    static void PatchAlphaChannel(std::unique_ptr<DirectX::ScratchImage>& Image);


    static void WriteDDSHeaderToStream(int8_t* Buffer, uint32_t Width, uint32_t Height, uint32_t MipLevels, ImageFormat Format, uint32_t& ResultSize, bool isCubemap = false, uint32_t Depth = 1);

    static const uint32_t GetMaximumDDSHeaderSize();

    // Enables this thread to load the conversion objects
    static void SetupConversionThread();
    // Disables this thread for conversion, cleaning up
    static void DisableConversionThread();

    static void InitializeImageAPI();
    static void ShutdownImageAPI();

private:

    static std::unique_ptr<int8_t[]> BuildDDSHeader(uint32_t Width, uint32_t Height, uint32_t MipLevels, ImageFormat Format, uint32_t& ResultSize, bool isCubemap = false, uint32_t Depth = 1);
};