#include "stdafx.h"

// The Viewport's video view: the selected film's frames (Video::Player, decoded ahead on a worker)
// uploaded into one dynamic texture, its sound through the Viewport's AudioPlayer (the clock while
// it plays), and Save original / Save MP4.
#include "ImGuiShell.Internal.h"
#include "AppLog.h"
#include "ImGuiTheme.h"
#include "UiAsync.h"
#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>
#include <thread>

namespace ShellUi
{
    using Microsoft::WRL::ComPtr;

    // a sound track decoded off the frame
    struct VideoAudioJob
    {
        std::atomic<bool> Done{ false }, Cancel{ false };
        std::vector<float> Pcm;
        unsigned Rate = 0, Channels = 0;
        std::string Error;
        std::thread Worker;
        ~VideoAudioJob() { Cancel = true; if (Worker.joinable()) Worker.join(); }
    };

    struct VideoView
    {
        Video::Source Src;
        Video::Player Player;
        std::string Name, Error;
        ComPtr<ID3D11Texture2D> Tex;
        ComPtr<ID3D11ShaderResourceView> Srv;
        int W = 0, H = 0;
        Video::Frame Last;                   // the frame in the texture
        bool HasFrame = false;
        bool Playing = true;
        bool Held = true;                    // the clock and the sound still, until the frame sought is there
        bool Dragging = false;               // the time line held by the mouse
        double Clock = 0, ClockBase = 0, WallBase = 0;
        int Track = 0;                       // into Info::AudioStreams
        std::unique_ptr<VideoAudioJob> Audio;
        bool AudioReady = false;
        // an MP4 being written: its share done, -1 when none
        std::shared_ptr<std::atomic<float>> Mp4Progress = std::make_shared<std::atomic<float>>(-1.0f);
        bool Mp4Hdr10 = false;               // an HDR film's MP4 kept HDR (HDR10), else mapped to SDR
    };

    namespace
    {
        void StartAudio(ViewportState& V, VideoView& Vv)
        {
            Vv.Audio.reset();
            Vv.AudioReady = false;
            V.Audio.Unload();
            const auto& Streams = Vv.Player.Streams().AudioStreams;
            if (Streams.empty()) return;
            const int Stream = Streams[std::clamp(Vv.Track, 0, (int)Streams.size() - 1)];
            auto Job = std::make_unique<VideoAudioJob>();
            VideoAudioJob* Raw = Job.get();
            const Video::Source Src = Vv.Src;
            Job->Worker = std::thread([Raw, Src, Stream] {
                if (!Video::DecodeAudio(Src, Stream, Raw->Pcm, Raw->Rate, Raw->Channels, Raw->Error, &Raw->Cancel)) Raw->Pcm.clear();
                Raw->Done = true;
            });
            Vv.Audio = std::move(Job);
        }

        void Play(ViewportState& V, VideoView& Vv, bool On)
        {
            Vv.Playing = On;
            Vv.ClockBase = Vv.Clock;
            Vv.WallBase = ImGui::GetTime();
            if (!Vv.AudioReady) return;
            // (not past the sound's end: AudioPlayer would start it over)
            if (On && !Vv.Held && Vv.Clock < V.Audio.Duration()) { V.Audio.Seek(Vv.Clock); V.Audio.Play(); }
            else V.Audio.Pause();
        }

        void SeekTo(ViewportState& V, VideoView& Vv, double T)
        {
            Vv.Clock = Vv.ClockBase = T;
            Vv.WallBase = ImGui::GetTime();
            Vv.Player.Seek(T);
            if (Vv.AudioReady) V.Audio.Seek(T);
        }

        // A film too slow to decode in time: its picture behind its sound, in seconds
        double Behind(const VideoView& Vv)
        {
            const bool Waits = Vv.Playing && !Vv.Held && Vv.HasFrame && !Vv.Player.Ended();
            return Waits ? std::max(0.0, Vv.Clock - Vv.Last.Seconds) : 0.0;
        }

