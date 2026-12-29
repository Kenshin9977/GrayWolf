#include "stdafx.h"

#include "CdnObjects.h"

#include "ExportNaming.h"
#include "FileSystems.h"
#include "MappedFile.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "WebClient.h"

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>

namespace
{
    constexpr const char* DirSetting = "cdn_dir";
    // the folders cdn_dir named before, still read ('|' between them: no path holds one)
    constexpr const char* EarlierSetting = "cdn_dir_earlier";

    std::filesystem::path DefaultFolder()
    {
        wchar_t* Local = nullptr;
        size_t Length = 0;
        std::filesystem::path Root;
        if (_wdupenv_s(&Local, &Length, L"LOCALAPPDATA") == 0 && Local != nullptr) Root = Local;
        std::free(Local);
        if (Root.empty()) Root = std::filesystem::temp_directory_path();
        return Root / "GrayWolf" / "cdn";
    }

    // A folder as a setting names it (UTF-8): a relative one from the exe's folder, no separator at
    // its end; empty: the default
    std::filesystem::path FolderOf(const std::string& Setting)
    {
        if (Setting.empty()) return DefaultFolder();
        std::filesystem::path P;
        try { P = Strings::ToUnicodeString(Setting); }
        catch (const std::range_error&) { P = Setting; }
        if (P.has_root_name() && !P.has_root_directory()) P = P.root_name() / L"/" / P.relative_path();   // "E:"
        if (P.is_relative()) P = std::filesystem::path(FileSystems::GetApplicationPath()) / P;
        P = P.lexically_normal();
        return P.has_filename() || !P.has_relative_path() ? P : P.parent_path();
    }

    std::filesystem::path Folder() { return FolderOf(SettingsManager::GetSetting(DirSetting, "")); }

    std::string Utf8(const std::filesystem::path& P) { return Strings::ToNormalString(P.wstring()); }

    bool Same(const std::filesystem::path& A, const std::filesystem::path& B)
    {
        return _wcsicmp(A.c_str(), B.c_str()) == 0;
    }

    void AddFolder(std::vector<std::filesystem::path>& To, const std::filesystem::path& P)
    {
        if (std::none_of(To.begin(), To.end(), [&](const auto& Q) { return Same(P, Q); })) To.push_back(P);
    }

    // the folders cdn_dir named before
    std::vector<std::filesystem::path> EarlierFolders()
    {
        std::vector<std::filesystem::path> All;
        const std::string Text = SettingsManager::GetSetting(EarlierSetting, "");
        for (size_t From = 0; From < Text.size();)
        {
            const size_t To = std::min(Text.find('|', From), Text.size());
            if (To > From) AddFolder(All, FolderOf(Text.substr(From, To - From)));
            From = To + 1;
        }
        return All;
    }

    std::string Joined(const std::vector<std::filesystem::path>& Folders)
    {
        std::string Text;
        for (const auto& P : Folders) Text += (Text.empty() ? "" : "|") + Utf8(P);
        return Text;
    }

    // cdn_dir_earlier once Now is chosen: what was downloaded so far stays where it is, and is read there
    std::string EarlierOnceChosen(const std::filesystem::path& Now)
    {
        std::vector<std::filesystem::path> Earlier = EarlierFolders();
        AddFolder(Earlier, Folder());
        std::erase_if(Earlier, [&](const auto& P) { return Same(P, Now) || Same(P, DefaultFolder()); });
        return Joined(Earlier);
    }

    // Where an object may lie: the folder downloads go to first, then those they went to before
    // (only read), the default last
    std::vector<std::filesystem::path> KeptFiles(const std::string& Base, uint64_t Key)
    {
        std::vector<std::filesystem::path> All{ Folder() };
        for (const auto& P : EarlierFolders()) AddFolder(All, P);
        AddFolder(All, DefaultFolder());
        for (auto& P : All) P = P / std::filesystem::path(Base).filename() / (ExportNaming::Hex16(Key) + ".bin");
        return All;
    }

