#pragma once

// What every offline exporter (BO3, BO4, Ghosts, ...) does once it has found an asset: write an
// image, run the live export code on a model, animation or sound without letting one crash end
// the run, and load a zonekit profile once. One place, so a fix or a speed-up reaches every game.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "LiveExport.h"
#include "ZoneTableWalker.h"

#include <wolff/ZoneLinks.h>

struct XImageDDS;
struct XImage_t;
struct XMaterial_t;
struct XSound;
class ICoDGame;
class CoDModel_t;
class CoDAnim_t;
class CoDSound_t;
class WraithModel;
struct XModel_t;
namespace Materials { class ICamo; }   // CamoDescription.h

namespace ExportWriters
{
    // The image format the user chose (setting "exportimg": DDS, TGA, TIFF, PNG) and its extension.
    std::string ImageFormatSetting();
    std::string ImageExtension(const std::string& Format);

    // Writes one image now: the DDS bytes as they are, or decoded and encoded (PNG/TGA).
    bool WriteImage(const XImageDDS& Dds, const std::string& Path, const std::string& Format);
    // Writes W x H RGBA pixels a reader made: Float (four floats a pixel, linear) as a Radiance
    // .hdr (its RGB), else bytes (R8G8B8A8) as WriteImage writes Format (PNG, TGA, DDS)
    bool WritePixels(const void* Pixels, uint32_t W, uint32_t H, bool Float, const std::string& Path, const std::string& Format = "PNG");

    // Whether an image's DDS format holds an alpha channel: 1 (BC2, BC3, BC7, RGBA, BGRA, A8...), 0
    // (BC1, BC4, BC5, BC6H, R8, R8G8, BGRX...: the alpha a decoder gives is 255), -1 not a DDS read.
    int DdsAlpha(const uint8_t* Data, size_t Size);
    // The images this process wrote (WriteImage, an ImageSink's files and links, the live export's),
    // their DdsAlpha by file stem (lower case: the same image in another format or folder). NoteImage
    // Alpha: Path's; ImageAlpha: Path's stem's, else Path read when it is a .dds, else -1 (unknown)
    void NoteImageAlpha(const std::string& Path, const XImageDDS& Dds);
    void NoteImageAlpha(const std::string& Path, int Alpha);
    int ImageAlpha(const std::string& Path);
    // the mean variance a normal map written with its Z rebuilt held in its blue (Image::TakeNormalVariance), by
    // file stem as the alpha; < 0: not known
    void NoteImageVariance(const std::string& Path, float Variance);
    float ImageVariance(const std::string& Path);
    // A watch on a file an ImageSink writes: Seen runs once with the image's pixels when the sink
    // writes Path (or finds it unchanged), on the thread that writes it, before the file is written
    // (a map's sky cube, whose six faces a PNG of it would lose: MapSky.h). Paths compare case-blind.
    void WatchImage(const std::string& Path, std::function<void(const XImageDDS&)> Seen);

    struct ImageSinkStats
    {
        size_t Written = 0, Failed = 0, Linked = 0;
        std::vector<std::string> FailedFiles;   // the files of Failed, in no set order
        std::vector<std::string> FailedWhy;     // beside FailedFiles: what its build threw, "" the writer failed
    };

    // Where the image sinks' time went, for the whole process, in microseconds: the run log reads
    // it around each kind. Convert is the pool's thread time (decode, encode and write a file).
    struct WriterTimes
    {
        std::atomic<uint64_t> ConvertUs{ 0 }, Converted{ 0 };
        std::atomic<uint64_t> Unchanged{ 0 };     // of Converted: the file already held those bytes
        std::atomic<uint64_t> QueueWaitUs{ 0 };   // the reading thread blocked on a full queue
        std::atomic<uint64_t> DrainUs{ 0 };       // Finish waiting for the pool
        std::atomic<uint64_t> LinkUs{ 0 };        // Finish making the links
        std::atomic<uint64_t> Workers{ 0 };       // the last sink's pool size
        // the image cache (ImageCacheDir): files taken from it, files put in it
        std::atomic<uint64_t> CacheHits{ 0 }, CacheStored{ 0 };
        // LiveExport::ExportModel on the reading thread: the read, the textures, the translation
        std::atomic<uint64_t> ModelReadUs{ 0 }, ModelTexturesUs{ 0 }, ModelTranslateUs{ 0 };
    };
    WriterTimes& Times();

