#include "stdafx.h"

#include "KeptFiles.h"
#include "SettingsManager.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    constexpr uint64_t Day = 24ull * 3600 * 10'000'000;   // a FILETIME's unit: 100 ns
    constexpr uint64_t Unused = 30 * Day;                 // a file not used for this long goes
    // over a folder's limits the least recently used go first, never one of the last two days: Used
    // marks a file once a day, a run may be reading it
    constexpr uint64_t Recent = 2 * Day;
    constexpr size_t MostFiles = 100'000;

    // The folders swept (%TEMP%/<Name>, what is under it included) and the extensions of the files that
    // are theirs. Only folders whose readers call Used. Not greyhound_index nor greyhound_packages: a
    // file per install, long to make again.
    struct Folder
    {
        const wchar_t* Name;
        std::vector<std::wstring> Extensions;
        uint64_t MostGb;
    };
    const std::vector<Folder>& Folders()
    {
        static const std::vector<Folder>& All = *new std::vector<Folder>{   // (never destroyed: the sweep may outlive main)
            { L"greyhound_resume", { L".gwr", L".gwh", L".tmp" }, 6 },
            { L"greyhound_names", { L".gwn", L".tmp" }, 3 },
            { L"greyhound_material_books", { L".tsv", L".tmp" }, 3 },
            { L"greyhound_anim_owner_facts", { L".json", L".tmp" }, 3 },
            { L"greyhound_bo4ff", { L".ff", L".fd" }, 20 },
            { L"greyhound_t9ff", { L".ff", L".fd" }, 20 },
            { L"greyhound_mw2cr", { L".ff", L".fd" }, 20 },
            { L"greyhound_iw8ff", { L".ff", L".fp" }, 20 },
            { L"greyhound_s4", { L".ff", L".fp" }, 20 },
            { L"greyhound_vgsab", { L".sabl", L".tmp" }, 10 },
            { L"greyhound_sab", { L".wraithdec", L".tmp" }, 10 },
        };
        return All;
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

    // An extracted zone's update patch goes after the zone: a zone left without it would be read unpatched
    bool Goes(const std::wstring& File, uint64_t Oldest)
    {
        const fs::path P(File);
        if (P.extension() == L".fd" || P.extension() == L".fp")
            if (GetFileAttributesW(fs::path(P).replace_extension(L".ff").c_str()) != INVALID_FILE_ATTRIBUTES) return false;
        return Delete(File, Oldest);
    }

    struct Listed
    {
        std::wstring File;
        uint64_t Age;
        uint64_t Size;
    };
    struct Count
    {
        size_t Seen = 0, Old = 0, Over = 0;
        uint64_t Freed = 0;
    };

    // The files of Dir that are the cache's own: those unused for long deleted, the others listed
    void List(const std::wstring& Dir, const Folder& Of, std::vector<Listed>& Left, Count& N)
    {
        WIN32_FIND_DATAW D;
        const HANDLE Find = FindFirstFileExW((Dir + L"\\*").c_str(), FindExInfoBasic, &D, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (Find == INVALID_HANDLE_VALUE) return;
        std::vector<std::wstring> Under;
        do
        {
            const std::wstring Name = D.cFileName;
            if (Name == L"." || Name == L".." || (D.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            std::wstring Path = Dir + L"\\" + Name;
            if (D.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                Under.push_back(std::move(Path));
                continue;
            }
            if (std::none_of(Of.Extensions.begin(), Of.Extensions.end(), [&](const std::wstring& E) { return Name.ends_with(E); })) continue;
            N.Seen++;
            const uint64_t Size = (uint64_t)D.nFileSizeHigh << 32 | D.nFileSizeLow;
            const uint64_t Since = Age(D.ftLastAccessTime, D.ftLastWriteTime);
            if (Since < Unused) Left.push_back({ std::move(Path), Since, Size });
            else if (Goes(Path, Unused)) N.Old++, N.Freed += Size;
        } while (FindNextFileW(Find, &D));
        FindClose(Find);
        for (const auto& U : Under) List(U, Of, Left, N);
    }

    void SweepFolder(const fs::path& Temp, const Folder& Of, Count& N)
    {
        std::vector<Listed> Left;
        List((Temp / Of.Name).wstring(), Of, Left, N);
        std::sort(Left.begin(), Left.end(), [](const Listed& A, const Listed& B) { return A.Age < B.Age; });
        size_t Files = 0;
        uint64_t Bytes = 0;
        for (const Listed& F : Left)
        {
            Files++, Bytes += F.Size;
            if ((Files > MostFiles || Bytes > Of.MostGb << 30) && F.Age >= Recent && Goes(F.File, Recent)) N.Over++, N.Freed += F.Size;
        }
    }

    // the setting temp_cleanup ("Clean up old temporary files")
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
        std::string Told;
        for (const Folder& Of : Folders())
        {
            if (!Wanted()) return;   // turned off meanwhile: the next sweep goes on
            Count N;
            SweepFolder(Temp, Of, N);
            if (N.Seen == 0) continue;
            Told += fs::path(Of.Name).string() + ": " + std::to_string(N.Seen) + " files, " + std::to_string(N.Old) + " unused and " + std::to_string(N.Over) +
                    " over the limit deleted, " + std::to_string(N.Freed >> 20) + " MB\r\n";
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
        WIN32_FILE_ATTRIBUTE_DATA A;
        if (!GetFileAttributesExW(File.c_str(), GetFileExInfoStandard, &A) || Age(A.ftLastAccessTime, A.ftLastWriteTime) < Day) return;
        const Handle F(CreateFileW(File.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr));
        FILETIME T;
        GetSystemTimeAsFileTime(&T);
        if (F) SetFileTime(F.H, nullptr, &T, nullptr);
    }
}