    // Why nothing can be written into Dir (not made yet: into the folder it would be made in), as
    // its drive and rights say, nothing written; empty: it can
    std::string Obstacle(const std::filesystem::path& Dir)
    {
        const auto Why = [](DWORD Error) -> std::string {
            switch (Error)
            {
            case ERROR_ACCESS_DENIED: return "access is denied";
            case ERROR_WRITE_PROTECT: return "it is write-protected";
            case ERROR_NOT_READY: return "the drive is not ready";
            default: return std::format("Windows error {}", Error);
            }
        };
        for (std::filesystem::path At = Dir;; At = At.parent_path())
        {
            const DWORD Attributes = GetFileAttributesW(At.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES)
            {
                const DWORD Error = GetLastError();
                if (Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND) return Why(Error);
                if (!At.has_relative_path() || At == At.parent_path()) return "there is no " + Utf8(At);
                continue;
            }
            if ((Attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) return Utf8(At) + " is a file";
            const HANDLE H = CreateFileW(At.c_str(), FILE_ADD_SUBDIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                         OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
            if (H == INVALID_HANDLE_VALUE) return Why(GetLastError());
            CloseHandle(H);
            return std::string();
        }
    }

    // The folder's state as last looked at: again after 2 s, or 30 s after a write that failed
    struct FolderState
    {
        std::filesystem::path Dir;
        std::string Problem;
        std::chrono::steady_clock::time_point Until;
    };
    std::mutex FolderLock;
    FolderState Looked;
    // the last one a download was not made for (Dir, Problem), and the one the GUI has yet to say
    FolderState Hindered;
    std::string Unsaid;

    std::string ProblemText(const std::filesystem::path& Dir, const std::string& Why)
    {
        return std::format("the downloads folder {} cannot be written ({}): choose another one (Load Game's \"Downloads folder\", the setting "
                           "cdn_dir, or --cdn-dir)", Utf8(Dir), Why);
    }

    // a download was not made or not kept for it (FolderLock held)
    void Hinder(const std::filesystem::path& Dir, const std::string& Problem)
    {
        if (!Same(Hindered.Dir, Dir)) Unsaid = Problem;
        Hindered.Dir = Dir;
        Hindered.Problem = Problem;
    }

    // whether downloads can be kept; when not, noted for the report and the GUI
    bool FolderWritable()
    {
        const std::string Problem = CdnObjects::DirProblem();
        if (Problem.empty()) return true;
        std::lock_guard<std::mutex> Lock(FolderLock);
        Hinder(Folder(), Problem);
        return false;
    }

    std::string HostOf(const std::string& Url)
    {
        size_t From = Url.find("://");
        From = From == std::string::npos ? 0 : From + 3;
        return Url.substr(From, Url.find_first_of(":/", From) - From);
    }

    // the session's answer and the GUI's pending question
    std::mutex ConsentLock;
    std::condition_variable Answered;
    CdnObjects::Decision Session = CdnObjects::Decision::Undecided;
    bool HasAsker = false, Pending = false;
    std::thread::id GuiThread;
    std::string PendingHost;

    std::mutex SkippedLock;
    std::unordered_set<uint64_t> SkippedKeys;
    std::unordered_set<std::string> SkippedFilms;

    // at most two requests per host at once; a host failing three times running is left alone
    // for the session, a URL that failed is not asked again
    constexpr int PerHost = 2, HostGivesUpAfter = 3, Attempts = 4;
    struct HostState
    {
        int Busy = 0, Failures = 0;
        bool GaveUp = false;
        std::condition_variable Free;
    };
    std::mutex HostLock;
    std::map<std::string, std::unique_ptr<HostState>> Hosts;
    std::unordered_set<std::string> FailedUrls;

    // one WinHTTP session for the run, its connections reused
    WebClient& Client()
    {
        static WebClient C;
        return C;
    }
}

CdnObjects::Mode CdnObjects::Setting()
{
    const std::string V = ExportNaming::Lower(SettingsManager::GetSetting("cdn_images", "ask"));
    if (V == "on" || V == "true") return Mode::On;
    if (V == "off" || V == "false") return Mode::Off;
    return Mode::Ask;
}

std::string CdnObjects::BaseInExe(const std::filesystem::path& Exe)
{
    static std::mutex Lock;
    static std::map<std::string, std::string> Found;
    std::lock_guard<std::mutex> Guard(Lock);
    const std::string Key = Exe.string();
    if (const auto It = Found.find(Key); It != Found.end()) return It->second;
    std::string Url;
    MappedFile Map;
    std::error_code Ec;
    if (std::filesystem::is_regular_file(Exe, Ec) && Map.Open(Exe))
    {
        // the shipped exes hold it in clear: "http://cod-assets.cdn.<host>:80/pc/<build>", NUL-ended
        static const std::string Prefix = "http://cod-assets.cdn.";
        const char* Begin = (const char*)Map.data();
        const char* End = Begin + Map.size();
        const char* At = std::search(Begin, End, std::boyer_moore_horspool_searcher(Prefix.begin(), Prefix.end()));
        if (At != End)
        {
            const char* Stop = At;
            while (Stop < End && Stop - At < 128 && *Stop >= 0x21 && *Stop < 0x7f) Stop++;
            Url.assign(At, Stop);
            // (WebClient takes no port in the host: 80 is http's anyway)
            if (const size_t Port = Url.find(":80/"); Port != std::string::npos) Url.erase(Port, 3);
            if (Url.find("/pc/") == std::string::npos) Url.clear();
        }
    }
    Found[Key] = Url;
    return Url;
}

std::string CdnObjects::BaseOf(const std::filesystem::path& Folder)
{
    // (cod23-cod.exe and sp24-cod.exe "pc/iw9_2"; cod24-cod.exe and HQ's cod.exe "pc/iw9_3")
    const std::string Name = Folder.filename().string();
    for (const auto& Exe : { Folder / (Name + "-cod.exe"), Folder.parent_path() / (Name + "-cod.exe"), Folder.parent_path() / "cod.exe", Folder / "cod.exe" })
        if (std::string Url = BaseInExe(Exe); !Url.empty()) return Url;
    // an install whose exe is named after no folder (Steam's Modern Warfare II: cod22-cod.exe at
    // the root, "pc/iw9_2"): any <title>-cod.exe beside the packages
    std::error_code Ec;
    std::string Title = ExportNaming::Lower(Name);
    for (std::filesystem::directory_iterator It(Folder, Ec), End; !Ec && It != End; It.increment(Ec))
        if (const std::string File = ExportNaming::Lower(It->path().filename().string()); File.ends_with("-cod.exe"))
        {
            if (std::string Url = BaseInExe(It->path()); !Url.empty()) return Url;
            // (the Xbox app's exes cannot be read: the title its name gives)
            Title = File.substr(0, File.size() - std::strlen("-cod.exe"));
        }
    // an exe named after its title alone (Vanguard.exe: "pc/s4_1"): any exe beside the packages
    Ec.clear();
    for (std::filesystem::directory_iterator It(Folder, Ec), End; !Ec && It != End; It.increment(Ec))
        if (ExportNaming::Lower(It->path().extension().string()) == ".exe")
            if (std::string Url = BaseInExe(It->path()); !Url.empty()) return Url;
    // Modern Warfare II (cod22, its campaign sp22), MWIII and Black Ops 6's campaign: iw9_2
    const bool Two = Title == "cod22" || Title == "sp22" || Title == "cod23" || Title == "sp24";
    return std::string("http://cod-assets.cdn.callofduty.com/pc/") + (Two ? "iw9_2" : "iw9_3");
}

namespace
{
    // An x64 exe's sections as mapped: RVA <-> file offset
    struct Sections
    {
        struct One
        {
            uint32_t Rva, Size, Raw;
            bool Code;
        };
        std::vector<One> All;
        bool Read(const uint8_t* Data, size_t Size)
        {
            if (Size < 0x400) return false;
            uint32_t Pe;
            std::memcpy(&Pe, Data + 0x3c, 4);
            if ((size_t)Pe + 0x18 > Size || std::memcmp(Data + Pe, "PE\0\0", 4) != 0) return false;
            uint16_t Count, Optional;
            std::memcpy(&Count, Data + Pe + 6, 2);
            std::memcpy(&Optional, Data + Pe + 0x14, 2);
            const size_t First = (size_t)Pe + 0x18 + Optional;
            if (First + (size_t)Count * 40 > Size) return false;
            for (size_t S = 0; S < Count; S++)
            {
                const uint8_t* H = Data + First + S * 40;
                uint32_t VirtualSize, Rva, RawSize, Raw, Flags;
                std::memcpy(&VirtualSize, H + 8, 4);
                std::memcpy(&Rva, H + 12, 4);
                std::memcpy(&RawSize, H + 16, 4);
                std::memcpy(&Raw, H + 20, 4);
                std::memcpy(&Flags, H + 36, 4);
                if ((size_t)Raw + RawSize > Size) RawSize = Raw < Size ? (uint32_t)(Size - Raw) : 0;
                All.push_back({ Rva, std::min(VirtualSize ? VirtualSize : RawSize, RawSize), Raw, (Flags & 0x20000000) != 0 });
            }
            return !All.empty();
        }
        int64_t Offset(uint64_t Rva) const
        {
            for (const auto& S : All)
                if (Rva >= S.Rva && Rva < (uint64_t)S.Rva + S.Size) return (int64_t)(Rva - S.Rva + S.Raw);
            return -1;
        }
        uint64_t Rva(size_t Offset) const
        {
            for (const auto& S : All)
                if (Offset >= S.Raw && Offset < (size_t)S.Raw + S.Size) return Offset - S.Raw + S.Rva;
            return 0;
        }
    };

    // Each code byte run Opcode (then a ModR/M byte with mod 0, rm 5: [rip + disp32]) whose target is
    // Target: the instruction's RVA and its ModR/M byte. Imm: the bytes after the displacement.
    template <typename F>
    void RipRefs(const uint8_t* Data, const Sections& S, std::string_view Opcode, uint64_t Target, size_t Imm, F&& Found)
    {
        for (const auto& Sec : S.All)
        {
            if (!Sec.Code) continue;
            const uint8_t* Begin = Data + Sec.Raw;
            const uint8_t* End = Begin + Sec.Size;
            const std::vector<uint8_t> Pattern(Opcode.begin(), Opcode.end());
            const auto Search = std::boyer_moore_horspool_searcher(Pattern.begin(), Pattern.end());
            for (const uint8_t* At = Begin;;)
            {
                At = std::search(At, End, Search);
                if (At == End || End - At < (std::ptrdiff_t)(Opcode.size() + 5 + Imm)) break;
                const uint8_t ModRm = At[Opcode.size()];
                if ((ModRm & 0xc7) == 0x05)
                {
                    int32_t Disp;
                    std::memcpy(&Disp, At + Opcode.size() + 1, 4);
                    const uint64_t Rva = Sec.Rva + (uint64_t)(At - Begin);
                    if (Rva + Opcode.size() + 5 + Imm + (int64_t)Disp == Target) Found(Rva, ModRm, At);
                }
                At++;
            }
        }
    }
}

std::string CdnObjects::TransientDirInExe(const std::filesystem::path& Exe)
{
    static std::mutex Lock;
    static std::map<std::string, std::string> Found;
    std::lock_guard<std::mutex> Guard(Lock);
    const std::string Key = Exe.string();
    if (const auto It = Found.find(Key); It != Found.end()) return It->second;
    std::string Dir;
    MappedFile Map;
    std::error_code Ec;
    Sections S;
    if (std::filesystem::is_regular_file(Exe, Ec) && Map.Open(Exe) && S.Read(Map.data(), Map.size()))
    {
        // (cod.exe of 2026-12-04: the code building a transient object's URL appends
        // "tr/<the string>/", the string a global its setup prints with "0x%08X%08X%08X%08X" from four
        // dwords it loads from a 16-byte constant: vmovaps xmmN, [rip + constant], then
        // vmovaps [rip + dwords], xmmN)
        static const std::string Text = "0x%08X%08X%08X%08X";
        std::vector<uint8_t> Format(Text.begin(), Text.end());
        Format.push_back(0);
        const auto Search = std::boyer_moore_horspool_searcher(Format.begin(), Format.end());
        const uint8_t* Data = Map.data();
        const uint8_t* End = Data + Map.size();
        std::set<uint64_t> Dwords;
        for (const uint8_t* At = Data; (At = std::search(At, End, Search)) != End; At++)
        {
            const uint64_t FormatRva = S.Rva((size_t)(At - Data));
            if (FormatRva == 0) continue;
            // lea r8, [rip + format]; the four dwords loaded with mov r32, [rip + x] just before it
            RipRefs(Data, S, std::string_view("\x4c\x8d", 2), FormatRva, 0, [&](uint64_t Rva, uint8_t ModRm, const uint8_t* Code) {
                if (((ModRm >> 3) & 7) != 0) return;   // r8
                std::set<uint64_t> Loaded;
                for (int Back = 6; Back <= 0x40; Back++)
                {
                    const uint8_t* I = Code - Back;
                    if (I < Data || I[0] != 0x8b || (I[1] & 0xc7) != 0x05) continue;
                    int32_t Disp;
                    std::memcpy(&Disp, I + 2, 4);
                    Loaded.insert(Rva - Back + 6 + (int64_t)Disp);
                }
                for (const uint64_t T : Loaded)
                    if (Loaded.count(T + 4) && Loaded.count(T + 8) && Loaded.count(T + 12)) Dwords.insert(T);
            });
        }
        for (const uint64_t Target : Dwords)
        {
            if (!Dir.empty()) break;
            // vmovaps / vmovups [rip + dwords], xmmN after vmovaps / vmovups xmmN, [rip + constant]
            for (const char* Store : { "\xc5\xf8\x29", "\xc5\xf8\x11" })
                RipRefs(Data, S, std::string_view(Store, 3), Target, 0, [&](uint64_t, uint8_t ModRm, const uint8_t* Code) {
                    if (!Dir.empty() || Code - Data < 8) return;
                    const uint8_t* Load = Code - 8;
                    if (Load[0] != 0xc5 || Load[1] != 0xf8 || (Load[2] != 0x28 && Load[2] != 0x10) || Load[3] != ModRm) return;
                    int32_t Disp;
                    std::memcpy(&Disp, Load + 4, 4);
                    const int64_t Constant = S.Offset(S.Rva((size_t)(Load - Data)) + 8 + (int64_t)Disp);
                    if (Constant < 0 || (size_t)Constant + 16 > Map.size()) return;
                    uint32_t D[4];
                    std::memcpy(D, Data + Constant, 16);
                    if ((D[0] | D[1] | D[2] | D[3]) == 0) return;
                    Dir = std::format("{:08x}{:08x}{:08x}{:08x}", D[0], D[1], D[2], D[3]);
                });
        }
    }
    Found[Key] = Dir;
    return Dir;
}

std::string CdnObjects::TransientDirOf(const std::filesystem::path& Folder)
{
    const std::string Name = Folder.filename().string();
    for (const auto& Exe : { Folder / (Name + "-cod.exe"), Folder.parent_path() / (Name + "-cod.exe"), Folder.parent_path() / "cod.exe", Folder / "cod.exe" })
        if (std::string Dir = TransientDirInExe(Exe); !Dir.empty()) return Dir;
    return std::string();
}

bool CdnObjects::Offline()
{
    char Value[8] = {};
    return GetEnvironmentVariableA("GRAYWOLF_OFFLINE_IMAGES", Value, sizeof(Value)) > 0 && Value[0] == '1';
}

bool CdnObjects::Decide(Mode M, bool Asker, bool OnGuiThread, Decision S, bool& Ask)
{
    (void)OnGuiThread;
    Ask = false;
    if (M == Mode::On) return true;
    if (M == Mode::Off) return false;
    if (S != Decision::Undecided) return S == Decision::Yes;
    // only the GUI asks: a CLI run, MCP or the regress mean off unless --cdn-images
    Ask = Asker;
    return false;
}

bool CdnObjects::Allowed()
{
    if (Offline()) return false;
    const Mode M = Setting();
    std::unique_lock<std::mutex> Lock(ConsentLock);
    bool Ask = false;
    const bool OnGui = HasAsker && std::this_thread::get_id() == GuiThread;
    bool Yes = Decide(M, HasAsker, OnGui, Session, Ask);
    if (!Yes)
    {
        if (!Ask) return false;
        Pending = true;
        // the GUI's own thread cannot wait for its own dialog: the low mips this time
        if (OnGui) return false;
        Answered.wait(Lock, [] { return Session != Decision::Undecided || !Pending; });
        Yes = Session == Decision::Yes;
    }
    Lock.unlock();
    // nowhere to keep it: not downloaded, never put in another folder unasked
    return Yes && FolderWritable();
}

void CdnObjects::NoteSkipped(uint64_t Key)
{
    std::lock_guard<std::mutex> Lock(SkippedLock);
    SkippedKeys.insert(Key);
}

size_t CdnObjects::Skipped()
{
    std::lock_guard<std::mutex> Lock(SkippedLock);
    return SkippedKeys.size();
}

void CdnObjects::NoteFilmSkipped(const std::string& Name)
{
    std::lock_guard<std::mutex> Lock(SkippedLock);
    SkippedFilms.insert(ExportNaming::Lower(Name));
}

size_t CdnObjects::FilmsSkipped()
{
    std::lock_guard<std::mutex> Lock(SkippedLock);
    return SkippedFilms.size();
}

void CdnObjects::AttachAsker()
{
    std::lock_guard<std::mutex> Lock(ConsentLock);
    HasAsker = true;
    GuiThread = std::this_thread::get_id();
}

bool CdnObjects::Question(std::string& Host)
{
    std::lock_guard<std::mutex> Lock(ConsentLock);
    if (!Pending || Session != Decision::Undecided) return false;
    Host = PendingHost.empty() ? "cod-assets.cdn.callofduty.com" : PendingHost;
    return true;
}

namespace
{
    // the answer for the session, and (Save) as the setting: asked once ever
    void Settle(bool Download, bool Save)
    {
        {
            std::lock_guard<std::mutex> Lock(ConsentLock);
            Session = Download ? CdnObjects::Decision::Yes : CdnObjects::Decision::No;
            Pending = false;
        }
        if (Save) CdnObjects::Remember(Download);
        Answered.notify_all();
    }
}

void CdnObjects::Answer(bool Download)
{
    Settle(Download, true);
}

void CdnObjects::Remember(bool Download)
{
    SettingsManager::SetChosenSetting("cdn_images", Download ? "on" : "off");
}

std::string CdnObjects::Dir()
{
    return Utf8(Folder());
}

bool CdnObjects::DefaultDir()
{
    return Same(Folder(), DefaultFolder());
}

void CdnObjects::ChooseDir(const std::string& Utf8Dir)
{
    const std::filesystem::path Now = FolderOf(Utf8Dir);
    SettingsManager::SetChosenSetting(EarlierSetting, EarlierOnceChosen(Now));
    SettingsManager::SetChosenSetting(DirSetting, Utf8Dir.empty() ? std::string() : Utf8(Now));
}

void CdnObjects::UseDirThisRun(const std::filesystem::path& Dir)
{
    std::error_code Ec;
    const std::filesystem::path Whole = std::filesystem::absolute(Dir, Ec);
    // the saved folder's files are read too
    std::vector<std::filesystem::path> Earlier = EarlierFolders();
    AddFolder(Earlier, Folder());
    SettingsManager::SetRunSetting(EarlierSetting, Joined(Earlier));
    SettingsManager::SetRunSetting(DirSetting, Utf8(Ec ? Dir : Whole));
}

std::string CdnObjects::DirProblem()
{
    const std::filesystem::path Dir = Folder();
    const auto Now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> Lock(FolderLock);
        if (Same(Looked.Dir, Dir) && Now < Looked.Until) return Looked.Problem;
    }
    // (not under the lock: a sleeping drive takes seconds to answer)
    const std::string Why = Obstacle(Dir);
    std::lock_guard<std::mutex> Lock(FolderLock);
    Looked = { Dir, Why.empty() ? std::string() : ProblemText(Dir, Why), Now + std::chrono::seconds(2) };
    return Looked.Problem;
}

std::string CdnObjects::DirHindered()
{
    const std::filesystem::path Dir = Folder();
    std::lock_guard<std::mutex> Lock(FolderLock);
    return Same(Hindered.Dir, Dir) ? Hindered.Problem : std::string();
}

std::string CdnObjects::TakeDirNotice()
{
    std::lock_guard<std::mutex> Lock(FolderLock);
    return std::exchange(Unsaid, std::string());
}

std::string CdnObjects::HowToDownload()
{
    if (Offline()) return "GRAYWOLF_OFFLINE_IMAGES=1 turns the CDN off";
    return DirHindered().empty() ? "--cdn-images (or the setting cdn_images=on) downloads them" : "the downloads folder " + Dir() + " cannot be written";
}

bool CdnObjects::IsKept(const std::string& Base, uint64_t Key)
{
    const auto Files = KeptFiles(Base, Key);
    return std::any_of(Files.begin(), Files.end(), [](const auto& P) {
        std::error_code Ec;
        return std::filesystem::is_regular_file(P, Ec);
    });
}

std::optional<std::vector<uint8_t>> CdnObjects::Fetch(const std::string& Base, const std::string& Path, uint64_t Key,
                                                      const std::function<bool(const std::vector<uint8_t>&)>& Whole)
{
    if (Offline()) return std::nullopt;
    // fetched once: read from the disk, whatever the setting says now
    for (const auto& Kept : KeptFiles(Base, Key))
        if (std::ifstream In(Kept, std::ios::binary); In)
        {
            std::vector<uint8_t> Stored((std::istreambuf_iterator<char>(In)), std::istreambuf_iterator<char>());
            if (Whole(Stored)) return Stored;
        }
    const std::string Host = HostOf(Base), Url = Base + Path;
    {
        std::lock_guard<std::mutex> Lock(ConsentLock);
        if (PendingHost.empty()) PendingHost = Host;
    }
    if (!Allowed())
    {
        NoteSkipped(Key);
        return std::nullopt;
    }
    HostState* H = nullptr;
    {
        std::unique_lock<std::mutex> Lock(HostLock);
        if (FailedUrls.count(Url)) return std::nullopt;
        auto& Slot = Hosts[Host];
        if (!Slot) Slot = std::make_unique<HostState>();
        H = Slot.get();
        H->Free.wait(Lock, [H] { return H->Busy < PerHost || H->GaveUp; });
        if (H->GaveUp)
        {
            NoteSkipped(Key);
            return std::nullopt;
        }
        H->Busy++;
    }
    std::optional<std::vector<uint8_t>> Body;
    bool HostTrouble = false;
    for (int Attempt = 0; Attempt < Attempts; Attempt++)
    {
        uint32_t Status = 0;
        try
        {
            Body = Client().DownloadData(Url, &Status);
        }
        catch (...)
        {
            Body.reset();
        }
        if (Status == 200 && Body) break;
        Body.reset();
        // throttled, a server error or no answer: again after 1, 2, 4 s; else (404) the key's answer
        HostTrouble = Status == 0 || Status == 429 || Status >= 500;
        if (!HostTrouble) break;
        if (Attempt + 1 < Attempts) std::this_thread::sleep_for(std::chrono::seconds(1 << Attempt));
    }
    const bool Good = Body && Whole(*Body);
    {
        std::lock_guard<std::mutex> Lock(HostLock);
        H->Busy--;
        if (Body) H->Failures = 0;
        else if (HostTrouble && ++H->Failures >= HostGivesUpAfter) H->GaveUp = true;
        if (!Good) FailedUrls.insert(Url);
    }
    H->Free.notify_all();
    if (!Good) return std::nullopt;
    // (the folder as it is now: the user may have changed it meanwhile)
    const std::filesystem::path Dir = Folder();
    if (!FileSystems::WriteReplacing(Dir / std::filesystem::path(Base).filename() / (ExportNaming::Hex16(Key) + ".bin"),
                                     [&](std::ostream& Out) { Out.write((const char*)Body->data(), (std::streamsize)Body->size()); }))
    {
        std::error_code Ec;
        const auto Space = std::filesystem::space(Dir, Ec);
        const std::string Problem = ProblemText(Dir, !Ec && Space.available < Body->size() + (1 << 20) ? "its drive is full" : "a file was not written there");
        std::lock_guard<std::mutex> Lock(FolderLock);
        Looked = { Dir, Problem, std::chrono::steady_clock::now() + std::chrono::seconds(30) };
        Hinder(Dir, Problem);
    }
    else
    {
        // (a drive plugged back in: what hindered is over)
        std::lock_guard<std::mutex> Lock(FolderLock);
        Hindered = {};
    }
    return Body;
}

std::string CdnObjects::SelfTest()
{
    std::string Failures;
    const auto Expect = [&](const char* Name, Mode M, bool Asker, bool OnGui, Decision S, bool WantAllowed, bool WantAsk) {
        bool Ask = false;
        const bool Got = Decide(M, Asker, OnGui, S, Ask);
        if (Got != WantAllowed || Ask != WantAsk)
            Failures += std::format("FAIL cdn consent {}: allowed {} ask {}\n", Name, Got, Ask);
    };
    Expect("on", Mode::On, false, false, Decision::Undecided, true, false);
    Expect("on, said no", Mode::On, true, false, Decision::No, true, false);
    Expect("off", Mode::Off, true, false, Decision::Undecided, false, false);
    Expect("off, said yes", Mode::Off, true, false, Decision::Yes, false, false);
    Expect("ask, CLI", Mode::Ask, false, false, Decision::Undecided, false, false);
    Expect("ask, GUI worker", Mode::Ask, true, false, Decision::Undecided, false, true);
    Expect("ask, GUI thread", Mode::Ask, true, true, Decision::Undecided, false, true);
    Expect("ask, said yes", Mode::Ask, true, false, Decision::Yes, true, false);
    Expect("ask, said not now", Mode::Ask, true, false, Decision::No, false, false);
    if (HostOf("http://cod-assets.cdn.callofduty.com/pc/iw9_3") != "cod-assets.cdn.callofduty.com")
        Failures += "FAIL cdn host of a URL\n";
    // the live round: a worker waits for the GUI's answer, which then holds for the session
    const auto Saved = SettingsManager::GetSetting("cdn_images", "ask");
    SettingsManager::SetRunSetting("cdn_images", "ask");
    AttachAsker();
    bool WorkerGot = true;
    std::thread Worker([&] { WorkerGot = Allowed(); });
    std::string H;
    for (int I = 0; I < 300 && !Question(H); I++) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!Question(H)) Failures += "FAIL cdn consent: no question put to the GUI\n";
    // (not saved: a self-test leaves the user's settings alone)
    Settle(false, false);
    Worker.join();
    if (WorkerGot) Failures += "FAIL cdn consent: a worker downloads after \"Don't download\"\n";
    if (Question(H)) Failures += "FAIL cdn consent: asked again after \"Don't download\"\n";
    if (Allowed()) Failures += "FAIL cdn consent: allowed after \"Don't download\"\n";
    {
        std::lock_guard<std::mutex> Lock(ConsentLock);
        Session = Decision::Undecided, HasAsker = false, Pending = false;
    }
    SettingsManager::SetRunSetting("cdn_images", Saved);