    // The model files written with no face (bones only), by name: LiveExport notes them, from any
    // thread; the export that wrote them takes them for its report (the list is emptied)
    void NoteEmptyModel(const std::string& Name);
    std::vector<std::string> TakeEmptyModels();

    // The machine's physical cores (SMT siblings count once)
    unsigned PhysicalCores();

    // Every thread's stack and the loaded modules, not the memory (a zone run holds gigabytes).
    bool WriteMinidump(const std::string& Path);

    // Jobs run by a pool of threads behind a bounded queue: the thread that reads (in disk order)
    // hands each one over and waits only while the queue is full (Times().QueueWaitUs). The writers'
    // pool (images, sounds); COM is initialised on its threads (WIC). 0 workers: each job inline.
    class WorkerPool
    {
    public:
        explicit WorkerPool(unsigned Workers = DefaultWorkers(), size_t MaxQueued = 64);
        ~WorkerPool();   // Drain
        WorkerPool(const WorkerPool&) = delete;
        WorkerPool& operator=(const WorkerPool&) = delete;

        void Post(std::function<void()> Job);
        // every job posted done and the threads ended (nothing posted after)
        void Drain();
        unsigned Workers() const;
        // half the physical cores, 70% past 12 cores; GH_CONVERT_THREADS=<n> (legacy GH_BO4_CONVERT_THREADS) sets it
        static unsigned DefaultWorkers();

    private:
        struct State;
        std::unique_ptr<State> St;
    };

    // Images written by a WorkerPool, so the thread that reads (in disk order) never waits on
    // encoding; and identical images written once: an image
    // whose content key was already written in this process becomes a hard link to that file, and
    // a DDS whose file already holds exactly its bytes (an earlier run) is left as it is.
    // GH_CONVERT_THREADS=<n> (legacy GH_BO4_CONVERT_THREADS) sets the pool (0 = inline);
    // GH_NODEDUP=1 (legacy GH_BO4_NODEDUP) turns the dedup off. With keep_previous_images (--keep-images, read once), a
    // file already there (an earlier run's) is kept: neither built nor written again.
    //
    // With an image cache (ImageCacheDir) and a run's stamp (ImageCacheScope), the content key is
    // also looked up across processes: a file an earlier export wrote for the same key, format and
    // stamp is hard-linked (or copied) into place and the image is not read; a file written is put
    // in the cache. Cacheable false (a key made of an output path, PngCopies): never.
    class ImageSink
    {
    public:
        explicit ImageSink(std::string Format = ImageFormatSetting(), bool Cacheable = true);
        ~ImageSink();
        ImageSink(const ImageSink&) = delete;
        ImageSink& operator=(const ImageSink&) = delete;

        const std::string& Format() const { return Fmt; }
        const std::string& Extension() const { return Ext; }

        // Content key already seen (this run, any zone): Path becomes a link Finish makes (nothing
        // when it is that very file), and true means the caller need not read the image. A new key
        // makes Path its target and returns false: the caller then Writes it. Key 0: no dedup.
        bool LinkIfKnown(uint64_t Key, const std::string& Path, size_t Tag = 0);
        // Queues a decoded image for the pool.
        void Write(std::unique_ptr<XImageDDS> Dds, const std::string& Path);
        // Queues an image the pool builds first (decompress, translate: the reading thread only
        // reads); a Build that gives nothing writes nothing and is the caller's to count.
        void Write(std::function<std::unique_ptr<XImageDDS>()> Build, const std::string& Path);
        // keep_previous_images and Path already a file: Write keeps it (counted written)
        bool Kept(const std::string& Path) const;

