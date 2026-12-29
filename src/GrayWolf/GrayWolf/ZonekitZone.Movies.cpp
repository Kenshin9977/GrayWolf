#include "stdafx.h"

// The video kind (ExportsMovies): each `movie` asset's film, its pieces read from the install's
// packages one at a time (a campaign film is close to 1 GB), written as the Bink file it was cut
// from and, with video_mp4, as an MP4 beside it. An HDR film (MovieLayout::MayBeHdr, Bink 2 header
// flag 0x4): with video_hdr sdr its SDR encoding when it has one, else its MP4 mapped to SDR; with
// hdr the HDR encoding and an HDR10 MP4.

#include "ZonekitZone.h"

#include "CdnObjects.h"
#include "CoDPackageCache.h"
#include "DiskGameSizes.h"
#include "ExportNaming.h"
#include "ExportWriters.h"
#include "VideoMedia.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>

namespace
{
    namespace fs = std::filesystem;

    // A film read at any offset from its pieces, the last two kept (a Bink file's sound and picture are
    // read close together). Any thread; the packages live as long as it does
    class Pieces
    {
    public:
        Pieces(std::shared_ptr<CoDPackageCache> From, std::vector<uint64_t> Keys, uint64_t Size, uint32_t Piece)
            : Packages(std::move(From)), Keys(std::move(Keys)), Size(Size), Piece(Piece) {}

        size_t Read(uint64_t Offset, uint8_t* Out, size_t N)
        {
            const std::lock_guard<std::mutex> G(Lock);
            size_t Done = 0;
            while (Done < N && Offset + Done < Size)
            {
                const uint64_t At = Offset + Done;
                const Held* H = Get((size_t)(At / Piece));
                if (H == nullptr) break;
                const size_t In = (size_t)(At % Piece), Take = std::min<size_t>(N - Done, H->Size - In);
                std::memcpy(Out + Done, H->Data.get() + In, Take);
                Done += Take;
            }
            return Done;
        }

    private:
        struct Held
        {
            size_t Index = SIZE_MAX;
            std::unique_ptr<uint8_t[]> Data;
            uint32_t Size = 0;
        };
        const Held* Get(size_t Index)
        {
            for (const Held& H : Last)
                if (H.Index == Index) return &H;
            Held& H = Last[Next];
            Next = (Next + 1) % Last.size();
            H = {};
            // a piece of another size than its place in the file says is not the film's
            const uint64_t Want = std::min<uint64_t>(Piece, Size - (uint64_t)Index * Piece);
            H.Data = Packages->ExtractPackageObject(Keys[Index], H.Size);
            if (H.Data == nullptr || H.Size != Want) return nullptr;
            H.Index = Index;
            return &H;
        }

        std::shared_ptr<CoDPackageCache> Packages;
        std::vector<uint64_t> Keys;
        uint64_t Size;
        uint32_t Piece;
        std::array<Held, 2> Last;
        size_t Next = 0;
        std::mutex Lock;
    };

    // ".bk2" or ".bik" by the file's first bytes; empty when they are no Bink header
    std::string BinkExtension(const uint8_t* Head)
    {
        return std::memcmp(Head, "KB2", 3) == 0 ? ".bk2" : std::memcmp(Head, "BIK", 3) == 0 ? ".bik" : "";
    }

    // Src's bytes into File, written under another name until whole; Go gets the bytes done, false stops it
    bool CopyOut(const Video::Source& Src, const fs::path& File, const std::function<bool(uint64_t)>& Go, std::string& Why)
    {
        std::error_code Ec;
        ExportWriters::MakeDirs(File.parent_path());
        ExportWriters::Claim(File);
        fs::path Part = File;
        Part += ".partial";
        uint64_t At = 0;
        {
            std::ofstream Out(Part, std::ios::binary | std::ios::trunc);
            std::vector<uint8_t> Buffer(1 << 21);
            while (Out && At < Src.Size && Go(At))
            {
                const size_t Got = Src.Read(At, Buffer.data(), (size_t)std::min<uint64_t>(Buffer.size(), Src.Size - At));
                if (Got == 0) break;
                Out.write(reinterpret_cast<const char*>(Buffer.data()), (std::streamsize)Got);
                At += Got;
            }
            Out.close();
            if (!Out) Why = "write failed";
            else if (At != Src.Size) Why = std::format("a piece was not read ({} of {} bytes)", At, Src.Size);
        }
        if (Why.empty()) fs::rename(Part, File, Ec);
        if (Ec) Why = "write failed";
        if (!Why.empty()) fs::remove(Part, Ec);
        return Why.empty();
    }
}

