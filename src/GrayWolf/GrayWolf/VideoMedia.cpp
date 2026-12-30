#include "stdafx.h"

// FFmpeg behind VideoMedia.h: the demuxers and decoders of the games' videos, an RGBA frame for the
// preview, the sound as PCM for AudioPlayer, an MP4 for export. The DLLs are librempeg's, delay-loaded
// (tools/fetch-ffmpeg.ps1; LoadOnce below).
#include "VideoMedia.h"
#include "VideoHdr.h"
#include "VideoRefs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <execution>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <numeric>
#include <thread>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace Video
{
    namespace
    {
        std::string AvError(int Code)
        {
            char B[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(Code, B, sizeof(B));
            return B;
        }

        // FFmpeg's last error line (any thread), for the reports; nothing printed
        std::mutex LogLock;
        std::string LastLog;
        thread_local std::string* ThreadLog = nullptr;   // this thread's first error line goes there too (DecodeSound)
        void QuietLogs()
        {
            static std::once_flag Once;
            std::call_once(Once, [] {
                av_log_set_level(AV_LOG_ERROR);
                av_log_set_callback([](void* Avcl, int Level, const char* Fmt, va_list Args) {
                    if (Level > AV_LOG_ERROR) return;
                    char Line[512] = {};
                    int Prefix = 1;
                    av_log_format_line2(Avcl, Level, Fmt, Args, Line, sizeof(Line), &Prefix);
                    std::string L = Line;
                    while (!L.empty() && (L.back() == '\n' || L.back() == '\r')) L.pop_back();
                    if (ThreadLog && ThreadLog->empty()) *ThreadLog = L;
                    std::lock_guard Lk(LogLock);
                    LastLog = L;
                });
            });
        }

        // An opened input: a file through FFmpeg's own I/O, or a Source's reader through an AVIOContext.
        struct Input
        {
            AVFormatContext* Fmt = nullptr;
            AVIOContext* Io = nullptr;
            Source Src;
            uint64_t Pos = 0;
            std::string Magic;

            Input() = default;
            Input(const Input&) = delete;
            Input& operator=(const Input&) = delete;
            ~Input()
            {
                if (Fmt) avformat_close_input(&Fmt);
                if (Io) { av_freep(&Io->buffer); avio_context_free(&Io); }
            }

            static int ReadCb(void* Opaque, uint8_t* Buf, int Size)
            {
                auto* Self = static_cast<Input*>(Opaque);
                if (Self->Pos >= Self->Src.Size) return AVERROR_EOF;
                const size_t Want = (size_t)std::min<uint64_t>((uint64_t)Size, Self->Src.Size - Self->Pos);
                const size_t Got = Self->Src.Read(Self->Pos, Buf, Want);
                if (Got == 0) return AVERROR_EOF;
                Self->Pos += Got;
                return (int)Got;
            }
            static int64_t SeekCb(void* Opaque, int64_t Offset, int Whence)
            {
                auto* Self = static_cast<Input*>(Opaque);
                if (Whence & AVSEEK_SIZE) return (int64_t)Self->Src.Size;
                Whence &= ~AVSEEK_FORCE;
                int64_t To = Offset;
                if (Whence == SEEK_CUR) To = (int64_t)Self->Pos + Offset;
                else if (Whence == SEEK_END) To = (int64_t)Self->Src.Size + Offset;
                if (To < 0) return -1;
                Self->Pos = (uint64_t)To;
                return To;
            }

            // Opened again on the same source: back at the first packet, the streams as before
            bool Reopen()
            {
                if (Fmt) avformat_close_input(&Fmt);
                if (Io) { av_freep(&Io->buffer); avio_context_free(&Io); }
                Pos = 0;
                std::string Error;
                const Source S = Src;
                return Open(S, Error);
            }

            bool Open(const Source& S, std::string& Error)
            {
                QuietLogs();
                Src = S;
                // the magic, for the report (a Bink's revision letter says Bink 1 or 2)
                uint8_t Head[4] = {};
                size_t HeadGot = 0;
                if (!Src.Path.empty())
                {
                    std::ifstream F(PathOf(Src.Path), std::ios::binary);
                    F.read((char*)Head, 4);
                    HeadGot = (size_t)F.gcount();
                }
                else if (Src.Read && Src.Size >= 4) HeadGot = Src.Read(0, Head, 4);
                bool Printable = HeadGot == 4;
                for (size_t I = 0; I < HeadGot; I++) Printable = Printable && Head[I] >= 0x20 && Head[I] < 0x7f;
                if (Printable) Magic.assign((const char*)Head, 4);
                else { char Hex[16] = {}; for (size_t I = 0; I < HeadGot; I++) std::snprintf(Hex + I * 2, 3, "%02x", Head[I]); Magic = Hex; }

                int R = 0;
                if (!Src.Path.empty())
                    R = avformat_open_input(&Fmt, Src.Path.c_str(), nullptr, nullptr);   // FFmpeg's file protocol reads UTF-8 paths
                else
                {
                    if (!Src.Read || Src.Size == 0) { Error = "empty source"; return false; }
                    const int BufSize = 1 << 16;
                    auto* Buf = static_cast<uint8_t*>(av_malloc(BufSize));
                    Io = avio_alloc_context(Buf, BufSize, 0, this, &Input::ReadCb, nullptr, &Input::SeekCb);
                    if (!Io) { av_free(Buf); Error = "out of memory"; return false; }
                    Fmt = avformat_alloc_context();
                    Fmt->pb = Io;
                    Fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
                    R = avformat_open_input(&Fmt, Src.Name.c_str(), nullptr, nullptr);
                }
                if (R < 0) { Fmt = nullptr; Error = "open: " + AvError(R); return false; }
                R = avformat_find_stream_info(Fmt, nullptr);
                if (R < 0) { Error = "stream info: " + AvError(R); return false; }
                return true;
            }

            int BestVideo() const
            {
                const int I = av_find_best_stream(Fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
                return I >= 0 ? I : -1;
            }
        };

        struct CodecCtx
        {
            AVCodecContext* C = nullptr;
            CodecCtx() = default;
            CodecCtx(const CodecCtx&) = delete;
            CodecCtx& operator=(const CodecCtx&) = delete;
            ~CodecCtx() { if (C) avcodec_free_context(&C); }
        };
        struct PacketPtr
        {
            AVPacket* P = av_packet_alloc();
            ~PacketPtr() { av_packet_free(&P); }
        };
        struct FramePtr
        {
            AVFrame* F = av_frame_alloc();
            ~FramePtr() { av_frame_free(&F); }
        };

        bool OpenDecoder(AVStream* St, CodecCtx& Out, std::string& Error)
        {
            Out.C = NewDecoder(St->codecpar, St->time_base, 0, Error);
            return Out.C != nullptr;
        }

        double FrameSeconds(const AVFrame* F, AVRational Tb)
        {
            const int64_t Ts = F->best_effort_timestamp != AV_NOPTS_VALUE ? F->best_effort_timestamp : F->pts;
            return Ts == AV_NOPTS_VALUE ? -1.0 : Ts * av_q2d(Tb);
        }

        // A frame the decoder tags as PQ ICtCp (librempeg's Bink 2 with the plane swap)
        bool TaggedIctcp(const AVFrame* F) { return F->colorspace == AVCOL_SPC_ICTCP && F->color_trc == AVCOL_TRC_SMPTE2084; }

        // An HDR film's signal (VideoHdr.h), else false: a Bink 2 with header flag 0x4. Its frame 0 is
        // decoded once: the decoder's tags say the planes' order, its black the chroma's grey.
        bool FilmSignal(const Input& In, int Vs, Hdr::Signal& Out)
        {
            Hdr::Film Film;
            // (by the magic: the codec ids of librempeg builds of the same major may differ)
            if (Vs < 0 || In.Magic.rfind("KB2", 0) != 0 || !Hdr::ReadBink(In.Src, Film)) return false;
            Out = Hdr::Signal{};
            Out.Peak = Film.Peak;
            Hdr::DefaultNeutral(Film.Peak, Out.NeutralCt, Out.NeutralCp);
            Out.Swapped = true;   // a decoder without the swap leaves no tag
            const AVStream* St = In.Fmt->streams[Vs];
            BinkIndex Index; BinkDecoder D; std::string Why;
            if (!Index.Open(In.Fmt, Vs, In.Magic) || !D.Open(In.Src, St->codecpar, St->time_base, &Index, 0, Why) || !D.Decode(0)) return true;
            const AVFrame* F = D.Picture();
            Out.Swapped = !TaggedIctcp(F);
            const uint8_t* const Planes[3] = { F->data[0], F->data[1], F->data[2] };
            const int Strides[3] = { F->linesize[0], F->linesize[1], F->linesize[2] };
            Hdr::MeasureNeutral(Planes, Strides, F->width, F->height, Out.Swapped, Out.NeutralCt, Out.NeutralCp);
            return true;
        }

        // An HDR frame mapped to SDR RGBA (VideoHdr.h): with the film's signal, or a frame tagged PQ ICtCp
        bool HdrToRgba(Hdr::Mapper& Map, const Hdr::Signal* Film, const AVFrame* F, uint8_t* Out, int OutStride)
        {
            Hdr::Signal Tagged;
            if (!Film && !TaggedIctcp(F)) return false;
            const AVPixFmtDescriptor* D = av_pix_fmt_desc_get((AVPixelFormat)F->format);
            if (!D || (F->format != AV_PIX_FMT_YUV420P && F->format != AV_PIX_FMT_YUVA420P && F->format != AV_PIX_FMT_YUVJ420P)) return false;
            const uint8_t* const Planes[4] = { F->data[0], F->data[1], F->data[2], F->format == AV_PIX_FMT_YUVA420P ? F->data[3] : nullptr };
            const int Strides[4] = { F->linesize[0], F->linesize[1], F->linesize[2], F->linesize[3] };
            Map.ToRgba(Film ? *Film : Tagged, Planes, Strides, F->width, F->height, Out, OutStride);
            return true;
        }

        // The frame converted to packed RGBA (an HDR film's mapped to SDR).
        struct ToRgba
        {
            SwsContext* Sws = nullptr;
            const Hdr::Signal* Film = nullptr;   // an HDR film's signal, or null
            Hdr::Mapper Map;
            ~ToRgba() { sws_freeContext(Sws); }
            bool Convert(const AVFrame* F, Frame& Out)
            {
                if (F->width <= 0 || F->height <= 0) return false;
                if (Film || TaggedIctcp(F))
                {
                    Out.Width = F->width; Out.Height = F->height;
                    Out.Rgba.resize((size_t)F->width * F->height * 4);
                    if (HdrToRgba(Map, Film, F, Out.Rgba.data(), F->width * 4)) return true;
                }
                Sws = sws_getCachedContext(Sws, F->width, F->height, (AVPixelFormat)F->format, F->width, F->height, AV_PIX_FMT_RGBA,
                                           SWS_BILINEAR, nullptr, nullptr, nullptr);
                if (!Sws) return false;
                Out.Width = F->width; Out.Height = F->height;
                Out.Rgba.resize((size_t)F->width * F->height * 4);
                uint8_t* Dst[4] = { Out.Rgba.data(), nullptr, nullptr, nullptr };
                int DstStride[4] = { F->width * 4, 0, 0, 0 };
                sws_scale(Sws, F->data, F->linesize, 0, F->height, Dst, DstStride);
                return true;
            }
        };

        // Back to the last keyframe before Seconds (Bink's demuxer: to the first frame)
        void Rewind(Input& In, int Vs, double Seconds)
        {
            // RoQ has no index and no seek: FFmpeg's generic seek reads to the end of the file
            if (In.Fmt->iformat && std::strcmp(In.Fmt->iformat->name, "roq") == 0)
            {
                In.Reopen();
                return;
            }
            const int64_t Target = (int64_t)std::llround(Seconds / av_q2d(In.Fmt->streams[Vs]->time_base));
            if (Seconds <= 0) avformat_seek_file(In.Fmt, Vs, INT64_MIN, 0, 0, 0);
            else av_seek_frame(In.Fmt, Vs, Target, AVSEEK_FLAG_BACKWARD);
        }

        // A RoQ's pictures and rate: the file says neither its length nor their number, so its chunks are
        // walked (each 8 bytes: id, size, argument; the first one's argument is the rate)
        bool RoqLength(const Source& Src, int64_t& Frames, double& Fps)
        {
            SourceReader From(Src);
            uint8_t H[8];
            if (From.Read(0, H, 8) != 8 || (H[0] | H[1] << 8) != 0x1084) return false;
            Fps = H[6] | H[7] << 8;
            Frames = 0;
            for (uint64_t At = 8; From.Read(At, H, 8) == 8;)
            {
                const int Id = H[0] | H[1] << 8;
                if (Id == 0x1011 || Id == 0x1012) Frames++;   // a picture: quadtree or JPEG
                At += 8 + (H[2] | H[3] << 8 | H[4] << 16 | (uint64_t)H[5] << 24);
            }
            return Frames > 0 && Fps > 0;
        }

        // A decoded audio frame as float planes at its own rate, at most two channels (the first two:
        // front left / right in FFmpeg's order). No libswresample: librempeg has none.
        struct SampleConv
        {
            int Channels = 0;
            std::vector<float> Planes[2];
            void Init(const AVCodecContext* Dec) { Channels = std::clamp(Dec->ch_layout.nb_channels, 1, 2); }
            static float At(const AVFrame* F, int Ch, int I)
            {
                const AVSampleFormat Fmt = (AVSampleFormat)F->format;
                const bool Planar = av_sample_fmt_is_planar(Fmt) != 0;
                const int N = F->ch_layout.nb_channels;
                const uint8_t* P = Planar ? F->extended_data[Ch] : F->extended_data[0];
                const size_t K = Planar ? (size_t)I : (size_t)I * N + Ch;
                switch (av_get_packed_sample_fmt(Fmt))
                {
                case AV_SAMPLE_FMT_U8:  return (P[K] - 128) / 128.0f;
                case AV_SAMPLE_FMT_S16: return reinterpret_cast<const int16_t*>(P)[K] / 32768.0f;
                case AV_SAMPLE_FMT_S32: return (float)(reinterpret_cast<const int32_t*>(P)[K] / 2147483648.0);
                case AV_SAMPLE_FMT_S64: return (float)(reinterpret_cast<const int64_t*>(P)[K] / 9223372036854775808.0);
                case AV_SAMPLE_FMT_FLT: return reinterpret_cast<const float*>(P)[K];
                case AV_SAMPLE_FMT_DBL: return (float)reinterpret_cast<const double*>(P)[K];
                default: return 0.0f;
                }
            }
            // Planes[0..Channels) hold the frame's samples
            void Convert(const AVFrame* F)
            {
                const int In = std::max(1, F->ch_layout.nb_channels);
                for (int C = 0; C < Channels; C++)
                {
                    Planes[C].resize((size_t)F->nb_samples);
                    const int Src = std::min(C, In - 1);   // a mono frame in a stereo stream: both sides
                    for (int I = 0; I < F->nb_samples; I++) Planes[C][I] = At(F, Src, I);
                }
            }
        };
    }

    namespace
    {
        // The DLLs in dependency order; their names are the ones the import libs were made for.
        constexpr const wchar_t* kDlls[] = { L"avutil-", L"swscale-", L"avcodec-", L"avformat-" };
        constexpr int kMajors[] = { LIBAVUTIL_VERSION_MAJOR, LIBSWSCALE_VERSION_MAJOR, LIBAVCODEC_VERSION_MAJOR, LIBAVFORMAT_VERSION_MAJOR };

        std::filesystem::path ExeDir()
        {
            wchar_t B[MAX_PATH * 4] = {};
            GetModuleFileNameW(nullptr, B, (DWORD)std::size(B));
            return std::filesystem::path(B).parent_path();
        }

        std::wstring DllName(int I) { return std::wstring(kDlls[I]) + std::to_wstring(kMajors[I]) + L".dll"; }

        struct Loaded { bool Ok = false; std::string Why; };

        Loaded LoadOnce()
        {
            Loaded L;
            std::vector<std::filesystem::path> Dirs;
            wchar_t Env[MAX_PATH * 4] = {};
            if (GetEnvironmentVariableW(L"GRAYWOLF_FFMPEG_DIR", Env, (DWORD)std::size(Env))) Dirs.push_back(Env);
            Dirs.push_back(ExeDir() / "ffmpeg");
            Dirs.push_back(ExeDir());
            if (GetEnvironmentVariableW(L"LOCALAPPDATA", Env, (DWORD)std::size(Env))) Dirs.push_back(std::filesystem::path(Env) / "GrayWolf" / "ffmpeg");
            std::error_code Ec;
            for (const auto& D : Dirs)
            {
                if (!std::filesystem::is_regular_file(D / DllName(2), Ec)) continue;
                bool All = true;
                for (int I = 0; I < (int)std::size(kDlls) && All; I++)
                {
                    const HMODULE Kept = LoadLibraryExW((D / DllName(I)).c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);   // for the process's life
                    All = Kept != nullptr;
                }
                if (!All) { L.Why = "FFmpeg's DLLs in " + Utf8(D) + " do not load"; return L; }
                // the delay-loaded imports now bind to these modules (same names)
                if ((int)(avcodec_version() >> 16) != LIBAVCODEC_VERSION_MAJOR || (int)(avformat_version() >> 16) != LIBAVFORMAT_VERSION_MAJOR)
                {
                    L.Why = "FFmpeg's DLLs in " + Utf8(D) + " are another version";
                    return L;
                }
                L.Ok = true;
                return L;
            }
            L.Why = "video needs FFmpeg's DLLs (" + Utf8(std::filesystem::path(DllName(2))) + " and the others), not found next to GrayWolf.exe";
            return L;
        }

        bool Ready(std::string& Error)
        {
            std::string Why;
            if (Available(&Why)) return true;
            Error = Why;
            return false;
        }
    }

    bool Available(std::string* Why)
    {
        static const Loaded L = LoadOnce();
        if (Why) *Why = L.Why;
        return L.Ok;
    }

    std::string Utf8(const std::filesystem::path& P)
    {
        const std::u8string S = P.u8string();
        return std::string(S.begin(), S.end());
    }

    std::filesystem::path PathOf(const std::string& Utf8Text)
    {
        return std::filesystem::path(std::u8string(Utf8Text.begin(), Utf8Text.end()));
    }

    std::string LastLibraryMessage()
    {
        std::lock_guard Lk(LogLock);
        return LastLog;
    }

    Source Source::File(const std::string& Path)
    {
        Source S;
        S.Path = Path;
        S.Name = Video::Utf8(Video::PathOf(Path).filename());
        return S;
    }

    bool IsVideoExtension(const std::string& Ext)
    {
        return Ext == ".bik" || Ext == ".bk2" || Ext == ".webm" || Ext == ".mkv" || Ext == ".mp4" || Ext == ".roq";
    }

    static void FillInfo(const Input& In, Info& Out)
    {
        Out = Info{};
        Out.Container = In.Fmt->iformat ? In.Fmt->iformat->name : "";
        Out.Magic = In.Magic;
        if (In.Fmt->duration > 0) Out.Duration = In.Fmt->duration / (double)AV_TIME_BASE;
        Out.VideoStream = In.BestVideo();
        for (unsigned I = 0; I < In.Fmt->nb_streams; I++)
        {
            const AVStream* St = In.Fmt->streams[I];
            const AVCodecParameters* Cp = St->codecpar;
            StreamInfo S;
            S.Index = (int)I;
            S.Video = Cp->codec_type == AVMEDIA_TYPE_VIDEO;
            if (!S.Video && Cp->codec_type != AVMEDIA_TYPE_AUDIO) continue;
            S.Codec = Cp->codec_id == AV_CODEC_ID_NONE ? "none" : avcodec_get_name(Cp->codec_id);
            S.Decodable = avcodec_find_decoder(Cp->codec_id) != nullptr;
            if (const AVDictionaryEntry* L = av_dict_get(St->metadata, "language", nullptr, 0)) S.Language = L->value;
            if (S.Video)
            {
                S.Width = Cp->width; S.Height = Cp->height;
                const AVRational R = St->avg_frame_rate.num ? St->avg_frame_rate : St->r_frame_rate;
                S.Fps = R.den ? av_q2d(R) : 0;
                if ((int)I == Out.VideoStream)
                {
                    Out.Frames = St->nb_frames > 0 ? St->nb_frames
                               : St->duration > 0 && S.Fps > 0 ? (int64_t)std::llround(St->duration * av_q2d(St->time_base) * S.Fps) : 0;
                    if (const AVPixFmtDescriptor* D = av_pix_fmt_desc_get((AVPixelFormat)Cp->format)) Out.HasAlpha = (D->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
                    if (Out.Duration <= 0 && St->duration > 0) Out.Duration = St->duration * av_q2d(St->time_base);
                }
            }
            else
            {
                S.Rate = Cp->sample_rate; S.Channels = Cp->ch_layout.nb_channels;
                Out.AudioStreams.push_back((int)I);
            }
            Out.Streams.push_back(std::move(S));
        }
        if (double Fps = 0; Out.Container == "roq" && Out.Duration <= 0 && RoqLength(In.Src, Out.Frames, Fps)) Out.Duration = Out.Frames / Fps;
    }

    bool SaveAs(const Source& Src, const std::string& OutPath, std::string& Error)
    {
        std::error_code Ec;
        const std::filesystem::path To = PathOf(OutPath);
        if (!Src.Path.empty())
        {
            if (std::filesystem::copy_file(PathOf(Src.Path), To, std::filesystem::copy_options::overwrite_existing, Ec)) return true;
            Error = Ec.message();
            return false;
        }
        std::ofstream Out(To, std::ios::binary);
        if (!Out) { Error = "cannot write " + OutPath; return false; }
        std::vector<uint8_t> Buf(1 << 20);
        SourceReader From(Src);
        uint64_t At = 0;
        while (Out && At < Src.Size)
        {
            const size_t Got = From.Read(At, Buf.data(), (size_t)std::min<uint64_t>(Buf.size(), Src.Size - At));
            if (Got == 0) break;
            Out.write((const char*)Buf.data(), (std::streamsize)Got);
            At += Got;
        }
        Out.close();
        if (Out && At == Src.Size) return true;
        Error = At == Src.Size ? "write error" : "the film could not be read to its end";
        std::filesystem::remove(To, Ec);
        return false;
    }

    bool Probe(const Source& Src, Info& Out, std::string& Error)
    {
        if (!Ready(Error)) return false;
        Input In;
        if (!In.Open(Src, Error)) return false;
        FillInfo(In, Out);
        return true;
    }

    bool DecodeFrameAt(const Source& Src, double Seconds, Frame& Out, std::string& Error)
    {
        if (!Ready(Error)) return false;
        Input In;
        if (!In.Open(Src, Error)) return false;
        const int Vs = In.BestVideo();
        if (Vs < 0) { Error = "no video stream"; return false; }
        Hdr::Signal Film;
        const bool IsHdr = FilmSignal(In, Vs, Film);
        if (BinkIndex Index; Index.Open(In.Fmt, Vs, In.Magic))
        {
            const AVStream* St = In.Fmt->streams[Vs];
            const int64_t N = std::max<int64_t>(0, (int64_t)std::ceil(Seconds / av_q2d(St->time_base) - 0.05));
            if (N >= Index.Count()) { Error = "no frame at that time"; return false; }
            BinkDecoder D;
            if (!D.Open(Src, St->codecpar, St->time_base, &Index, 0, Error)) return false;
            bool Ok = false;
            for (int64_t I = Index.KeyBefore(N); I <= N; I++) Ok = D.Decode(I);
            ToRgba Conv;
            if (IsHdr) Conv.Film = &Film;
            if (!Ok || !Conv.Convert(D.Picture(), Out)) { Error = "the frame does not decode"; return false; }
            Out.Seconds = N * av_q2d(St->time_base);
            return true;
        }
        CodecCtx Dec;
        if (!OpenDecoder(In.Fmt->streams[Vs], Dec, Error)) return false;
        const AVRational Tb = In.Fmt->streams[Vs]->time_base;
        if (Seconds > 0) Rewind(In, Vs, Seconds);
        PacketPtr Pkt; FramePtr Fr; ToRgba Conv;
        if (IsHdr) Conv.Film = &Film;
        bool Draining = false;
        for (;;)
        {
            if (!Draining)
            {
                const int R = av_read_frame(In.Fmt, Pkt.P);
                if (R < 0) { Draining = true; avcodec_send_packet(Dec.C, nullptr); }
                else
                {
                    const bool Skip = Pkt.P->stream_index != Vs;
                    if (!Skip) avcodec_send_packet(Dec.C, Pkt.P);
                    av_packet_unref(Pkt.P);
                    if (Skip) continue;
                }
            }
            for (;;)
            {
                const int R = avcodec_receive_frame(Dec.C, Fr.F);
                if (R == AVERROR(EAGAIN)) break;
                if (R < 0)
                {
                    if (Draining) { Error = "no frame at that time"; return false; }
                    break;   // a damaged frame: the next packet goes on
                }
                const double T = FrameSeconds(Fr.F, Tb);
                if (T + 1e-3 >= Seconds || T < 0)
                {
                    if (!Conv.Convert(Fr.F, Out)) { Error = "pixel conversion"; return false; }
                    Out.Seconds = std::max(0.0, T);
                    return true;
                }
                av_frame_unref(Fr.F);
            }
        }
    }

    std::string HdrText(const Source& Src)
    {
        std::string Error;
        if (!Ready(Error)) return {};
        Input In;
        Hdr::Signal S;
        if (!In.Open(Src, Error) || !FilmSignal(In, In.BestVideo(), S)) return {};
        return std::format("hdr=1 hdr_peak={:.0f} hdr_neutral_ct={:.1f} hdr_neutral_cp={:.1f} hdr_decoder_swaps={}", S.Peak, S.NeutralCt, S.NeutralCp, S.Swapped ? 0 : 1);
    }

    bool DecodeHdr10FrameAt(const Source& Src, double Seconds, Hdr10Frame& Out, std::string& Error)
    {
        if (!Ready(Error)) return false;
        Input In;
        if (!In.Open(Src, Error)) return false;
        const int Vs = In.BestVideo();
        Hdr::Signal Film;
        if (Vs < 0 || !FilmSignal(In, Vs, Film)) { Error = "not an HDR film"; return false; }
        BinkIndex Index;
        if (!Index.Open(In.Fmt, Vs, In.Magic)) { Error = "not a Bink film"; return false; }
        const AVStream* St = In.Fmt->streams[Vs];
        const int64_t N = std::max<int64_t>(0, (int64_t)std::ceil(Seconds / av_q2d(St->time_base) - 0.05));
        if (N >= Index.Count()) { Error = "no frame at that time"; return false; }
        BinkDecoder D;
        if (!D.Open(Src, St->codecpar, St->time_base, &Index, 0, Error)) return false;
        bool Ok = false;
        for (int64_t I = Index.KeyBefore(N); I <= N; I++) Ok = D.Decode(I);
        const AVFrame* F = D.Picture();
        if (!Ok || !F || (F->format != AV_PIX_FMT_YUV420P && F->format != AV_PIX_FMT_YUVA420P && F->format != AV_PIX_FMT_YUVJ420P))
        {
            Error = "the frame does not decode";
            return false;
        }
        const int W = F->width, H = F->height, Cw = (W + 1) / 2, Ch = (H + 1) / 2;
        Out = Hdr10Frame{};
        Out.Width = W; Out.Height = H;
        Out.Seconds = N * av_q2d(St->time_base);
        Out.Signal = std::format("hdr_peak={:.0f} hdr_neutral_ct={:.1f} hdr_neutral_cp={:.1f} hdr_decoder_swaps={}", Film.Peak, Film.NeutralCt, Film.NeutralCp, Film.Swapped ? 0 : 1);
        Out.Yuv.resize((size_t)W * H + 2 * (size_t)Cw * Ch);
        uint16_t* const Dst[3] = { Out.Yuv.data(), Out.Yuv.data() + (size_t)W * H, Out.Yuv.data() + (size_t)W * H + (size_t)Cw * Ch };
        const int DstStrides[3] = { W, Cw, Cw };
        const uint8_t* const Planes[3] = { F->data[0], F->data[1], F->data[2] };
        const int Strides[3] = { F->linesize[0], F->linesize[1], F->linesize[2] };
        Hdr::Hdr10 Conv;
        Conv.ToYuv(Film, Planes, Strides, W, H, Dst, DstStrides);
        // the source planes, Ct then Cp
        Out.Planes.resize((size_t)W * H + 2 * (size_t)Cw * Ch);
        const int Ctp = Film.Swapped ? 2 : 1, Cpp = Film.Swapped ? 1 : 2;
        for (int R = 0; R < H; R++) std::memcpy(Out.Planes.data() + (size_t)R * W, F->data[0] + (ptrdiff_t)R * F->linesize[0], W);
        for (int R = 0; R < Ch; R++)
        {
            std::memcpy(Out.Planes.data() + (size_t)W * H + (size_t)R * Cw, F->data[Ctp] + (ptrdiff_t)R * F->linesize[Ctp], Cw);
            std::memcpy(Out.Planes.data() + (size_t)W * H + (size_t)Cw * Ch + (size_t)R * Cw, F->data[Cpp] + (ptrdiff_t)R * F->linesize[Cpp], Cw);
        }
        return true;
    }

    bool DecodeAll(const Source& Src, DecodeStats& Out, std::string& Error, const std::atomic<bool>* Cancel)
    {
        if (!Ready(Error)) return false;
        Out = DecodeStats{};
        Input In;
        if (!In.Open(Src, Error)) return false;
        const int Vs = In.BestVideo();
        if (Vs < 0) { Error = "no video stream"; return false; }
        CodecCtx Dec;
        if (!OpenDecoder(In.Fmt->streams[Vs], Dec, Error)) return false;
        const AVRational Tb = In.Fmt->streams[Vs]->time_base;
        const auto Start = std::chrono::steady_clock::now();
        PacketPtr Pkt; FramePtr Fr;
        bool Draining = false, Done = false;
        while (!Done)
        {
            if (Cancel && Cancel->load()) { Error = "cancelled"; return false; }
            if (!Draining)
            {
                if (av_read_frame(In.Fmt, Pkt.P) < 0) { Draining = true; avcodec_send_packet(Dec.C, nullptr); }
                else
                {
                    const int E = Pkt.P->stream_index == Vs ? avcodec_send_packet(Dec.C, Pkt.P) : 0;
                    if (E < 0 && E != AVERROR(EAGAIN)) { if (!Out.Errors++) Out.FirstError = AvError(E) + " | " + LastLibraryMessage(); }
                    av_packet_unref(Pkt.P);
                }
            }
            for (;;)
            {
                const int R = avcodec_receive_frame(Dec.C, Fr.F);
                if (R == AVERROR(EAGAIN)) break;
                if (R == AVERROR_EOF) { Done = true; break; }
                if (R < 0) { if (!Out.Errors++) Out.FirstError = AvError(R) + " | " + LastLibraryMessage(); if (Draining) Done = true; break; }
                Out.Frames++;
                Out.MediaSeconds = std::max(Out.MediaSeconds, FrameSeconds(Fr.F, Tb));
                av_frame_unref(Fr.F);
            }
        }
        Out.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        return true;
    }

    bool DecodeAudio(const Source& Src, int Stream, std::vector<float>& Pcm, unsigned& Rate, unsigned& Channels,
                     std::string& Error, const std::atomic<bool>* Cancel)
    {
        Pcm.clear(); Rate = Channels = 0;
        if (!Ready(Error)) return false;
        Input In;
        if (!In.Open(Src, Error)) return false;
        if (Stream < 0 || Stream >= (int)In.Fmt->nb_streams || In.Fmt->streams[Stream]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
        { Error = "no such audio stream"; return false; }
        for (unsigned I = 0; I < In.Fmt->nb_streams; I++)
            if ((int)I != Stream) In.Fmt->streams[I]->discard = AVDISCARD_ALL;
        CodecCtx Dec;
        if (!OpenDecoder(In.Fmt->streams[Stream], Dec, Error)) return false;
        SampleConv Sc;
        Sc.Init(Dec.C);
        Rate = (unsigned)Dec.C->sample_rate;
        Channels = (unsigned)Sc.Channels;
        PacketPtr Pkt; FramePtr Fr;
        bool Draining = false, Done = false;
        while (!Done)
        {
            if (Cancel && Cancel->load()) { Error = "cancelled"; return false; }
            if (!Draining)
            {
                if (av_read_frame(In.Fmt, Pkt.P) < 0) { Draining = true; avcodec_send_packet(Dec.C, nullptr); }
                else
                {
                    if (Pkt.P->stream_index == Stream) avcodec_send_packet(Dec.C, Pkt.P);
                    av_packet_unref(Pkt.P);
                }
            }
            for (;;)
            {
                const int R = avcodec_receive_frame(Dec.C, Fr.F);
                if (R == AVERROR(EAGAIN)) break;
                if (R < 0) { if (Draining) Done = true; break; }
                Sc.Convert(Fr.F);
                const size_t Base = Pcm.size();
                Pcm.resize(Base + (size_t)Fr.F->nb_samples * Channels);
                for (int I = 0; I < Fr.F->nb_samples; I++)
                    for (unsigned C = 0; C < Channels; C++) Pcm[Base + (size_t)I * Channels + C] = Sc.Planes[C][I];
                av_frame_unref(Fr.F);
            }
        }
        if (Pcm.empty()) { Error = "no samples decoded"; return false; }
        return true;
    }

    bool DecodeSound(const std::string& Name, const uint8_t* Data, size_t Size, std::vector<int16_t>& Pcm, unsigned& Rate,
                     unsigned& Channels, std::string& Error)
    {
        Pcm.clear(); Rate = Channels = 0;
        if (!Ready(Error)) return false;
        std::string Log;
        struct LogScope { explicit LogScope(std::string* To) { ThreadLog = To; } ~LogScope() { ThreadLog = nullptr; } } Scope(&Log);
        Source Src;
        Src.Name = Name;
        Src.Size = Size;
        Src.Read = [Data, Size](uint64_t Offset, uint8_t* Buffer, size_t Want) -> size_t {
            if (Offset >= Size) return 0;
            const size_t N = std::min(Want, Size - (size_t)Offset);
            std::memcpy(Buffer, Data + Offset, N);
            return N;
        };
        Input In;
        if (!In.Open(Src, Error)) return false;
        const int Stream = av_find_best_stream(In.Fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        CodecCtx Dec;
        if (Stream < 0) { Error = "no audio stream"; return false; }
        if (!OpenDecoder(In.Fmt->streams[Stream], Dec, Error)) return false;
        Rate = (unsigned)Dec.C->sample_rate;
        Channels = (unsigned)Dec.C->ch_layout.nb_channels;
        PacketPtr Pkt; FramePtr Fr;
        for (bool Draining = false; Log.empty();)
        {
            int R = av_read_frame(In.Fmt, Pkt.P);
            Draining = R < 0;
            if (Draining || Pkt.P->stream_index == Stream)
            {
                R = avcodec_send_packet(Dec.C, Draining ? nullptr : Pkt.P);
                if (R < 0) { Error = AvError(R); return false; }
                while ((R = avcodec_receive_frame(Dec.C, Fr.F)) >= 0)
                {
                    if ((unsigned)Fr.F->ch_layout.nb_channels != Channels) { Error = "the channel count changes"; return false; }
                    for (int I = 0; I < Fr.F->nb_samples; I++)
                        for (unsigned C = 0; C < Channels; C++)
                            Pcm.push_back((int16_t)std::clamp(std::lrintf(SampleConv::At(Fr.F, (int)C, I) * 32768.0f), -32768l, 32767l));
                    av_frame_unref(Fr.F);
                }
                if (R != AVERROR(EAGAIN) && R != AVERROR_EOF) { Error = AvError(R); return false; }
            }
            av_packet_unref(Pkt.P);
            if (Draining) break;
        }
        if (!Log.empty()) { Error = Log; return false; }
        if (Pcm.empty()) { Error = "no samples decoded"; return false; }
        return true;
    }

    // ---- MP4 export

    namespace
    {
        // The 10-bit HEVC encoders this build has, in the order tried, each with the 10-bit 4:2:0 format it
        // takes (yuv420p10 or P010): NVIDIA's NVENC and AMD's AMF on the GPU (they open only on a machine
        // with that GPU and a driver recent enough), x265 on the CPU, Media Foundation's. Only: that one alone.
        struct Hdr10Enc { const AVCodec* Enc = nullptr; AVPixelFormat Format = AV_PIX_FMT_NONE; };
        std::vector<Hdr10Enc> Hdr10Encoders(const std::string& Only = {})
        {
            std::vector<Hdr10Enc> Out;
            for (const char* Name : { "hevc_nvenc", "hevc_amf", "libx265", "hevc_mf" })
            {
                if (!Only.empty() && Only != Name) continue;
                const AVCodec* Enc = avcodec_find_encoder_by_name(Name);
                if (!Enc) continue;
                const void* List = nullptr;
                int N = 0;
                if (avcodec_get_supported_config(nullptr, Enc, AV_CODEC_CONFIG_PIX_FORMAT, 0, &List, &N) < 0 || !List) continue;
                const auto* Formats = static_cast<const AVPixelFormat*>(List);
                for (const AVPixelFormat Want : { AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_P010LE })
                    if (std::find(Formats, Formats + N, Want) != Formats + N) { Out.push_back({ Enc, Want }); break; }
            }
            return Out;
        }

        // BT.2020's primaries and D65 (the mastering display's: the films' own is not known)
        void MasteringOf(double Peak, AVMasteringDisplayMetadata& M)
        {
            const double P[3][2] = { { 0.708, 0.292 }, { 0.170, 0.797 }, { 0.131, 0.046 } };   // R, G, B
            for (int I = 0; I < 3; I++)
                for (int J = 0; J < 2; J++) M.display_primaries[I][J] = av_make_q((int)std::lround(P[I][J] * 50000), 50000);
            M.white_point[0] = av_make_q(15635, 50000);
            M.white_point[1] = av_make_q(16450, 50000);
            M.min_luminance = av_make_q(1, 10000);
            M.max_luminance = av_make_q((int)std::lround(Peak), 1);
            M.has_primaries = M.has_luminance = 1;
        }

        // 10-bit planes (low bits) into an encoder's frame: yuv420p10 as is, P010 with Cb/Cr interleaved and shifted up
        void PutHdr10(const std::vector<uint16_t>& Y, const std::vector<uint16_t>& Cb, const std::vector<uint16_t>& Cr, int W, int H, AVFrame* F)
        {
            const int Cw = (W + 1) / 2, Chh = (H + 1) / 2;
            if (F->format == AV_PIX_FMT_YUV420P10LE)
            {
                for (int R = 0; R < H; R++) std::memcpy(F->data[0] + (ptrdiff_t)R * F->linesize[0], Y.data() + (size_t)R * W, (size_t)W * 2);
                for (int R = 0; R < Chh; R++)
                {
                    std::memcpy(F->data[1] + (ptrdiff_t)R * F->linesize[1], Cb.data() + (size_t)R * Cw, (size_t)Cw * 2);
                    std::memcpy(F->data[2] + (ptrdiff_t)R * F->linesize[2], Cr.data() + (size_t)R * Cw, (size_t)Cw * 2);
                }
                return;
            }
            // a chroma row and its two luma rows a task: a 4K picture is 12 M values
            std::vector<int> Rows(Chh);
            std::iota(Rows.begin(), Rows.end(), 0);
            std::for_each(std::execution::par, Rows.begin(), Rows.end(), [&](int R) {
                for (int L = 2 * R; L < std::min(2 * R + 2, H); L++)
                {
                    auto* D = reinterpret_cast<uint16_t*>(F->data[0] + (ptrdiff_t)L * F->linesize[0]);
                    const uint16_t* S = Y.data() + (size_t)L * W;
                    for (int X = 0; X < W; X++) D[X] = (uint16_t)(S[X] << 6);
                }
                auto* D = reinterpret_cast<uint16_t*>(F->data[1] + (ptrdiff_t)R * F->linesize[1]);
                const uint16_t *B = Cb.data() + (size_t)R * Cw, *C = Cr.data() + (size_t)R * Cw;
                for (int X = 0; X < Cw; X++) { D[2 * X] = (uint16_t)(B[X] << 6); D[2 * X + 1] = (uint16_t)(C[X] << 6); }
            });
        }
    }

    bool Hdr10Available(std::string* Why)
    {
        std::string Error;
        if (!Ready(Error)) { if (Why) *Why = Error; return false; }
        if (!Hdr10Encoders().empty()) return true;
        if (Why) *Why = "this FFmpeg build has no 10-bit HEVC encoder (hevc_nvenc, hevc_amf, libx265, or hevc_mf taking P010)";
        return false;
    }

    bool TranscodeMp4(const Source& Src, const std::string& OutPath, int AudioStream, TranscodeResult& Result,
                      std::string& Error, const std::function<bool(double)>& Progress, const Mp4Options& Options)
    {
        Result = TranscodeResult{};
        if (!Ready(Error)) return false;
        const auto Start = std::chrono::steady_clock::now();
        Input In;
        if (!In.Open(Src, Error)) return false;
        Info Inf;
        FillInfo(In, Inf);

        // the video, when FFmpeg decodes it and it is a picture (a Bink holding only sound is 1x1)
        int Vs = Inf.VideoStream;
        CodecCtx VDec;
        if (Vs >= 0)
        {
            const AVCodecParameters* Cp = In.Fmt->streams[Vs]->codecpar;
            std::string Why;
            if (Cp->width < 16 || Cp->height < 16 || !OpenDecoder(In.Fmt->streams[Vs], VDec, Why)) Vs = -1;
        }
        int As = AudioStream >= 0 ? AudioStream : Inf.AudioStreams.empty() ? -1 : Inf.AudioStreams.front();
        CodecCtx ADec;
        if (As >= 0)
        {
            std::string Why;
            if (As >= (int)In.Fmt->nb_streams || In.Fmt->streams[As]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO || !OpenDecoder(In.Fmt->streams[As], ADec, Why)) As = -1;
        }
        if (Vs < 0 && As < 0) { Error = "nothing this build decodes"; return false; }
        // an HDR film: mapped to SDR RGBA (VideoHdr.h), then BT.709 limited range
        Hdr::Signal Film;
        const bool IsHdr = Vs >= 0 && FilmSignal(In, Vs, Film);
        Hdr::Mapper Map;
        std::vector<uint8_t> HdrRgba;
        // kept HDR (Options.Hdr10): BT.2100 PQ Y'CbCr, 10 bits
        const bool Hdr10 = IsHdr && Options.Hdr10;
        Hdr::Hdr10 Pq10;
        std::vector<uint16_t> Y10, Cb10, Cr10;
        const std::vector<Hdr10Enc> Hdr10Encs = Hdr10 ? Hdr10Encoders(Options.Hdr10Encoder) : std::vector<Hdr10Enc>{};
        if (Hdr10 && Hdr10Encs.empty())
        {
            if (!Options.Hdr10Encoder.empty()) Error = Options.Hdr10Encoder + ": not a 10-bit HEVC encoder of this FFmpeg build";
            else Hdr10Available(&Error);
            return false;
        }
        bool GpuEnc = false;   // hevc_nvenc / hevc_amf: the HDR metadata as frame side data
        for (unsigned I = 0; I < In.Fmt->nb_streams; I++)
            if ((int)I != Vs && (int)I != As) In.Fmt->streams[I]->discard = AVDISCARD_ALL;

        AVFormatContext* Oc = nullptr;
        int R = avformat_alloc_output_context2(&Oc, nullptr, "mp4", OutPath.c_str());
        if (R < 0 || !Oc) { Error = "mp4 muxer: " + AvError(R); return false; }
        struct OcGuard { AVFormatContext*& O; ~OcGuard() { if (O) { if (O->pb) avio_closep(&O->pb); avformat_free_context(O); } } } OcG{ Oc };

        // video encoder: H.264 through Media Foundation (Windows' own encoder), else MPEG-4 part 2
        CodecCtx VEnc; AVStream* VSt = nullptr; SwsContext* Sws = nullptr; FramePtr VFrame;
        struct SwsGuard { SwsContext*& S; ~SwsGuard() { sws_freeContext(S); } } SwsG{ Sws };
        if (Vs >= 0)
        {
            AVStream* St = In.Fmt->streams[Vs];
            AVRational FrameRate = av_guess_frame_rate(In.Fmt, St, nullptr);
            if (FrameRate.num <= 0 || FrameRate.den <= 0) FrameRate = { 30, 1 };
            int Num = 0, Den = 0;
            av_reduce(&Num, &Den, FrameRate.den, FrameRate.num, 65535);   // MPEG-4's time base fits 16 bits
            const int W = (VDec.C->width + 1) & ~1, H = (VDec.C->height + 1) & ~1;
            if (Hdr10)
            {
                // HEVC Main 10, the first encoder that opens: a GPU one (no NVIDIA or AMD GPU, or a driver too
                // old: it fails to open) at a constant quality, its SEI from the mastering display and light
                // level side data; libx265 at a constant quality, its SEI from the same values; hevc_mf at a bit rate
                std::string Skipped;
                for (const Hdr10Enc& E : Hdr10Encs)
                {
                    const std::string_view Name = E.Enc->name;
                    const bool X265 = Name == "libx265", Nvenc = Name == "hevc_nvenc", Amf = Name == "hevc_amf";
                    CodecCtx Try;
                    Try.C = avcodec_alloc_context3(E.Enc);
                    Try.C->width = W; Try.C->height = H;
                    Try.C->pix_fmt = E.Format;
                    Try.C->time_base = { Num, Den };
                    Try.C->framerate = { Den, Num };
                    Try.C->profile = AV_PROFILE_HEVC_MAIN_10;
                    Try.C->gop_size = 60;
                    Try.C->color_primaries = AVCOL_PRI_BT2020; Try.C->color_trc = AVCOL_TRC_SMPTE2084;
                    Try.C->colorspace = AVCOL_SPC_BT2020_NCL; Try.C->color_range = AVCOL_RANGE_MPEG;
                    Try.C->chroma_sample_location = AVCHROMA_LOC_TOPLEFT;
                    if (!X265 && !Nvenc && !Amf) Try.C->bit_rate = std::clamp<int64_t>((int64_t)W * H * 8, 4'000'000, 80'000'000);
                    if (Oc->oformat->flags & AVFMT_GLOBALHEADER) Try.C->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                    if (Nvenc || Amf)
                    {
                        if (AVFrameSideData* Sd = av_frame_side_data_new(&Try.C->decoded_side_data, &Try.C->nb_decoded_side_data,
                                                                         AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata), 0))
                        {
                            std::memset(Sd->data, 0, Sd->size);
                            MasteringOf(Film.Peak, *reinterpret_cast<AVMasteringDisplayMetadata*>(Sd->data));
                        }
                        if (AVFrameSideData* Sd = av_frame_side_data_new(&Try.C->decoded_side_data, &Try.C->nb_decoded_side_data,
                                                                         AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata), 0))
                        {
                            std::memset(Sd->data, 0, Sd->size);
                            reinterpret_cast<AVContentLightMetadata*>(Sd->data)->MaxCLL = (unsigned)std::lround(std::min(Film.Peak, 10000.0));
                        }
                    }
                    AVDictionary* Opts = nullptr;
                    const int Peak = (int)std::lround(Film.Peak);
                    if (X265)
                    {
                        av_dict_set(&Opts, "crf", "16", 0);
                        av_dict_set(&Opts, "preset", "medium", 0);
                        // G, B, R and the white point in 0.00002, the luminance in 0.0001 nits
                        const std::string Params = std::format("hdr10=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:range=limited:"
                                                               "master-display=G(8500,39850)B(6550,2300)R(35400,14600)WP(15635,16450)L({},1):max-cll={},0",
                                                               (int64_t)Peak * 10000, Peak);
                        av_dict_set(&Opts, "x265-params", Params.c_str(), 0);
                    }
                    else if (Nvenc)
                    {
                        // its slowest, best preset (the encoder is not what limits the speed), a constant QP: 18 gives
                        // libx265 crf 16's error on MW4's films for a file about 20 % larger (its VBR mode ignored cq
                        // and wrote 2.5 times x265's error)
                        av_dict_set(&Opts, "preset", "p7", 0);
                        av_dict_set(&Opts, "tune", "hq", 0);
                        av_dict_set(&Opts, "rc", "constqp", 0);
                        av_dict_set(&Opts, "qp", "18", 0);
                    }
                    else if (Amf)
                    {
                        av_dict_set(&Opts, "quality", "quality", 0);
                        av_dict_set(&Opts, "rc", "cqp", 0);
                        av_dict_set(&Opts, "qp_i", "16", 0);
                        av_dict_set(&Opts, "qp_p", "18", 0);
                    }
                    else av_dict_set(&Opts, "scenario", "archive", 0);
                    R = avcodec_open2(Try.C, E.Enc, &Opts);
                    av_dict_free(&Opts);
                    if (R < 0) { Skipped += std::format("{}{}: {}", Skipped.empty() ? "" : "; ", Name, AvError(R)); continue; }
                    std::swap(VEnc.C, Try.C);
                    Result.VideoEncoder = E.Enc->name;
                    GpuEnc = Nvenc || Amf;
                    break;
                }
                Result.Hdr10Skipped = Skipped;
                if (!VEnc.C) { Error = "no 10-bit HEVC encoder opened (" + Skipped + ")"; return false; }
                Result.Hdr10 = true;
                Y10.resize((size_t)VDec.C->width * VDec.C->height);
                Cb10.resize((size_t)((VDec.C->width + 1) / 2) * ((VDec.C->height + 1) / 2));
                Cr10.resize(Cb10.size());
            }
            else for (const char* Name : { "h264_mf", "mpeg4" })
            {
                const AVCodec* Enc = avcodec_find_encoder_by_name(Name);
                if (!Enc) continue;
                const bool Mf = std::strcmp(Name, "h264_mf") == 0;
                CodecCtx Try;
                Try.C = avcodec_alloc_context3(Enc);
                Try.C->width = W; Try.C->height = H;
                Try.C->pix_fmt = Mf ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
                Try.C->time_base = { Num, Den };
                Try.C->framerate = { Den, Num };
                Try.C->bit_rate = std::clamp<int64_t>((int64_t)W * H * 6, 2'000'000, 40'000'000);   // about 12 Mb/s at 1080p
                Try.C->gop_size = 60;
                if (!Mf) { Try.C->qmin = 2; Try.C->qmax = 8; }
                if (IsHdr)
                {
                    Try.C->color_primaries = AVCOL_PRI_BT709; Try.C->color_trc = AVCOL_TRC_BT709;
                    Try.C->colorspace = AVCOL_SPC_BT709; Try.C->color_range = AVCOL_RANGE_MPEG;
                }
                if (Oc->oformat->flags & AVFMT_GLOBALHEADER) Try.C->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                AVDictionary* Opts = nullptr;
                if (Mf) av_dict_set(&Opts, "scenario", "archive", 0);
                R = avcodec_open2(Try.C, Enc, &Opts);
                av_dict_free(&Opts);
                if (R < 0) continue;
                std::swap(VEnc.C, Try.C);
                Result.VideoEncoder = Name;
                break;
            }
            if (!VEnc.C) { Error = "no H.264 or MPEG-4 encoder opened"; return false; }
            VSt = avformat_new_stream(Oc, nullptr);
            avcodec_parameters_from_context(VSt->codecpar, VEnc.C);
            VSt->time_base = VEnc.C->time_base;
            if (Hdr10)
            {
                // the container's mdcv / clli boxes (MaxCLL: the header's peak; MaxFALL not known: 0), hvc1 as players want it
                VSt->codecpar->codec_tag = MKTAG('h', 'v', 'c', '1');
                if (AVPacketSideData* Sd = av_packet_side_data_new(&VSt->codecpar->coded_side_data, &VSt->codecpar->nb_coded_side_data,
                                                                   AV_PKT_DATA_MASTERING_DISPLAY_METADATA, sizeof(AVMasteringDisplayMetadata), 0))
                {
                    std::memset(Sd->data, 0, Sd->size);
                    MasteringOf(Film.Peak, *reinterpret_cast<AVMasteringDisplayMetadata*>(Sd->data));
                }
                if (AVPacketSideData* Sd = av_packet_side_data_new(&VSt->codecpar->coded_side_data, &VSt->codecpar->nb_coded_side_data,
                                                                   AV_PKT_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata), 0))
                {
                    std::memset(Sd->data, 0, Sd->size);
                    reinterpret_cast<AVContentLightMetadata*>(Sd->data)->MaxCLL = (unsigned)std::lround(std::min(Film.Peak, 10000.0));
                }
            }
            VFrame.F->format = VEnc.C->pix_fmt; VFrame.F->width = VEnc.C->width; VFrame.F->height = VEnc.C->height;
            if (av_frame_get_buffer(VFrame.F, 0) < 0) { Error = "out of memory"; return false; }
            // AMF takes the HDR metadata from each frame (NVENC from the context or the frame): the context's on the frame
            if (GpuEnc)
                for (int I = 0; I < VEnc.C->nb_decoded_side_data; I++)
                    if (AVFrameSideData* Sd = av_frame_new_side_data(VFrame.F, VEnc.C->decoded_side_data[I]->type, VEnc.C->decoded_side_data[I]->size))
                        std::memcpy(Sd->data, VEnc.C->decoded_side_data[I]->data, Sd->size);
        }

        // audio encoder: FFmpeg's AAC, planar float at the source's rate, at most stereo
        CodecCtx AEnc; AVStream* ASt = nullptr; SampleConv Sc; AVAudioFifo* Fifo = nullptr;
        struct FifoGuard { AVAudioFifo*& F; ~FifoGuard() { if (F) av_audio_fifo_free(F); } } FifoG{ Fifo };
        if (As >= 0)
        {
            const AVCodec* Enc = avcodec_find_encoder(AV_CODEC_ID_AAC);
            if (!Enc) { Error = "no AAC encoder"; return false; }
            AEnc.C = avcodec_alloc_context3(Enc);
            AEnc.C->sample_fmt = AV_SAMPLE_FMT_FLTP;
            AEnc.C->sample_rate = ADec.C->sample_rate;
            av_channel_layout_default(&AEnc.C->ch_layout, std::min(2, std::max(1, ADec.C->ch_layout.nb_channels)));
            AEnc.C->bit_rate = AEnc.C->ch_layout.nb_channels * 96000;
            AEnc.C->time_base = { 1, AEnc.C->sample_rate };
            if (Oc->oformat->flags & AVFMT_GLOBALHEADER) AEnc.C->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            R = avcodec_open2(AEnc.C, Enc, nullptr);
            if (R < 0) { Error = "aac: " + AvError(R); return false; }
            Sc.Init(ADec.C);
            Fifo = av_audio_fifo_alloc(AV_SAMPLE_FMT_FLTP, AEnc.C->ch_layout.nb_channels, 4096);
            ASt = avformat_new_stream(Oc, nullptr);
            avcodec_parameters_from_context(ASt->codecpar, AEnc.C);
            ASt->time_base = AEnc.C->time_base;
            Result.AudioEncoder = "aac";
        }

        R = avio_open(&Oc->pb, OutPath.c_str(), AVIO_FLAG_WRITE);
        if (R < 0) { Error = "write " + OutPath + ": " + AvError(R); return false; }
        R = avformat_write_header(Oc, nullptr);
        if (R < 0) { Error = "mp4 header: " + AvError(R); return false; }

        PacketPtr OutPkt;
        auto Drain = [&](AVCodecContext* Enc, AVStream* St) -> bool {
            for (;;)
            {
                const int E = avcodec_receive_packet(Enc, OutPkt.P);
                if (E == AVERROR(EAGAIN) || E == AVERROR_EOF) return true;
                if (E < 0) { Error = "encode: " + AvError(E); return false; }
                av_packet_rescale_ts(OutPkt.P, Enc->time_base, St->time_base);
                OutPkt.P->stream_index = St->index;
                if (av_interleaved_write_frame(Oc, OutPkt.P) < 0) { Error = "mp4 write"; return false; }
            }
        };
        int64_t VideoPts = 0, AudioPts = 0;
        auto EncodeAudio = [&](bool Flush) -> bool {
            const int N = AEnc.C->frame_size > 0 ? AEnc.C->frame_size : 1024;
            while (av_audio_fifo_size(Fifo) >= N || (Flush && av_audio_fifo_size(Fifo) > 0))
            {
                FramePtr F;
                F.F->nb_samples = std::min(N, av_audio_fifo_size(Fifo));
                F.F->format = AEnc.C->sample_fmt; F.F->sample_rate = AEnc.C->sample_rate;
                av_channel_layout_copy(&F.F->ch_layout, &AEnc.C->ch_layout);
                if (av_frame_get_buffer(F.F, 0) < 0) { Error = "out of memory"; return false; }
                av_audio_fifo_read(Fifo, (void**)F.F->data, F.F->nb_samples);
                F.F->pts = AudioPts; AudioPts += F.F->nb_samples;
                if (avcodec_send_frame(AEnc.C, F.F) < 0 || !Drain(AEnc.C, ASt)) return false;
            }
            return true;
        };

        const double Total = Inf.Duration > 0 ? Inf.Duration : 1.0;
        CodecCtx* Decs[2] = { Vs >= 0 ? &VDec : nullptr, As >= 0 ? &ADec : nullptr };
        PacketPtr Pkt; FramePtr Fr;
        double Done = 0;
        auto Handle = [&](int Which) -> bool {
            AVCodecContext* D = Decs[Which]->C;
            for (;;)
            {
                const int E = avcodec_receive_frame(D, Fr.F);
                if (E < 0) return true;   // EAGAIN, EOF, or a damaged frame skipped as a player would
                if (Which == 0)
                {
                    if (Hdr10)
                    {
                        const AVPixelFormat Fmt = (AVPixelFormat)Fr.F->format;
                        if (Fmt != AV_PIX_FMT_YUV420P && Fmt != AV_PIX_FMT_YUVA420P && Fmt != AV_PIX_FMT_YUVJ420P) { Error = "pixel conversion"; return false; }
                        if ((size_t)Fr.F->width * Fr.F->height != Y10.size()) { Error = "the picture changed size"; return false; }
                        const uint8_t* const Planes[3] = { Fr.F->data[0], Fr.F->data[1], Fr.F->data[2] };
                        const int Strides[3] = { Fr.F->linesize[0], Fr.F->linesize[1], Fr.F->linesize[2] };
                        uint16_t* const Out[3] = { Y10.data(), Cb10.data(), Cr10.data() };
                        const int OutStrides[3] = { Fr.F->width, (Fr.F->width + 1) / 2, (Fr.F->width + 1) / 2 };
                        Pq10.ToYuv(Film, Planes, Strides, Fr.F->width, Fr.F->height, Out, OutStrides);
                        if (av_frame_make_writable(VFrame.F) < 0) { Error = "pixel conversion"; return false; }
                        PutHdr10(Y10, Cb10, Cr10, Fr.F->width, Fr.F->height, VFrame.F);
                    }
                    else if (IsHdr)
                    {
                        // SDR RGBA, then to the encoder's format with BT.709's matrix, limited range
                        HdrRgba.resize((size_t)Fr.F->width * Fr.F->height * 4);
                        if (!HdrToRgba(Map, &Film, Fr.F, HdrRgba.data(), Fr.F->width * 4)) { Error = "pixel conversion"; return false; }
                        SwsContext* Was = Sws;
                        Sws = sws_getCachedContext(Sws, Fr.F->width, Fr.F->height, AV_PIX_FMT_RGBA, VEnc.C->width, VEnc.C->height,
                                                   VEnc.C->pix_fmt, SWS_BICUBIC, nullptr, nullptr, nullptr);
                        if (Sws && Sws != Was)
                        {
                            const int* T709 = sws_getCoefficients(SWS_CS_ITU709);
                            sws_setColorspaceDetails(Sws, T709, 1, T709, 0, 0, 1 << 16, 1 << 16);
                        }
                        if (!Sws || av_frame_make_writable(VFrame.F) < 0) { Error = "pixel conversion"; return false; }
                        const uint8_t* Src[4] = { HdrRgba.data(), nullptr, nullptr, nullptr };
                        const int SrcStride[4] = { Fr.F->width * 4, 0, 0, 0 };
                        sws_scale(Sws, Src, SrcStride, 0, Fr.F->height, VFrame.F->data, VFrame.F->linesize);
                    }
                    else
                    {
                        Sws = sws_getCachedContext(Sws, Fr.F->width, Fr.F->height, (AVPixelFormat)Fr.F->format, VEnc.C->width, VEnc.C->height,
                                                   VEnc.C->pix_fmt, SWS_BICUBIC, nullptr, nullptr, nullptr);
                        if (!Sws || av_frame_make_writable(VFrame.F) < 0) { Error = "pixel conversion"; return false; }
                        sws_scale(Sws, Fr.F->data, Fr.F->linesize, 0, Fr.F->height, VFrame.F->data, VFrame.F->linesize);
                    }
                    VFrame.F->pts = VideoPts++;
                    Result.Frames++;
                    Done = std::max(Done, FrameSeconds(Fr.F, In.Fmt->streams[Vs]->time_base));
                    av_frame_unref(Fr.F);
                    if (avcodec_send_frame(VEnc.C, VFrame.F) < 0 || !Drain(VEnc.C, VSt)) return false;
                }
                else
                {
                    Sc.Convert(Fr.F);
                    void* Planes[2] = { Sc.Planes[0].data(), Sc.Planes[1].data() };
                    if (Fr.F->nb_samples > 0) av_audio_fifo_write(Fifo, Planes, Fr.F->nb_samples);
                    if (Vs < 0) Done = std::max(Done, FrameSeconds(Fr.F, In.Fmt->streams[As]->time_base));
                    av_frame_unref(Fr.F);
                    if (!EncodeAudio(false)) return false;
                }
            }
        };
        while (av_read_frame(In.Fmt, Pkt.P) >= 0)
        {
            const int Which = Pkt.P->stream_index == Vs ? 0 : Pkt.P->stream_index == As ? 1 : -1;
            if (Which >= 0) avcodec_send_packet(Decs[Which]->C, Pkt.P);
            av_packet_unref(Pkt.P);
            if (Which >= 0 && !Handle(Which)) return false;
            if (Progress && !Progress(std::clamp(Done / Total, 0.0, 1.0))) { Error = "cancelled"; return false; }
        }
        for (int Which = 0; Which < 2; Which++)
            if (Decs[Which]) { avcodec_send_packet(Decs[Which]->C, nullptr); if (!Handle(Which)) return false; }
        if (Vs >= 0) { avcodec_send_frame(VEnc.C, nullptr); if (!Drain(VEnc.C, VSt)) return false; }
        if (As >= 0) { if (!EncodeAudio(true)) return false; avcodec_send_frame(AEnc.C, nullptr); if (!Drain(AEnc.C, ASt)) return false; }
        R = av_write_trailer(Oc);
        if (R < 0) { Error = "mp4 trailer: " + AvError(R); return false; }
        if (Progress) Progress(1.0);
        Result.Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        return true;
    }

    // ---- Player

    // Two workers: one decodes, one turns the pictures due into RGBA. A picture whose time has passed is
    // dropped before the conversion when a newer one is there. Bink films are read by frame number, from
    // the nearest picture kept (VideoRefs.h); the others through their demuxer's own seek.
    struct Player::Impl
    {
        struct Decoded { AVFrame* F; double Seconds; uint64_t Gen; bool Rough; };

        Input In;
        Info Inf;
        int Vs = -1;
        CodecCtx Dec;                 // the films read through their demuxer
        BinkIndex Index;              // Bink: the frames, the decoder, the pictures kept
        BinkDecoder Bink;
        ReferenceStore Refs;
        ReferenceScan Scan;
        bool ByFrame = false;
        bool IsHdr = false; Hdr::Signal Film;   // an HDR film, mapped to SDR (VideoHdr.h)
        double FrameTime = 1.0 / 30;
        std::thread DecodeWorker, ConvertWorker;

        mutable std::mutex M;
        std::condition_variable Cv;
        std::deque<Decoded> Pictures; // decoded, in time order
        std::deque<Frame> Queue;      // converted, in time order
        std::vector<std::vector<uint8_t>> Spare;   // buffers of the frames shown, used again
        int Converting = 0;
        bool Stop = false;
        bool SeekPending = false; double SeekTo = 0;
        bool FirstAfterSeek = true;   // the next frame shows whatever the clock
        bool Eof = false;
        double Clock = 0;             // the caller's, as of its last TakeFrame
        uint64_t Generation = 0;      // bumped by each seek: a frame of the older one is dropped
        int64_t Dropped = 0;
        std::string Error;
        static constexpr size_t MaxPictures = 3, MaxQueue = 3;

        ~Impl() { ClearPictures(); }

        void ClearPictures()
        {
            for (auto& D : Pictures) av_frame_free(&D.F);
            Pictures.clear();
        }

        // a decoded picture handed to the converter, unless a seek came in
        void Push(const AVFrame* F, double Seconds, uint64_t Gen, bool Rough)
        {
            AVFrame* Ref = av_frame_clone(F);
            if (!Ref) return;
            {
                std::lock_guard Lk(M);
                if (Gen == Generation && !SeekPending) { Pictures.push_back({ Ref, std::max(0.0, Seconds), Gen, Rough }); Ref = nullptr; }
            }
            if (Ref) av_frame_free(&Ref);
            else Cv.notify_all();
        }

        void Convert()
        {
            ToRgba Conv;
            if (IsHdr) Conv.Film = &Film;
            std::unique_lock Lk(M);
            for (;;)
            {
                Cv.wait(Lk, [&] { return Stop || (!Pictures.empty() && Queue.size() < MaxQueue); });
                if (Stop) return;
                Decoded D = Pictures.front();
                Pictures.pop_front();
                while (!FirstAfterSeek && !Pictures.empty() && Pictures.front().Seconds <= Clock)
                {
                    av_frame_free(&D.F);
                    D = Pictures.front();
                    Pictures.pop_front();
                    Dropped++;
                }
                Frame F;
                if (!Spare.empty()) { F.Rgba = std::move(Spare.back()); Spare.pop_back(); }
                Converting++;
                Lk.unlock();
                Cv.notify_all();
                const bool Ok = Conv.Convert(D.F, F);
                F.Seconds = D.Seconds;
                F.Rough = D.Rough;
                av_frame_free(&D.F);
                Lk.lock();
                Converting--;
                if (Ok && D.Gen == Generation && !SeekPending) Queue.push_back(std::move(F));
            }
        }

        // Waits for room or a seek; false to stop. Sought: a new one, its target in T
        bool Wait(bool& Sought, double& T, uint64_t& Gen)
        {
            std::unique_lock Lk(M);
            Cv.wait(Lk, [&] { return Stop || SeekPending || (Pictures.size() < MaxPictures && !Eof); });
            if (Stop) return false;
            Sought = SeekPending;
            if (!SeekPending) return true;
            SeekPending = false;
            ClearPictures();
            Queue.clear();
            Eof = false;
            FirstAfterSeek = true;
            Gen = ++Generation;
            T = SeekTo;
            return true;
        }

        bool Interrupted() const { std::lock_guard Lk(M); return Stop || SeekPending; }
        void End() { std::lock_guard Lk(M); if (!SeekPending) Eof = true; }

        // The decoder put where it reaches frame N soonest: going on, from a picture kept, or a keyframe
        void Approach(int64_t N, uint64_t Gen, bool ShowRough)
        {
            const int64_t Key = Index.KeyBefore(N);
            if (Key == N) return;
            int64_t Found = -1;
            const auto R = Refs.Before(N - 1, Key, Found);
            const int64_t From = std::max(Key - 1, Found);
            if (Bink.Last() >= From && Bink.Last() < N && Bink.Picture()->data[0]) return;
            if (!R || !Bink.Restore(Found, *R)) { Bink.Decode(Key); Found = Key; }
            if (ShowRough && Found < N - 4 && Bink.Picture()->data[0]) Push(Bink.Picture(), Found * FrameTime, Gen, true);
        }

        void RunBink()
        {
            uint64_t Gen = 0;
            int64_t N = 0;         // the next frame to show
            for (;;)
            {
                bool Sought = false; double T = 0;
                if (!Wait(Sought, T, Gen)) return;
                if (Sought)
                {
                    N = std::clamp<int64_t>((int64_t)std::floor(T / FrameTime + 1e-3), 0, Index.Count() - 1);
                    Scan.Want(N);
                    Approach(N, Gen, true);
                }
                else
                {
                    // more than half a second late: on from a picture kept nearer the clock, when there is one
                    double Now;
                    { std::lock_guard Lk(M); Now = FirstAfterSeek ? 0 : Clock; }
                    const int64_t Due = std::min((int64_t)std::floor(Now / FrameTime), Index.Count() - 1);
                    if ((Due - N) * FrameTime > 0.5)
                    {
                        int64_t Found = -1;
                        const auto R = Refs.Before(Due, N, Found);
                        const int64_t Key = Index.KeyBefore(Due);
                        const int64_t To = Key > N && Key > Found ? Key : R && Bink.Restore(Found, *R) ? Found + 1 : N;
                        { std::lock_guard Lk(M); Dropped += To - N; }
                        N = To;
                    }
                }
                if (N >= Index.Count()) { End(); continue; }
                // up to N: nothing shown on the way; the pictures the store wants kept, and the one sought
                const int64_t Start = Index.Key(N) ? N : Bink.Last() + 1;
                bool Left = false;
                for (int64_t I = Start; I <= N; I++)
                {
                    if (I < N && (Left = Interrupted())) break;
                    Bink.Decode(I);
                    if (Refs.OnGrid(I) && !Refs.Has(I)) Refs.Keep(I, Bink.Save());
                }
                if (Left) continue;   // sought again meanwhile
                if (N - Start > 8) Refs.Keep(N, Bink.Save());
                if (Bink.Picture()->data[0]) Push(Bink.Picture(), N * FrameTime, Gen, false);
                N++;
            }
        }

        void RunDemuxed()
        {
            PacketPtr Pkt; FramePtr Fr;
            const AVRational Tb = In.Fmt->streams[Vs]->time_base;
            double DropBefore = -1;
            uint64_t Gen = 0;
            bool Draining = false;
            for (;;)
            {
                bool Sought = false; double T = 0;
                if (!Wait(Sought, T, Gen)) return;
                if (Sought)
                {
                    Rewind(In, Vs, T);
                    DropBefore = T - FrameTime / 2;
                    avcodec_flush_buffers(Dec.C);
                    Draining = false;
                }
                if (!Draining)
                {
                    if (av_read_frame(In.Fmt, Pkt.P) < 0) { Draining = true; avcodec_send_packet(Dec.C, nullptr); }
                    else
                    {
                        const bool Skip = Pkt.P->stream_index != Vs;
                        if (!Skip) avcodec_send_packet(Dec.C, Pkt.P);
                        av_packet_unref(Pkt.P);
                        if (Skip) continue;
                    }
                }
                for (;;)
                {
                    const int R = avcodec_receive_frame(Dec.C, Fr.F);
                    if (R == AVERROR(EAGAIN)) break;
                    if (R < 0)
                    {
                        if (Draining) End();
                        break;
                    }
                    const double At = FrameSeconds(Fr.F, Tb);
                    if (At < 0 || At >= DropBefore) Push(Fr.F, At, Gen, false);
                    av_frame_unref(Fr.F);
                }
            }
        }
    };

    Player::Player() = default;
    Player::~Player() { Close(); }

    // The memory the pictures kept for seeking may take: an eighth of what is free, 128 MB to 512 MB
    static size_t ReferenceBudget()
    {
        MEMORYSTATUSEX Mem{ sizeof(Mem) };
        GlobalMemoryStatusEx(&Mem);
        return (size_t)std::clamp<uint64_t>(Mem.ullAvailPhys / 8, 128ull << 20, 512ull << 20);
    }

    bool Player::Open(const Source& Src, std::string& Error)
    {
        Close();
        if (!Ready(Error)) return false;
        auto Pi = std::make_unique<Impl>();
        if (!Pi->In.Open(Src, Error)) return false;
        FillInfo(Pi->In, Pi->Inf);
        Pi->Vs = Pi->Inf.VideoStream;
        if (Pi->Vs >= 0)
        {
            std::string Why;
            AVStream* St = Pi->In.Fmt->streams[Pi->Vs];
            const AVCodecParameters* Cp = St->codecpar;
            const bool Picture = Cp->width >= 16 && Cp->height >= 16;
            Pi->IsHdr = Picture && FilmSignal(Pi->In, Pi->Vs, Pi->Film);
            Pi->ByFrame = Picture && Pi->Index.Open(Pi->In.Fmt, Pi->Vs, Pi->In.Magic);
            if (St->avg_frame_rate.num > 0 && St->avg_frame_rate.den > 0) Pi->FrameTime = 1.0 / av_q2d(St->avg_frame_rate);
            if (Pi->ByFrame ? Pi->Bink.Open(Src, Cp, St->time_base, &Pi->Index, 0, Why) : Picture && OpenDecoder(St, Pi->Dec, Why))
            {
                for (unsigned I = 0; I < Pi->In.Fmt->nb_streams; I++)
                    if ((int)I != Pi->Vs) Pi->In.Fmt->streams[I]->discard = AVDISCARD_ALL;
                Impl* Raw = Pi.get();
                if (Pi->ByFrame)
                {
                    Pi->Refs.Plan(Pi->Index.Count(), 1.0 / Pi->FrameTime, Pi->Bink.ReferenceBytes(), ReferenceBudget());
                    Pi->Scan.Start(Src, Cp, St->time_base, &Pi->Index, &Pi->Refs);
                }
                Pi->DecodeWorker = std::thread([Raw] { if (Raw->ByFrame) Raw->RunBink(); else Raw->RunDemuxed(); });
                Pi->ConvertWorker = std::thread([Raw] { Raw->Convert(); });
            }
            else { Pi->Error = Why.empty() ? "no picture (sound only)" : Why; Pi->Vs = -1; }
        }
        P = std::move(Pi);
        return true;
    }

    void Player::Close()
    {
        if (!P) return;
        { std::lock_guard Lk(P->M); P->Stop = true; }
        P->Cv.notify_all();
        P->Scan.Stop();
        if (P->DecodeWorker.joinable()) P->DecodeWorker.join();
        if (P->ConvertWorker.joinable()) P->ConvertWorker.join();
        P.reset();
    }

    bool Player::IsOpen() const { return P != nullptr; }
    bool Player::Hdr() const { return P != nullptr && P->IsHdr; }

    const Info& Player::Streams() const
    {
        static const Info None;
        return P ? P->Inf : None;
    }

    void Player::Seek(double Seconds)
    {
        if (!P || P->Vs < 0) return;
        { std::lock_guard Lk(P->M); P->SeekPending = true; P->SeekTo = P->Clock = std::max(0.0, Seconds); P->Queue.clear(); }
        P->Cv.notify_all();
    }

    bool Player::Seeking() const
    {
        if (!P || P->Vs < 0) return false;
        std::lock_guard Lk(P->M);
        // (a seek past the last picture ends with none)
        return P->SeekPending || (P->FirstAfterSeek && !(P->Eof && P->Queue.empty() && P->Pictures.empty() && P->Converting == 0));
    }

    bool Player::TakeFrame(double Clock, Frame& Out)
    {
        if (!P || P->Vs < 0) return false;
        bool Got = false;
        {
            std::lock_guard Lk(P->M);
            if (P->SeekPending) return false;
            P->Clock = Clock;
            const auto Take = [&] {
                if (!Out.Rgba.empty() && P->Spare.size() < Impl::MaxQueue) P->Spare.push_back(std::move(Out.Rgba));
                Out = std::move(P->Queue.front());
                P->Queue.pop_front();
                Got = true;
            };
            while (P->FirstAfterSeek && !P->Queue.empty())
            {
                Take();
                if (!Out.Rough) P->FirstAfterSeek = false;
            }
            while (!P->Queue.empty() && P->Queue.front().Seconds <= Clock + 1e-3)
            {
                if (Got) P->Dropped++;
                Take();
            }
        }
        if (Got) P->Cv.notify_all();
        return Got;
    }

    bool Player::Ended() const
    {
        if (!P || P->Vs < 0) return true;
        std::lock_guard Lk(P->M);
        return P->Eof && P->Queue.empty() && P->Pictures.empty() && P->Converting == 0 && !P->SeekPending;
    }

    int64_t Player::Dropped() const
    {
        if (!P) return 0;
        std::lock_guard Lk(P->M);
        return P->Dropped;
    }

    bool Player::SeekReady() const { return !P || !P->ByFrame || P->Scan.Done(); }

    std::string Player::LastError() const
    {
        if (!P) return {};
        std::lock_guard Lk(P->M);
        return P->Error;
    }
}