        // Waits for the pool, then makes the links. A link that cannot be made (target failed, is
        // being written by another thread's zone, NTFS's 1023-link limit) is rebuilt with
        // Rebuild(Tag) and written normally; Rebuild may return nullptr (counted in Missing).
        ImageSinkStats Finish(const std::function<std::unique_ptr<XImageDDS>(size_t Tag)>& Rebuild,
                              size_t& Missing, const std::function<uint64_t(size_t Tag)>& KeyOf = nullptr);

    private:
        struct State;
        std::unique_ptr<State> St;
        std::string Fmt, Ext;
        bool UseDedup = true, KeepPrevious = false;
        uint64_t CacheSeed = 0;   // the cache's part of a key (format, stamp, version); 0: no cache
    };

    // The image cache shared by exports of one game (setting "image_cache", --image-cache <dir>; ""
    // off, the default). Its entries are keyed by an image's content key mixed with the output
    // format, the run's stamp and a format version, so that an entry is never served to a run that
    // would write other bytes; written to a temporary name and renamed (exports of the same game may
    // run side by side). An entry whose file changed since it was stored (a hard link written
    // through) is dropped, not served.
    std::string ImageCacheDir();
    // The run's stamp, while one lives (DiskGame::Export): what besides an image's content key
    // decides its file: the game, its install's files, this exe, the reader's tables. No scope: no
    // cache. More adds to it (the reader's key, known once a zone opened).
    class ImageCacheScope
    {
    public:
        explicit ImageCacheScope(const std::string& Stamp);
        ~ImageCacheScope();
        ImageCacheScope(const ImageCacheScope&) = delete;
        ImageCacheScope& operator=(const ImageCacheScope&) = delete;
        static void More(const std::string& Text);
    };
    // This exe's size and write time (a rebuild changes what the readers write)
    std::string ExeStamp();
    // the keep_previous_images setting (--keep-images): images already written are kept (ImageSink), and an image a run
    // would pull from another zone is not when its file is there
    bool KeepPreviousImages();

    // While one lives, the models ExportModel exports on the thread that made it have their files
    // written by a pool (LiveExport::WriteModelFilesWith): the read and the translation stay on that
    // thread, the writing overlaps the next model's read. Owner(Tag) before each ExportModel names
    // the jobs that follow; a job that fails (a C++ exception or a crash, guarded like ExportModel)
    // is reported by Finish, which waits for every job. Finish before the run's settings change.
    class ModelFilesOnPool
    {
    public:
        ModelFilesOnPool();
        ~ModelFilesOnPool();   // Finish, its failures dropped
        ModelFilesOnPool(const ModelFilesOnPool&) = delete;
        ModelFilesOnPool& operator=(const ModelFilesOnPool&) = delete;

        void Owner(size_t Tag);
        // every job done; the failed ones: their owner and why ("code -1 seh ...", as ExportModel's)
        std::vector<std::pair<size_t, std::string>> Finish();

    private:
        struct State;
        std::unique_ptr<State> St;
    };

    // Dir and its parents made, each asked of the file system once per run: create_directories asks
    // about every component of the path (CreateDirectoryW, then a stat, each through the file system
    // filters: Defender's among them), 21 calls a file on a sound export. ForgetDirs at a run's
    // start, so that a folder deleted since is made again. False when Dir could not be made.
    bool MakeDirs(const std::filesystem::path& Dir);
    void ForgetDirs();

    // What this run knows of a file without asking the file system (a stat costs as much as a
    // CreateDirectoryW: a skip check per asset in a fresh output tree found nothing, thousands of
    // times). MayExist is false only when MakeDirs created File's folder this run (so it was empty)
    // and no writer has claimed File's name there since; true otherwise (the file system decides).
    // A writer of a file a skip check looks for Claims it before creating it: the file itself, or
    // the base its extensions follow ("dir\x_LOD0" for x_LOD0.semodel, .cast, .materials.json).
    // Claim returns what MayExist answered just before. HasFile: MayExist, then is_regular_file.
    bool MayExist(const std::filesystem::path& File);
    bool Claim(const std::filesystem::path& File);
    bool HasFile(const std::filesystem::path& File);