        double FrameTime(const VideoView& Vv)
        {
            for (const auto& St : Vv.Player.Streams().Streams)
                if (St.Index == Vv.Player.Streams().VideoStream && St.Fps > 0) return 1.0 / St.Fps;
            return 1.0 / 30;
        }

        void Upload(ID3D11Device* Dev, ID3D11DeviceContext* Ctx, VideoView& Vv, const Video::Frame& F)
        {
            if (!Vv.Tex || Vv.W != F.Width || Vv.H != F.Height)
            {
                Vv.Tex.Reset(); Vv.Srv.Reset();
                D3D11_TEXTURE2D_DESC D{};
                D.Width = (UINT)F.Width; D.Height = (UINT)F.Height; D.MipLevels = 1; D.ArraySize = 1;
                D.Format = DXGI_FORMAT_R8G8B8A8_UNORM; D.SampleDesc.Count = 1;
                D.Usage = D3D11_USAGE_DYNAMIC; D.BindFlags = D3D11_BIND_SHADER_RESOURCE; D.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
                if (FAILED(Dev->CreateTexture2D(&D, nullptr, &Vv.Tex)) || FAILED(Dev->CreateShaderResourceView(Vv.Tex.Get(), nullptr, &Vv.Srv)))
                { Vv.Tex.Reset(); Vv.Srv.Reset(); return; }
                Vv.W = F.Width; Vv.H = F.Height;
            }
            D3D11_MAPPED_SUBRESOURCE M{};
            if (FAILED(Ctx->Map(Vv.Tex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &M))) return;
            const size_t Row = (size_t)F.Width * 4;
            for (int Y = 0; Y < F.Height; Y++) memcpy((uint8_t*)M.pData + (size_t)Y * M.RowPitch, F.Rgba.data() + Y * Row, Row);
            Ctx->Unmap(Vv.Tex.Get(), 0);
            Vv.HasFrame = true;
        }

        std::string Clock(double S)
        {
            const int T = (int)std::max(0.0, S);
            return std::format("{}:{:02}.{}", T / 60, T % 60, (int)((S - std::floor(S)) * 10));
        }
    }

    void UnloadVideo(ViewportState& V)
    {
        if (!V.Video) return;
        V.Video->Audio.reset();   // its worker stopped
        V.Video->Player.Close();
        V.Video.reset();
        V.Audio.Unload();
    }

    void LoadVideo(ShellState& S, const Item& Sel)
    {
        ViewportState& V = S.Viewport;
        UnloadVideo(V);
        auto Vv = std::make_shared<VideoView>();
        const auto Film = S.Films.find(Sel.Path);
        Vv->Src = Film != S.Films.end() ? Film->second : Video::Source::File(Sel.Path);
        Vv->Name = Sel.Name;
        AppLog::Timer Open("video open");
        if (!Vv->Player.Open(Vv->Src, Vv->Error)) { V.Video = Vv; return; }
        Vv->WallBase = ImGui::GetTime();
        V.Video = Vv;
        StartAudio(V, *Vv);
    }

    void ListFilms(ShellState& S, const std::vector<ShownFilm>& Films, const std::string& Game)
    {
        std::vector<Item> Batch;
        std::string Show;
        for (const auto& F : Films)
        {
            Item M;
            M.Path = F.Path; M.Name = F.Name; M.Format = F.Format; M.Game = Game; M.Kind = 6;
            M.Root = F.Path.substr(0, F.Path.find_last_of("\\/"));   // two folders' films of one name stay two rows
            M.SizeBytes = (long long)F.Size;
            S.Films[F.Path] = F.Src;
            if (F.Show) Show = F.Path;
            Batch.push_back(std::move(M));
        }
        SortModels(S, S.Catalog.Merge(Batch));
        if (Show.empty()) { UiAsync::Notify(std::format("{} films listed in the Library", Films.size())); return; }
        for (int k = 0; k < (int)S.Catalog.Models.size(); k++)
            if (S.Catalog.Models[k].Path == Show)
            {
                S.MultiSel.clear();
                LoadSelection(S, k);
                S.ScrollToSelected = true;
                ImGui::SetWindowFocus("Viewport");
                break;
            }
    }

