#include "stdafx.h"

#include "VideoLibrary.h"
#include "CascFileSystem.h"

#include <miniz/miniz.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <mutex>

namespace Video
{
    namespace fs = std::filesystem;

    struct Library::Impl
    {
        std::string Install;
        std::unique_ptr<CascFileSystem> Casc;
        std::mutex CascLock;   // CascLib handles are not shared across threads
    };

    namespace
    {
        std::string Lower(std::string S)
        {
            for (auto& C : S) C = (char)tolower((unsigned char)C);
            return S;
        }

        // A CASC file read through its own handle (opened on first read, closed with the last copy).
        struct CascReader
        {
            std::shared_ptr<Library::Impl> Lib;
            std::string Name;
            HANDLE H = nullptr;
            ~CascReader() { if (H) { std::lock_guard Lk(Lib->CascLock); Lib->Casc->CloseFile(H); } }
            size_t Read(uint64_t Offset, uint8_t* Buffer, size_t Size)
            {
                std::lock_guard Lk(Lib->CascLock);
                if (!H) H = Lib->Casc->OpenFile(Name, "r");
                if (!H) return 0;
                Lib->Casc->Seek(H, (size_t)Offset, FILE_BEGIN);
                return Lib->Casc->Read(H, Buffer, 0, Size);
            }
        };

        // A zip entry inflated whole on first read (CoD 1/2's films: 6 to 120 MB).
        struct ZipReader
        {
            std::string Archive, Entry;
            std::once_flag Once;
            std::vector<uint8_t> Bytes;
            size_t Read(uint64_t Offset, uint8_t* Buffer, size_t Size)
            {
                std::call_once(Once, [this] {
                    mz_zip_archive Zip{};
                    if (!mz_zip_reader_init_file(&Zip, Archive.c_str(), 0)) return;
                    size_t N = 0;
                    if (void* P = mz_zip_reader_extract_file_to_heap(&Zip, Entry.c_str(), &N, 0))
                    {
                        Bytes.assign((uint8_t*)P, (uint8_t*)P + N);
                        mz_free(P);
                    }
                    mz_zip_reader_end(&Zip);
                });
                if (Offset >= Bytes.size()) return 0;
                const size_t N = (size_t)std::min<uint64_t>(Size, Bytes.size() - Offset);
                std::memcpy(Buffer, Bytes.data() + Offset, N);
                return N;
            }
        };
    }

    Library::Library() = default;
    Library::~Library() = default;

    bool Library::HasCasc() const { return P && P->Casc; }