namespace
{
    // What an encoding's Bink 2 header says (its first piece, when the packages hold it or the CDN's was
    // fetched before: nothing is downloaded here): flag 0x4 (HDR), its frames
    struct BinkHead { bool Hdr = false; uint32_t Frames = 0; };
    bool HeadOf(const std::shared_ptr<CoDPackageCache>& Held, const MovieFilm& F, BinkHead& Out)
    {
        PackageCacheObject O;
        if (Held == nullptr || F.Keys.empty() || F.Piece == 0 || (!Held->Find(F.Keys[0], O) && !Held->FetchedFromCdn(F.Keys[0]))) return false;
        Pieces First(Held, { F.Keys[0] }, std::min<uint64_t>(F.Size, F.Piece), F.Piece);
        uint8_t H[0x28] = {};
        if (First.Read(0, H, sizeof(H)) != sizeof(H) || std::memcmp(H, "KB2", 3) != 0) return false;
        uint32_t Flags = 0;
        std::memcpy(&Out.Frames, H + 8, 4);
        std::memcpy(&Flags, H + 0x24, 4);
        Out.Hdr = (Flags & 4) != 0;
        return true;
    }

    // An HDR encoding's SDR twin: another encoding of the film whose header lacks flag 0x4 and holds as many
    // frames (Modern Warfare 4: the three DMZ intros' and the front end loop's 1080p beside their 4K; the
    // one-second placeholder beside rex_sh_xsh1_v04_dfx is none), else null
    const MovieFilm* SdrTwin(const std::shared_ptr<CoDPackageCache>& Held, const std::vector<MovieFilm>& Films, const MovieFilm& Hdr, const BinkHead& HdrHead)
    {
        for (const MovieFilm& F : Films)
        {
            BinkHead H;
            if (&F != &Hdr && (F.Whole() || F.Fetchable()) && HeadOf(Held, F, H) && !H.Hdr && H.Frames == HdrHead.Frames) return &F;
        }
        return nullptr;
    }
}

std::vector<MovieFilm> ZonekitZone::MovieFilms(int64_t Pos, std::string& Why) const
{
    std::vector<MovieFilm> Films;
    if (!Movie) return Films;
    const MovieLayout& L = *Movie;
    const auto& Img = Image();
    for (const auto& V : L.Versions)
    {
        const int64_t S = V.Stream < 0 ? Pos : Off(PointerAt(Pos + V.Stream));
        if (S < 0) continue;
        MovieFilm F;
        const uint32_t Count = At<uint32_t>(Img, S + V.Count);
        const int64_t List = Off(PointerAt(S + V.Keys));
        F.Piece = At<uint32_t>(Img, S + V.Piece);
        F.Size = At<uint64_t>(Img, (V.SizeInStream ? S : Pos) + V.Size);
        if (Count == 0 && F.Size == 0) continue;
        // (read as the game's: as many pieces as the size needs)
        if (List < 0 || F.Piece == 0 || F.Size == 0 || (F.Size - 1) / F.Piece + 1 != Count || (uint64_t)List + (uint64_t)Count * L.KeyStride > Img.size())
        {
            Why = std::format("its pieces are not read: {} of {} bytes for {} bytes", Count, F.Piece, F.Size);
            continue;
        }
        for (uint32_t K = 0; K < Count; K++)
        {
            F.Keys.push_back(At<uint64_t>(Img, List + (int64_t)K * L.KeyStride));
            PackageCacheObject O;
            if (Held != nullptr && Held->Find(F.Keys.back(), O)) F.Here++;
            else if (Held != nullptr && Held->OnCdn(F.Keys.back())) F.OnCdn++;
        }
        Films.push_back(std::move(F));
    }
    std::stable_sort(Films.begin(), Films.end(), [](const MovieFilm& A, const MovieFilm& B) { return A.Size > B.Size; });
    return Films;
}

namespace
{
    // The encoding written: the largest the packages hold whole, else the largest only the CDN holds
    // (with what the packages hold of it), else none
    const MovieFilm* Chosen(const std::vector<MovieFilm>& Films)
    {
        for (const MovieFilm& F : Films)
            if (F.Whole()) return &F;
        for (const MovieFilm& F : Films)
            if (F.Fetchable()) return &F;
        return nullptr;
    }
}

void ZonekitZone::WeighMovie(int64_t Pos, DiskGame::Weight& W) const
{
    using DiskGame::FilmPlace;
    std::string Why;
    const auto Films = MovieFilms(Pos, Why);
    const MovieFilm* F = Chosen(Films);
    if (F == nullptr && !Films.empty()) F = &Films.front();
    if (F == nullptr || Held == nullptr) return;
    W.Bytes = F->Size;
    W.A = (uint32_t)(F->Whole() ? FilmPlace::OnDisk : F->Fetchable() ? FilmPlace::OnCdn : FilmPlace::Elsewhere);
    // an HDR film, and whether its other encoding is the same film in SDR (known when its first piece is here)
    if (BinkHead H; Movie->MayBeHdr && HeadOf(Held, *F, H) && H.Hdr)
        W.A |= DiskGame::FilmHdr | (SdrTwin(Held, Films, *F, H) ? DiskGame::FilmSdrTwin : 0u);
}