    void ScriptVideo(ViewportState& V, double SeekSeconds, int PlayIt)
    {
        if (!V.Video) return;
        if (SeekSeconds >= 0) SeekTo(V, *V.Video, SeekSeconds);
        if (PlayIt >= 0) Play(V, *V.Video, PlayIt != 0);
    }

    bool VideoSettling(const ViewportState& V)
    {
        const VideoView& Vv = *V.Video;
        if (!Vv.Player.IsOpen()) return false;
        return Vv.Player.Seeking() || Vv.Audio || Behind(Vv) >= FrameTime(Vv);
    }

    void DrawVideoView(ShellState& S)
    {
        ViewportState& V = S.Viewport;
        if (!V.Video) { ImGui::TextDisabled("No video"); return; }
        VideoView& Vv = *V.Video;
        const Video::Info& Inf = Vv.Player.Streams();
        if (!Vv.Player.IsOpen()) { ImGui::TextDisabled("Could not open this video: %s", Vv.Error.c_str()); return; }

        // the sound, once decoded: joins at the clock
        if (Vv.Audio && Vv.Audio->Done.load() && !Vv.AudioReady)
        {
            if (!Vv.Audio->Pcm.empty() && V.Audio.LoadPcm(std::move(Vv.Audio->Pcm), Vv.Audio->Rate, Vv.Audio->Channels))
            {
                Vv.AudioReady = true;
                if (Vv.Playing) Play(V, Vv, true);
            }
            else Vv.Error = "sound: " + Vv.Audio->Error;
            Vv.Audio.reset();
        }

        // the clock: the sound's position while it plays, else the wall's; both wait for the frame sought
        const double Duration = Inf.Duration;
        const bool Hold = Vv.Player.Seeking() || Vv.Dragging;
        if (Hold != Vv.Held)
        {
            Vv.Held = Hold;
            if (Vv.Playing && !Hold) Play(V, Vv, true);
            else if (Vv.AudioReady) V.Audio.Pause();
        }
        if (Vv.Playing && !Vv.Held)
        {
            if (Vv.AudioReady && V.Audio.IsPlaying()) Vv.Clock = V.Audio.Position();
            else Vv.Clock = Vv.ClockBase + (ImGui::GetTime() - Vv.WallBase);
            const bool SoundDone = !Vv.AudioReady || !V.Audio.IsPlaying();
            if (Duration > 0 && Vv.Clock >= Duration && Vv.Player.Ended() && SoundDone) { Vv.Clock = Duration; Play(V, Vv, false); }
        }
        if (Vv.Player.TakeFrame(Vv.Clock, Vv.Last)) Upload(S.Dev.Get(), S.Ctx.Get(), Vv, Vv.Last);

        // the picture, fitted to the view above the controls
        const float Em = ImGui::GetFontSize();
        const ImVec2 Avail = ImGui::GetContentRegionAvail();
        const float ControlsH = ImGui::GetFrameHeightWithSpacing() * 2.0f + Em * 0.5f;
        const ImVec2 Box(Avail.x, std::max(Em * 4.0f, Avail.y - ControlsH));
        if (Vv.HasFrame && Vv.W > 0 && Vv.H > 0)
        {
            const float Scale = std::min(Box.x / Vv.W, Box.y / Vv.H);
            const ImVec2 Size(Vv.W * Scale, Vv.H * Scale);
            const ImVec2 At = ImGui::GetCursorPos();
            ImGui::SetCursorPos(ImVec2(At.x + (Box.x - Size.x) * 0.5f, At.y + (Box.y - Size.y) * 0.5f));
            ImGui::Image((ImTextureID)(intptr_t)Vv.Srv.Get(), Size);
            ImGui::SetCursorPos(ImVec2(At.x, At.y + Box.y));
        }
        else
        {
            const ImVec2 At = ImGui::GetCursorPos();
            const std::string Why = Inf.VideoStream < 0 ? "No picture: sound only"
                                  : !Vv.Player.LastError().empty() ? "No picture: " + Vv.Player.LastError() : "Decoding\xE2\x80\xA6";
            const ImVec2 T = ImGui::CalcTextSize(Why.c_str());
            ImGui::SetCursorPos(ImVec2(At.x + (Box.x - T.x) * 0.5f, At.y + (Box.y - T.y) * 0.5f));
            ImGui::TextDisabled("%s", Why.c_str());
            ImGui::SetCursorPos(ImVec2(At.x, At.y + Box.y));
        }

        // play / pause, the time line, the time
        if (Theme::IconButton("video_play", Vv.Playing ? Theme::Icon::Pause : Theme::Icon::Play, Vv.Playing ? "Pause (Space)" : "Play (Space)")
            || (!ImGui::GetIO().WantTextInput && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Space, false)))
        {
            if (!Vv.Playing && Duration > 0 && Vv.Clock >= Duration - 0.05) SeekTo(V, Vv, 0);
            Play(V, Vv, !Vv.Playing);
        }
        ImGui::SameLine();
        const std::string TimeText = Clock(Vv.Clock) + " / " + Clock(Duration);
        ImGui::SetNextItemWidth(std::max(Em * 6.0f, ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(TimeText.c_str()).x - Em));
        float T = (float)Vv.Clock;
        if (ImGui::SliderFloat("##video_seek", &T, 0.0f, (float)std::max(0.01, Duration), "", ImGuiSliderFlags_NoInput) )
            SeekTo(V, Vv, T);
        Vv.Dragging = ImGui::IsItemActive();
        ImGui::SameLine();
        ImGui::TextUnformatted(TimeText.c_str());