    // Writes Size bytes to P as they are, its folders made first; false when the file is not written
    bool WriteBytes(const std::filesystem::path& P, const uint8_t* Data, size_t Size);
    // Reads the whole file P into Out; false when it does not open
    bool ReadBytes(const std::filesystem::path& P, std::vector<uint8_t>& Out);

    // ---- Sounds: every game's sounds written by WriteSound, in the format the user chose (setting
    // "exportsnd", --audio-format): OPUS (the default: small, lossy), WAV or FLAC (lossless).
    std::string SoundFormatSetting();
    // A sound as a game holds it.
    struct SoundSource
    {
        enum class Form
        {
            File,    // a whole sound file (Extension says which: ".wav" PCM or ADPCM, ".flac", ".mp3")
            Pcm16,   // interleaved 16-bit samples, Rate and Channels
            Opus,    // the game's Opus packets, {u16 size, packet} until Size (the last may end past
                     // it, up to Available), Rate, Channels and Frames (samples per channel, 0 unknown)
        };
        Form Is = Form::File;
        const uint8_t* Data = nullptr;
        size_t Size = 0, Available = 0;
        uint32_t Rate = 0, Channels = 0, Frames = 0;
        int32_t PreSkip = -1;   // Opus: the game's (XSound::OpusPreSkip)
        std::string Extension = ".wav";
        // WAV chosen: the file is written as the game keeps it, whatever it holds (Black Ops II's
        // FLAC bank entries stay .flac). Without it, only a WAV or a file that is no FLAC is (an .mp3
        // stays one); FLAC is decoded to WAV.
        bool KeptUnderWav = false;

        // A whole file, what it is said by its name's extension (none: a WAV)
        static SoundSource OfFile(const uint8_t* Data, size_t Size, const std::string& Name, bool KeptUnderWav = false)
        {
            SoundSource S;
            S.Data = Data, S.Size = S.Available = Size;
            const size_t Dot = Name.rfind('.'), Slash = Name.find_last_of("/\\");
            const bool Has = Dot != std::string::npos && (Slash == std::string::npos || Dot > Slash) && Dot + 1 < Name.size();
            S.Extension = Has ? Name.substr(Dot) : std::string(".wav");
            S.KeptUnderWav = KeptUnderWav;
            return S;
        }
    };
    // The extension WriteSound gives a sound in Format: ".flac", ".opus", or under WAV ".wav" or the
    // file's own when it is kept as it is (SoundSource::KeptUnderWav, or not a FLAC)
    std::string SoundExtension(const std::string& Format, const std::string& SourceExtension = ".wav", bool KeptUnderWav = false);
    // A sound file's name (a game's "sound/x/y.wav") as WriteSound writes that file in Format
    std::string SoundFileName(const std::string& Name, const std::string& Format, bool KeptUnderWav = false);
    // One sound written at Path (its extension SoundExtension's) in Format: kept as it is when it
    // already is that format; Opus packets remuxed into an Ogg Opus file without re-encoding;
    // anything else decoded to 16-bit PCM (WAV with or without ADPCM, FLAC, MP3, the game's Opus)
    // and encoded (Opus: 64 kb/s a channel, resampled to 48 kHz when its rate is not one Opus
    // takes). A file nothing here decodes (xWMA) is written as it is under its own extension
    // (counted sounds_kept_undecoded). Why says what failed.
    bool WriteSound(const SoundSource& S, const std::filesystem::path& Path, const std::string& Format, std::string* Why = nullptr);
    // "true" for a run whose sounds are only played (a preview; never saved): not encoded, whatever the format
    inline constexpr const char* SoundPreviewSetting = "sound_preview";
    // While one lives, WriteSound on this thread writes nothing and decodes nothing: it hands each
    // sound to Run and says it was written (a size estimate's dry run, DiskGameSizes.h)
    class DrySounds
    {
    public:
        using Sink = std::function<void(const SoundSource&, const std::filesystem::path&)>;
        explicit DrySounds(Sink Run);
        ~DrySounds();
        DrySounds(const DrySounds&) = delete;
        DrySounds& operator=(const DrySounds&) = delete;