void ZonekitZone::ExportsMovies(MovieLayout L)
{
    MovieType = L.Type;
    Movie = L;
    Exports(DiskGame::Kind::Video, [this, L = std::move(L)](const DiskGame::Context& C, DiskGame::Totals& T) {
        using DiskGame::Kind;
        auto& Kt = T.Kinds[Kind::Video];
        std::vector<std::pair<int64_t, std::string>> Found;
        std::set<std::string> Seen;
        for (const auto& I : R.Instances)
        {
            if (!OwnerIs(I, L.Type)) continue;
            std::string Name = AssetName(Kind::Video, I.Pos);
            if (Name.empty() || IsReference(Kind::Video, Name, I.Pos) || !C.Wants(Kind::Video, Name) || !Seen.insert(ExportNaming::Lower(Name)).second) continue;
            Found.emplace_back(I.Pos, std::move(Name));
        }
        if (Found.empty()) return;
        const bool Mp4 = DiskGame::VideoMp4.Of(C.Settings) == "on";
        std::string NoMp4;   // video_mp4 asked and FFmpeg missing: said once, the Bink files written
        if (Mp4 && !Video::Available(&NoMp4)) T.Warnings.push_back(ZoneName + ": no MP4 written, " + NoMp4);
        // video_hdr: an HDR film kept HDR (its HDR encoding, an HDR10 MP4), else its SDR encoding when it has one
        const bool KeepHdr = L.MayBeHdr && DiskGame::VideoHdr.Of(C.Settings) == "hdr";
        bool Hdr10 = KeepHdr && Mp4 && NoMp4.empty();
        if (std::string NoHdr10; Hdr10 && !Video::Hdr10Available(&NoHdr10))
        {
            Hdr10 = false;
            T.Warnings.push_back(ZoneName + ": HDR films' MP4 mapped to SDR, " + NoHdr10);
        }
        const fs::path Dir = C.KindDir(Kind::Video);
        for (size_t N = 0; N < Found.size(); N++)
        {
            const auto& [Pos, Name] = Found[N];
            if (!C.Advance(N, Found.size(), Name)) break;
            Kt.Seen++;
            // the film's encodings, the largest first; each with how many of its pieces the packages hold
            std::string Why;
            const std::vector<MovieFilm> Films = MovieFilms(Pos, Why);
            const MovieFilm* Whole = Chosen(Films);
            if (Whole == nullptr)
            {
                if (Films.empty())
                {
                    if (Why.empty()) Counter("videos_without_film")++;   // a name alone
                    else T.Fail(ZoneName, Kind::Video, Name, Why);
                    continue;
                }
                const MovieFilm& F = Films.front();
                Counter("videos_elsewhere")++;
                T.Lacks(ZoneName, Kind::Video, Name,
                        LacksPackages()     ? StreamedNoInstall
                        : F.Here != 0       ? "some of its pieces are in no package of the install"
                        : CdnObjects::Offline() ? "only on the game's CDN: offline (GRAYWOLF_OFFLINE_IMAGES=1)"
                                            : "streamed on demand (the game downloads it): in no package of the install");
                continue;
            }
            // an HDR film's SDR encoding, unless it is kept HDR
            bool Twin = false;
            if (BinkHead H; L.MayBeHdr && !KeepHdr && HeadOf(Held, *Whole, H) && H.Hdr)
                if (const MovieFilm* Sdr = SdrTwin(Held, Films, *Whole, H))
                {
                    Whole = Sdr;
                    Twin = true;
                    Counter("videos_sdr_version")++;
                }
            if (Whole != &Films.front() && !Twin)
            {
                Counter("videos_smaller_version")++;
                T.Warnings.push_back(std::format("{}: video {}: its smaller version written ({} bytes), the packages lack the full one ({} bytes)",
                                                 ZoneName, Name, Whole->Size, Films.front().Size));
            }
            // only on the game's CDN: its pieces downloaded first (kept in GrayWolf's cache), as cdn_images allows
            if (!Whole->Whole())
            {
                std::vector<uint64_t> Remote;
                for (const uint64_t K : Whole->Keys)
                    if (PackageCacheObject O; !Held->Find(K, O) && !Held->FetchedFromCdn(K)) Remote.push_back(K);
                if (!Remote.empty() && !CdnObjects::Allowed())
                {
                    Counter("videos_on_cdn")++;
                    CdnObjects::NoteFilmSkipped(Name);
                    T.Lacks(ZoneName, Kind::Video, Name,
                            CdnObjects::Offline() ? "only on the game's CDN: offline (GRAYWOLF_OFFLINE_IMAGES=1)"
                            : !CdnObjects::DirHindered().empty()
                                                  ? "only on the game's CDN: not downloaded, " + CdnObjects::DirHindered()
                                                  : std::format("only on the game's CDN ({}): not downloaded, cdn_images does not allow it", DiskGame::Sizes::Text(Whole->Size)));
                    continue;
                }
                if (!Remote.empty())
                {
                    const uint64_t PieceMb = Whole->Piece >> 20;
                    Held->Prefetch(Remote, [&](size_t Done, size_t Of) {
                        return C.Working("downloading " + Name, (size_t)(Done * PieceMb), (size_t)(Of * PieceMb));
                    });
                    C.Working("");
                    if (C.Cancelled()) break;
                    const size_t Got = (size_t)std::count_if(Remote.begin(), Remote.end(), [&](uint64_t K) { return Held->FetchedFromCdn(K); });
                    if (Got != Remote.size())
                    {
                        T.Fail(ZoneName, Kind::Video, Name, std::format("only on the game's CDN: {} of its {} pieces not downloaded{}", Remote.size() - Got, Remote.size(),
                                                                      CdnObjects::DirHindered().empty() ? "" : ", " + CdnObjects::DirHindered()));
                        continue;
                    }
                    Counter("videos_downloaded")++;
                    Counter("video_bytes_downloaded") += (size_t)Whole->Size;
                }
            }
            Video::Source Src;
            Src.Name = Name;
            Src.Size = Whole->Size;
            const auto Reader = std::make_shared<Pieces>(Held, Whole->Keys, Whole->Size, Whole->Piece);
            Src.Read = [Reader](uint64_t Offset, uint8_t* Out, size_t Size) { return Reader->Read(Offset, Out, Size); };
            uint8_t Head[8] = {};
            if (Src.Read(0, Head, sizeof(Head)) != sizeof(Head))
            {
                T.Fail(ZoneName, Kind::Video, Name, "its first piece was not read");
                continue;
            }
            const std::string Ext = BinkExtension(Head);
            uint32_t Says = 0;
            std::memcpy(&Says, Head + 4, 4);
            if (Ext.empty())
            {
                Counter("videos_encrypted")++;
                T.Fail(ZoneName, Kind::Video, Name, "its pieces are no Bink file (encrypted)");
                continue;
            }
            if ((uint64_t)Says + 8 != Whole->Size)
            {
                T.Fail(ZoneName, Kind::Video, Name, std::format("its Bink header says {} bytes, its pieces hold {}", (uint64_t)Says + 8, Whole->Size));
                continue;
            }
            const fs::path File = Dir / (ExportNaming::SafeFileName(Name) + Ext);
            // the same film in another zone of the run, or an earlier run's
            std::error_code Ec;
            if (ExportWriters::HasFile(File) && fs::file_size(File, Ec) == Whole->Size) Kt.Known++;
            else
            {
                std::string Failed;
                if (!CopyOut(Src, File, [&](uint64_t Done) { return C.Working("writing " + Name, (size_t)(Done >> 20), (size_t)(Src.Size >> 20)); }, Failed))
                {
                    C.Working("");
                    if (C.Cancelled()) break;
                    T.Fail(ZoneName, Kind::Video, Name, Failed);
                    continue;
                }
                C.Working("");
                Kt.Written++;
                Counter("video_bytes") += (size_t)Src.Size;
            }
            if (!Mp4 || !NoMp4.empty()) continue;
            fs::path Out = File;
            Out.replace_extension(".mp4");
            if (ExportWriters::HasFile(Out)) continue;
            ExportWriters::Claim(Out);
            Video::TranscodeResult Got;
            std::string Error;
            Video::Mp4Options Mo;
            Mo.Hdr10 = Hdr10;
            const bool Ok = Video::TranscodeMp4(Src, Video::Utf8(Out), -1, Got, Error, [&](double Done) {
                return C.Working("MP4 of " + Name, (size_t)(Done * 100), 100);
            }, Mo);
            C.Working("");
            if (Ok)
            {
                Counter("videos_mp4")++;
                if (Got.Hdr10) { Counter("videos_mp4_hdr10")++; Counter("videos_mp4_hdr10_" + Got.VideoEncoder)++; }
                continue;
            }
            fs::remove(Out, Ec);
            if (C.Cancelled()) break;
            T.Fail(ZoneName, Kind::Video, Name, "MP4: " + Error);
        }
        C.Advance(Found.size(), Found.size());
    });
}