        // what it is, the sound track, the saves
        Theme::PushSmall();
        std::string What = Inf.Magic + "  \xC2\xB7  " + Inf.Container;
        for (const auto& St : Inf.Streams)
            if (St.Index == Inf.VideoStream) What += std::format("  \xC2\xB7  {} {}x{} {:.2f} fps{}", St.Codec, St.Width, St.Height, St.Fps, St.Decodable ? "" : " (no decoder)");
        ImGui::TextDisabled("%s", What.c_str());
        Theme::PopFont();
        if (Inf.AudioStreams.size() > 1)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(Em * 9.0f);
            const std::string Label = std::format("Sound {}/{}", Vv.Track + 1, Inf.AudioStreams.size());
            if (ImGui::BeginCombo("##video_track", Label.c_str()))
            {
                for (int I = 0; I < (int)Inf.AudioStreams.size(); I++)
                {
                    const auto& St = *std::find_if(Inf.Streams.begin(), Inf.Streams.end(), [&](const Video::StreamInfo& X) { return X.Index == Inf.AudioStreams[I]; });
                    const std::string Item = std::format("{}: {} Hz, {} ch{}", I + 1, St.Rate, St.Channels, St.Language.empty() ? "" : " " + St.Language);
                    if (ImGui::Selectable(Item.c_str(), I == Vv.Track) && I != Vv.Track) { Vv.Track = I; StartAudio(V, Vv); }
                }
                ImGui::EndCombo();
            }
        }
        else if (Inf.AudioStreams.empty()) { ImGui::SameLine(); ImGui::TextDisabled("  no sound"); }
        else if (!Vv.AudioReady && Vv.Audio) { ImGui::SameLine(); ImGui::TextDisabled("  sound decoding\xE2\x80\xA6"); }
        if (const double Late = Behind(Vv); Late > 0.5)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("  picture %.1f s late (slow to decode)", Late);
        }
        if (!Vv.Error.empty()) { ImGui::SameLine(); ImGui::TextColored(ImVec4(1, 0.5f, 0.4f, 1), "  %s", Vv.Error.c_str()); }

        ImGui::SameLine();
        const float Mp4 = Vv.Mp4Progress->load();
        if (ImGui::Button("Save original\xE2\x80\xA6"))
        {
            const std::wstring Ext = Video::PathOf(Vv.Src.Name).extension().wstring();
            UiAsync::PickSaveFile("video_save_original", "Save the video as stored", { { L"Video", L"*" + Ext } }, Ext.empty() ? Ext : Ext.substr(1), Vv.Src.Name);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(Mp4 >= 0.0f);
        // an HDR film: its MP4 in SDR (mapped, as shown) or kept HDR (HDR10, when this FFmpeg build has a 10-bit HEVC encoder)
        if (Vv.Player.Hdr())
        {
            static std::string NoHdr10;
            static const bool CanHdr10 = Video::Hdr10Available(&NoHdr10);
            if (!CanHdr10) Vv.Mp4Hdr10 = false;
            ImGui::SetNextItemWidth(Em * 7.0f);
            if (ImGui::BeginCombo("##video_mp4_hdr", Vv.Mp4Hdr10 ? "HDR10" : "SDR"))
            {
                if (ImGui::Selectable("SDR", !Vv.Mp4Hdr10)) Vv.Mp4Hdr10 = false;
                ImGui::BeginDisabled(!CanHdr10);
                if (ImGui::Selectable("HDR10", Vv.Mp4Hdr10)) Vv.Mp4Hdr10 = true;
                ImGui::EndDisabled();
                if (!CanHdr10 && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", NoHdr10.c_str());
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "An HDR film. Its MP4: SDR (H.264, mapped as shown here) or HDR10 (HEVC Main 10, BT.2020, PQ),\n"
                                        "for an HDR screen and a player that reads HDR10");
            ImGui::SameLine();
        }
        const bool Hdr10 = Vv.Player.Hdr() && Vv.Mp4Hdr10;
        if (ImGui::Button(Mp4 >= 0.0f ? std::format("MP4 {:.0f}%###video_mp4", Mp4 * 100).c_str() : "Save MP4\xE2\x80\xA6###video_mp4"))
            UiAsync::PickSaveFile("video_save_mp4", Hdr10 ? "Save the video as an HDR10 MP4 (HEVC Main 10, AAC)" : "Save the video as an MP4 (H.264, AAC)",
                                  { { L"MP4", L"*.mp4" } }, L"mp4", Vv.Name + ".mp4");
        ImGui::EndDisabled();

        std::string To;
        if (UiAsync::Picked("video_save_original", To))
            UiAsync::Run("video save " + To, [Src = Vv.Src, To] {
                std::string Error;
                if (Video::SaveAs(Src, To, Error)) UiAsync::Notify("Saved " + To);
                else UiAsync::Notify("Could not save " + To + ": " + Error, true);
            });
        if (UiAsync::Picked("video_save_mp4", To))
        {
            const int Track = Inf.AudioStreams.empty() ? -1 : Inf.AudioStreams[std::clamp(Vv.Track, 0, (int)Inf.AudioStreams.size() - 1)];
            auto Progress = Vv.Mp4Progress;
            Progress->store(0.0f);
            Video::Mp4Options Mo;
            Mo.Hdr10 = Vv.Player.Hdr() && Vv.Mp4Hdr10;
            UiAsync::Run("video mp4 " + To, [Src = Vv.Src, To, Track, Progress, Mo] {
                Video::TranscodeResult R;
                std::string Error;
                const bool Ok = Video::TranscodeMp4(Src, To, Track, R, Error, [Progress](double F) { Progress->store((float)F); return true; }, Mo);
                Progress->store(-1.0f);
                if (Ok) UiAsync::Notify(std::format("Saved {} ({}, {} frames, {:.1f} s)", To, R.VideoEncoder.empty() ? "sound only" : R.VideoEncoder, R.Frames, R.Seconds));
                else UiAsync::Notify("MP4 failed: " + Error, true);
            });
        }
    }
}
