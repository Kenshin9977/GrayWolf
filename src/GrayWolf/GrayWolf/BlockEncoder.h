#pragma once

// A fast block compressor (BC1, BC3, BC4, BC5, BC7) for a map's smaller texture copies
// (ExportWriters::ResizedDdsCopies, map_textures_encoder fast). DirectXTex's own is made for quality:
// 134 ms for a 1K BC7 image on a GPU, one image at a time, 27 to 41 ms for the others. Here a block's
// colours are fitted with one line (BC7: mode 6, or mode 5 with a channel apart when one does not
// follow the others) and the ends refined once, on the calling thread.

#include <cstddef>
#include <cstdint>
#include <string>

namespace BlockEncoder
{
    enum class Format { Bc1, Bc3, Bc4, Bc5, Bc7 };

    // Bytes of a block, and bytes of a texel of the source: R8 (Bc4), R8G8 (Bc5), else R8G8B8A8
    size_t BlockBytes(Format F);
    size_t TexelBytes(Format F);

    // One image, Width x Height texels of the source format, a row every Pitch bytes, into Out (rows of
    // blocks one after the other). An edge block past the image repeats its last texels.
    void Encode(Format F, const uint8_t* Pixels, size_t Width, size_t Height, size_t Pitch, uint8_t* Out);

    // Images encoded, then decoded by DirectXTex, against the source; what failed, one line each
    std::string SelfTest();
}
