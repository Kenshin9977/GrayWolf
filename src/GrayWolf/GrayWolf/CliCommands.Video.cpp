#include "stdafx.h"

// video-list, video-probe, video-export: an install's films and videos (VideoLibrary.h), read and
// decoded through FFmpeg (VideoMedia.h).
#include "CliOptions.h"
#include "CliCommands.h"
#include "CliSupport.h"
#include "VideoLibrary.h"
#include "VideoMedia.h"

#include <CLI/CLI.hpp>
#include <stb_image_write.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>

namespace
{
    namespace fs = std::filesystem;

    std::string Lower(std::string S)
    {
        for (auto& C : S) C = (char)tolower((unsigned char)C);
        return S;
    }

    // --name-filter a,b: case-insensitive substrings, any of them
    bool Wanted(const std::string& Filter, const std::string& Name)
    {
        if (Filter.empty()) return true;
        const std::string N = Lower(Name);
        size_t From = 0;
        while (From <= Filter.size())
        {
            const size_t To = std::min(Filter.find(',', From), Filter.size());
            const std::string Part = Lower(Filter.substr(From, To - From));
            if (!Part.empty() && N.find(Part) != std::string::npos) return true;
            From = To + 1;
        }
        return false;
    }

    std::string StreamsText(const Video::Info& I)
    {
        std::string T = std::format("container={} magic={} duration={:.3f} frames={} alpha={}\n", I.Container, I.Magic, I.Duration, I.Frames, I.HasAlpha ? 1 : 0);
        for (const auto& S : I.Streams)
        {
            if (S.Video) T += std::format("stream={} video codec={} decodable={} size={}x{} fps={:.3f}\n", S.Index, S.Codec, S.Decodable ? 1 : 0, S.Width, S.Height, S.Fps);
            else T += std::format("stream={} audio codec={} decodable={} rate={} channels={}{}\n", S.Index, S.Codec, S.Decodable ? 1 : 0, S.Rate, S.Channels,
                                  S.Language.empty() ? "" : " language=" + S.Language);
        }
        return T;
    }

    // The file named, else the install's video of that name (its CASC name or loose path, case ignored).
    bool Resolve(const CliOptions& Options, Video::Library& Lib, Video::Source& Out, std::string& Error)
    {
        std::error_code Ec;
        if (fs::is_regular_file(Video::PathOf(Options.VideoProbe), Ec)) { Out = Video::Source::File(Options.VideoProbe); return true; }
        if (Options.Install.empty()) { Error = "no such file (give --install to look in an install)"; return false; }
        if (!Lib.Open(Options.Install, Error)) return false;
        const std::string Want = Lower(Options.VideoProbe);
        for (const auto& E : Lib.Entries())
            if (Lower(E.Name) == Want || Lower(Video::Utf8(Video::PathOf(E.Name).filename())) == Want) { Out = Lib.SourceOf(E); return true; }
        Error = "no video of that name in the install";
        return false;
    }

