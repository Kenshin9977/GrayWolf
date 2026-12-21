#pragma once

// HDR films shown and exported as SDR: MW4's Bink 2 films with header flag 0x4 hold an ICtCp picture
// (BT.2100, PQ, full range) whose chroma is not centred on 128. They are mapped here to BT.709 SDR
// (sRGB-encoded RGBA): ICtCp -> linear BT.2020 light (scaled by the header's peak) -> tone map on the
// intensity -> BT.709 -> gamma. Facts and measures: graywolf-tools docs/films/playback.md.
// No FFmpeg type here: VideoMedia.cpp hands the planes.

#include "VideoMedia.h"

#include <array>
#include <cstdint>
#include <vector>

namespace Video::Hdr
{
    // What a film's header says (Bink 2 only)
    struct Film
    {
        bool Flag4 = false;      // header flag 0x4: the HDR films (with a fifth plane, not shown)
        double Peak = 10000;     // the last u16 of the 12 bytes flag 0x4 adds (1000 or 10000 seen): the nits a code of 1.0 stands for
    };
    // Reads Src's Bink 2 header; false (Film untouched) when it is no Bink 2 file with flag 0x4.
    bool ReadBink(const Source& Src, Film& Out);

    // How a picture's planes are read
    struct Signal
    {
        bool Swapped = false;          // planes 1/2 hold Cp/Ct (a decoder without the swap) rather than Ct/Cp
        double Peak = 10000;
        double NeutralCt = 128, NeutralCp = 128;   // the chroma codes of grey
        bool operator==(const Signal&) const = default;
    };

    // The chroma codes of grey in a film whose decoder does not centre them: the median over the darkest
    // pixels (luma <= 2 in a 2x2 block) of one picture, when there are enough of them (true); else false.
    // Ct/Cp are named for the planes' order given by Swapped.
    bool MeasureNeutral(const uint8_t* const Planes[3], const int Strides[3], int Width, int Height, bool Swapped, double& Ct, double& Cp);

    // The grey codes taken when no picture of the film shows enough black (measured on MW4's films, by header peak)
    void DefaultNeutral(double Peak, double& Ct, double& Cp);

    struct Tables;

    // A picture (planes Y, plane 1, plane 2 at half size each way, optional alpha) to packed RGBA,
    // on all cores. Tables are built once per Signal.
    class Mapper
    {
    public:
        void ToRgba(const Signal& S, const uint8_t* const Planes[4], const int Strides[4], int Width, int Height, uint8_t* Out, int OutStride);
    private:
        void Build(const Signal& S);
        Tables Rows() const;
        bool Built = false;
        Signal For;
        std::vector<float> Pq;               // PQ EOTF over [0, 1], Peak-scaled, relative to SDR white
        std::array<float, 256> Gain{};       // tone-mapped / linear, by luma code
        std::array<float, 256> Intensity{};  // I by luma code
        std::array<float, 256> Ct{}, Cp{};   // chroma by code
        std::vector<uint8_t> Encode;         // linear [0, 1] -> sRGB code
        std::vector<uint32_t> Cube;          // RGB of the pixels whose chroma is near grey, by code (Build)
        int Ct0 = 0, Cp0 = 0;
    };

    // HDR kept (an HDR10 stream): a picture to BT.2100 PQ Y'CbCr. ICtCp -> linear light (the PQ curve
    // scaled by the header's peak, as the SDR mapping reads it) -> linear BT.2020 RGB (clipped to
    // [0, 10000] nits) -> PQ R'G'B' -> BT.2020 non-constant-luminance Y'CbCr, 10 bits, limited range
    // (Y 64..940, Cb/Cr 64..960), 4:2:0 (a chroma sample: the mean of its four pixels' Cb/Cr, the
    // left-top siting of the source's). Out: planes Y, Cb, Cr of 16-bit values (low 10 bits), their
    // strides in values. On all cores; tables built once per Signal.
    class Hdr10
    {
    public:
        void ToYuv(const Signal& S, const uint8_t* const Planes[3], const int Strides[3], int Width, int Height,
                   uint16_t* const Out[3], const int OutStrides[3]);
        // the codes back to PQ R'G'B' [0, 1] (the inverse of the last step; a check of the conversion)
        static void RgbOf(int Y, int Cb, int Cr, double& R, double& G, double& B);
    private:
        void Build(const Signal& S);
        bool Built = false;
        Signal For;
        std::vector<float> Pq;        // PQ EOTF over [0, 1] (kPq steps), Peak-scaled, light / 10000 nits
        std::vector<float> Oetf;      // PQ signal by (light / 10000) ^ (1/4) over [0, 1]
        std::array<float, 256> Intensity{}, Ct{}, Cp{};
    };
}
