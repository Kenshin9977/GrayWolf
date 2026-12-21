#pragma once

// What a modern IW reader shares (MW3 (2023) today): images whose mips are package objects
// (local, on demand or CDN).

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

#include "CoDRawImageTranslator.h"
#include "CoDXModelTranslator.h"

namespace ModernIwReaders
{
    // Columns x Rows slices of Width x Height one after the other (block compressed: their 4x4 blocks), each perhaps
    // followed by its smaller levels, as the cells of one image; null when the sizes do not say so
    inline std::unique_ptr<XImageDDS> SheetOf(const uint8_t* Data, size_t Size, uint32_t Width, uint32_t Height, uint32_t Columns, uint32_t Rows, uint32_t Format)
    {
        const size_t Block = Format == 71 || Format == 72 || Format == 80 || Format == 81 ? 8 : (Format >= 74 && Format <= 78) || (Format >= 83 && Format <= 84) || (Format >= 95 && Format <= 99) ? 16 : 0;
        const size_t Cells = (size_t)Columns * Rows;
        if (Block == 0 || Cells == 0 || Width % 4 != 0 || Height % 4 != 0) return nullptr;
        const size_t Line = Width / 4 * Block, Lines = Height / 4, Slice = Size / Cells;
        if (Line == 0 || Size % Cells != 0 || Slice < Line * Lines) return nullptr;
        auto Out = std::make_unique<uint8_t[]>(Line * Lines * Cells);
        for (size_t C = 0; C < Cells; C++)
            for (size_t L = 0; L < Lines; L++)
                std::memcpy(Out.get() + ((C / Columns * Lines + L) * Columns + C % Columns) * Line, Data + C * Slice + L * Line, Line);
        return CoDRawImageTranslator::TranslateBC(Out, (uint32_t)(Line * Lines * Cells), Width * Columns, Height * Rows, (uint8_t)Format);
    }

    // An image (TImage) of MW2 (2022) / MW3 (2023): its pixels in the zone when loaded, else its
    // largest mip from the CDN or the on-demand cache, else the largest the local packages hold.
    // Formats maps the game's format to DXGI.
    // Sheet: an array of slices (TImage::Levels, its grid UnkByte0 columns by UnkByte1 rows) as one image, its slices the
    // cells row by row (a flipbook); false, its first slice.
    template <typename TImage, typename TMipArray>
    std::unique_ptr<XImageDDS> LoadMipImage(const XImage_t& Image, const uint32_t* Formats, bool Sheet = false)
    {
        auto ImageInfo = CoDAssets::GameInstance->Read<TImage>(Image.ImagePtr);
        std::unique_ptr<uint8_t[]> ImageData = nullptr;
        size_t ImageSize = 0;

        if (ImageInfo.LoadedImagePtr != 0)
        {
            ImageData = std::make_unique<uint8_t[]>(ImageInfo.BufferSize);
            ImageSize = (size_t)ImageInfo.BufferSize;

            if (CoDAssets::GameInstance->Read(ImageData.get(), ImageInfo.LoadedImagePtr, ImageSize) != ImageSize)
                return nullptr;

            const uint32_t Format = Formats[ImageInfo.ImageFormat];
            if (Sheet && ImageInfo.Levels > 1 && ImageInfo.Levels == ImageInfo.UnkByte0 * ImageInfo.UnkByte1)
                if (auto S = SheetOf(ImageData.get(), ImageSize, ImageInfo.Width, ImageInfo.Height, ImageInfo.UnkByte0, ImageInfo.UnkByte1, Format)) return S;
            return CoDRawImageTranslator::TranslateBC(ImageData, ImageSize, ImageInfo.Width, ImageInfo.Height, Format);
        }

        if (ImageInfo.MipMaps == 0)
            return nullptr;

        TMipArray Mips{};
        const size_t MipSize = sizeof(Mips.MipMaps[0]);
        size_t MipCount = std::min((size_t)ImageInfo.MipCount, Mips.GetMipCount());

        if (CoDAssets::GameInstance->Read((uint8_t*)&Mips.MipMaps, ImageInfo.MipMaps, MipCount * MipSize) != (MipCount * MipSize))
            return nullptr;

        ImageInfo.ImageFormat = Formats[ImageInfo.ImageFormat];

        // the largest mip the packages give (the install's, the game's on-demand cache, the CDN
        // when cdn_images is on: XSUBCache), the last record being the full size
        size_t HighestIndex = MipCount;
        for (size_t i = MipCount; i-- > 0 && ImageData == nullptr;)
        {
            if (!CoDAssets::InPackages(Mips.MipMaps[i].HashID)) continue;
            uint32_t PackageSize = 0;
            ImageData = CoDAssets::ReadPackages(Mips.MipMaps[i].HashID, PackageSize, (int32_t)Mips.GetImageSize(i));
            ImageSize = PackageSize;
            HighestIndex = i;
        }

        if (ImageData == nullptr || ImageSize == 0)
            return nullptr;

        const uint32_t Width = ImageInfo.Width >> (MipCount - HighestIndex - 1), Height = ImageInfo.Height >> (MipCount - HighestIndex - 1);
        if (Sheet && ImageInfo.Levels > 1 && ImageInfo.Levels == ImageInfo.UnkByte0 * ImageInfo.UnkByte1)
            if (auto S = SheetOf(ImageData.get(), ImageSize, Width, Height, ImageInfo.UnkByte0, ImageInfo.UnkByte1, ImageInfo.ImageFormat)) return S;
        return CoDRawImageTranslator::TranslateBC(ImageData, ImageSize, Width, Height,
                                                  ImageInfo.ImageFormat);
    }
}
