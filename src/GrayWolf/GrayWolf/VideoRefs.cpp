#include "stdafx.h"

#include "VideoRefs.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Video
{
    namespace
    {
        uint32_t U32(const uint8_t* P) { uint32_t V; std::memcpy(&V, P, 4); return V; }
        constexpr size_t kSoughtKept = 8;
    }

    AVCodecContext* NewDecoder(const AVCodecParameters* Par, AVRational TimeBase, int Threads, std::string& Error)
    {
        const AVCodec* Codec = avcodec_find_decoder(Par->codec_id);
        if (!Codec) { Error = std::string("no decoder for ") + avcodec_get_name(Par->codec_id); return nullptr; }
        AVCodecContext* C = avcodec_alloc_context3(Codec);
        if (!C) { Error = "out of memory"; return nullptr; }
        int R = avcodec_parameters_to_context(C, Par);
        if (R >= 0)
        {
            C->pkt_timebase = TimeBase;
            C->thread_count = Threads;
            R = avcodec_open2(C, Codec, nullptr);
        }
        if (R < 0)
        {
            char Why[AV_ERROR_MAX_STRING_SIZE] = {};
            av_strerror(R, Why, sizeof(Why));
            Error = std::string("open ") + Codec->name + ": " + Why;
            avcodec_free_context(&C);
        }
        return C;
    }

    SourceReader::SourceReader(const Source& S) : Src(S)
    {
        if (!Src.Path.empty()) File.open(PathOf(Src.Path), std::ios::binary);
    }

    size_t SourceReader::Read(uint64_t Offset, uint8_t* Buffer, size_t Size)
    {
        if (Src.Path.empty())
        {
            size_t Got = 0;
            while (Got < Size)
            {
                const size_t N = Src.Read(Offset + Got, Buffer + Got, Size - Got);
                if (N == 0) break;
                Got += N;
            }
            return Got;
        }
        File.clear();
        File.seekg((std::streamoff)Offset);
        File.read((char*)Buffer, (std::streamsize)Size);
        return (size_t)File.gcount();
    }

    // ---- BinkIndex

    bool BinkIndex::Open(AVFormatContext* Fmt, int VideoStream, const std::string& Magic)
    {
        Entries.clear();
        // (a film inside a Smush file, offset from its start, is left to the demuxer)
        if (VideoStream < 0 || (Magic.rfind("BIK", 0) != 0 && Magic.rfind("KB2", 0) != 0)) return false;
        AVStream* St = Fmt->streams[VideoStream];
        const int N = avformat_index_get_entries_count(St);
        for (int I = 0; I < N; I++)
        {
            const AVIndexEntry* E = avformat_index_get_entry(St, I);
            if (E->timestamp != I) { Entries.clear(); return false; }
            Entries.push_back({ (uint64_t)E->pos, (uint32_t)E->size, (E->flags & AVINDEX_KEYFRAME) != 0 });
        }
        if (Entries.empty()) return false;
        Entries[0].Key = true;
        Tracks = (int)Fmt->nb_streams - 1;
        return true;
    }

    int64_t BinkIndex::KeyBefore(int64_t N) const
    {
        for (N = std::min(N, Count() - 1); N > 0 && !Entries[(size_t)N].Key;) N--;
        return std::max<int64_t>(N, 0);
    }

    int64_t BinkIndex::KeyAfter(int64_t N) const
    {
        for (N++; N < Count() && !Entries[(size_t)N].Key;) N++;
        return std::min(N, Count());
    }

    bool BinkIndex::Packet(SourceReader& From, int64_t N, AVPacket* Out) const
    {
        av_packet_unref(Out);
        if (N < 0 || N >= Count()) return false;
        uint64_t Pos = Entries[(size_t)N].Pos;
        uint32_t Left = Entries[(size_t)N].Size;
        for (int T = 0; T < Tracks; T++)   // each track's sound, its size before it
        {
            uint8_t Head[4];
            if (Left < 4 || From.Read(Pos, Head, 4) != 4) return false;
            const uint32_t Size = U32(Head);
            if (Size > Left - 4) return false;
            Pos += 4ull + Size;
            Left -= 4 + Size;
        }
        if (Left == 0 || av_new_packet(Out, (int)Left) < 0) return false;
        if (From.Read(Pos, Out->data, Left) != Left) return false;
        Out->pts = Out->dts = N;
        if (Key(N)) Out->flags |= AV_PKT_FLAG_KEY;
        return true;
    }

    // ---- BinkDecoder

    BinkDecoder::~BinkDecoder()
    {
        av_frame_free(&Out);
        av_packet_free(&Pkt);
        avcodec_free_context(&C);
    }

    bool BinkDecoder::Open(const Source& Src, const AVCodecParameters* Par, AVRational TimeBase, const BinkIndex* Ix, int Threads, std::string& Error)
    {
        Index = Ix;
        From = std::make_unique<SourceReader>(Src);
        Pkt = av_packet_alloc();
        Out = av_frame_alloc();
        C = NewDecoder(Par, TimeBase, Threads, Error);
        return C != nullptr;
    }

    bool BinkDecoder::Decode(int64_t N)
    {
        At = N;
        if (!Index->Packet(*From, N, Pkt)) return false;
        av_frame_unref(Out);
        const bool Sent = avcodec_send_packet(C, Pkt) >= 0;
        av_packet_unref(Pkt);
        return Sent && avcodec_receive_frame(C, Out) >= 0;
    }

    // Each row of the picture at the size the decoder allocates and predicts from (whole 16x16 blocks)
    template <class F> void BinkDecoder::Rows(F&& Row) const
    {
        const int W = FFALIGN(std::max(C->coded_width, C->width), 16), H = FFALIGN(std::max(C->coded_height, C->height), 16);
        for (int P = 0; P < 4 && Out->data[P]; P++)
        {
            const int Half = (P == 1 || P == 2) ? 1 : 0;   // 4:2:0, with or without alpha
            for (int Y = 0; Y < H >> Half; Y++) Row(Out->data[P] + (ptrdiff_t)Y * Out->linesize[P], (size_t)(W >> Half));
        }
    }

    size_t BinkDecoder::ReferenceBytes() const
    {
        const size_t W = FFALIGN(std::max(C->coded_width, C->width), 16), H = FFALIGN(std::max(C->coded_height, C->height), 16);
        return W * H * 3 / 2 + (C->pix_fmt == AV_PIX_FMT_YUVA420P ? W * H : 0);
    }

    std::shared_ptr<Reference> BinkDecoder::Save() const
    {
        auto R = std::make_shared<Reference>();
        if (!Out->data[0]) return nullptr;
        R->Planes.reserve(ReferenceBytes());
        Rows([&](const uint8_t* P, size_t N) { R->Planes.insert(R->Planes.end(), P, P + N); });
        return R;
    }

    bool BinkDecoder::Restore(int64_t N, const Reference& R)
    {
        // The decoder's reference is the last picture it gave, which Out still holds: a keyframe decoded
        // into a buffer nobody else reads, then R written over it.
        if (!Decode(Index->KeyBefore(N)) && !Decode(0)) return false;
        size_t Size = 0;
        Rows([&](uint8_t*, size_t W) { Size += W; });
        if (Size != R.Planes.size()) return false;
        const uint8_t* From = R.Planes.data();
        Rows([&](uint8_t* P, size_t W) { std::memcpy(P, From, W); From += W; });
        At = N;
        return true;
    }

    // ---- ReferenceStore

    void ReferenceStore::Plan(int64_t Frames, double Fps, size_t Bytes, size_t Budget)
    {
        const int64_t Room = std::max<int64_t>(4, (int64_t)(Budget / std::max<size_t>(1, Bytes)));
        MaxSought = (size_t)std::min<int64_t>(kSoughtKept, Room / 4);
        const int64_t Grid = Room - (int64_t)MaxSought;
        // half a second apart when they fit
        Every = std::max({ (int64_t)1, (int64_t)std::llround(Fps / 2), (Frames + Grid - 1) / Grid });
    }

    bool ReferenceStore::Has(int64_t N) const { std::lock_guard Lk(M); return Kept.count(N) != 0; }
    size_t ReferenceStore::Count() const { std::lock_guard Lk(M); return Kept.size(); }

    void ReferenceStore::Keep(int64_t N, std::shared_ptr<Reference> R)
    {
        if (!R) return;
        std::lock_guard Lk(M);
        if (!Kept.emplace(N, std::move(R)).second || OnGrid(N)) return;
        Sought.push_back(N);
        if (Sought.size() > MaxSought) { Kept.erase(Sought.front()); Sought.erase(Sought.begin()); }
    }

    std::shared_ptr<Reference> ReferenceStore::Before(int64_t N, int64_t From, int64_t& Found) const
    {
        std::lock_guard Lk(M);
        auto It = Kept.upper_bound(N);
        if (It == Kept.begin() || (--It)->first < From) return nullptr;
        Found = It->first;
        return It->second;
    }

    // ---- ReferenceScan

    void ReferenceScan::Start(const Source& S, const AVCodecParameters* P, AVRational Tb, const BinkIndex* Ix, ReferenceStore* Into)
    {
        Stop();
        Src = S; TimeBase = Tb; Index = Ix; Store = Into; Halt = false; Wanted = 0;
        Par = avcodec_parameters_alloc();
        avcodec_parameters_copy(Par, P);
        Taken.clear();
        for (int64_t K = 0; K < Ix->Count(); K = Ix->KeyAfter(K)) Taken[K] = false;
        // a quarter of the machine at most, whatever is playing
        const int Share = std::clamp((int)std::thread::hardware_concurrency() / 4, 1, 6);
        const int N = std::min<int>(Share, (int)Taken.size());
        Running = N;
        for (int I = 0; I < N; I++)
            Workers.emplace_back([this, Threads = std::max(1, Share / N)] {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
                Run(Threads);
                Running--;
            });
    }

    void ReferenceScan::Stop()
    {
        Halt = true;
        for (auto& T : Workers) T.join();
        Workers.clear();
        avcodec_parameters_free(&Par);
    }

    // The stretch with the frame wanted, else the first one after it left, else any; -1 when all are taken
    int64_t ReferenceScan::NextStretch()
    {
        std::lock_guard Lk(M);
        const int64_t First = Index->KeyBefore(Wanted.load());
        auto It = std::find_if(Taken.lower_bound(First), Taken.end(), [](const auto& E) { return !E.second; });
        if (It == Taken.end()) It = std::find_if(Taken.begin(), Taken.end(), [](const auto& E) { return !E.second; });
        if (It == Taken.end()) return -1;
        It->second = true;
        return It->first;
    }

    void ReferenceScan::Run(int Threads)
    {
        BinkDecoder D;
        std::string Error;
        if (!D.Open(Src, Par, TimeBase, Index, Threads, Error)) return;
        for (int64_t First; !Halt && (First = NextStretch()) >= 0;)
        {
            const int64_t End = Index->KeyAfter(First);
            int64_t N = First;   // the next frame to decode
            while (!Halt && N < End)
            {
                // the pictures the player kept meanwhile are not decoded again
                const int64_t Grid = N / Store->Step() * Store->Step();
                const int64_t Due = Grid == N ? N : Grid + Store->Step();   // the next one to keep
                if (Due >= End) break;
                if (Store->Has(Due))
                {
                    N = Due + 1;
                    continue;
                }
                if (D.Last() != N - 1 && N != First)
                {
                    int64_t Found = 0;
                    const auto R = Store->Before(N - 1, First, Found);
                    if (R && D.Restore(Found, *R)) N = Found + 1;
                    else N = First;
                }
                for (; N <= Due && !Halt; N++) D.Decode(N);
                if (D.Last() == Due) Store->Keep(Due, D.Save());
            }
        }
    }
}