    private:
        Sink Previous;
    };
    // True while a DrySounds lives on this thread
    bool DrySoundsActive();
    // The SoundSource a live reader's XSound is (its WAV, FLAC or Opus packets)
    SoundSource SourceOf(const XSound& Sound);

    // Sounds written by a WorkerPool: the thread that reads (in bank or disk order) hands each
    // sound over and goes on reading, the pool decodes, encodes and writes it (WriteSound), each
    // under a crash guard. Its format, and skipprevsound, are read once. The callbacks run on the
    // pool's threads, one at a time (under the sink's lock): they may count without a lock of their
    // own. A DrySounds on the calling thread makes every sound run inline (a dry run writes
    // nothing). GH_CONVERT_THREADS sets the pool (0 = inline, WorkerPool::DefaultWorkers).
    class SoundSink
    {
    public:
        // Ok and Why as WriteSound gives them; Crash names an exception (Ok false)
        using WriteDone = std::function<void(bool Ok, const std::string& Why, const std::string& Crash)>;
        // The code ExportSound returns (ExportGameResult, -1 crashed) and Crash
        using ExportDone = std::function<void(int Code, const std::string& Crash)>;

        explicit SoundSink(std::string Format = SoundFormatSetting());
        ~SoundSink();   // Finish
        SoundSink(const SoundSink&) = delete;
        SoundSink& operator=(const SoundSink&) = delete;

        const std::string& Format() const { return Fmt; }

        // WriteSound(S, Path, Format()) on the pool. S's bytes are copied first, unless Keep holds
        // them (S then points into what Keep keeps alive until the sound is written).
        void Write(const SoundSource& S, std::filesystem::path Path, WriteDone Done = nullptr, std::shared_ptr<const void> Keep = nullptr);
        // ExportSound's way (LiveExport::ExportSound): Game reads Sound on this thread (guarded),
        // the file <Dir>/<AssetName><Extension> is written on the pool; skipprevsound keeps a file
        // already there. Game is the one given, never CoDAssets::Game.
        void Export(const ICoDGame* Game, const CoDSound_t& Sound, const std::string& Dir, const std::string& Extension, ExportDone Done);
        // Export, the file written on this thread (after any sound being written to it): its code
        int ExportNow(const ICoDGame* Game, const CoDSound_t& Sound, const std::string& Dir, const std::string& Extension, std::string& Crash);
        // Returns once no sound handed over is being written to Path
        void WaitFor(const std::filesystem::path& Path);
        // F under the lock the callbacks run under: what the reading thread adds to the totals the
        // callbacks also change (a failure list, a counter map)
        void Locked(const std::function<void()>& F);
        // Every sound handed over written (the callbacks run); nothing handed over after
        void Finish();

    private:
        struct State;
        std::unique_ptr<State> St;
        std::string Fmt;
        bool SkipPrevious = false;
        void ExportOn(const ICoDGame* Game, const CoDSound_t& Sound, const std::string& Dir, const std::string& Extension, ExportDone Done, bool Inline);
    };
    // Measures of the sounds written in this process (sounds_opus_remuxed, sounds_resampled ...),
    // for a run's counters
    std::map<std::string, size_t> SoundCounters();
    // one more of Name in SoundCounters (a decoder's measure)
    void CountSound(const char* Name);

    // An ImageSink content key, mixed from what an image's file is made of (where its pixels are,
    // its shape and format, the extension); never 0 (no dedup).
    class ContentKey
    {
    public:
        explicit ContentKey(uint64_t Seed = 0x9E3779B97F4A7C15ull) : H(Seed) {}
        ContentKey& Mix(uint64_t V)
        {
            H = (H ^ V) * 0xFF51AFD7ED558CCDull;
            H ^= H >> 32;
            return *this;
        }
        ContentKey& Mix(const std::string& Bytes)
        {
            for (const char Ch : Bytes) Mix((uint8_t)Ch);
            return *this;
        }
        uint64_t Key() const { return H ? H : 1; }