    // the downloads folder: one key looked for in the chosen folder, then the earlier ones and the default
    SettingsManager::SetRunSetting(DirSetting, "");
    SettingsManager::SetRunSetting(EarlierSetting, "");
    if (!DefaultDir() || KeptFiles("http://h/pc/b", 1).size() != 1) Failures += "FAIL cdn folder: the default\n";
    SettingsManager::SetRunSetting(DirSetting, "Q:/one/");
    UseDirThisRun("Q:/two");
    const auto Files = KeptFiles("http://h/pc/b", 0x1f);
    if (Files.size() != 3 || Files[0] != L"Q:\\two\\b\\000000000000001f.bin" || Files[1] != L"Q:\\one\\b\\000000000000001f.bin"
        || !Same(Files[2].parent_path().parent_path(), DefaultFolder()))
        Failures += "FAIL cdn folder: where a kept object is looked for\n";
    if (Dir() != "Q:\\two" || DefaultDir()) Failures += "FAIL cdn folder: the one of this run\n";
    if (EarlierOnceChosen(FolderOf("Q:/three")) != "Q:\\one|Q:\\two" || EarlierOnceChosen(FolderOf("q:/ONE/")) != "Q:\\two"
        || EarlierOnceChosen(FolderOf("")) != "Q:\\one|Q:\\two")
        Failures += "FAIL cdn folder: the earlier ones once another is chosen\n";
    // a folder under a file cannot be made
    std::vector<wchar_t> Exe(32768);
    GetModuleFileNameW(nullptr, Exe.data(), (DWORD)Exe.size());
    if (Obstacle(std::filesystem::path(Exe.data()) / "x").empty()) Failures += "FAIL cdn folder: one under a file taken as writable\n";
    SettingsManager::ClearRunSetting(DirSetting);
    SettingsManager::ClearRunSetting(EarlierSetting);
    return Failures;
}