    bool Library::Open(const std::string& Install, std::string& Error)
    {
        List.clear();
        P = std::make_shared<Impl>();
        P->Install = Install;
        std::error_code Ec;
        const fs::path Root = Video::PathOf(Install);
        if (!fs::is_directory(Root, Ec)) { Error = "not a folder: " + Install; return false; }

        const bool IsCasc = fs::is_regular_file(Root / ".build.info", Ec);
        // loose files: the install folder walked (its CASC data folder and caches left out)
        for (auto It = fs::recursive_directory_iterator(Root, fs::directory_options::skip_permission_denied, Ec);
             !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
        {
            const fs::path& Path = It->path();
            if (It->is_directory(Ec))
            {
                const std::string Dir = Lower(Video::Utf8(Path.filename()));
                if (It.depth() >= 3 || (IsCasc && Dir == "data") || Dir == "xpak_cache" || Dir == "telescopecache" || Dir == "shadercache")
                    It.disable_recursion_pending();
                continue;
            }
            const std::string Ext = Lower(Video::Utf8(Path.extension()));
            if (IsVideoExtension(Ext))
            {
                Entry E;
                E.From = Entry::Where::Loose;
                E.Path = Video::Utf8(Path);
                E.Name = Video::Utf8(fs::relative(Path, Root, Ec));
                E.Size = (uint64_t)It->file_size(Ec);
                List.push_back(std::move(E));
            }
            else if ((Ext == ".pk3" || Ext == ".iwd") && It.depth() <= 1)
            {
                mz_zip_archive Zip{};
                if (!mz_zip_reader_init_file(&Zip, Video::Utf8(Path).c_str(), 0)) continue;
                const mz_uint N = mz_zip_reader_get_num_files(&Zip);
                for (mz_uint I = 0; I < N; I++)
                {
                    mz_zip_archive_file_stat St;
                    if (!mz_zip_reader_file_stat(&Zip, I, &St) || St.m_is_directory) continue;
                    const std::string Inner = St.m_filename;
                    if (!IsVideoExtension(Lower(Video::Utf8(Video::PathOf(Inner).extension())))) continue;
                    Entry E;
                    E.From = Entry::Where::Zip;
                    E.Path = Video::Utf8(Path);
                    E.Inner = Inner;
                    E.Name = Video::Utf8(Path.filename()) + "/" + Inner;
                    E.Size = St.m_uncomp_size;
                    List.push_back(std::move(E));
                }
                mz_zip_reader_end(&Zip);
            }
        }
        if (IsCasc)
        {
            P->Casc = std::make_unique<CascFileSystem>(Video::Utf8(Root));
            if (!P->Casc->IsValid()) P->Casc.reset();
            else
                P->Casc->EnumerateFiles("*", [this](const std::string& Name, size_t Size) {
                    if (!IsVideoExtension(Lower(Video::Utf8(Video::PathOf(Name).extension())))) return;
                    Entry E;
                    E.From = Entry::Where::Casc;
                    E.Name = Name;
                    E.Size = Size;
                    List.push_back(std::move(E));
                });
        }
        std::sort(List.begin(), List.end(), [](const Entry& A, const Entry& B) { return Lower(A.Name) < Lower(B.Name); });
        return true;
    }

    std::string Library::DisplayPath(const Entry& E) const
    {
        if (E.From == Entry::Where::Loose) return E.Path;
        std::string S = E.From == Entry::Where::Zip ? E.Path + "\\" + E.Inner : (P ? P->Install : std::string()) + "\\" + E.Name;
        std::replace(S.begin(), S.end(), '/', '\\');
        return S;
    }

    Source Library::SourceOf(const Entry& E) const
    {
        if (E.From == Entry::Where::Loose) return Source::File(E.Path);
        Source S;
        S.Name = Video::Utf8(Video::PathOf(E.From == Entry::Where::Zip ? E.Inner : E.Name).filename());
        S.Size = E.Size;
        if (E.From == Entry::Where::Casc && P && P->Casc)
        {
            auto R = std::make_shared<CascReader>();
            R->Lib = P;
            R->Name = E.Name;
            S.Read = [R](uint64_t Offset, uint8_t* Buffer, size_t Size) { return R->Read(Offset, Buffer, Size); };
        }
        else if (E.From == Entry::Where::Zip)
        {
            auto R = std::make_shared<ZipReader>();
            R->Archive = E.Path;
            R->Entry = E.Inner;
            S.Read = [R](uint64_t Offset, uint8_t* Buffer, size_t Size) { return R->Read(Offset, Buffer, Size); };
        }
        return S;
    }

    Library::Saved Library::Save(const Entry& E, const fs::path& Root, const SaveOptions& O) const
    {
        Saved R;
        std::string Rel = E.From == Entry::Where::Zip ? E.Inner : E.Name;
        for (auto& C : Rel) if (C == '\\') C = '/';
        const fs::path To = Root / Video::PathOf(Rel);
        std::error_code Ec;
        fs::create_directories(To.parent_path(), Ec);
        const Source Src = SourceOf(E);
        std::string Error;
        if (!Video::SaveAs(Src, Video::Utf8(To), Error)) { R.Error = "copy: " + Error; return R; }
        R.Out = Video::Utf8(To);
        if (!O.Mp4 || Lower(Video::Utf8(To.extension())) == ".mp4") return R;
        fs::path Mp4 = To;
        Mp4.replace_extension(".mp4");
        Info I;
        int Track = -1;
        if (Video::Probe(Src, I, Error) && !I.AudioStreams.empty())
            Track = I.AudioStreams[std::min<size_t>((size_t)std::max(0, O.AudioTrack), I.AudioStreams.size() - 1)];
        if (Video::TranscodeMp4(Src, Video::Utf8(Mp4), Track, R.Encoded, Error, {}, O.With)) R.Mp4 = Video::Utf8(Mp4);
        else { R.Error = "mp4: " + Error; fs::remove(Mp4, Ec); }
        return R;
    }
}