    private:
        uint64_t H;
    };

    // Where a model's textures go and how the model file names them.
    struct ModelTextures
    {
        std::string ImagesDir;   // where the image files are written
        std::string Relative;    // how the model file refers to that folder (escaped backslashes)
        std::string Extension;   // ImageExtension(ImageFormatSetting()) unless overridden
        // When set, each texture is handed to it (renamed as it says, dropped when it returns
        // false) and written by the caller, all in ImagesDir: the image kind's own writer.
        std::function<bool(XImage_t& Image)> Take;
        // When set, each material read without an image is handed to it first (it may give it the
        // images of the material another zone defines: LiveExport::MaterialFiller)
        std::function<void(XMaterial_t& Material)> Fill;
        // each material's textures named below Relative's <material>/ folder (model_images=material)
        bool PerMaterial = false;
        // the camo the models wear (LiveExport::ExportModel)
        std::shared_ptr<const Materials::ICamo> Camo;
    };
    // The pointer of a texture known by name only: a material another zone defines named it, and
    // this zone holds no image for it (Take hands it on, the zone that defines it writes it).
    constexpr uint64_t ImageElsewhere = 1;

    // The live export code, guarded: the ExportGameResult as an int, or -1 when it crashed, with
    // Crash naming the exception (C++ type, or SEH code and module offset). GH_EXPORT_CRASHDUMP
    // (legacy GH_BO4_CRASHDUMP) = <file> writes a full minidump of the first crash.
    int ExportModel(const CoDModel_t& Model, const std::string& Dir, const ModelTextures& Textures, std::string& Crash);
    // A composite model's parts as one model, Name (LiveExport::ExportCompositeModel; RebindFrom: the
    // parts from this index on are bound in their own space, a character's head and pieces; Tags: the
    // bone each part hangs from)
    int ExportComposite(const std::string& Name, const std::vector<CoDModel_t>& Parts, const std::string& Dir, const ModelTextures& Textures,
                        size_t& PartsRead, std::string& Crash, size_t RebindFrom = SIZE_MAX, const std::vector<std::string>& Tags = {});
    int ExportAnim(const CoDAnim_t& Anim, const std::string& Dir, std::string& Crash);
    int ExportSound(const CoDSound_t& Sound, const std::string& Dir, const std::string& Extension, std::string& Crash);

    // The sound files one zone writes: no sound replaces another of the same name. A second
    // sound under a file name this object already wrote (its path, case ignored) is written as
    // <name>_2, <name>_3... in the order met; when that file holds the same bytes as the name's
    // first one (the same sound met twice) it is removed again.
    class SoundFiles
    {
    public:
        // ExportSound of Sound (its AssetName the file's stem) in Dir, its folders made first;
        // File gets the file that holds the sound
        int Write(const CoDSound_t& Sound, const std::filesystem::path& Dir, const std::string& Extension, std::string& Crash,
                  std::filesystem::path* File = nullptr);
        // The same, Game reading the sound on this thread: the name's first file written by Sink's
        // pool; a second sound under a name taken written here once that first file is (and compared
        // with it). Done(code, Crash, the file holding the sound) under Sink's lock. Renamed and
        // Copies are this thread's.
        void Write(SoundSink& Sink, const ICoDGame* Game, const CoDSound_t& Sound, const std::filesystem::path& Dir, const std::string& Extension,
                   std::function<void(int Code, const std::string& Crash, const std::filesystem::path& File)> Done);
        size_t Renamed = 0;   // sounds written under another name than their own
        size_t Copies = 0;    // sounds dropped as a copy of the name's first file

    private:
        std::set<std::string> Taken;
    };

    // A model as the live reader gives it: its generic form (materials, LODs) and the LOD an
    // export would write (the biggest loaded one) as a mesh.
    struct LiveModel
    {
        LiveModel();
        ~LiveModel();
        std::unique_ptr<XModel_t> Generic;
        std::unique_ptr<WraithModel> Mesh;
        int Lod = -1;
    };
    // The live model reader, guarded like ExportModel: 0 with Out filled, 1 without a loaded LOD,
    // -1 when it crashed (Crash names it).
    int ReadModel(const CoDModel_t& Model, LiveModel& Out, std::string& Crash);

