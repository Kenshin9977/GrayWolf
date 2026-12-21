#pragma once

// Seeking inside Bink 1 and 2 films. They hold one keyframe, or a few at scene cuts, and every other
// frame is a change to the one before it; but nothing else passes from frame to frame (checked bit for
// bit on both codecs), so one decoded picture given back to a decoder is enough to go on from there.
// FFmpeg types: for VideoMedia.cpp and VideoRefs.cpp only.

#include "VideoMedia.h"

#include <atomic>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace Video
{
    // Threads: 0 for as many as FFmpeg picks. Null with Error when there is no decoder.
    AVCodecContext* NewDecoder(const AVCodecParameters* Par, AVRational TimeBase, int Threads, std::string& Error);

    // A Source read at any offset; one per thread for a file on disk.
    class SourceReader
    {
    public:
        explicit SourceReader(const Source& S);
        size_t Read(uint64_t Offset, uint8_t* Buffer, size_t Size);
    private:
        Source Src;
        std::ifstream File;
    };

    // A Bink file's video packets by frame number, the sound beside them never read.
    class BinkIndex
    {
    public:
        // From an opened demuxer; false when it is no Bink file (or one with no index).
        bool Open(AVFormatContext* Fmt, int VideoStream, const std::string& Magic);
        int64_t Count() const { return (int64_t)Entries.size(); }
        bool Key(int64_t N) const { return Entries[(size_t)N].Key; }
        // The last keyframe at or before N, the first one after it (Count() for none).
        int64_t KeyBefore(int64_t N) const;
        int64_t KeyAfter(int64_t N) const;
        bool Packet(SourceReader& From, int64_t N, AVPacket* Out) const;
    private:
        struct Entry { uint64_t Pos; uint32_t Size; bool Key; };
        std::vector<Entry> Entries;
        int Tracks = 0;
    };

    // One decoded picture, the size the decoder predicts from.
    struct Reference { std::vector<uint8_t> Planes; };

    // A decoder that can start at any frame it has the picture before of.
    class BinkDecoder
    {
    public:
        ~BinkDecoder();
        bool Open(const Source& Src, const AVCodecParameters* Par, AVRational TimeBase, const BinkIndex* Index, int Threads, std::string& Error);
        // Frame N, when Last() is N - 1 or N a keyframe. False for a damaged one (Last() is N all the same:
        // the next frames are decoded over the picture before).
        bool Decode(int64_t N);
        // As if frame N, whose picture R is, had just been decoded.
        bool Restore(int64_t N, const Reference& R);
        std::shared_ptr<Reference> Save() const;
        const AVFrame* Picture() const { return Out; }
        int64_t Last() const { return At; }   // -1 before the first
        size_t ReferenceBytes() const;
    private:
        template <class F> void Rows(F&& Row) const;
        const BinkIndex* Index = nullptr;
        std::unique_ptr<SourceReader> From;
        AVCodecContext* C = nullptr;
        AVPacket* Pkt = nullptr;
        AVFrame* Out = nullptr;
        int64_t At = -1;
    };

    // The pictures kept of one film: one every Step() frames, as many as the memory given holds, and the
    // last few places sought to.
    class ReferenceStore
    {
    public:
        void Plan(int64_t Frames, double Fps, size_t Bytes, size_t Budget);
        int64_t Step() const { return Every; }
        bool OnGrid(int64_t N) const { return N % Every == 0; }
        bool Has(int64_t N) const;
        void Keep(int64_t N, std::shared_ptr<Reference> R);
        // The last picture kept in [From, N], its frame in Found; null for none.
        std::shared_ptr<Reference> Before(int64_t N, int64_t From, int64_t& Found) const;
        size_t Count() const;
    private:
        mutable std::mutex M;
        std::map<int64_t, std::shared_ptr<Reference>> Kept;
        std::vector<int64_t> Sought;   // off the grid, the oldest first
        int64_t Every = 1;
        size_t MaxSought = 0;
    };

    // Fills a store from the whole film on background threads, each from a keyframe on.
    class ReferenceScan
    {
    public:
        ~ReferenceScan() { Stop(); }
        void Start(const Source& Src, const AVCodecParameters* Par, AVRational TimeBase, const BinkIndex* Index, ReferenceStore* Store);
        void Stop();
        // The stretch holding frame N is scanned next.
        void Want(int64_t N) { Wanted = N; }
        bool Done() const { return Running.load() == 0; }
    private:
        void Run(int Threads);
        int64_t NextStretch();
        Source Src;
        AVCodecParameters* Par = nullptr;
        AVRational TimeBase{};
        const BinkIndex* Index = nullptr;
        ReferenceStore* Store = nullptr;
        std::mutex M;
        std::map<int64_t, bool> Taken;   // a stretch's first frame -> a worker has it
        std::atomic<int64_t> Wanted{ 0 };
        std::atomic<bool> Halt{ false };
        std::atomic<int> Running{ 0 };
        std::vector<std::thread> Workers;
    };
}