    int RunList(const CliOptions& Options)
    {
        Video::Library Lib;
        std::string Error;
        const auto Start = std::chrono::steady_clock::now();
        if (Options.Install.empty() || !Lib.Open(Options.Install, Error))
        {
            CliReport(Options, "result=error\nreason=" + (Error.empty() ? std::string("--install is required") : Error) + "\n");
            return 2;
        }
        std::string Rows;
        size_t N = 0; uint64_t Bytes = 0;
        for (const auto& E : Lib.Entries())
        {
            if (!Wanted(Options.NameFilter, E.Name)) continue;
            // the magic only (a probe of every file opens hundreds of them): its first bytes
            std::string Magic = "?";
            const Video::Source S = Lib.SourceOf(E);
            uint8_t H[4] = {};
            size_t Got = 0;
            if (!S.Path.empty()) { std::ifstream F(Video::PathOf(S.Path), std::ios::binary); F.read((char*)H, 4); Got = (size_t)F.gcount(); }
            else if (S.Read) Got = S.Read(0, H, 4);
            if (Got == 4)
            {
                const bool Text = std::all_of(H, H + 4, [](uint8_t C) { return C >= 0x20 && C < 0x7f; });
                Magic = Text ? std::string((const char*)H, 4) : std::format("{:02x}{:02x}{:02x}{:02x}", H[0], H[1], H[2], H[3]);
            }
            const char* From = E.From == Video::Entry::Where::Casc ? "casc" : E.From == Video::Entry::Where::Zip ? "zip" : "loose";
            Rows += std::format("video={} size={} from={} magic={}\n", E.Name, E.Size, From, Magic);
            N++; Bytes += E.Size;
        }
        const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - Start).count();
        CliReport(Options, std::format("result=ok\ninstall={}\ncasc={}\nvideos={}\nbytes={}\nlist_ms={:.0f}\n", Options.Install, Lib.HasCasc() ? 1 : 0, N, Bytes, Ms) + Rows);
        return 0;
    }

    // The picture's bytes as a number: a frame reached by a seek against the same one decoded from the start
    uint64_t PictureHash(const Video::Frame& F)
    {
        uint64_t H = 0xcbf29ce484222325ull;
        for (const uint8_t B : F.Rgba) H = (H ^ B) * 0x100000001b3ull;
        return H;
    }

    // The player run as the preview runs it, asked every few ms on the wall clock: --play seconds
    // of film, then --seek-to's times one after the other. What was shown, how late, how long each seek took.
    std::string PlayReport(const CliOptions& Options, const Video::Source& Src, bool& Ok)
    {
        using Clk = std::chrono::steady_clock;
        const auto Since = [](Clk::time_point A) { return std::chrono::duration<double>(Clk::now() - A).count(); };
        const auto Tick = [] { std::this_thread::sleep_for(std::chrono::milliseconds(4)); };
        Video::Player P;
        Video::Frame F;
        std::string Error;
        const auto Opened = Clk::now();
        if (!P.Open(Src, Error)) { Ok = false; return "play_error=" + Error + "\n"; }
        while (!P.TakeFrame(0, F) && Since(Opened) < 30) Tick();
        std::string Report = std::format("first_frame_ms={:.0f}\n", Since(Opened) * 1000);
        const auto Seek = [&](double T) {
            const auto From = Clk::now();
            double Rough = -1;
            P.Seek(T);
            while (P.Seeking() && Since(From) < 600) { if (P.TakeFrame(T, F) && F.Rough && Rough < 0) Rough = Since(From); else Tick(); }
            Report += std::format("seek={:.3f} shown={:.3f} seek_ms={:.0f} rough_ms={:.0f} scan_done={} hash={:016x}\n", T, F.Seconds, Since(From) * 1000, Rough < 0 ? -1.0 : Rough * 1000, P.SeekReady() ? 1 : 0, PictureHash(F));
        };
        if (Options.VideoPlay > 0)
        {
            const auto From = Clk::now();
            int64_t Shown = 0; double Late = 0, Worst = 0, Last = 0;
            const double First = F.Seconds;
            while (Since(From) < Options.VideoPlay && !P.Ended())
            {
                const double Now = First + Since(From);
                if (P.TakeFrame(Now, F)) { Shown++; Last = F.Seconds; Late += Now - F.Seconds; Worst = std::max(Worst, Now - F.Seconds); }
                Tick();
            }
            Report += std::format("played_s={:.2f} film_s={:.2f} frames_shown={} frames_dropped={} late_ms={:.0f} worst_late_ms={:.0f}\n", Since(From), Last - First, Shown,
                                  P.Dropped(), Shown ? Late / Shown * 1000 : 0.0, Worst * 1000);
        }
        if (Options.VideoSeekAfter > 0)
        {
            const auto From = Clk::now();
            while (!P.SeekReady() && Since(From) < Options.VideoSeekAfter) Tick();
            Report += std::format("scan_waited_s={:.2f} scan_done={}\n", Since(From), P.SeekReady() ? 1 : 0);
        }
        for (const double T : Options.VideoSeeks) Seek(T);
        return Report;
    }

    int RunProbe(const CliOptions& Options)
    {
        Video::Library Lib;
        Video::Source Src;
        std::string Error;
        Video::Info Info;
        if (!Resolve(Options, Lib, Src, Error) || !Video::Probe(Src, Info, Error))
        {
            CliReport(Options, "result=error\nfile=" + Options.VideoProbe + "\nreason=" + Error + "\n");
            return 2;
        }
        std::string Report = "result=ok\nfile=" + Options.VideoProbe + "\n" + StreamsText(Info);
        if (const std::string Hdr = Video::HdrText(Src); !Hdr.empty()) Report += Hdr + "\n";
        bool Ok = true;
        if (!Options.VideoFramePng.empty())
        {
            Video::Frame F;
            const auto T0 = std::chrono::steady_clock::now();
            if (Video::DecodeFrameAt(Src, Options.VideoAt, F, Error))
            {
                const bool Wrote = stbi_write_png(Options.VideoFramePng.c_str(), F.Width, F.Height, 4, F.Rgba.data(), F.Width * 4) != 0;
                Report += std::format("frame_at={:.3f} frame_size={}x{} frame_ms={:.0f} hash={:016x} png={} png_written={}\n", F.Seconds, F.Width, F.Height,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count(), PictureHash(F), Options.VideoFramePng, Wrote ? 1 : 0);
                Ok = Ok && Wrote;
            }
            else { Report += "frame_error=" + Error + " | " + Video::LastLibraryMessage() + "\n"; Ok = false; }
        }
        if (!Options.VideoFrameHdr10.empty())
        {
            // the 10-bit Y'CbCr the HDR10 MP4 gets (<base>.yuv, yuv420p10le) and the decoder's planes (<base>.src: Y, Ct, Cp, 8 bits)
            Video::Hdr10Frame F;
            if (Video::DecodeHdr10FrameAt(Src, Options.VideoAt, F, Error))
            {
                std::ofstream Yuv(Options.VideoFrameHdr10 + ".yuv", std::ios::binary), Raw(Options.VideoFrameHdr10 + ".src", std::ios::binary);
                Yuv.write(reinterpret_cast<const char*>(F.Yuv.data()), (std::streamsize)(F.Yuv.size() * 2));
                Raw.write(reinterpret_cast<const char*>(F.Planes.data()), (std::streamsize)F.Planes.size());
                const bool Wrote = (bool)Yuv && (bool)Raw;
                Report += std::format("hdr10_frame_at={:.3f} hdr10_frame_size={}x{} {} hdr10_written={}\n", F.Seconds, F.Width, F.Height, F.Signal, Wrote ? 1 : 0);
                Ok = Ok && Wrote;
            }
            else { Report += "hdr10_frame_error=" + Error + "\n"; Ok = false; }
        }
        if (Options.VideoDecodeAll)
        {
            Video::DecodeStats St;
            if (Video::DecodeAll(Src, St, Error))
                Report += std::format("decoded_frames={} decode_errors={} decode_s={:.2f} decode_fps={:.1f} media_s={:.2f}\n", St.Frames, St.Errors, St.Seconds,
                                      St.Seconds > 0 ? St.Frames / St.Seconds : 0.0, St.MediaSeconds) + (St.FirstError.empty() ? "" : "first_error=" + St.FirstError + "\n");
            else { Report += "decode_error=" + Error + "\n"; Ok = false; }
            if (!Info.AudioStreams.empty())
            {
                std::vector<float> Pcm; unsigned Rate = 0, Ch = 0;
                const auto T0 = std::chrono::steady_clock::now();
                const int Track = Info.AudioStreams[std::min<size_t>((size_t)std::max(0, Options.VideoAudioTrack), Info.AudioStreams.size() - 1)];
                if (Video::DecodeAudio(Src, Track, Pcm, Rate, Ch, Error))
                    Report += std::format("audio_stream={} audio_rate={} audio_channels={} audio_s={:.2f} audio_decode_ms={:.0f}\n", Track, Rate, Ch,
                        Rate && Ch ? Pcm.size() / (double)Ch / Rate : 0.0, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count());
                else { Report += "audio_error=" + Error + "\n"; Ok = false; }
            }
        }
        if (Options.VideoPlay > 0 || !Options.VideoSeeks.empty()) Report += PlayReport(Options, Src, Ok);
        if (!Ok) Report.replace(0, 9, "result=partial");
        CliReport(Options, Report);
        return Ok ? 0 : 1;
    }

    // Each video as stored (<out>/videos/<its name>), and with --mp4 an MP4 beside it.
    int RunExport(const CliOptions& Options)
    {
        Video::Library Lib;
        std::string Error;
        if (Options.Install.empty() || Options.Out.empty() || !Lib.Open(Options.Install, Error))
        {
            CliReport(Options, "result=error\nreason=" + (Error.empty() ? std::string("--install and --out are required") : Error) + "\n");
            return 2;
        }
        const fs::path Root = Video::PathOf(Options.Out) / "videos";
        const auto Start = std::chrono::steady_clock::now();
        std::string Rows;
        size_t Copied = 0, Mp4s = 0, Failed = 0; uint64_t Bytes = 0;
        for (const auto& E : Lib.Entries())
        {
            if (!Wanted(Options.NameFilter, E.Name)) continue;
            if (Options.Limit && Copied + Failed >= Options.Limit) break;
            std::string Rel = E.From == Video::Entry::Where::Zip ? E.Inner : E.Name;
            for (auto& C : Rel) if (C == '\\') C = '/';
            const fs::path To = Root / Video::PathOf(Rel);
            std::error_code Ec;
            fs::create_directories(To.parent_path(), Ec);
            const Video::Source Src = Lib.SourceOf(E);
            if (!Video::SaveAs(Src, Video::Utf8(To), Error)) { Failed++; Rows += std::format("failed={} reason=copy: {}\n", E.Name, Error); continue; }
            Copied++; Bytes += E.Size;
            Rows += std::format("video={} out={}\n", E.Name, Video::Utf8(To));
            if (Options.VideoMp4 && Lower(Video::Utf8(To.extension())) != ".mp4")
            {
                fs::path Mp4 = To; Mp4.replace_extension(".mp4");
                Video::Info Info;
                int Track = -1;
                if (Video::Probe(Src, Info, Error) && !Info.AudioStreams.empty())
                    Track = Info.AudioStreams[std::min<size_t>((size_t)std::max(0, Options.VideoAudioTrack), Info.AudioStreams.size() - 1)];
                Video::TranscodeResult R;
                Video::Mp4Options Mo;
                Mo.Hdr10 = Options.VideoHdr10;
                Mo.Hdr10Encoder = Options.VideoHdr10Encoder;
                if (Video::TranscodeMp4(Src, Video::Utf8(Mp4), Track, R, Error, {}, Mo))
                {
                    Mp4s++;
                    Rows += std::format("mp4={} video_encoder={} audio_encoder={} frames={} encode_s={:.1f}{}{}\n", Video::Utf8(Mp4),
                                        R.VideoEncoder.empty() ? "-" : R.VideoEncoder, R.AudioEncoder.empty() ? "-" : R.AudioEncoder, R.Frames, R.Seconds,
                                        R.Hdr10 ? " hdr10=1" : "", R.Hdr10Skipped.empty() ? "" : " hdr10_skipped=" + R.Hdr10Skipped);
                }
                else { Failed++; Rows += std::format("failed={} reason=mp4: {}\n", E.Name, Error); fs::remove(Mp4, Ec); }
            }
        }
        const double S = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
        CliReport(Options, std::format("result={}\ninstall={}\nout={}\ncopied={}\nbytes={}\nmp4={}\nfailed={}\nseconds={:.1f}\n", Failed ? "partial" : "ok",
                                       Options.Install, Video::Utf8(Root), Copied, Bytes, Mp4s, Failed, S) + Rows);
        return Failed ? 1 : 0;
    }
}