    // Images as PNG (what a glTF file may refer to): each Source (a file the image kind wrote) to
    // its Target through an ImageSink, a PNG source linked, a Target already there kept. Sources
    // seen before in this process are linked to their first copy. The number written or kept.
    size_t PngCopies(const std::vector<std::pair<std::string, std::string>>& SourceTarget, size_t& Failed);

    // Signed DDS (BC4/BC5 SNORM, R8G8(B8A8) SNORM: Ghosts' normals) that Blender cannot read,
    // copied to Target as the UNORM format, remapped to v * 0.5 + 0.5 without decoding: +128 on
    // each block endpoint or texel. Other formats are skipped. The number written or kept.
    size_t UnsignedDdsCopies(const std::vector<std::pair<std::string, std::string>>& SourceTarget, size_t& Failed);

    // DDS larger than MaxSize (either side) copied to Target at most MaxSize, with a full mip chain,
    // in the source's format, on a pool of threads. A source holding a mip at most MaxSize gives it
    // and the mips below as they are (MipsPicked: the game's blocks, nothing decoded); else it is
    // decoded, resized, its mips made and encoded again (BC6H/BC7 on the GPU with DirectCompute when
    // a D3D11 device exists, as texconv does; BC1-5 on the CPU), or with Fast by BlockEncoder (the same
    // formats, BC6H aside). A Target already there is the source
    // (an unsigned copy) and is replaced. With an image cache (ImageCacheDir), a copy is kept there
    // under its source's bytes and taken from there (FromCache). The number written; Seconds, the
    // time spent.
    size_t ResizedDdsCopies(const std::vector<std::pair<std::string, std::string>>& SourceTarget, uint32_t MaxSize,
                            bool Fast, size_t& Failed, double& Seconds, bool& Gpu, size_t* MipsPicked = nullptr, size_t* FromCache = nullptr);

    // RFC4180-ish: a field quoted only when it needs it (comma/quote/newline), quotes doubled.
    std::string CsvField(const std::string& S);
    // A string table as CSV, every game's: Rows lines of Columns cells (Cells row by row, a missing
    // cell empty), each field CsvField's, CRLF, in <DataDir>/stringtables/<the name, '/' made '_'>
    // (.csv added unless it ends so)
    bool WriteStringTable(const std::string& DataDir, const std::string& Name, uint32_t Columns, uint32_t Rows,
                          const std::vector<std::string>& Cells);
    // A game's text as UTF-8: kept when it already is, else read in CodePage (CODOL's GBK, 936), or
    // as Windows-1252 (the older games') when it is 0. Always: read in CodePage even when it reads as
    // UTF-8 (a game whose every text is in CodePage: two GBK characters can make valid UTF-8)
    std::string Utf8(const std::string& S, unsigned CodePage = 0, bool Always = false);
    // The code page the older games (CoD1 to Black Ops) keep a language's text in, by its name in a
    // path or a language setting ("zone/russian/", "localized_polish_"): 1251 Cyrillic, 1250
    // Central European, 0 (Windows-1252) for the others
    unsigned LanguageCodePage(const std::string& PathOrLanguage);
    // A zone's localized strings as one CSV: "key,text" then a row per entry, CRLF, in UTF-8 (a
    // field that is not is read in CodePage, as Utf8 does).
    bool WriteLocalize(const std::string& Path, const std::vector<std::pair<std::string, std::string>>& Rows,
                       unsigned CodePage = 0);

    // A zonekit profile and its compiled tables, loaded once per name for the process (Wolff's
    // cache; GrayWolf's profile roots set in WolffSetup.cpp).
    using LoadedProfile = wolff::ZoneTables::LoadedProfile;
    inline const LoadedProfile* ZoneProfile(const std::string& Name, std::string& Error)
    {
        return wolff::ZoneTables::ZoneProfile(Name, Error);
    }
}
