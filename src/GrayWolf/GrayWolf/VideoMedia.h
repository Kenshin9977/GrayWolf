#pragma once

// The games' films and videos (Bink 1 and 2, WebM, Matroska, MP4, RoQ), read through FFmpeg
// (libavformat / libavcodec: a pinned prebuilt build, tools/fetch-ffmpeg.ps1, its DLLs delay-loaded;
// Bink 2 video needs a build with the decoder upstream lacks). No FFmpeg type leaves VideoMedia.cpp.
//
// A video comes from a Source: a file on disk (Path), or any reader of a file stored elsewhere (a
// Battle.net CASC storage, VideoLibrary.h) given as its size and a read-at-offset function.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Video
{
    struct Source
    {
        std::string Name;   // what the video is called (a file name), for messages
        std::string Path;   // a file on disk, or empty when Read is given
        uint64_t Size = 0;  // with Read: the file's size
        // with an empty Path: Size bytes at Offset into Buffer, the count read returned
        std::function<size_t(uint64_t Offset, uint8_t* Buffer, size_t Size)> Read;

        static Source File(const std::string& Path);
    };

    struct StreamInfo
    {
        int Index = -1;
        bool Video = false;
        std::string Codec;        // FFmpeg's codec name ("binkvideo", "binkvideo2", "binkaudio_dct", "vp8"...)
        bool Decodable = false;   // this build has its decoder
        int Width = 0, Height = 0;
        double Fps = 0;
        int Rate = 0, Channels = 0;
        std::string Language;     // the container's tag, when it has one
    };

    struct Info
    {
        std::string Container;    // FFmpeg's demuxer name ("bink", "matroska,webm", "mov,mp4,..." "roq")
        std::string Magic;        // the first four bytes when printable ("BIKi", "KB2j"), else hex
        double Duration = 0;      // seconds
        int64_t Frames = 0;       // the video stream's frame count when the container says it
        std::vector<StreamInfo> Streams;
        int VideoStream = -1;     // the best video stream, -1 for none
        std::vector<int> AudioStreams;   // in stream order
        bool HasAlpha = false;    // the decoded pixel format carries alpha
    };

    // A path as UTF-8 text and back (the paths here are UTF-8, as FFmpeg's file protocol takes them).
    std::string Utf8(const std::filesystem::path& P);
    std::filesystem::path PathOf(const std::string& Utf8Text);

    // The extensions a video file has (lowercase, with the dot): .bik .bk2 .webm .mkv .mp4 .roq
    bool IsVideoExtension(const std::string& Ext);

    // Opens Src, reads its streams. False with Error when FFmpeg cannot open it.
    bool Probe(const Source& Src, Info& Out, std::string& Error);

    // An HDR film (MW4's Bink 2 with header flag 0x4, shown and exported mapped to SDR BT.709, VideoHdr.h):
    // "hdr=1 hdr_peak=... hdr_neutral_ct=... hdr_neutral_cp=... hdr_decoder_swaps=0|1"; empty for another film.
    std::string HdrText(const Source& Src);

    // Src written to OutPath as it is stored. False with Error, nothing left behind.
    bool SaveAs(const Source& Src, const std::string& OutPath, std::string& Error);

    // One RGBA frame (8 bits a channel, rows packed): the first one shown at or after Seconds.
    struct Frame
    {
        int Width = 0, Height = 0;
        double Seconds = 0;           // its presentation time
        bool Rough = false;           // Player: one near the time sought, shown until the one asked for is decoded
        std::vector<uint8_t> Rgba;
    };
    bool DecodeFrameAt(const Source& Src, double Seconds, Frame& Out, std::string& Error);

    // Every frame decoded once, nothing kept: how many, how long it took (a check of a decoder on a
    // whole file). Cancel may be null.
    struct DecodeStats { int64_t Frames = 0; int64_t Errors = 0; double Seconds = 0; double MediaSeconds = 0; std::string FirstError; };
    // FFmpeg's last error line, from any thread (its log is not printed)
    std::string LastLibraryMessage();

    // FFmpeg's DLLs, loaded at the first call (delay-loaded: GrayWolf runs without them). Looked for in
    // GRAYWOLF_FFMPEG_DIR, <exe folder>\ffmpeg, <exe folder>, %LOCALAPPDATA%\GrayWolf\ffmpeg. False with
    // the reason (missing, or another FFmpeg version) when video is unavailable; every call below
    // then fails with that reason.
    bool Available(std::string* Why = nullptr);
    bool DecodeAll(const Source& Src, DecodeStats& Out, std::string& Error, const std::atomic<bool>* Cancel = nullptr);

    // One audio stream decoded whole: interleaved f32, its rate, at most two channels (more are
    // mixed down to stereo). Stream: an index from Info::AudioStreams.
    bool DecodeAudio(const Source& Src, int Stream, std::vector<float>& Pcm, unsigned& Rate, unsigned& Channels,
                     std::string& Error, const std::atomic<bool>* Cancel = nullptr);

    // A sound file in memory (Name's extension helps the probe) decoded whole to interleaved 16-bit PCM,
    // every channel kept. Strict: any error the library reports fails it, with that message.
    bool DecodeSound(const std::string& Name, const uint8_t* Data, size_t Size, std::vector<int16_t>& Pcm, unsigned& Rate,
                     unsigned& Channels, std::string& Error);

    // Src written as an MP4 the usual players read: H.264 through Windows Media Foundation
    // (h264_mf), else MPEG-4 part 2, and AAC for the audio stream AudioStream (-1: the first; none
    // when the file has none). Progress gets the fraction done and returns false to stop.
    // Hdr10: an HDR film (HdrText not empty) kept HDR: HEVC Main 10, BT.2020 primaries, PQ, BT.2020
    // non-constant-luminance matrix, limited range, mastering display and content light level from its
    // header's peak (VideoHdr.h's Hdr10). Other films ignore it. Needs a 10-bit HEVC encoder
    // (Hdr10Available); without one the call fails, nothing written. The encoder: the first that opens of
    // hevc_nvenc (NVIDIA GPU), hevc_amf (AMD GPU), libx265 (CPU), hevc_mf; Hdr10Encoder names one to use
    // alone. Result: VideoEncoder the one used, Hdr10Skipped those that failed to open and why.
    struct Mp4Options { bool Hdr10 = false; std::string Hdr10Encoder; };
    struct TranscodeResult { std::string VideoEncoder, AudioEncoder, Hdr10Skipped; int64_t Frames = 0; double Seconds = 0; bool Hdr10 = false; };
    bool TranscodeMp4(const Source& Src, const std::string& OutPath, int AudioStream, TranscodeResult& Result,
                      std::string& Error, const std::function<bool(double)>& Progress = {}, const Mp4Options& Options = {});
    // Whether this FFmpeg build has a 10-bit HEVC encoder (hevc_nvenc, hevc_amf, libx265, or Media
    // Foundation's hevc_mf when it takes 10-bit pictures); false with the reason. A GPU encoder counts
    // although it may not open on this machine: libx265 is then used.
    bool Hdr10Available(std::string* Why = nullptr);

    // An HDR film's frame at or after Seconds as the HDR10 MP4 gets it: Yuv the 10-bit Y, Cb, Cr planes
    // (4:2:0, 16-bit values, rows packed), Planes the decoder's 8-bit Y, Ct, Cp planes (4:2:0, packed;
    // Ct/Cp in that order whatever the decoder's), Signal the HdrText of the film. A check of the
    // conversion; false with Error for a film that is not HDR.
    struct Hdr10Frame { int Width = 0, Height = 0; double Seconds = 0; std::vector<uint16_t> Yuv; std::vector<uint8_t> Planes; std::string Signal; };
    bool DecodeHdr10FrameAt(const Source& Src, double Seconds, Hdr10Frame& Out, std::string& Error);

    // A video playing: frames decoded ahead on a worker, the caller showing the one due at its
    // clock (the sound's position when the sound plays, else its own).
    class Player
    {
    public:
        Player();
        ~Player();
        Player(const Player&) = delete;
        Player& operator=(const Player&) = delete;

        bool Open(const Source& Src, std::string& Error);
        void Close();
        bool IsOpen() const;
        const Info& Streams() const;
        // an HDR film (shown mapped to SDR; its MP4 may be kept HDR, Mp4Options::Hdr10)
        bool Hdr() const;

        // Goes to the frame shown at Seconds. Until it is decoded Seeking() holds (the caller keeps its clock
        // and its sound still) and TakeFrame may give a Rough one near it.
        void Seek(double Seconds);
        bool Seeking() const;
        // The whole film's pictures for seeking are kept (Bink films, read in the background after Open).
        bool SeekReady() const;
        // Frames never shown because their time had passed
        int64_t Dropped() const;
        // The newest decoded frame due at Clock (seconds), moved into Out (whose buffer is used again);
        // false when the one shown still stands. After a Seek the first frame comes whatever the clock.
        bool TakeFrame(double Clock, Frame& Out);
        // The worker has decoded the last frame and the queue is empty.
        bool Ended() const;
        std::string LastError() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> P;
    };
}
