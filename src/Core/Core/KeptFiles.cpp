#include "stdafx.h"

#include "KeptFiles.h"
#include "SettingsManager.h"

#include <Windows.h>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    constexpr uint64_t Hour = 3600ull * 10'000'000;   // a FILETIME's unit: 100 ns
    constexpr uint64_t Day = 24 * Hour;
    // used that recently: another GrayWolf at work may be about to read it (Used marks a file once an hour)
    constexpr uint64_t Recent = Day;

    // The folders of the temporary one that are GrayWolf's (<Temp>/<Name>, what is under it included) and the
    // extensions of the files it makes in them: nothing else is counted nor deleted.
    struct Folder
    {
        const wchar_t* Name;
        std::vector<std::wstring> Extensions;
    };
    // Those the age is known of: their readers call Used. Swept once a day.
    const std::vector<Folder>& Aged()
    {
        static const std::vector<Folder>& All = *new std::vector<Folder>{   // (never destroyed: the sweep may outlive main)
            { L"greyhound_resume", { L".gwr", L".gwh", L".tmp" } },
            { L"greyhound_names", { L".gwn", L".tmp" } },
            { L"greyhound_material_books", { L".tsv", L".tmp" } },
            { L"greyhound_anim_owner_facts", { L".json", L".tmp" } },
            { L"greyhound_bo4ff", { L".ff", L".fd" } },
            { L"greyhound_t9ff", { L".ff", L".fd" } },
            { L"greyhound_mw2cr", { L".ff", L".fd" } },
            { L"greyhound_iw8ff", { L".ff", L".fp" } },
            { L"greyhound_s4", { L".ff", L".fp" } },
            { L"greyhound_vgsab", { L".sabl", L".tmp" } },
            { L"greyhound_sab", { L".wraithdec", L".tmp" } },
        };
        return All;
    }
    // The others, deleted only when asked: material books, thumbnails, previews, what a measure or a tool left
    const std::vector<Folder>& Ageless()
    {
        static const std::vector<std::wstring> Books = { L".gwb", L".tsv", L".book", L".book2", L".meshes", L".tmp" };
        static const std::vector<std::wstring> Exports = { L".cast", L".semodel", L".seanim", L".ma", L".mel", L".obj", L".mtl", L".smd", L".fbx", L".glb", L".bin", L".dds", L".png", L".tga",
                                                           L".tiff", L".wav", L".flac", L".opus", L".ogg", L".mp3", L".bik", L".bk2", L".webm", L".mp4", L".json", L".csv", L".tsv", L".txt", L".log",
                                                           L".efx", L".tmp" };
        static const std::vector<Folder>& All = *new std::vector<Folder>{
            { L"greyhound_books", Books },
            { L"greyhound_mwr", Books },
            { L"greyhound_iw7", Books },
            { L"greyhound_aw", Books },
            { L"greyhound_ww2", Books },
            { L"greyhound_mw2cr", Books },
            { L"greyhound_iw8ff", Books },
            { L"greyhound_s4", Books },
            { L"greyhound_bo4ff", Books },
            { L"greyhound_t9ff", Books },
            { L"greyhound_bo4mat", Books },
            { L"greyhound_t9mat", Books },
            { L"graywolf_thumbs", { L".png" } },
            { L"graywolf_preview", Exports },
            { L"greyhound_rigs", Exports },
            { L"greyhound_sizes", Exports },
            { L"greyhound_bo3_movie_decrypt", { L".gsc", L".gscc", L".csc", L".cscc", L".gsh", L".gshc", L".gdb", L".dec", L".csv", L".txt", L".log" } },
        };
        return All;
    }
    // The game indexes, a few files per install: <game>_<16 hex digits>.<...>, what the packages hold, <16 hex digits>.<...>
    constexpr const wchar_t* IndexFolder = L"greyhound_index";
    constexpr const wchar_t* PackageFolder = L"greyhound_packages";
    const std::vector<std::wstring>& IndexExtensions()
    {
        static const std::vector<std::wstring>& All = *new std::vector<std::wstring>{
            L".gwi", L".idx", L".install", L".names", L".sizes", L".cipher", L".camos", L".labels", L".packed", L".animowners", L".sndnames", L".sndnames-zones",
            L".side", L".side.fx", L".side.snd", L".partial", L".tmp", L".lock" };
        return All;
    }
    bool EndsWithAny(const std::wstring& Name, const std::vector<std::wstring>& Extensions)
    {
        return std::any_of(Extensions.begin(), Extensions.end(), [&](const std::wstring& E) { return Name.ends_with(E); });
    }
    bool IsHash(std::wstring_view S)
    {
        return S.size() == 16 && std::all_of(S.begin(), S.end(), [](wchar_t C) { return (C >= L'0' && C <= L'9') || (C >= L'a' && C <= L'f') || (C >= L'A' && C <= L'F'); });
    }
    // "bo2_0123456789abcdef" of an index's file, empty for another's
    std::wstring IndexOf(const std::wstring& Name)
    {
        const size_t Dot = Name.find(L'.'), Line = Dot == std::wstring::npos ? Dot : Name.rfind(L'_', Dot);
        if (Line == std::wstring::npos || Line == 0 || !IsHash(std::wstring_view(Name).substr(Line + 1, Dot - Line - 1))) return {};
        const bool Owners = Name.compare(Dot, 8, L".owners-") == 0 && Name.ends_with(L".json");
        return Owners || EndsWithAny(Name, IndexExtensions()) ? Name.substr(0, Dot) : std::wstring();
    }

    uint64_t Ticks(const FILETIME& T) { return (uint64_t)T.dwHighDateTime << 32 | T.dwLowDateTime; }
    uint64_t Now()
    {
        FILETIME T;
        GetSystemTimeAsFileTime(&T);
        return Ticks(T);
    }
    // how long ago a file was last read or written (0 for a time to come)
    uint64_t Age(const FILETIME& Accessed, const FILETIME& Written)
    {
        const uint64_t At = std::max(Ticks(Accessed), Ticks(Written)), T = Now();
        return T > At ? T - At : 0;
    }

    struct Handle
    {
        HANDLE H;
        explicit Handle(HANDLE H) : H(H) {}
        ~Handle()
        {
            if (*this) CloseHandle(H);
        }
        Handle(const Handle&) = delete;
        Handle& operator=(const Handle&) = delete;
        explicit operator bool() const { return H != INVALID_HANDLE_VALUE; }
    };

    // Deleted when it is still that old (another process may have used it since it was listed) and no
    // one has it open: one opened without sharing its deletion does not open here, one mapped
    // (MappedFile) refuses the deletion.
    bool Delete(const std::wstring& File, uint64_t Oldest)
    {
        const Handle F(CreateFileW(File.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        BY_HANDLE_FILE_INFORMATION I;
        if (!F || !GetFileInformationByHandle(F.H, &I) || Age(I.ftLastAccessTime, I.ftLastWriteTime) < Oldest) return false;
        FILE_DISPOSITION_INFO Gone{ TRUE };
        const bool Done = SetFileInformationByHandle(F.H, FileDispositionInfo, &Gone, sizeof(Gone)) != 0;
        // the disk let go between two batches: hundreds of thousands of files may go the first time
        static thread_local unsigned Count = 0;
        if (Done && ++Count % 64 == 0) Sleep(10);
        return Done;
    }

    bool IsPatch(const fs::path& P) { return P.extension() == L".fd" || P.extension() == L".fp"; }

    // An extracted zone's update patch goes after the zone: a zone left without it would be read unpatched
    bool Goes(const std::wstring& File, uint64_t Oldest)
    {
        const fs::path P(File);
        if (IsPatch(P))
            if (GetFileAttributesW(fs::path(P).replace_extension(L".ff").c_str()) != INVALID_FILE_ATTRIBUTES) return false;
        return Delete(File, Oldest);
    }

    struct Listed
    {
        std::wstring File;
        uint64_t Age;
        uint64_t Size;
    };

    // The files of Dir and under it Is says yes to (its name): no link followed, Dir itself included
    template <class F>
    void List(const std::wstring& Dir, bool Under, const F& Is, std::vector<Listed>& Out)
    {
        const DWORD Self = GetFileAttributesW(Dir.c_str());
        if (Self == INVALID_FILE_ATTRIBUTES || (Self & FILE_ATTRIBUTE_REPARSE_POINT)) return;
        WIN32_FIND_DATAW D;
        const HANDLE Find = FindFirstFileExW((Dir + L"\\*").c_str(), FindExInfoBasic, &D, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (Find == INVALID_HANDLE_VALUE) return;
        std::vector<std::wstring> Folders;
        do
        {
            const std::wstring Name = D.cFileName;
            if (Name == L"." || Name == L".." || (D.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            if (D.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (Under) Folders.push_back(Dir + L"\\" + Name);
            }
            else if (Is(Name))
                Out.push_back({ Dir + L"\\" + Name, Age(D.ftLastAccessTime, D.ftLastWriteTime), (uint64_t)D.nFileSizeHigh << 32 | D.nFileSizeLow });
        } while (FindNextFileW(Find, &D));
        FindClose(Find);
        for (const auto& U : Folders) List(U, Under, Is, Out);
    }

    // A folder's own files. An extracted zone and its patch are as old as the younger of the two.
    std::vector<Listed> FilesOf(const fs::path& Temp, const Folder& Of)
    {
        std::vector<Listed> Out;
        List((Temp / Of.Name).wstring(), true, [&](const std::wstring& Name) { return EndsWithAny(Name, Of.Extensions); }, Out);
        std::map<std::wstring, size_t> Zones;
        for (size_t F = 0; F < Out.size(); F++)
            if (Out[F].File.ends_with(L".ff")) Zones.emplace(Out[F].File, F);
        for (Listed& F : Out)
            if (IsPatch(F.File))
                if (const auto Z = Zones.find(fs::path(F.File).replace_extension(L".ff").wstring()); Z != Zones.end())
                    F.Age = Out[Z->second].Age = std::min(F.Age, Out[Z->second].Age);
        // the zones before their patches (Goes)
        std::stable_partition(Out.begin(), Out.end(), [](const Listed& F) { return !IsPatch(F.File); });
        return Out;
    }

    // What an install's index files are, by install
    std::map<std::wstring, std::vector<Listed>> Indexes(const fs::path& Temp)
    {
        std::vector<Listed> Files;
        List((Temp / IndexFolder).wstring(), false, [](const std::wstring& Name) { return !IndexOf(Name).empty(); }, Files);
        std::map<std::wstring, std::vector<Listed>> Out;
        for (Listed& F : Files) Out[IndexOf(fs::path(F.File).filename().wstring())].push_back(std::move(F));
        return Out;
    }
    std::vector<Listed> PackageLists(const fs::path& Temp)
    {
        std::vector<Listed> Out;
        List((Temp / PackageFolder).wstring(), false, [](const std::wstring& Name) {
            return IsHash(std::wstring_view(Name).substr(0, Name.find(L'.'))) && EndsWithAny(Name, { L".xpk", L".xsk", L".tmp" });
        }, Out);
        return Out;
    }
    // The files beside the folders: a sound being played, what Blender said
    std::vector<Listed> Loose(const fs::path& Temp)
    {
        std::vector<Listed> Out;
        List(Temp.wstring(), false, [](const std::wstring& Name) {
            return (Name.starts_with(L"greyhound_ap_opus_") && Name.ends_with(L".wav")) || (Name.starts_with(L"graywolf_blender_") && Name.ends_with(L".log"));
        }, Out);
        return Out;
    }

    void Add(KeptFiles::Size& To, const Listed& F) { To.Files++, To.Bytes += F.Size; }
    void Delete(const std::vector<Listed>& Files, uint64_t Oldest, KeptFiles::Cleaned& N)
    {
        for (const Listed& F : Files)
            if (Goes(F.File, Oldest)) Add(N.Gone, F);
            else if (GetFileAttributesW(F.File.c_str()) != INVALID_FILE_ATTRIBUTES) Add(N.Stayed, F);
    }

    // An install's index goes whole or stays whole: it stays while a GrayWolf (this one too) reads it (the file is
    // mapped: Windows refuses) or makes it or what is beside it (the locks of wolff::IndexLock, held here meanwhile)
    void DeleteIndex(const std::wstring& Stem, const std::vector<Listed>& Files, KeptFiles::Cleaned& N)
    {
        const auto Stay = [&] { for (const Listed& F : Files) Add(N.Stayed, F); };
        std::vector<std::unique_ptr<Handle>> Locks;
        for (const wchar_t* L : { L".gwi.lock", L".gwi.side.lock", L".gwi.side.fx.lock", L".gwi.side.snd.lock" })
        {
            Locks.push_back(std::make_unique<Handle>(CreateFileW((Stem + L).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)));
            if (!*Locks.back())
            {
                // (those made here, empty and unused, are left: an index makes them again)
                Stay();
                return;
            }
        }
        const auto Index = std::find_if(Files.begin(), Files.end(), [](const Listed& F) { return F.File.ends_with(L".gwi"); });
        if (Index != Files.end() && !Goes(Index->File, 0) && GetFileAttributesW(Index->File.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            Stay();
            return;
        }
        std::vector<Listed> Rest;
        for (const Listed& F : Files)
            if (F.File.ends_with(L".gwi")) Add(N.Gone, F);
            else if (!F.File.ends_with(L".lock")) Rest.push_back(F);
        Delete(Rest, 0, N);
        FILE_DISPOSITION_INFO Gone{ TRUE };
        for (const auto& L : Locks) SetFileInformationByHandle(L->H, FileDispositionInfo, &Gone, sizeof(Gone));
        for (const Listed& F : Files)
            if (F.File.ends_with(L".lock")) Add(N.Gone, F);
    }

    // <Temp>/greyhound_use.lock: held, shared, by every process that used a kept file, until it ends. Taken alone
    // by the one deleting everything: files just extracted for an export elsewhere, not open yet, are not taken from it.
    class InUse
    {
    public:
        void Hold()
        {
            const std::lock_guard<std::mutex> G(Lock);
            if (Mine != INVALID_HANDLE_VALUE) return;
            std::error_code Ec;
            const fs::path Temp = fs::temp_directory_path(Ec);
            if (Ec) return;
            // (while another one deletes: a minute at most)
            for (int Try = 0; Try < 600 && Mine == INVALID_HANDLE_VALUE; Try++)
            {
                Mine = Open(Temp, false);
                if (Mine == INVALID_HANDLE_VALUE && GetLastError() != ERROR_SHARING_VIOLATION) return;
                if (Mine == INVALID_HANDLE_VALUE) Sleep(100);
            }
        }
        // Work done with no other GrayWolf using Temp (true), or with one doing so (false)
        void Alone(const fs::path& Temp, const std::function<void(bool)>& Work)
        {
            const std::lock_guard<std::mutex> G(Lock);
            const bool Had = Mine != INVALID_HANDLE_VALUE;
            if (Had) CloseHandle(Mine);
            Mine = INVALID_HANDLE_VALUE;
            {
                const Handle All(Open(Temp, true));
                Work((bool)All);
            }
            std::error_code Ec;
            if (Had) Mine = Open(fs::temp_directory_path(Ec), false);
        }

    private:
        static HANDLE Open(const fs::path& Temp, bool Alone)
        {
            return CreateFileW((Temp / "greyhound_use.lock").c_str(), GENERIC_READ, Alone ? 0 : FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        std::mutex Lock;
        HANDLE Mine = INVALID_HANDLE_VALUE;
    };
    InUse& Using = *new InUse;   // (never destroyed: held until the process ends)

    // the setting temp_cleanup (Settings > Folders)
    bool Wanted() { return SettingsManager::GetSetting("temp_cleanup", "on") != "off"; }

    // %TEMP%/greyhound_sweep.txt: held by the process sweeping, written once it is done (what it did).
    // A process that ends before leaves it unwritten: the next one goes on.
    void Sweep()
    {
        if (!Wanted()) return;
        // (not THREAD_MODE_BACKGROUND_BEGIN: its reads and deletions, slowed, would hold the folder an export writes in)
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        std::error_code Ec;
        const fs::path Temp = fs::temp_directory_path(Ec);
        if (Ec) return;
        const Handle Done(CreateFileW((Temp / "greyhound_sweep.txt").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        BY_HANDLE_FILE_INFORMATION I;
        if (!Done || !GetFileInformationByHandle(Done.H, &I)) return;
        if (const uint64_t At = Ticks(I.ftLastWriteTime), T = Now(); I.nFileSizeLow != 0 && At <= T && T - At < Day) return;
        const uint64_t Unused = KeptFiles::UnusedDays() * Day;
        std::string Told;
        for (const Folder& Of : Aged())
        {
            if (!Wanted()) return;   // turned off meanwhile: the next sweep goes on
            std::vector<Listed> Files = FilesOf(Temp, Of);
            const size_t Seen = Files.size();
            if (Seen == 0) continue;
            std::erase_if(Files, [&](const Listed& F) { return F.Age < Unused; });
            KeptFiles::Cleaned N;
            Delete(Files, Unused, N);
            Told += fs::path(Of.Name).string() + ": " + std::to_string(Seen) + " files, " + std::to_string(N.Gone.Files) + " unused deleted, " +
                    std::to_string(N.Gone.Bytes >> 20) + " MB\r\n";
        }
        if (Told.empty()) Told = "nothing kept\r\n";
        DWORD Written = 0;
        if (WriteFile(Done.H, Told.data(), (DWORD)Told.size(), &Written, nullptr)) SetEndOfFile(Done.H);
    }
}

namespace KeptFiles
{
    void Used(const fs::path& File)
    {
        static std::once_flag Once;
        std::call_once(Once, [] {
            try
            {
                std::thread([] {
                    try { Sweep(); }
                    catch (...) {}   // (no memory for the list: another day)
                }).detach();
            }
            catch (...) {}
        });
        Using.Hold();
        WIN32_FILE_ATTRIBUTE_DATA A;
        if (!GetFileAttributesExW(File.c_str(), GetFileExInfoStandard, &A) || Age(A.ftLastAccessTime, A.ftLastWriteTime) < Hour) return;
        const Handle F(CreateFileW(File.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr));
        FILETIME T;
        GetSystemTimeAsFileTime(&T);
        if (F) SetFileTime(F.H, nullptr, &T, nullptr);
    }

    unsigned UnusedDays()
    {
        const std::string Set = SettingsManager::GetSetting("temp_cleanup_days", "30");
        const unsigned Days = DaysOf(Set);
        return Days ? Days : 30;
    }

    unsigned DaysOf(const std::string& Text)
    {
        unsigned Days = 0;
        const auto [End, Why] = std::from_chars(Text.data(), Text.data() + Text.size(), Days);
        return Why == std::errc() && End == Text.data() + Text.size() && Days >= 1 && Days <= 3650 ? Days : 0;
    }

    Sizes Count(const fs::path& Temp, unsigned Days)
    {
        Sizes N;
        for (const Folder& Of : Aged())
            for (const Listed& F : FilesOf(Temp, Of)) Add(F.Age >= Days * Day ? N.Unused : N.Others, F);
        for (const Folder& Of : Ageless())
            for (const Listed& F : FilesOf(Temp, Of)) Add(N.Others, F);
        for (const Listed& F : Loose(Temp)) Add(N.Others, F);
        for (const auto& [Stem, Files] : Indexes(Temp))
            for (const Listed& F : Files) Add(N.Indexes, F);
        for (const Listed& F : PackageLists(Temp)) Add(N.Indexes, F);
        return N;
    }

    Cleaned Free(const fs::path& Temp, unsigned Days, const Groups& Which)
    {
        Cleaned N;
        const auto SweepAged = [&](bool Old, uint64_t Oldest) {
            for (const Folder& Of : Aged())
            {
                std::vector<Listed> Files = FilesOf(Temp, Of);
                std::erase_if(Files, [&](const Listed& F) { return (F.Age >= Days * Day) != Old; });
                Delete(Files, Oldest, N);
            }
        };
        if (Which.Unused) SweepAged(true, Days * Day);
        if (Which.Others)
            Using.Alone(Temp, [&](bool Alone) {
                const uint64_t Oldest = Alone ? 0 : Recent;
                SweepAged(false, Oldest);
                for (const Folder& Of : Ageless()) Delete(FilesOf(Temp, Of), Oldest, N);
                Delete(Loose(Temp), Oldest, N);
            });
        if (Which.Indexes)
        {
            for (const auto& [Stem, Files] : Indexes(Temp)) DeleteIndex((Temp / IndexFolder / Stem).wstring(), Files, N);
            Delete(PackageLists(Temp), 0, N);
        }
        return N;
    }

    std::string SelfTest()
    {
        std::error_code Ec;
        const fs::path Root = fs::temp_directory_path(Ec) / ("graywolf_kept_selftest_" + std::to_string(GetCurrentProcessId())), T = Root / "temp", Else = Root / "elsewhere";
        std::string Failed;
        const auto Check = [&](bool Ok, const std::string& What) { if (!Ok) Failed += "FAIL KeptFiles: " + What + "\n"; };
        const auto Put = [&](const fs::path& File, size_t Size, unsigned Days) {
            fs::create_directories(File.parent_path(), Ec);
            std::ofstream(File, std::ios::binary) << std::string(Size, 'x');
            const Handle F(CreateFileW(File.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            const uint64_t At = Now() - Days * Day;
            const FILETIME Time{ (DWORD)At, (DWORD)(At >> 32) };
            SetFileTime(F.H, nullptr, &Time, &Time);
            return File;
        };
        const auto There = [&](const fs::path& P) { return fs::exists(P, Ec); };
        // GrayWolf's: a zone and its patch 40 days old, one whose patch was used since, books, an image previewed, a log
        const fs::path Old = Put(T / "greyhound_s4" / "old.ff", 1000, 40), OldPatch = Put(T / "greyhound_s4" / "old.fp", 1000, 40);
        const fs::path New = Put(T / "greyhound_s4" / "new.ff", 1000, 40), NewPatch = Put(T / "greyhound_s4" / "new.fp", 1000, 3);
        const fs::path JustNow = Put(T / "greyhound_names" / "now.gwn", 1000, 0), Book = Put(T / "greyhound_s4" / "s4_materials" / "a.gwb", 1000, 40);
        const fs::path Seen = Put(T / "graywolf_preview" / "bo2" / "images" / "a.dds", 1000, 3), Said = Put(T / "graywolf_blender_a.log", 1000, 3);
        const auto Index = [&](const std::string& Stem) {
            std::vector<fs::path> Files;
            for (const char* E : { ".gwi", ".gwi.side", ".gwi.lock", ".names", ".install" }) Files.push_back(Put(T / "greyhound_index" / (Stem + E), 100, 60));
            return Files;
        };
        const auto Read = Index("bo2_00000000000000aa"), Made = Index("bo2_00000000000000bb"), NotUsed = Index("bo2_00000000000000cc");
        const fs::path Package = Put(T / "greyhound_packages" / "00000000000000aa.xsk", 100, 60);
        // not GrayWolf's, or not made by it: a user's in its folders, another program's, one behind a link
        const std::vector<fs::path> Others = {
            Put(T / "greyhound_s4" / "notes.doc", 10, 400), Put(T / "graywolf_preview" / "bo2" / "scene.blend", 10, 400), Put(T / "greyhound_index" / "bo2_notes.gwi", 10, 400),
            Put(T / "greyhound_index" / "bo2_00000000000000cc.gwi.bak", 10, 400), Put(T / "greyhound_packages" / "mine.xsk", 10, 400), Put(T / "another program" / "old.gwn", 10, 400),
            Put(T / "greyhound_other" / "old.ff", 10, 400), Put(T / "old.ff", 10, 400), Put(T / "exports" / "a.dds", 10, 400), Put(Else / "old.ff", 10, 400), Put(Else / "a.gwb", 10, 400) };
        const auto Link = [&](const fs::path& At) {
            std::wstring Cmd = L"cmd.exe /c mklink /J \"" + At.wstring() + L"\" \"" + Else.wstring() + L"\"";
            STARTUPINFOW Si{};
            Si.cb = sizeof(Si);
            PROCESS_INFORMATION Pi{};
            if (CreateProcessW(nullptr, Cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &Si, &Pi))
            {
                WaitForSingleObject(Pi.hProcess, 20000);
                CloseHandle(Pi.hThread);
                CloseHandle(Pi.hProcess);
            }
            const DWORD A = GetFileAttributesW(At.c_str());
            Check(A != INVALID_FILE_ATTRIBUTES && (A & FILE_ATTRIBUTE_REPARSE_POINT), "no link made at " + At.string());
        };
        const fs::path Inside = T / "greyhound_s4" / "linked", Whole = T / "greyhound_iw8ff";
        Link(Inside);
        Link(Whole);

        const auto Is = [](const Size& S, size_t Files, uint64_t Bytes) { return S.Files == Files && S.Bytes == Bytes; };
        const auto Told = [](const Size& S) { return std::to_string(S.Files) + " files, " + std::to_string(S.Bytes) + " bytes"; };
        Sizes N = Count(T, 30);
        Check(Is(N.Unused, 2, 2000), "unused for 30 days: " + Told(N.Unused));
        Check(Is(N.Others, 6, 6000), "the others: " + Told(N.Others));
        Check(Is(N.Indexes, 16, 1600), "the indexes: " + Told(N.Indexes));
        N = Count(T, 41);
        Check(Is(N.Unused, 0, 0) && Is(N.Others, 8, 8000), "unused for 41 days: " + Told(N.Unused));

        Cleaned C = Free(T, 30, { true, false, false });
        Check(Is(C.Gone, 2, 2000) && Is(C.Stayed, 0, 0) && !There(Old) && !There(OldPatch) && There(New) && There(NewPatch) && There(Book), "the unused deleted: " + Told(C.Gone));
        {
            // another GrayWolf at work: what was used in the last day stays, and a file open for itself alone
            const Handle Other(CreateFileW((T / "greyhound_use.lock").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            const Handle Open(CreateFileW(Seen.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            C = Free(T, 30, { false, true, false });
            Check(Is(C.Gone, 4, 4000) && Is(C.Stayed, 2, 2000) && There(JustNow) && There(Seen) && !There(New) && !There(NewPatch) && !There(Book) && !There(Said),
                  "the others while another GrayWolf works: " + Told(C.Gone) + " gone, " + Told(C.Stayed) + " stayed");
        }
        C = Free(T, 30, { false, true, false });
        Check(Is(C.Gone, 2, 2000) && !There(JustNow) && !There(Seen), "the others: " + Told(C.Gone));
        {
            // an index read in place, one being made: each stays whole
            const Handle F(CreateFileW(Read[0].c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
            const Handle Map(CreateFileMappingW(F.H, nullptr, PAGE_READONLY, 0, 0, nullptr));
            const void* const View = MapViewOfFile(Map.H, FILE_MAP_READ, 0, 0, 0);
            const Handle Making(CreateFileW(Made[2].c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
            C = Free(T, 30, { false, false, true });
            Check(View != nullptr && Is(C.Gone, 6, 600) && Is(C.Stayed, 10, 1000), "the indexes, two in use: " + Told(C.Gone) + " gone, " + Told(C.Stayed) + " stayed");
            for (const auto& P : Read) Check(There(P), "an index read in place lost " + P.filename().string());
            for (const auto& P : Made) Check(There(P), "an index being made lost " + P.filename().string());
            for (const auto& P : NotUsed) Check(!There(P), "an index not in use kept " + P.filename().string());
            Check(!There(Package), "a package list stayed");
            if (View) UnmapViewOfFile(View);
        }
        Free(T, 30, { true, true, true });
        N = Count(T, 30);
        Check(N.Unused.Files + N.Others.Files + N.Indexes.Files <= 4 && N.Indexes.Bytes == 0, "left: " + Told(N.Indexes));   // (empty locks)
        for (const auto& P : Others) Check(There(P), "not GrayWolf's to delete: " + P.string());
        Check(There(T) && There(Inside) && There(Whole), "the folder or a link deleted");
        for (const char* Text : { "0", "3651", "-1", "1.5", "7d", "", " 7" }) Check(DaysOf(Text) == 0, std::string("a number of days: ") + Text);
        Check(DaysOf("1") == 1 && DaysOf("3650") == 3650, "1 and 3650 days");
        RemoveDirectoryW(Inside.c_str());   // the links alone
        RemoveDirectoryW(Whole.c_str());
        fs::remove_all(Root, Ec);
        return Failed;
    }
}