int RunVideo(const CliOptions& Options)
{
    if (Options.VideoList) return RunList(Options);
    if (Options.VideoExport) return RunExport(Options);
    return RunProbe(Options);
}

void AddVideoCommands(CliCommandBuilders& B)
{
    B["video-list"] = [](CLI::App& App, CliOptions& Options) {
        App.add_subcommand("video-list", "The films and videos of the install given by --install (loose, CASC, zipped), --name-filter applies")
            ->callback([&Options] { Options.VideoList = true; });
    };
    B["video-probe"] = [](CLI::App& App, CliOptions& Options) {
        auto* Sub = App.add_subcommand("video-probe", "A video's container and streams; --frame-png writes a frame, --decode-all decodes every frame and the sound");
        Sub->add_option("video", Options.VideoProbe, "A video file, or with --install the name of one of the install's videos")->required();
        Sub->add_option("--frame-png", Options.VideoFramePng, "Write the frame at --at as a PNG");
        Sub->add_option("--frame-hdr10", Options.VideoFrameHdr10,
                        "An HDR film: write the frame at --at as the HDR10 MP4 gets it (<base>.yuv: yuv420p10le BT.2020 PQ, limited range) "
                        "and the decoder's planes (<base>.src: Y, Ct, Cp at 8 bits, 4:2:0)");
        Sub->add_option("--at", Options.VideoAt, "Seconds into the video (default 0)");
        Sub->add_flag("--decode-all", Options.VideoDecodeAll, "Decode every frame and the sound track (--audio-track), timed");
        Sub->add_option("--audio-track", Options.VideoAudioTrack, "Which sound track (0: the first)");
        Sub->add_option("--play", Options.VideoPlay, "Play that many seconds as the preview does, without the sound: frames shown, dropped, how late");
        Sub->add_option("--seek-to", Options.VideoSeeks, "Then go to these times (seconds), each one timed")->delimiter(',');
        Sub->add_option("--seek-after", Options.VideoSeekAfter, "Before them, wait up to that many seconds for the film to be read for seeking");
    };
    B["video-export"] = [](CLI::App& App, CliOptions& Options) {
        auto* Sub = App.add_subcommand("video-export", "Write the install's videos as stored to <--out>/videos/ (--name-filter, --limit); --mp4 also an H.264/AAC MP4");
        Sub->add_flag("--mp4", Options.VideoMp4, "Also write each one as an MP4 (H.264 through Media Foundation, AAC)");
        Sub->add_option("--audio-track", Options.VideoAudioTrack, "Which sound track goes into the MP4 (0: the first)");
        Sub->add_flag("--hdr10", Options.VideoHdr10,
                      "With --mp4: an HDR film (Modern Warfare 4's Bink 2 flag 0x4) kept HDR, HEVC Main 10, BT.2020, PQ, its peak as "
                      "mastering display and MaxCLL (needs a 10-bit HEVC encoder: the first that opens of hevc_nvenc, hevc_amf, libx265); "
                      "other films as without it");
        Sub->add_option("--hdr10-encoder", Options.VideoHdr10Encoder,
                        "With --hdr10: that 10-bit HEVC encoder alone (hevc_nvenc, hevc_amf, libx265, hevc_mf) instead of the first that opens");
        Sub->callback([&Options] { Options.VideoExport = true; });
    };
}
