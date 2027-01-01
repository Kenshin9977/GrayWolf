// NOMINMAX before <windows.h>: std::max/std::min below would be mangled by its macros.
#define NOMINMAX
#include <Windows.h>

#include "CastReader.h"
#include "CdnObjects.h"
#include "TempFolder.h"
#include "CliCommands.h"
#include "CliOptions.h"
#include "GameInstalls.h"
#include "MaterialDescription.h"
#include "McpServer.h"
#include "PackedZones.h"
#include "SeAnimReader.h"
#include "SettingsManager.h"
#include "Updater.h"

#include <CLI/CLI.hpp>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>

#include <map>
#include <memory>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

// `GrayWolf.exe mcp`: GrayWolf's tools for an AI agent, over MCP (McpServer.h). Each tool runs this
// same exe as a child with --report, so a crash or a stuck export never takes the server down,
// and cancelling = terminating that child (only children this server started: a job object).

// Guards: an install only as list-installs reports it, a zone only one of its zones, writes only
// under the output root, one export at a time, never update / apply-update / open-map / a game.
// The one setting written: cdn_images, when the user answers the server's question (elicitation).

namespace fs = std::filesystem;
using Mcp::Json;
using Mcp::ToolError;

namespace
{
    std::wstring Wide(const std::string& S)
    {
        if (S.empty()) return {};
        const int N = MultiByteToWideChar(CP_UTF8, 0, S.data(), (int)S.size(), nullptr, 0);
        std::wstring Out(N, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, S.data(), (int)S.size(), Out.data(), N);
        return Out;
    }

    std::string Utf8(const std::wstring& S)
    {
        if (S.empty()) return {};
        const int N = WideCharToMultiByte(CP_UTF8, 0, S.data(), (int)S.size(), nullptr, 0, nullptr, nullptr);
        std::string Out(N, '\0');
        WideCharToMultiByte(CP_UTF8, 0, S.data(), (int)S.size(), Out.data(), N, nullptr, nullptr);
        return Out;
    }

    std::string Utf8(const fs::path& P) { return Utf8(P.wstring()); }

    std::string Lower(std::string S)
    {
        std::transform(S.begin(), S.end(), S.begin(), [](unsigned char C) { return (char)std::tolower(C); });
        return S;
    }

    // Win32's own full-path rules (trailing dots and spaces dropped, .. folded): what a write lands on.
    fs::path FullPath(const fs::path& P)
    {
        std::vector<wchar_t> Buf(32768);
        const DWORD N = GetFullPathNameW(P.c_str(), (DWORD)Buf.size(), Buf.data(), nullptr);
        return N > 0 && N < Buf.size() ? fs::path(std::wstring(Buf.data(), N)) : P;
    }

    // os.path.normcase(normpath(abspath(p))) of the prototype
    std::wstring Norm(const std::string& P)
    {
        std::wstring S = FullPath(fs::path(Wide(P)).make_preferred()).wstring();
        while (S.size() > 3 && (S.back() == L'\\' || S.back() == L'/')) S.pop_back();
        CharLowerBuffW(S.data(), (DWORD)S.size());
        return S;
    }

    // Windows' command-line quoting (CommandLineToArgvW's rules).
    std::wstring Quote(const std::wstring& Arg)
    {
        if (!Arg.empty() && Arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return Arg;
        std::wstring Out = L"\"";
        for (size_t I = 0;; I++)
        {
            size_t Slashes = 0;
            while (I < Arg.size() && Arg[I] == L'\\') { I++; Slashes++; }
            if (I == Arg.size()) { Out.append(Slashes * 2, L'\\'); break; }
            if (Arg[I] == L'"') Out.append(Slashes * 2 + 1, L'\\');
            else Out.append(Slashes, L'\\');
            Out += Arg[I];
        }
        return Out + L"\"";
    }

    // ---- the server's state

    fs::path g_Exe;           // this exe: every tool runs it
    fs::path g_OutRoot;       // every export writes under it
    std::string g_CdnDir;     // --cdn-dir as given to the server, for its children (empty: they read the setting)
    std::string g_TempDir;    // --temp-dir, the same
    HANDLE g_Job = nullptr;   // the children; closing it (or this process dying) kills them

    const std::vector<std::string> kKinds = { "model", "anim", "image", "sound", "rawfile", "data", "localize", "map", "script", "material", "fx" };
    const std::vector<std::string> kModelFormats = { "cast", "semodel", "obj", "ma", "xna", "xmodel_export", "xmodel_bin", "smd", "gltf", "glb" };
    const std::vector<std::string> kAnimFormats = { "cast", "seanim", "xanim_export", "xanim_bin" };

    // A --report file: key=value lines, a key met twice holds them all; other lines under Lines.
    struct Report
    {
        std::map<std::string, std::vector<std::string>> Values;
        std::vector<std::string> Lines;

        std::string Get(const std::string& Key, const std::string& Default = "") const
        {
            auto It = Values.find(Key);
            return It == Values.end() || It->second.empty() ? Default : It->second.front();
        }
        std::vector<std::string> All(const std::string& Key) const
        {
            auto It = Values.find(Key);
            return It == Values.end() ? std::vector<std::string>{} : It->second;
        }
        // a value given once as a string, several times as a list (the prototype's shape)
        Json AsJson(const std::string& Key) const
        {
            const auto V = All(Key);
            return V.size() == 1 ? Json(V.front()) : Json(V);
        }
    };

    Report ParseReport(const std::string& Text)
    {
        Report R;
        std::istringstream In(Text);
        std::string Line;
        while (std::getline(In, Line))
        {
            if (!Line.empty() && Line.back() == '\r') Line.pop_back();
            if (Line.empty() || Line[0] == '#') continue;
            const size_t Eq = Line.find('=');
            if (Eq == std::string::npos || Line.substr(0, Eq).find(' ') != std::string::npos)
            {
                R.Lines.push_back(Line);
                continue;
            }
            R.Values[Line.substr(0, Eq)].push_back(Line.substr(Eq + 1));
        }
        return R;
    }

    long long ToInt(const std::string& S)
    {
        try { return S.empty() ? 0 : std::stoll(S); }
        catch (...) { return 0; }
    }

    // ---- running the exe

    // GrayWolf.exe Args --report <tmp>, the report parsed. Stdio on NUL (the protocol's pipes are
    // never inherited), in the job, killed on cancel or past Timeout. Throws ToolError on failure.
    Report RunChild(const std::vector<std::string>& Args, int TimeoutSec, Mcp::CancelToken& Cancel)
    {
        std::error_code Ec;
        if (!fs::is_regular_file(g_Exe, Ec)) throw ToolError("GrayWolf.exe not found at " + Utf8(g_Exe));
        if (Cancel.Fired()) throw Mcp::Cancelled{};
        wchar_t TempDir[MAX_PATH + 1] = {}, Temp[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH, TempDir);
        if (!GetTempFileNameW(TempDir, L"gwm", 0, Temp)) throw ToolError("cannot create a temporary report file");
        const std::wstring ReportPath = Temp;

        std::wstring Cmd = Quote(g_Exe.wstring());
        for (const auto& A : Args) Cmd += L" " + Quote(Wide(A));
        if (!g_CdnDir.empty()) Cmd += L" --cdn-dir " + Quote(Wide(g_CdnDir));
        if (!g_TempDir.empty()) Cmd += L" --temp-dir " + Quote(Wide(g_TempDir));
        Cmd += L" --report " + Quote(ReportPath);

        SECURITY_ATTRIBUTES Sa{ sizeof(Sa), nullptr, TRUE };
        HANDLE Nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &Sa, OPEN_EXISTING, 0, nullptr);
        SIZE_T AttrSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &AttrSize);
        std::vector<uint8_t> AttrBuf(AttrSize);
        auto* Attr = (LPPROC_THREAD_ATTRIBUTE_LIST)AttrBuf.data();
        InitializeProcThreadAttributeList(Attr, 1, 0, &AttrSize);
        UpdateProcThreadAttribute(Attr, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &Nul, sizeof(Nul), nullptr, nullptr);
        STARTUPINFOEXW Si{};
        Si.StartupInfo.cb = sizeof(Si);
        Si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        Si.StartupInfo.hStdInput = Si.StartupInfo.hStdOutput = Si.StartupInfo.hStdError = Nul;
        Si.lpAttributeList = Attr;
        PROCESS_INFORMATION Pi{};
        const BOOL Started = CreateProcessW(g_Exe.c_str(), Cmd.data(), nullptr, nullptr, TRUE,
                                            CREATE_SUSPENDED | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                            nullptr, nullptr, &Si.StartupInfo, &Pi);
        const DWORD StartError = GetLastError();
        DeleteProcThreadAttributeList(Attr);
        CloseHandle(Nul);
        if (!Started)
        {
            DeleteFileW(ReportPath.c_str());
            throw ToolError(std::format("cannot start GrayWolf.exe ({})", StartError));
        }
        AssignProcessToJobObject(g_Job, Pi.hProcess);
        ResumeThread(Pi.hThread);
        CloseHandle(Pi.hThread);
        HANDLE Proc = Pi.hProcess;
        Cancel.OnFire([Proc] { TerminateProcess(Proc, 1); });

        const auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(TimeoutSec);
        bool TimedOut = false;
        while (WaitForSingleObject(Proc, 250) == WAIT_TIMEOUT)
        {
            if (std::chrono::steady_clock::now() > Deadline)
            {
                TerminateProcess(Proc, 1);
                WaitForSingleObject(Proc, 10000);
                TimedOut = true;
                break;
            }
        }
        Cancel.Clear();
        DWORD Code = 0;
        GetExitCodeProcess(Proc, &Code);
        CloseHandle(Proc);

        std::string Text;
        {
            std::ifstream F(fs::path(ReportPath), std::ios::binary);
            Text.assign(std::istreambuf_iterator<char>(F), std::istreambuf_iterator<char>());
        }
        DeleteFileW(ReportPath.c_str());
        if (Cancel.Fired()) throw Mcp::Cancelled{};
        if (TimedOut)
            throw ToolError(std::format("GrayWolf did not finish within {} s: {}{}", TimeoutSec, Args[0], Args.size() > 1 ? " " + Args[1] : ""));
        const Report R = ParseReport(Text);
        if (R.Get("result") != "ok")
        {
            const std::string Why = !R.Get("reason").empty() ? R.Get("reason")
                                  : Text.empty() ? std::format("exit code {}, no report", (int)Code)
                                                 : "result=" + R.Get("result", "None");
            throw ToolError(std::format("GrayWolf {} failed: {}", Args[0], Why));
        }
        return R;
    }

    // ---- the installs, the only places zones are read from

    struct Install
    {
        std::string Title, Source, Game, Language, Text, Installed, Path;
        int Year = 0;
        Json ToJson() const
        {
            return { { "title", Title }, { "year", Year }, { "source", Source }, { "game", Game }, { "language", Language },
                     { "text", Text }, { "installed", Installed }, { "path", Path } };
        }
    };

    std::mutex g_CacheLock;
    std::optional<std::vector<Install>> g_Installs;
    std::map<std::wstring, std::vector<std::pair<std::string, std::string>>> g_Zones;   // (zone, level) per install

    std::vector<Install> Installs(Mcp::CancelToken& Cancel)
    {
        {
            std::lock_guard<std::mutex> G(g_CacheLock);
            if (g_Installs) return *g_Installs;
        }
        const Report R = RunChild({ "list-installs" }, 120, Cancel);
        static const std::regex Line(R"(^(.*?) year=(\d+) source=(\S+) disk=(\S+) language=(\S+) text=(\S+) installed=(\S+) path=(.*)$)");
        std::vector<Install> Found;
        for (const auto& L : R.All("install"))
        {
            std::smatch M;
            if (!std::regex_match(L, M, Line)) continue;
            Install I;
            I.Title = M[1]; I.Year = (int)ToInt(M[2]); I.Source = M[3]; I.Game = M[4];
            I.Language = M[5]; I.Text = M[6]; I.Installed = M[7]; I.Path = M[8];
            Found.push_back(std::move(I));
        }
        std::lock_guard<std::mutex> G(g_CacheLock);
        g_Installs = Found;
        return Found;
    }

    std::string OptString(const Json& Args, const char* Key)
    {
        return Args.contains(Key) && Args[Key].is_string() ? Args[Key].get<std::string>() : std::string();
    }

    std::vector<std::string> OptList(const Json& Args, const char* Key)
    {
        std::vector<std::string> Out;
        if (Args.contains(Key) && Args[Key].is_array())
            for (const auto& V : Args[Key]) Out.push_back(V.get<std::string>());
        return Out;
    }

    long long OptInt(const Json& Args, const char* Key, long long Default)
    {
        return Args.contains(Key) && Args[Key].is_number() ? (long long)Args[Key].get<double>() : Default;
    }

    bool OptBool(const Json& Args, const char* Key, bool Default)
    {
        return Args.contains(Key) && Args[Key].is_boolean() ? Args[Key].get<bool>() : Default;
    }

    // The install at path, as list-installs reports it; game, when given, must match it.
    Install FindInstall(const Json& Args, Mcp::CancelToken& Cancel)
    {
        const std::string Path = OptString(Args, "install"), Game = OptString(Args, "game");
        const std::wstring Want = Norm(Path);
        for (const auto& I : Installs(Cancel))
            if (Norm(I.Path) == Want && (Game.empty() || Game == I.Game || (Lower(Game) == GameInstalls::WarzoneId && I.Game == GameInstalls::WarzoneDiskId)))
                return I;
        throw ToolError(Path + " is not an install graywolf_list_installs reports" + (Game.empty() ? "" : " for game " + Game) +
                        ": use one of its paths");
    }

    std::vector<std::pair<std::string, std::string>> ZonesOf(const Install& I, Mcp::CancelToken& Cancel)
    {
        const std::wstring Key = Norm(I.Path) + L"|" + Wide(I.Game);
        {
            std::lock_guard<std::mutex> G(g_CacheLock);
            auto It = g_Zones.find(Key);
            if (It != g_Zones.end()) return It->second;
        }
        const Report R = RunChild({ "level-names", I.Path, "--game", I.Game }, 600, Cancel);
        std::vector<std::pair<std::string, std::string>> Zones;
        for (const auto& L : R.All("zone"))
        {
            // zone, level, then "cdn" for a zone only the game's CDN holds (OnCdn tells it by its name)
            const size_t Tab = L.find('\t');
            const size_t Next = Tab == std::string::npos ? Tab : L.find('\t', Tab + 1);
            Zones.emplace_back(L.substr(0, Tab), Tab == std::string::npos ? "" : L.substr(Tab + 1, Next == std::string::npos ? Next : Next - Tab - 1));
        }
        std::lock_guard<std::mutex> G(g_CacheLock);
        g_Zones[Key] = Zones;
        return Zones;
    }

    std::string BaseName(std::string Zone)
    {
        std::replace(Zone.begin(), Zone.end(), '\\', '/');
        const size_t Slash = Zone.rfind('/');
        return Lower(Slash == std::string::npos ? Zone : Zone.substr(Slash + 1));
    }

    // Each zone as GrayWolf lists it: given so, or by its file name without folder or extension
    // (the base game's copy before a DLC pack's, then the shortest path).
    std::vector<std::string> ResolveZones(const Install& I, const std::vector<std::string>& Wanted, Mcp::CancelToken& Cancel)
    {
        const auto Listed = ZonesOf(I, Cancel);
        std::vector<std::string> Out;
        for (const auto& Want : Wanted)
        {
            const std::string LowWant = Lower(Want);
            auto Exact = std::find_if(Listed.begin(), Listed.end(), [&](const auto& Z) { return Lower(Z.first) == LowWant; });
            if (Exact != Listed.end()) { Out.push_back(Exact->first); continue; }
            std::string Stem = BaseName(Want);
            if (Stem.ends_with(".ff")) Stem.resize(Stem.size() - 3);
            std::vector<std::string> Hits;
            for (const auto& [Zone, Level] : Listed)
            {
                const std::string B = BaseName(Zone);
                if (B == Stem || B == Stem + ".ff") Hits.push_back(Zone);
            }
            if (Hits.empty()) throw ToolError("zone " + Want + " is not one of the install's (graywolf_list_zones lists them)");
            auto Depth = [](const std::string& Z) { return std::count(Z.begin(), Z.end(), '/') + std::count(Z.begin(), Z.end(), '\\'); };
            std::stable_sort(Hits.begin(), Hits.end(), [&](const std::string& A, const std::string& B) {
                return std::make_pair(Depth(A), A.size()) < std::make_pair(Depth(B), B.size());
            });
            Out.push_back(Hits.front());
        }
        return Out;
    }

    // g_OutRoot\Name, refusing anything that leaves it.
    fs::path OutDir(const std::string& Name)
    {
        static const std::regex Ok(R"([A-Za-z0-9_.\-]+)");
        if (Name.empty() || !std::regex_match(Name, Ok) || Name == "." || Name == "..")
            throw ToolError("out_name: letters, digits, '_', '-', '.' only");
        const fs::path D = FullPath(g_OutRoot / Wide(Name));
        const std::wstring Root = g_OutRoot.wstring() + L"\\";
        if (_wcsnicmp(D.c_str(), Root.c_str(), Root.size()) != 0 || D.wstring().size() <= Root.size())
            throw ToolError("out_name leaves the output root");
        return D;
    }

    // Values joined by commas for the CLI, each checked against Allowed when given.
    std::string Csv(const std::vector<std::string>& Items, const std::vector<std::string>* Allowed, const std::string& What)
    {
        std::string Out;
        for (const auto& X : Items)
        {
            if (Allowed && std::find(Allowed->begin(), Allowed->end(), X) == Allowed->end())
            {
                std::string List;
                for (const auto& A : *Allowed) List += (List.empty() ? "" : ", ") + A;
                throw ToolError(What + ": " + X + " is not one of " + List);
            }
            if (X.find(',') != std::string::npos) throw ToolError(What + ": one value per item");
            Out += (Out.empty() ? "" : ",") + X;
        }
        return Out;
    }

    std::vector<std::string> SplitCsv(const std::string& Text)
    {
        std::vector<std::string> Out;
        std::stringstream SS(Text);
        std::string Part;
        while (std::getline(SS, Part, ',')) Out.push_back(Part);
        return Out;
    }

    Json Page(const std::vector<Json>& Items, long long Offset, long long Limit)
    {
        Limit = std::clamp<long long>(Limit, 1, 500);
        Offset = std::max<long long>(0, Offset);
        Json Part = Json::array();
        for (long long I = Offset; I < (long long)Items.size() && I < Offset + Limit; I++) Part.push_back(Items[(size_t)I]);
        const long long Next = Offset + (long long)Part.size();
        return { { "total", Items.size() }, { "offset", Offset }, { "items", Part },
                 { "next_offset", Next < (long long)Items.size() ? Json(Next) : Json() } };
    }

    // ---- exports: one at a time (the preview's too), followed by a job id

    // A lock released by whichever thread holds the export, not only the one that took it.
    struct ExportSlot
    {
        std::mutex M;
        std::condition_variable Cv;
        bool Held = false;
        bool TryTake()
        {
            std::lock_guard<std::mutex> G(M);
            if (Held) return false;
            Held = true;
            return true;
        }
        void Take(Mcp::CancelToken& Cancel)
        {
            std::unique_lock<std::mutex> G(M);
            while (Held)
            {
                Cv.wait_for(G, std::chrono::milliseconds(200));
                if (Cancel.Fired()) throw Mcp::Cancelled{};
            }
            Held = true;
        }
        void Release()
        {
            {
                std::lock_guard<std::mutex> G(M);
                Held = false;
            }
            Cv.notify_all();
        }
    } g_Slot;

    struct Job
    {
        std::string Id;
        std::vector<std::string> Args;
        fs::path Out;
        std::vector<std::string> Zones;
        std::chrono::steady_clock::time_point Started = std::chrono::steady_clock::now();
        Mcp::CancelToken Cancel;

        std::mutex M;
        std::condition_variable Done;
        std::string State = "running";   // running, done, failed, cancelled
        size_t ZoneIndex = 0;
        std::vector<Report> Reports;
        std::string Error;
        std::string CdnNote;   // why the CDN's images were not downloaded, when the game has some

        bool WaitDone(std::chrono::milliseconds For)
        {
            std::unique_lock<std::mutex> G(M);
            return Done.wait_for(G, For, [this] { return State != "running"; });
        }
    };

    std::mutex g_JobsLock;
    std::map<std::string, std::shared_ptr<Job>> g_Jobs;
    std::atomic<int> g_JobThreads{ 0 };

    std::pair<long long, long long> FilesUnder(const fs::path& D, long long Cap = 200000)
    {
        long long N = 0, Size = 0;
        std::error_code Ec;
        for (auto It = fs::recursive_directory_iterator(D, fs::directory_options::skip_permission_denied, Ec);
             !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
        {
            std::error_code E2;
            if (!It->is_regular_file(E2)) continue;
            N++;
            const auto S = It->file_size(E2);
            if (!E2) Size += (long long)S;
            if (N >= Cap) break;
        }
        return { N, Size };
    }

    Json Summary(Job& J, size_t FilesListed = 50)
    {
        std::string State, Error;
        size_t ZoneIndex;
        std::vector<Report> Reports;
        {
            std::lock_guard<std::mutex> G(J.M);
            State = J.State;
            Error = J.Error;
            ZoneIndex = J.ZoneIndex;
            Reports = J.Reports;
        }
        std::error_code Ec;
        const auto [Files, Bytes] = fs::exists(J.Out, Ec) ? FilesUnder(J.Out) : std::pair<long long, long long>{ 0, 0 };
        const double Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - J.Started).count();
        Json S = { { "job", J.Id }, { "state", State }, { "out", Utf8(J.Out) }, { "zones", J.Zones },
                   { "zone_now", J.Zones.empty() ? Json() : Json(J.Zones[std::min(ZoneIndex, J.Zones.size() - 1)]) },
                   { "seconds", std::round(Seconds * 10) / 10 }, { "files", Files }, { "bytes", Bytes } };
        if (!Error.empty()) S["error"] = Error;
        if (!Reports.empty())
        {
            Json Written = Json::object();
            std::vector<std::string> Failures, Unresolved, ZoneErrors;
            for (const auto& R : Reports)
            {
                for (const auto& L : R.Lines)
                {
                    if (L.starts_with("zone_error ")) ZoneErrors.push_back(L.substr(11));
                    else if (L.starts_with("unresolved ")) Unresolved.push_back(L.substr(11));
                    else if (L.starts_with("failure ")) Failures.push_back(L.substr(8));
                }
                for (const auto& [K, V] : R.Values)
                    if (K.ends_with("_written") && V.size() == 1 && !V[0].empty() &&
                        std::all_of(V[0].begin(), V[0].end(), [](unsigned char C) { return std::isdigit(C); }))
                    {
                        const std::string Kind = K.substr(0, K.size() - 8);
                        Written[Kind] = Written.value(Kind, 0LL) + ToInt(V[0]);
                    }
            }
            S["written"] = Written;
            if (!ZoneErrors.empty()) S["zones_not_read"] = ZoneErrors;
            if (Failures.size() > 50) Failures.resize(50);
            if (Unresolved.size() > 50) Unresolved.resize(50);
            S["failures"] = Failures;
            S["unresolved_dependencies"] = Unresolved;
            // the image mips only the game's CDN holds, not downloaded (DiskGame::Report)
            long long CdnSkipped = 0;
            std::string CdnFolder;   // the downloads folder cannot be written: why
            for (const auto& R : Reports)
            {
                CdnSkipped += ToInt(R.Get("cdn_images_skipped", "0"));
                if (CdnFolder.empty()) CdnFolder = R.Get("cdn_dir_problem", "");
                if (const std::string Temp = R.Get("temp_dir_problem", ""); !Temp.empty()) S["temp_dir_problem"] = Temp;
            }
            if (!CdnFolder.empty()) S["cdn_dir_problem"] = CdnFolder;
            if (CdnSkipped > 0)
            {
                S["cdn_images_skipped"] = CdnSkipped;
                S["cdn_images_note"] = std::format("{} image mips only on the game's CDN were not downloaded, their images written at a "
                                                   "lower size than the game's full one{}", CdnSkipped,
                                                   !CdnFolder.empty()  ? ": " + CdnFolder
                                                   : J.CdnNote.empty() ? std::string(" (the CDN did not give them)")
                                                                       : ": " + J.CdnNote);
            }
        }
        if (State == "done" && fs::exists(J.Out, Ec))
        {
            Json Listed = Json::array();
            for (auto It = fs::recursive_directory_iterator(J.Out, fs::directory_options::skip_permission_denied, Ec);
                 !Ec && It != fs::recursive_directory_iterator() && Listed.size() < FilesListed; It.increment(Ec))
            {
                std::error_code E2;
                if (!It->is_regular_file(E2) || It->path().filename() == L"export.log") continue;
                Listed.push_back(Utf8(It->path().lexically_relative(J.Out)));
            }
            S["some_files"] = Listed;
        }
        return S;
    }

    // The job's thread: one disk-export per zone, holding the export slot throughout.
    void RunJob(std::shared_ptr<Job> J)
    {
        std::string State = "done", Error;
        try
        {
            for (size_t I = 0; I < J->Zones.size(); I++)
            {
                {
                    std::lock_guard<std::mutex> G(J->M);
                    J->ZoneIndex = I;
                }
                std::vector<std::string> Args = { J->Args[0], J->Zones[I] };
                Args.insert(Args.end(), J->Args.begin() + 1, J->Args.end());
                Report R = RunChild(Args, 6 * 3600, J->Cancel);
                std::lock_guard<std::mutex> G(J->M);
                J->Reports.push_back(std::move(R));
            }
        }
        catch (const Mcp::Cancelled&) { State = "cancelled"; }
        catch (const ToolError& E) { State = "failed"; Error = E.what(); }
        catch (const std::exception& E) { State = "failed"; Error = std::string("internal error: ") + E.what(); }
        g_Slot.Release();
        {
            std::lock_guard<std::mutex> G(J->M);
            J->State = State;
            J->Error = Error;
        }
        J->Done.notify_all();
        Mcp::Log(std::format("export job {} {}", J->Id, State));
        g_JobThreads--;
    }

    std::shared_ptr<Job> FindJob(const Json& Args)
    {
        const std::string Id = OptString(Args, "job");
        std::lock_guard<std::mutex> G(g_JobsLock);
        auto It = g_Jobs.find(Id);
        if (It == g_Jobs.end()) throw ToolError("no export job " + Id);
        return It->second;
    }

    std::string NewId()
    {
        static std::mt19937_64 Rng{ std::random_device{}() };
        static std::mutex M;
        std::lock_guard<std::mutex> G(M);
        return std::format("{:08x}", (uint32_t)Rng());
    }

    // ---- what each game exports (game-info, once per server)

    std::optional<std::vector<Json>> g_Games;   // under g_CacheLock

    std::vector<Json> GamesInfo(Mcp::CancelToken& Cancel)
    {
        {
            std::lock_guard<std::mutex> G(g_CacheLock);
            if (g_Games) return *g_Games;
        }
        const Report R = RunChild({ "game-info", "all" }, 120, Cancel);
        std::vector<Json> Found;
        for (const auto& L : R.All("game"))
        {
            Json J = Json::parse(L, nullptr, false);
            if (J.is_object()) Found.push_back(std::move(J));
        }
        std::lock_guard<std::mutex> G(g_CacheLock);
        g_Games = Found;
        return Found;
    }

    Json GameInfoOf(const std::string& Game, Mcp::CancelToken& Cancel)
    {
        for (const auto& G : GamesInfo(Cancel))
            if (G.value("id", "") == Game) return G;
        throw ToolError("no game " + Game + " (graywolf_game_info lists them)");
    }

    // ---- the full-size images on a game's CDN (CdnObjects): the setting cdn_images, as the GUI

    std::mutex g_CdnLock;
    std::optional<bool> g_CdnSession;   // the user's answer this session, when it was not saved

    struct CdnPlan
    {
        bool Download = false;
        std::string Why;   // when not: why, and how to have them
    };

    // Whether a run of Kinds downloads the game's CDN images: cdn_images on; ask: the user asked
    // once (MayAsk, a client taking forms), the answer saved as the GUI saves it; else not.
    CdnPlan PlanCdn(const std::string& Game, const std::vector<std::string>& Kinds, Mcp::Call& C, bool MayAsk)
    {
        CdnPlan P;
        static const std::set<std::string> WithImages = { "image", "model", "map", "material", "camo", "video" };   // (video: the films only the CDN holds)
        if (std::none_of(Kinds.begin(), Kinds.end(), [](const std::string& K) { return WithImages.count(K) > 0; })) return P;
        const Json Info = GameInfoOf(Game, C.Cancel);
        if (!Info.value("cdn_images", false)) return P;
        const std::string Enable = "\"cdn_images\": \"on\" in graywolf.json, or the GUI's \"Full-size images from the game's server\" "
                                   "box under the export formats, downloads them";
        if (CdnObjects::Offline())
        {
            P.Why = "GRAYWOLF_OFFLINE_IMAGES=1 turns the CDN off";
            return P;
        }
        const std::string Mode = Lower(SettingsManager::SavedSetting("cdn_images", "ask"));
        if (Mode == "on" || Mode == "true")
        {
            P.Download = true;
            return P;
        }
        if (Mode == "off" || Mode == "false")
        {
            P.Why = "cdn_images is off: " + Enable;
            return P;
        }
        {
            std::lock_guard<std::mutex> G(g_CdnLock);
            if (g_CdnSession)
            {
                P.Download = *g_CdnSession;
                if (!P.Download) P.Why = "not downloaded while this server runs (the question was not answered): " + Enable;
                return P;
            }
        }
        if (!MayAsk || !C.CanAsk())
        {
            P.Why = std::string(MayAsk ? "cdn_images is ask and this client takes no question (MCP elicitation): "
                                       : "cdn_images is ask (graywolf_export asks it): ") + Enable;
            return P;
        }
        const Json Schema = { { "type", "object" },
                              { "properties", { { "download", { { "type", "boolean" }, { "title", "Download full-size images" },
                                                                { "description", "Download them from the game's server, now and for every later export" } } } } },
                              { "required", Json::array({ "download" }) } };
        SettingsManager::SavedSetting("cdn_dir", "");   // as the file holds it now: the GUI may have changed it
        const std::string Message = Info.value("title", Game) +
            " installs only the small sizes of its images; the game downloads the full-size ones from its own server while it is "
            "played. Download them for this export? They are kept in " + CdnObjects::Dir() + " (cdn_dir in graywolf.json). The answer is saved "
            "(cdn_images in graywolf.json): GrayWolf's GUI and this server will not ask again.";
        const auto A = C.Ask(Message, Schema);
        if (A && A->value("action", "") == "accept" && A->contains("content") && (*A)["content"].is_object() &&
            (*A)["content"].contains("download") && (*A)["content"]["download"].is_boolean())
        {
            const bool Yes = (*A)["content"]["download"].get<bool>();
            CdnObjects::Remember(Yes);
            Mcp::Log(std::format("cdn_images: the user answered {}, saved", Yes ? "on" : "off"));
            std::lock_guard<std::mutex> G(g_CdnLock);
            g_CdnSession = Yes;
            P.Download = Yes;
            if (!Yes) P.Why = "the answer was not to download them (cdn_images off): " + Enable;
            return P;
        }
        Mcp::Log("cdn_images: the question was declined or not answered, nothing saved");
        std::lock_guard<std::mutex> G(g_CdnLock);
        g_CdnSession = false;
        P.Why = "the question was declined, not downloaded while this server runs: " + Enable;
        return P;
    }

    // A scratch folder under the output root, removed with everything in it at the end of a tool
    struct Scratch
    {
        fs::path P;
        explicit Scratch(const char* Under) : P(OutDir(Under) / Wide(NewId())) {}
        ~Scratch()
        {
            std::error_code Ec;
            fs::remove_all(P, Ec);
        }
    };

    // RunChild holding the export slot (one export at a time), waiting for it
    Report RunExportChild(const std::vector<std::string>& Args, int TimeoutSec, Mcp::CancelToken& Cancel)
    {
        g_Slot.Take(Cancel);
        try
        {
            Report R = RunChild(Args, TimeoutSec, Cancel);
            g_Slot.Release();
            return R;
        }
        catch (...)
        {
            g_Slot.Release();
            throw;
        }
    }

    // The files under Dir, by their lower-case path relative to it without extension
    std::map<std::string, fs::path> FilesByName(const fs::path& Dir)
    {
        std::map<std::string, fs::path> Out;
        std::error_code Ec;
        for (auto It = fs::recursive_directory_iterator(Dir, fs::directory_options::skip_permission_denied, Ec);
             !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
        {
            std::error_code E2;
            if (!It->is_regular_file(E2)) continue;
            Out[Lower(Utf8(It->path().lexically_relative(Dir).replace_extension().generic_wstring()))] = It->path();
        }
        return Out;
    }

    std::vector<uint8_t> ReadFile(const fs::path& P, size_t Max = (size_t)-1)
    {
        std::ifstream F(P, std::ios::binary);
        std::vector<uint8_t> B;
        if (!F) return B;
        F.seekg(0, std::ios::end);
        const size_t Size = std::min<size_t>((size_t)F.tellg(), Max);
        F.seekg(0);
        B.resize(Size);
        F.read((char*)B.data(), (std::streamsize)Size);
        B.resize((size_t)F.gcount());
        return B;
    }

    // ---- the tools

    Mcp::ToolResult ListInstalls(const Json&, Mcp::Call& C)
    {
        Json List = Json::array();
        for (const auto& I : Installs(C.Cancel)) List.push_back(I.ToJson());
        return Mcp::ToolResult::Object({ { "installs", List }, { "output_root", Utf8(g_OutRoot) } });
    }

    Mcp::ToolResult ListZones(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        const std::string Contains = Lower(OptString(Args, "contains"));
        const bool LevelsOnly = OptBool(Args, "levels_only", false);
        std::vector<Json> Rows;
        for (const auto& [Zone, Level] : ZonesOf(I, C.Cancel))
        {
            if (LevelsOnly && Level.empty()) continue;
            if (!Contains.empty() && Lower(Zone).find(Contains) == std::string::npos && Lower(Level).find(Contains) == std::string::npos) continue;
            Rows.push_back({ { "zone", Zone }, { "level", Level.empty() ? Json() : Json(Level) } });
            // only on the game's CDN: downloaded when exported, as the full-size images are
            if (PackedZones::ListedOnCdn(I.Path, Zone)) Rows.back()["on_cdn"] = true;
        }
        Json Out = Page(Rows, OptInt(Args, "offset", 0), OptInt(Args, "limit", 100));
        Out["game"] = I.Game;
        return Mcp::ToolResult::Object(Out);
    }

    Mcp::ToolResult FindAssets(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        const auto Names = OptList(Args, "names"), Contains = OptList(Args, "contains"), Kinds = OptList(Args, "kinds");
        if (Names.empty() && Contains.empty()) throw ToolError("give names or contains");
        std::vector<std::string> Cmd = { "disk-where", I.Path, "--game", I.Game };
        if (!Names.empty()) Cmd.insert(Cmd.end(), { "--names", Csv(Names, nullptr, "names") });
        if (!Contains.empty()) Cmd.insert(Cmd.end(), { "--name-filter", Csv(Contains, nullptr, "contains") });
        if (!Kinds.empty()) Cmd.insert(Cmd.end(), { "--type", Csv(Kinds, &kKinds, "kinds") });
        const Report R = RunChild(Cmd, 3600, C.Cancel);
        std::vector<Json> Rows;
        for (const auto& L : R.All("asset"))
        {
            std::vector<std::string> F;
            std::stringstream SS(L);
            std::string Part;
            while (std::getline(SS, Part, '\t')) F.push_back(Part);
            F.resize(6);
            Rows.push_back({ { "kind", F[0] }, { "name", F[1] }, { "zone", F[2] }, { "zone_bytes", ToInt(F[3]) } });
            if (!F[4].empty()) Rows.back()["display_name"] = F[4];
            // a zone only the game's CDN holds (downloaded when exported); name_cut: the name is the
            // model's first characters and a '*', as the zone's name cut it (export's assets take it)
            if (F[5].starts_with("cdn")) Rows.back()["on_cdn"] = true;
            if (F[5] == "cdn_cut") Rows.back()["name_cut"] = true;
        }
        Json Out = Page(Rows, OptInt(Args, "offset", 0), OptInt(Args, "limit", 100));
        Out["game"] = I.Game;
        Out["assets"] = ToInt(R.Get("assets", "0"));
        Out["missing"] = R.All("missing");
        if (R.Get("effects_kept", "1") == "0") Out["note"] = "this index lists no effect yet: kinds [\"fx\"] lists them (a read of the zones, once)";
        if (R.Get("sounds_kept", "1") == "0") Out["sounds_note"] = "this index lists no sound yet: kinds [\"sound\"] lists them (a read of the zones, once)";
        return Mcp::ToolResult::Object(Out);
    }

    Mcp::ToolResult Estimate(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        std::vector<std::string> Cmd = { "disk-estimate", I.Path, "--game", I.Game, "--picked", Csv(OptList(Args, "zones"), nullptr, "zones") };
        if (const auto Kinds = OptList(Args, "kinds"); !Kinds.empty()) Cmd.insert(Cmd.end(), { "--type", Csv(Kinds, &kKinds, "kinds") });
        const Report R = RunChild(Cmd, 1800, C.Cancel);
        Json PerKind = Json::object();
        for (const auto& [K, V] : R.Values)
            if (K.starts_with("kind_")) PerKind[K.substr(5)] = R.AsJson(K);
        return Mcp::ToolResult::Object({ { "game", I.Game }, { "bytes", ToInt(R.Get("bytes", "0")) },
                                         { "text", R.Values.contains("text") ? R.AsJson("text") : Json() }, { "kinds", PerKind } });
    }

    Mcp::ToolResult Export(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        auto Zones = OptList(Args, "zones");
        if (Zones.empty()) throw ToolError("give at least one zone");
        const fs::path Out = OutDir(OptString(Args, "out_name"));
        Zones = ResolveZones(I, Zones, C.Cancel);
        std::vector<std::string> Cmd = { "disk-export", "--install", I.Path, "--game", I.Game, "--out", Utf8(Out) };
        const auto Assets = OptList(Args, "assets");
        std::vector<std::string> AssetKinds;
        if (!Assets.empty())
        {
            std::string Joined;
            for (const auto& A : Assets)
            {
                const size_t Colon = A.find(':');
                const std::string Kind = Colon == std::string::npos ? "" : A.substr(0, Colon);
                if (Colon == std::string::npos || std::find(kKinds.begin(), kKinds.end(), Kind) == kKinds.end() || Colon + 1 == A.size())
                    throw ToolError("assets: kind:name, not " + A);
                if (std::find(AssetKinds.begin(), AssetKinds.end(), Kind) == AssetKinds.end()) AssetKinds.push_back(Kind);
                Joined += (Joined.empty() ? "" : ",") + A;
            }
            Cmd.insert(Cmd.end(), { "--assets", Joined });
            std::sort(AssetKinds.begin(), AssetKinds.end());
        }
        std::string Types = Csv(OptList(Args, "kinds"), &kKinds, "kinds");
        if (Types.empty()) Types = Assets.empty() ? "model,anim,image,sound" : Csv(AssetKinds, nullptr, "kinds");
        Cmd.insert(Cmd.end(), { "--type", Types });
        static const std::vector<std::string> ImageFormats = { "png", "tga", "dds" }, AudioFormats = { "opus", "wav", "flac" };
        if (const auto F = OptList(Args, "name_filter"); !F.empty()) Cmd.insert(Cmd.end(), { "--name-filter", Csv(F, nullptr, "name_filter") });
        if (const long long L = OptInt(Args, "limit", 0); L != 0) Cmd.insert(Cmd.end(), { "--limit", std::to_string(std::clamp<long long>(L, 1, 100000)) });
        if (const auto F = OptList(Args, "model_format"); !F.empty()) Cmd.insert(Cmd.end(), { "--model-format", Csv(F, &kModelFormats, "model_format") });
        if (const auto F = OptList(Args, "anim_format"); !F.empty()) Cmd.insert(Cmd.end(), { "--anim-format", Csv(F, &kAnimFormats, "anim_format") });
        if (const auto R = OptString(Args, "xanim_rig"); !R.empty()) Cmd.insert(Cmd.end(), { "--xanim-rig", R });
        if (const auto F = OptString(Args, "image_format"); !F.empty()) Cmd.insert(Cmd.end(), { "--image-format", Csv({ F }, &ImageFormats, "image_format") });
        if (const auto F = OptString(Args, "audio_format"); !F.empty()) Cmd.insert(Cmd.end(), { "--audio-format", Csv({ F }, &AudioFormats, "audio_format") });
        if (Args.contains("material_gdt") && Args["material_gdt"].is_boolean())   // not given: the export's default (with an xmodel format)
            Cmd.insert(Cmd.end(), { "--material-gdt", Args["material_gdt"].get<bool>() ? "on" : "off" });
        if (Args.contains("split_maps") && Args["split_maps"].is_boolean())   // not given: the export's default (for Cast)
            Cmd.insert(Cmd.end(), { "--split-maps", Args["split_maps"].get<bool>() ? "on" : "off" });
        {
            // true/false, or "on", "off", "material" (each material's textures in their own folder)
            std::string Mi = "on";
            if (Args.contains("model_images") && Args["model_images"].is_boolean()) Mi = Args["model_images"].get<bool>() ? "on" : "off";
            else if (const auto S = Lower(OptString(Args, "model_images")); !S.empty())
            {
                static const std::vector<std::string> Modes = { "on", "off", "material" };
                Mi = Csv({ S }, &Modes, "model_images");
            }
            Cmd.insert(Cmd.end(), { "--model-images", Mi });
        }
        if (Args.contains("image_lists") && Args["image_lists"].is_boolean())
            Cmd.insert(Cmd.end(), { "--image-lists", Args["image_lists"].get<bool>() ? "on" : "off" });
        if (OptBool(Args, "sound_aliases", false)) Cmd.insert(Cmd.end(), { "--sound-aliases", "on" });
        if (OptBool(Args, "map_radiant", false)) Cmd.insert(Cmd.end(), { "--map-radiant", "on" });
        if (OptBool(Args, "decompile", false)) Cmd.push_back("--decompile");
        Cmd.push_back(OptBool(Args, "with_heads", true) ? "--with-heads" : "--with-heads=off");
        if (!OptBool(Args, "with_pieces", true)) Cmd.push_back("--with-pieces=off");
        if (const auto L = OptString(Args, "languages"); !L.empty()) Cmd.insert(Cmd.end(), { "--languages", L });
        if (!OptBool(Args, "pull_dependencies", true)) throw ToolError("pull_dependencies=false is not offered by the CLI yet");
        // the full-size images on the game's CDN: asked before the export, not after it (the answer
        // would otherwise need the images exported again)
        const CdnPlan Cdn = PlanCdn(I.Game, SplitCsv(Types), C, true);
        if (Cdn.Download) Cmd.push_back("--cdn-images");

        if (!g_Slot.TryTake())
        {
            std::string Running;
            std::lock_guard<std::mutex> G(g_JobsLock);
            for (auto& [Id, Other] : g_Jobs)
            {
                std::lock_guard<std::mutex> G2(Other->M);
                if (Other->State == "running") Running += (Running.empty() ? "" : ", ") + Id;
            }
            throw ToolError("an export is running (" + Running + "): wait for it (graywolf_export_status)");
        }
        auto J = std::make_shared<Job>();
        J->Id = NewId();
        J->Args = Cmd;
        J->Out = Out;
        J->Zones = Zones;
        J->CdnNote = Cdn.Why;
        {
            std::lock_guard<std::mutex> G(g_JobsLock);
            g_Jobs[J->Id] = J;
        }
        g_JobThreads++;
        std::thread(RunJob, J).detach();
        Mcp::Log(std::format("export job {}: {} zone(s) to {}", J->Id, Zones.size(), Utf8(Out)));
        // a task waits (its client follows the task, not the job)
        if (C.Task().empty() && !OptBool(Args, "wait", true)) return Mcp::ToolResult::Object(Summary(*J));

        // Waiting: progress every 3 s, zones done plus a growing part of the current one (always
        // increasing). Cancelling this request cancels the export, as in the prototype.
        C.Cancel.OnFire([J] { J->Cancel.Fire(); });
        C.Progress(0, (double)J->Zones.size(), std::format("zone {}: started", J->Zones.front()));
        size_t Zone = (size_t)-1;
        int Ticks = 0;
        while (!J->WaitDone(std::chrono::seconds(3)))
        {
            size_t Now;
            {
                std::lock_guard<std::mutex> G(J->M);
                Now = J->ZoneIndex;
            }
            Ticks = Now == Zone ? Ticks + 1 : 0;
            Zone = Now;
            const long long Files = FilesUnder(Out).first;
            C.Progress((double)Now + 1.0 - 1.0 / (1.0 + Ticks / 20.0), (double)J->Zones.size(),
                       std::format("zone {}: {} files written", J->Zones[Now], Files));
        }
        C.Cancel.Clear();
        if (C.Cancel.Fired()) throw Mcp::Cancelled{};
        return Mcp::ToolResult::Object(Summary(*J));
    }

    Mcp::ToolResult ExportStatus(const Json& Args, Mcp::Call&)
    {
        return Mcp::ToolResult::Object(Summary(*FindJob(Args)));
    }

    Mcp::ToolResult ExportCancel(const Json& Args, Mcp::Call&)
    {
        const auto J = FindJob(Args);
        J->Cancel.Fire();
        J->WaitDone(std::chrono::seconds(60));
        return Mcp::ToolResult::Object(Summary(*J));
    }

    Mcp::ToolResult PreviewModel(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        const std::string Model = OptString(Args, "model");
        const std::string Zone = ResolveZones(I, { OptString(Args, "zone") }, C.Cancel).front();
        const struct Scratch Dir("_preview");
        const fs::path& Scratch = Dir.P;
        std::vector<std::string> Cmd = { "disk-export", Zone, "--install", I.Path, "--game", I.Game, "--out", Utf8(Scratch), "--assets", "model:" + Model,
                                         "--type", "model", "--model-format", "semodel", "--image-format", "png" };
        if (PlanCdn(I.Game, { "model" }, C, false).Download) Cmd.push_back("--cdn-images");
        RunExportChild(Cmd, 900, C.Cancel);

        std::vector<fs::path> Found;
        std::error_code Ec;
        for (auto It = fs::recursive_directory_iterator(Scratch, Ec); !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
            if (Lower(Utf8(It->path().extension())) == ".semodel") Found.push_back(It->path());
        const std::string LowModel = Lower(Model);
        auto Rank = [&](const fs::path& P) { return std::make_pair(Lower(Utf8(P.stem())) != LowModel, P.native().size()); };
        std::stable_sort(Found.begin(), Found.end(), [&](const fs::path& A, const fs::path& B) { return Rank(A) < Rank(B); });
        if (Found.empty()) throw ToolError("model " + Model + " was not written from " + Zone + " (graywolf_find_assets finds its zone)");
        const fs::path Png = Scratch / "preview.png";
        RunChild({ "render-model", Utf8(Found.front()), "--out", Utf8(Png) }, 300, C.Cancel);
        std::vector<uint8_t> Bytes;
        {
            std::ifstream F(Png, std::ios::binary);
            Bytes.assign(std::istreambuf_iterator<char>(F), std::istreambuf_iterator<char>());
        }
        if (Bytes.empty()) throw ToolError("render-model wrote no image for " + Model);
        return Mcp::ToolResult::Image(Bytes, "image/png");
    }

    // ---- what a game exports

    // the graywolf_export argument a setting or a kind's format is given by, when it takes one
    const std::map<std::string, std::string> kExportArgument = {
        { "material_gdt", "material_gdt" }, { "split_maps", "split_maps" }, { "model_images", "model_images" }, { "exportimgnames", "image_lists" },
        { "sound_aliases", "sound_aliases" }, { "map_radiant", "map_radiant" }, { "decompile", "decompile" }, { "char_heads", "with_heads" }, { "char_pieces", "with_pieces" },
        { "model", "model_format" }, { "anim", "anim_format" }, { "image", "image_format" }, { "sound", "audio_format" } };

    Mcp::ToolResult GameInfo(const Json& Args, Mcp::Call& C)
    {
        const std::string Want = OptString(Args, "game");
        const std::string Cdn = Lower(SettingsManager::SavedSetting("cdn_images", "ask"));
        Json Games = Json::array();
        for (Json G : GamesInfo(C.Cancel))
        {
            // a game by its id or an alias (warzone: the game holding it this season)
            if (!Want.empty() && G.value("id", "") != Want && !(G.contains("aliases") && std::find(G["aliases"].begin(), G["aliases"].end(), Json(Lower(Want))) != G["aliases"].end()))
                continue;
            if (Want.empty())
            {
                // the list: each game in brief, graywolf_game_info with its id for the rest
                Json Kinds = Json::array();
                for (const auto& K : G["kinds"])
                    if (!K.value("research", false)) Kinds.push_back(K["kind"]);
                Games.push_back({ { "id", G["id"] }, { "title", G["title"] }, { "kinds", Kinds }, { "cdn_images", G["cdn_images"] } });
                if (G.contains("also")) Games.back()["also"] = G["also"];
                if (G.contains("partly_tested")) Games.back()["partly_tested"] = G["partly_tested"];
                continue;
            }
            for (auto& K : G["kinds"])
                if (auto It = kExportArgument.find(K.value("kind", "")); It != kExportArgument.end() && K.contains("formats"))
                    K["export_argument"] = It->second;
            for (auto& S : G["settings"])
                if (auto It = kExportArgument.find(S.value("key", "")); It != kExportArgument.end()) S["export_argument"] = It->second;
            if (G.value("cdn_images", false)) G["cdn_images_setting"] = Cdn;
            Games.push_back(std::move(G));
        }
        if (Games.empty()) throw ToolError("no game " + Want + " (graywolf_game_info without game lists them)");
        Json Out = { { "games", Games } };
        if (Want.empty())
            Out["note"] = "research kinds (data dumps for naming or reading a game) are left out here; graywolf_game_info with a game id lists "
                          "everything: each kind's formats, the game's settings and the graywolf_export argument for each";
        return Mcp::ToolResult::Object(Out);
    }

    // ---- a text asset read back

    const std::vector<std::string> kTextKinds = { "localize", "rawfile", "data", "script" };

    struct TextRead
    {
        std::string Key;
        Json Files;
        std::string Text;
        Json Failures;
    };
    std::mutex g_TextLock;
    std::vector<std::shared_ptr<const TextRead>> g_TextCache;   // the newest last, a few kept for paging

    // a file as text: false when it holds NUL bytes (compiled scripts, Lua bytecode)
    bool IsText(const std::vector<uint8_t>& B)
    {
        return std::find(B.begin(), B.begin() + (std::ptrdiff_t)std::min<size_t>(B.size(), 1 << 16), (uint8_t)0) ==
               B.begin() + (std::ptrdiff_t)std::min<size_t>(B.size(), 1 << 16);
    }

    std::shared_ptr<const TextRead> ExportText(const Install& I, const std::string& Zone, const std::string& Kind, const Json& Args, Mcp::Call& C)
    {
        const auto Names = OptList(Args, "names"), Filter = OptList(Args, "name_filter");
        const bool Decompile = OptBool(Args, "decompile", false);
        const long long Limit = std::clamp<long long>(OptInt(Args, "limit", 20), 1, 1000);
        const std::string Key = Utf8(Norm(I.Path)) + "|" + I.Game + "|" + Zone + "|" + Kind + "|" + Csv(Names, nullptr, "names") + "|" +
                                Csv(Filter, nullptr, "name_filter") + "|" + std::to_string(Decompile) + "|" + std::to_string(Limit);
        {
            std::lock_guard<std::mutex> G(g_TextLock);
            for (const auto& E : g_TextCache)
                if (E->Key == Key) return E;
        }
        const Scratch Dir("_read");
        std::vector<std::string> Cmd = { "disk-export", Zone, "--install", I.Path, "--game", I.Game, "--out", Utf8(Dir.P), "--type", Kind };
        if (!Names.empty())
        {
            std::string Joined;
            for (const auto& N : Names) Joined += (Joined.empty() ? "" : ",") + Kind + ":" + N;
            if (std::any_of(Names.begin(), Names.end(), [](const std::string& N) { return N.find(',') != std::string::npos; }))
                throw ToolError("names: one name per item, no comma");
            Cmd.insert(Cmd.end(), { "--assets", Joined });
        }
        else
        {
            if (!Filter.empty()) Cmd.insert(Cmd.end(), { "--name-filter", Csv(Filter, nullptr, "name_filter") });
            Cmd.insert(Cmd.end(), { "--limit", std::to_string(Limit) });
        }
        if (Decompile) Cmd.push_back("--decompile");
        const Report R = RunExportChild(Cmd, 1800, C.Cancel);

        auto Out = std::make_shared<TextRead>();
        Out->Key = Key;
        Out->Files = Json::array();
        Out->Failures = Json::array();
        for (const auto& L : R.Lines)
            if (L.starts_with("failure ") && Out->Failures.size() < 20) Out->Failures.push_back(L.substr(8));
        std::string Folder = Kind;
        for (const auto& K : GameInfoOf(I.Game, C.Cancel).value("kinds", Json::array()))
            if (K.value("kind", "") == Kind) Folder = K.value("folder", Kind);
        constexpr size_t Cap = 64u << 20;   // what one read keeps in memory
        for (const auto& [Name, Path] : FilesByName(Dir.P / Wide(I.Game) / Wide(Folder)))
        {
            const std::string Rel = Utf8(Path.lexically_relative(Dir.P / Wide(I.Game) / Wide(Folder)).generic_wstring());
            std::error_code Ec;
            const uint64_t Size = fs::file_size(Path, Ec);
            Json F = { { "path", Rel }, { "bytes", Size } };
            const std::vector<uint8_t> B = Out->Text.size() + Size < Cap ? ReadFile(Path) : std::vector<uint8_t>();
            if (Out->Text.size() + Size >= Cap) F["left_out"] = "past what one read returns: ask for fewer names";
            else if (!IsText(B)) F["binary"] = true;
            else
            {
                F["offset"] = Out->Text.size();
                Out->Text += "=== " + Rel + " ===\n";
                Out->Text.append((const char*)B.data(), B.size());
                if (!Out->Text.empty() && Out->Text.back() != '\n') Out->Text += '\n';
            }
            Out->Files.push_back(std::move(F));
        }
        std::lock_guard<std::mutex> G(g_TextLock);
        g_TextCache.push_back(Out);
        size_t Held = 0;
        for (const auto& E : g_TextCache) Held += E->Text.size();
        while (g_TextCache.size() > 4 || (g_TextCache.size() > 1 && Held > Cap))
        {
            Held -= g_TextCache.front()->Text.size();
            g_TextCache.erase(g_TextCache.begin());
        }
        return Out;
    }

    Mcp::ToolResult ReadText(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        const std::string Kind = OptString(Args, "kind");
        if (std::find(kTextKinds.begin(), kTextKinds.end(), Kind) == kTextKinds.end())
            throw ToolError("kind: localize, rawfile, data or script, not " + Kind);
        if (Kind != "localize" && OptList(Args, "names").empty() && OptList(Args, "name_filter").empty())
            throw ToolError("give names or name_filter (a zone may hold thousands of " + Kind + " files)");
        const std::string Zone = ResolveZones(I, { OptString(Args, "zone") }, C.Cancel).front();
        const auto Read = ExportText(I, Zone, Kind, Args, C);

        // the page: whole UTF-8 sequences
        const std::string& T = Read->Text;
        size_t Start = (size_t)std::clamp<long long>(OptInt(Args, "offset", 0), 0, (long long)T.size());
        const size_t Max = (size_t)std::clamp<long long>(OptInt(Args, "max_bytes", 60000), 1000, 400000);
        while (Start < T.size() && ((unsigned char)T[Start] & 0xC0) == 0x80) Start++;
        size_t End = std::min(T.size(), Start + Max);
        while (End > Start && End < T.size() && ((unsigned char)T[End] & 0xC0) == 0x80) End--;
        Json Out = { { "game", I.Game }, { "zone", Zone }, { "kind", Kind }, { "files", Read->Files }, { "total_bytes", T.size() },
                     { "offset", Start }, { "returned_bytes", End - Start }, { "truncated", End < T.size() },
                     { "next_offset", End < T.size() ? Json(End) : Json() } };
        if (!Read->Failures.empty()) Out["failures"] = Read->Failures;
        if (Read->Files.empty()) Out["note"] = "nothing written: check the names with graywolf_find_assets (kind " + Kind + ")";
        // the text as it is in a second content block (no JSON escaping), and in structuredContent
        Mcp::ToolResult R;
        R.Content.push_back({ { "type", "text" }, { "text", Out.dump(-1, ' ', false, Json::error_handler_t::replace) } });
        Out["text"] = Json(T.substr(Start, End - Start));
        R.Content.push_back({ { "type", "text" }, { "text", Out["text"] } });
        R.Structured = std::move(Out);
        return R;
    }

    // ---- an asset's details, read back from its files exported to a scratch folder

    template <class T>
    T At(const std::vector<uint8_t>& B, size_t Offset)
    {
        T V{};
        if (Offset + sizeof(T) <= B.size()) std::memcpy(&V, B.data() + Offset, sizeof(T));
        return V;
    }

    std::string DxgiName(uint32_t F)
    {
        static const std::map<uint32_t, const char*> Names = {
            { 2, "R32G32B32A32_FLOAT" }, { 10, "R16G16B16A16_FLOAT" }, { 11, "R16G16B16A16_UNORM" }, { 24, "R10G10B10A2_UNORM" },
            { 26, "R11G11B10_FLOAT" }, { 28, "R8G8B8A8_UNORM" }, { 29, "R8G8B8A8_UNORM_SRGB" }, { 34, "R16G16_FLOAT" }, { 35, "R16G16_UNORM" },
            { 41, "R32_FLOAT" }, { 49, "R8G8_UNORM" }, { 54, "R16_FLOAT" }, { 56, "R16_UNORM" }, { 61, "R8_UNORM" }, { 65, "A8_UNORM" },
            { 71, "BC1_UNORM" }, { 72, "BC1_UNORM_SRGB" }, { 74, "BC2_UNORM" }, { 75, "BC2_UNORM_SRGB" }, { 77, "BC3_UNORM" },
            { 78, "BC3_UNORM_SRGB" }, { 80, "BC4_UNORM" }, { 81, "BC4_SNORM" }, { 83, "BC5_UNORM" }, { 84, "BC5_SNORM" },
            { 87, "B8G8R8A8_UNORM" }, { 91, "B8G8R8A8_UNORM_SRGB" }, { 95, "BC6H_UF16" }, { 96, "BC6H_SF16" }, { 98, "BC7_UNORM" },
            { 99, "BC7_UNORM_SRGB" } };
        const auto It = Names.find(F);
        return It == Names.end() ? std::format("DXGI {}", F) : It->second;
    }

    // a .dds as the image kind writes it: its size, format, mips, faces
    Json DdsInfo(const fs::path& P)
    {
        const auto B = ReadFile(P, 148);
        if (B.size() < 128 || std::memcmp(B.data(), "DDS ", 4) != 0) return { { "error", "not a DDS file" } };
        Json J = { { "width", At<uint32_t>(B, 16) }, { "height", At<uint32_t>(B, 12) }, { "mips", std::max<uint32_t>(1, At<uint32_t>(B, 28)) } };
        if (const uint32_t Depth = At<uint32_t>(B, 24); Depth > 1) J["depth"] = Depth;
        const uint32_t Flags = At<uint32_t>(B, 80);
        const std::string FourCc((const char*)B.data() + 84, 4);
        bool Cube = (At<uint32_t>(B, 112) & 0x200) != 0;
        if ((Flags & 4) && FourCc == "DX10")
        {
            J["format"] = DxgiName(At<uint32_t>(B, 128));
            Cube = Cube || (At<uint32_t>(B, 136) & 4) != 0;
            if (const uint32_t Array = At<uint32_t>(B, 140); Array > 1) J["array"] = Array;
        }
        else if (Flags & 4) J["format"] = FourCc;
        else J["format"] = std::format("uncompressed {}-bit", At<uint32_t>(B, 88));
        if (Cube) J["cube"] = true;
        return J;
    }

    // a sound as the sound kind writes it under WAV: a .wav's fmt and data, a .flac's STREAMINFO
    Json SoundInfo(const fs::path& P)
    {
        const std::string Ext = Lower(Utf8(P.extension()));
        Json J = { { "file", Ext.empty() ? std::string() : Ext.substr(1) } };
        std::error_code Ec;
        const uint64_t Size = fs::file_size(P, Ec);
        J["bytes"] = Size;
        if (Ext == ".flac")
        {
            const auto B = ReadFile(P, 64);
            if (B.size() < 42 || std::memcmp(B.data(), "fLaC", 4) != 0) return J;
            const uint8_t* S = B.data() + 8;   // STREAMINFO, past its block header
            const uint32_t Rate = (uint32_t)S[10] << 12 | (uint32_t)S[11] << 4 | S[12] >> 4;
            const uint32_t Channels = ((S[12] >> 1) & 7) + 1, Bits = (((S[12] & 1) << 4) | (S[13] >> 4)) + 1;
            const uint64_t Frames = (uint64_t)(S[13] & 15) << 32 | (uint64_t)S[14] << 24 | (uint64_t)S[15] << 16 | (uint64_t)S[16] << 8 | S[17];
            J.update({ { "rate", Rate }, { "channels", Channels }, { "bits", Bits }, { "frames", Frames } });
            if (Rate) J["seconds"] = std::round((double)Frames / Rate * 1000) / 1000;
            return J;
        }
        if (Ext != ".wav") return J;
        const auto B = ReadFile(P, 1 << 16);
        if (B.size() < 12 || std::memcmp(B.data(), "RIFF", 4) != 0 || std::memcmp(B.data() + 8, "WAVE", 4) != 0) return J;
        uint32_t Rate = 0, Channels = 0, Bits = 0, ByteRate = 0, Facts = 0;
        uint16_t Tag = 0;
        uint64_t Data = 0;
        for (size_t O = 12; O + 8 <= B.size();)
        {
            const std::string Id((const char*)B.data() + O, 4);
            const uint32_t Len = At<uint32_t>(B, O + 4);
            if (Id == "fmt ")
            {
                Tag = At<uint16_t>(B, O + 8);
                Channels = At<uint16_t>(B, O + 10);
                Rate = At<uint32_t>(B, O + 12);
                ByteRate = At<uint32_t>(B, O + 16);
                Bits = At<uint16_t>(B, O + 22);
            }
            else if (Id == "fact") Facts = At<uint32_t>(B, O + 8);
            else if (Id == "data")
            {
                Data = std::min<uint64_t>(Len, Size > O + 8 ? Size - O - 8 : 0);
                break;
            }
            O += 8 + (size_t)Len + (Len & 1);
        }
        static const std::map<uint16_t, const char*> Tags = { { 1, "pcm" }, { 2, "adpcm" }, { 3, "float" }, { 0x11, "ima adpcm" }, { 0x55, "mp3" } };
        const auto T = Tags.find(Tag);
        J.update({ { "rate", Rate }, { "channels", Channels }, { "bits", Bits }, { "encoding", T == Tags.end() ? std::format("format {}", Tag) : T->second } });
        if (Facts && Rate) J["seconds"] = std::round((double)Facts / Rate * 1000) / 1000;
        else if (ByteRate) J["seconds"] = std::round((double)Data / ByteRate * 1000) / 1000;
        return J;
    }

    // a model's LOD files (<name>_LOD<n>.cast), its sidecars' materials
    Json ModelInfo(const std::vector<std::pair<int, fs::path>>& Lods, size_t MaxBones)
    {
        Json J = { { "lod_count", Lods.size() } }, LodRows = Json::array(), Materials = Json::array();
        std::set<std::string> Seen;
        for (const auto& [Index, Path] : Lods)
        {
            const auto Bytes = ReadFile(Path);
            std::vector<CastFile::Node> Roots;
            const CastFile::Node* Model = nullptr;
            if (CastFile::Parse(Bytes, Roots))
                for (const auto& Root : Roots)
                    for (const auto& Child : Root.Children)
                        if (Model == nullptr && Child.Id == CastFile::IdModel) Model = &Child;
            if (Model == nullptr)
            {
                LodRows.push_back({ { "lod", Index }, { "error", "its Cast file did not read" } });
                continue;
            }
            uint64_t Vertices = 0, Faces = 0, Meshes = 0;
            std::map<uint64_t, std::string> MaterialNames;
            Json Bones = Json::array();
            size_t BoneCount = 0;
            for (const auto& Node : Model->Children)
            {
                if (Node.Id == CastFile::IdMesh)
                {
                    Meshes++;
                    if (const auto* Vp = Node.Find("vp")) Vertices += Vp->Floats() / 3;
                    if (const auto* F = Node.Find("f")) Faces += F->Count / 3;
                }
                else if (Node.Id == CastFile::IdSkeleton && Index == Lods.front().first)
                {
                    for (const auto& B : Node.Children)
                        if (B.Id == CastFile::IdBone && BoneCount++ < MaxBones) Bones.push_back(B.String("n"));
                }
                else if (Node.Id == CastFile::IdMaterial) MaterialNames[Node.Hash] = Node.String("n");
            }
            if (Index == Lods.front().first)
            {
                J["bone_count"] = BoneCount;
                J["bones"] = Bones;
                if (BoneCount > MaxBones) J["bones_truncated"] = true;
            }
            LodRows.push_back({ { "lod", Index }, { "meshes", Meshes }, { "vertices", Vertices }, { "faces", Faces }, { "materials", MaterialNames.size() } });
            // the materials as the game names them and their images, from the LOD's sidecar
            Materials::Sidecar Side;
            const bool HasSide = Materials::ReadSidecar(Materials::SidecarPath(Utf8(Path)), Side);
            if (HasSide)
                for (size_t M = 0; M < Side.Materials.size(); M++)
                {
                    if (!Seen.insert(Lower(Side.Materials[M].Name)).second) continue;
                    // its images: every file its description and its game's inputs name, once
                    Materials::Sidecar One;
                    One.Materials = { Side.Materials[M] };
                    if (M < Side.Sources.size()) One.Sources = { Side.Sources[M] };
                    Json Images = Json::array();
                    std::set<std::string> Named;
                    Materials::ForEachPath(One, [&](std::string& File) {
                        const std::string Stem = Utf8(fs::path(Wide(File)).stem());
                        if (!File.empty() && Named.insert(Lower(Stem)).second) Images.push_back(Stem);
                    });
                    Json Row = { { "name", Side.Materials[M].Name }, { "images", Images } };
                    if (M < Side.Sources.size() && !Side.Sources[M].Techset.empty()) Row["techset"] = Side.Sources[M].Techset;
                    Materials.push_back(std::move(Row));
                }
            else
                for (const auto& Node : Model->Children)
                    if (Node.Id == CastFile::IdMaterial && Seen.insert(Lower(Node.String("n"))).second)
                    {
                        Json Images = Json::array();
                        for (const auto& F : Node.Children)
                            if (F.Id == CastFile::IdFile) Images.push_back(Utf8(fs::path(Wide(F.String("p"))).stem()));
                        Materials.push_back({ { "name", Node.String("n") }, { "images", Images } });
                    }
        }
        J["lods"] = LodRows;
        J["materials"] = Materials;
        return J;
    }

    Json AnimInfo(const fs::path& P, size_t MaxBones)
    {
        SeAnimClip Clip;
        if (!ReadAnimClip(Utf8(P), Clip)) return { { "error", "its Cast file did not read" } };
        static const char* Types[] = { "absolute", "additive", "relative", "delta" };
        Json Bones = Json::array();
        for (size_t I = 0; I < Clip.Bones.size() && I < MaxBones; I++) Bones.push_back(Clip.Bones[I].Name);
        Json J = { { "frames", Clip.FrameCount }, { "fps", Clip.FrameRate }, { "bone_count", Clip.Bones.size() }, { "bones", Bones },
                   { "type", Types[std::min<size_t>((size_t)Clip.Type, 3)] }, { "looping", Clip.Looping } };
        if (Clip.FrameRate > 0) J["seconds"] = std::round((double)Clip.FrameCount / Clip.FrameRate * 1000) / 1000;
        J["fps"] = std::round((double)Clip.FrameRate * 1000) / 1000;
        if (Clip.Bones.size() > MaxBones) J["bones_truncated"] = true;
        return J;
    }

    Mcp::ToolResult AssetInfo(const Json& Args, Mcp::Call& C)
    {
        const Install I = FindInstall(Args, C.Cancel);
        const auto Assets = OptList(Args, "assets");
        if (Assets.empty() || Assets.size() > 20) throw ToolError("assets: 1 to 20 \"kind:name\" (model, anim, image, sound)");
        static const std::vector<std::string> InfoKinds = { "model", "anim", "image", "sound" };
        std::vector<std::pair<std::string, std::string>> Wanted;
        std::vector<std::string> Kinds;
        for (const auto& A : Assets)
        {
            const size_t Colon = A.find(':');
            const std::string Kind = Colon == std::string::npos ? "" : A.substr(0, Colon);
            if (std::find(InfoKinds.begin(), InfoKinds.end(), Kind) == InfoKinds.end() || Colon + 1 == A.size() || A.find(',') != std::string::npos)
                throw ToolError("assets: model:name, anim:name, image:name or sound:name, not " + A);
            Wanted.emplace_back(Kind, A.substr(Colon + 1));
            if (std::find(Kinds.begin(), Kinds.end(), Kind) == Kinds.end()) Kinds.push_back(Kind);
        }
        const std::string Zone = ResolveZones(I, { OptString(Args, "zone") }, C.Cancel).front();
        const size_t MaxBones = (size_t)std::clamp<long long>(OptInt(Args, "max_bones", 300), 0, 5000);
        const Scratch Dir("_info");
        // Cast (bones, meshes, materials), every LOD, DDS images (their header says it all) and WAV
        // sounds; no head joined, no per-model image folder
        std::vector<std::string> Cmd = { "disk-export", Zone, "--install", I.Path, "--game", I.Game, "--out", Utf8(Dir.P),
                                         "--assets", Csv(Assets, nullptr, "assets"), "--type", Csv(Kinds, nullptr, "kinds"),
                                         "--model-format", "cast", "--anim-format", "cast", "--image-format", "dds", "--audio-format", "wav",
                                         "--lods", "--model-images", "off", "--with-heads=off", "--with-pieces=off" };
        if (PlanCdn(I.Game, Kinds, C, false).Download) Cmd.push_back("--cdn-images");
        const Report R = RunExportChild(Cmd, 1800, C.Cancel);

        const fs::path Root = Dir.P / Wide(I.Game);
        std::map<std::string, std::map<std::string, fs::path>> Files;   // by kind folder
        const auto In = [&](const char* Folder) -> const std::map<std::string, fs::path>& {
            auto It = Files.find(Folder);
            if (It == Files.end()) It = Files.emplace(Folder, FilesByName(Root / Folder)).first;
            return It->second;
        };
        // a file by the asset's name: its path under the kind's folder, else its file name
        const auto Find = [](const std::map<std::string, fs::path>& Where, std::string Name, const std::set<std::string>& Exts) {
            Name = Lower(Name);
            std::replace(Name.begin(), Name.end(), '\\', '/');
            std::vector<fs::path> Hits;
            for (const auto& [Key, P] : Where)
            {
                if (!Exts.count(Lower(Utf8(P.extension())))) continue;
                const std::string Stem = Key.substr(Key.rfind('/') == std::string::npos ? 0 : Key.rfind('/') + 1);
                if (Key == Name || Stem == Name || Key + Lower(Utf8(P.extension())) == Name) Hits.push_back(P);
            }
            return Hits.empty() ? std::optional<fs::path>() : std::optional<fs::path>(Hits.front());
        };
        Json Out = Json::array();
        for (const auto& [Kind, Name] : Wanted)
        {
            Json Row = { { "kind", Kind }, { "name", Name } };
            Json Info;
            if (Kind == "model")
            {
                std::vector<std::pair<int, fs::path>> Lods;
                static const std::regex Lod(R"(_lod(\d+)$)");
                for (const auto& [Key, P] : In("models"))
                {
                    std::smatch M;
                    const std::string Stem = Lower(Utf8(P.stem()));
                    if (Lower(Utf8(P.extension())) == ".cast" && std::regex_search(Stem, M, Lod) && Stem.substr(0, (size_t)M.position(0)) == Lower(Name))
                        Lods.emplace_back(std::stoi(M[1].str()), P);
                }
                std::sort(Lods.begin(), Lods.end());
                if (!Lods.empty()) Info = ModelInfo(Lods, MaxBones);
            }
            else if (Kind == "anim")
            {
                if (const auto P = Find(In("anims"), Name, { ".cast" })) Info = AnimInfo(*P, MaxBones);
            }
            else if (Kind == "image")
            {
                if (const auto P = Find(In("images"), Name, { ".dds" })) Info = DdsInfo(*P);
            }
            else if (const auto P = Find(In("sounds"), Name, { ".wav", ".flac", ".mp3", ".ogg", ".opus" }))
                Info = SoundInfo(*P);
            if (Info.is_null()) Row["found"] = false;
            else
            {
                Row["found"] = true;
                Row.update(Info);
            }
            Out.push_back(std::move(Row));
        }
        Json Result = { { "game", I.Game }, { "zone", Zone }, { "assets", Out } };
        Json Failures = Json::array();
        for (const auto& L : R.Lines)
            if (L.starts_with("failure ") && Failures.size() < 20) Failures.push_back(L.substr(8));
        if (!Failures.empty()) Result["failures"] = Failures;
        if (std::any_of(Out.begin(), Out.end(), [](const Json& A) { return !A.value("found", false); }))
            Result["note"] = "an asset not found is not in this zone under that name: graywolf_find_assets finds its zone";
        if (const long long Skipped = ToInt(R.Get("cdn_images_skipped", "0")); Skipped > 0)
            Result["cdn_images_skipped"] = Skipped;   // the sizes then are the installed ones, not the game's full ones
        return Mcp::ToolResult::Object(Result);
    }

    // ---- the tools' declarations (inputSchema/outputSchema as the prototype's)

    Json Annotations(bool ReadOnly)
    {
        return { { "readOnlyHint", ReadOnly }, { "destructiveHint", false }, { "idempotentHint", true }, { "openWorldHint", false } };
    }

    Json Schema(const std::string& Text) { return Json::parse(Text); }

    std::vector<Mcp::Tool> Tools()
    {
        const std::string PageProps = R"("offset": {"type": "integer", "default": 0}, "limit": {"type": "integer", "default": 100})";
        const std::string PageOut = R"("total": {"type": "integer"}, "offset": {"type": "integer"}, "items": {"type": "array"},
                                       "next_offset": {"type": ["integer", "null"]})";
        const std::string OptStr = R"({"type": ["string", "null"], "default": null})";
        const std::string OptArr = R"({"type": ["array", "null"], "items": {"type": "string"}, "default": null})";
        std::vector<Mcp::Tool> T;
        T.push_back({ "graywolf_list_installs", "List Call of Duty installs",
            "The Call of Duty installs found on this machine (Steam, Battle.net, Xbox, folders), oldest game first: each one's "
            "title, year, game id (what the other tools take as `game`), language and path (what they take as `install`).",
            Schema(R"({"type": "object", "properties": {}})"),
            Schema(R"({"type": "object", "properties": {"installs": {"type": "array", "items": {"type": "object"}}, "output_root": {"type": "string"}}})"),
            Annotations(true), ListInstalls });
        T.push_back({ "graywolf_list_zones", "List an install's zones",
            "An install's zones (fast files) as GrayWolf lists them, each with its level's display name when it is a level "
            "(\"Blood of the Dead\"). contains: substring of the zone or level name, any case. levels_only: only the zones that "
            "are levels. on_cdn: a zone only the game's CDN holds (Modern Warfare 4's Warzone cosmetics), downloaded when "
            "exported if CDN downloads are allowed, as full-size images are. Paged (offset, limit <= 500).",
            Schema(R"({"type": "object", "required": ["install"], "properties": {"install": {"type": "string"}, "game": )" + OptStr +
                   R"(, "contains": )" + OptStr + R"(, "levels_only": {"type": "boolean", "default": false}, )" + PageProps + "}}"),
            Schema(R"({"type": "object", "properties": {"game": {"type": "string"}, )" + PageOut + "}}"),
            Annotations(true), ListZones });
        T.push_back({ "graywolf_find_assets", "Find which zones define assets",
            "Which zones of an install define assets, from GrayWolf's install index (built on first use: can take minutes for a "
            "large install, then kept). names: whole asset names, any case; contains: substrings of names. kinds: model, anim, "
            "image, sound, fx (effects), ... Each row: kind, name, zone, the zone's size in bytes; the smallest zone first for each asset (the "
            "quickest to export it from). Names not found are listed. on_cdn: a model of a zone only the game's CDN holds (Modern "
            "Warfare 4's Warzone cosmetics), as the zone's name tells it, downloaded when exported if CDN downloads are allowed; "
            "name_cut: the zone's name cut the model's, the name is its first characters and a '*' (export's assets take it as is).",
            Schema(R"({"type": "object", "required": ["install"], "properties": {"install": {"type": "string"}, "names": )" + OptArr +
                   R"(, "contains": )" + OptArr + R"(, "kinds": )" + OptArr + R"(, "game": )" + OptStr + ", " + PageProps + "}}"),
            Schema(R"({"type": "object", "properties": {"game": {"type": "string"}, "assets": {"type": "integer"},
                "missing": {"type": "array", "items": {"type": "string"}}, "note": {"type": "string"}, )" + PageOut + "}}"),
            Annotations(true), FindAssets });
        T.push_back({ "graywolf_estimate", "Estimate an export's size",
            "The size an export of these zones would write, as GrayWolf's Load Game panel estimates it (a sample of each kind is "
            "measured: can take a minute). zones: as graywolf_list_zones names them.",
            Schema(R"({"type": "object", "required": ["install", "zones"], "properties": {"install": {"type": "string"},
                "zones": {"type": "array", "items": {"type": "string"}}, "kinds": )" + OptArr + R"(, "game": )" + OptStr + "}}"),
            Schema(R"({"type": "object", "properties": {"game": {"type": "string"}, "bytes": {"type": "integer"},
                "text": {}, "kinds": {"type": "object"}}})"),
            Annotations(true), Estimate });
        T.push_back({ "graywolf_export", "Export assets or zones",
            "Export from an install's zones into <output root>/<out_name>/<game>/, through GrayWolf's own export (what the Load "
            "Game panel runs). zones: as graywolf_list_zones names them (find an asset's zone with graywolf_find_assets). assets: "
            "only these, \"kind:name\" (\"model:wpn_t7_ar_standard\", \"image:i_x\"); else kinds (default model, anim, image, "
            "sound) and name_filter (substrings, or an in-game name, a weapon's, an operator's, a level's: AK-27). Formats: model_format (cast, semodel, xmodel_export, glb, ...; several allowed), "
            "anim_format (cast, seanim, xanim_export, xanim_bin), image_format (png, tga, dds), audio_format (opus, wav, flac). "
            "xanim_bin (Black Ops III mod tools) needs xanim_rig: the model (.xmodel_bin, .xmodel_export) the anims' GDT entries "
            "name, on whose skeleton every frame is posed. Black Ops III mod tools: material_gdt (material/image GDT entries), sound_aliases (alias CSV beside the audio), map_radiant (a map's "
            ".map). decompile: scripts decompiled (kind script). with_heads: each character's body also joined with its head "
            "(models/<body>+<head>/, one skeleton). with_pieces: a character the game dresses with separate models (armour, helmet) also "
            "whole beside its body, models/<body>/<body>_COMPLETE_LOD0: the file to open. model_images: each model's textures also linked into models/<model>/images/ "
            "(true or \"on\", the default), into one folder per material, models/<model>/images/<material>/ (\"material\"), or not "
            "(false or \"off\"); the images themselves stay in <out>/<game>/images/. image_lists: each model material's "
            "<material>_images.txt (texture role and file), unset = the saved setting. What the assets need from other zones (textures, rigs) is pulled "
            "too. A whole level takes minutes: wait=false returns a job id at once, followed with graywolf_export_status (a "
            "client taking MCP tasks can run it as a task instead). One export runs at a time. Games whose full-size images are on "
            "their CDN (graywolf_game_info: cdn_images): downloaded as the cdn_images setting says; when it is ask, the user is "
            "asked once (MCP elicitation) and the answer saved; else the result counts the images left at a lower size.",
            Schema(R"({"type": "object", "required": ["install", "zones", "out_name"], "properties": {
                "install": {"type": "string"}, "zones": {"type": "array", "items": {"type": "string"}}, "out_name": {"type": "string"},
                "game": )" + OptStr + R"(, "assets": )" + OptArr + R"(, "kinds": )" + OptArr + R"(, "name_filter": )" + OptArr + R"(,
                "limit": {"type": ["integer", "null"], "default": null},
                "model_format": )" + OptArr + R"(, "anim_format": )" + OptArr + R"(, "xanim_rig": )" + OptStr + R"(,
                "image_format": )" + OptStr + R"(, "audio_format": )" + OptStr + R"(,
                "material_gdt": {"type": ["boolean", "null"], "default": null}, "split_maps": {"type": ["boolean", "null"], "default": null},
                "model_images": {"type": ["boolean", "string"], "enum": [true, false, "on", "off", "material"], "default": true},
                "image_lists": {"type": ["boolean", "null"], "default": null},
                "sound_aliases": {"type": "boolean", "default": false},
                "map_radiant": {"type": "boolean", "default": false}, "decompile": {"type": "boolean", "default": false},
                "with_heads": {"type": "boolean", "default": true},
                "with_pieces": {"type": "boolean", "default": true},
                "languages": )" + OptStr + R"(,
                "pull_dependencies": {"type": "boolean", "default": true}, "wait": {"type": "boolean", "default": true}}})"),
            Schema(R"({"type": "object", "properties": {"job": {"type": "string"}, "state": {"type": "string"}, "out": {"type": "string"},
                "files": {"type": "integer"}, "bytes": {"type": "integer"}}})"),
            Annotations(false), Export });
        T.back().TaskSupport = true;
        const std::string JobIn = R"({"type": "object", "required": ["job"], "properties": {"job": {"type": "string"}}})";
        const std::string JobOut = R"({"type": "object", "properties": {"job": {"type": "string"}, "state": {"type": "string"}}})";
        T.push_back({ "graywolf_export_status", "An export's status",
            "Where an export started with wait=false is: running/done/failed/cancelled, the zone it is on, the files and bytes "
            "written so far; once done, the counts per kind, failures, unresolved dependencies and some of the files written.",
            Schema(JobIn), Schema(JobOut), Annotations(true), ExportStatus });
        T.push_back({ "graywolf_export_cancel", "Cancel an export", "Stop a running export (what it wrote so far stays).",
            Schema(JobIn), Schema(JobOut), Annotations(false), ExportCancel });
        T.push_back({ "graywolf_preview_model", "Preview a model",
            "A rendered PNG of one model (shaded and textured, software renderer), to check it is the right one before exporting "
            "it: the model alone is exported from the zone into a scratch folder under the output root, then drawn.",
            Schema(R"({"type": "object", "required": ["install", "zone", "model"], "properties": {
                "install": {"type": "string"}, "zone": {"type": "string"}, "model": {"type": "string"}, "game": )" + OptStr + "}}"),
            Json(), Annotations(false), PreviewModel });
        T.push_back({ "graywolf_game_info", "What a game exports",
            "Without game: every game id GrayWolf reads, its title, the kinds it exports and whether its full-size images are on "
            "its CDN. With game: each kind it exports with the formats it is written in, the game's settings (their values, "
            "default, the kinds they concern, the graywolf_export argument for each), and for a CDN game the cdn_images setting "
            "now. Read off GrayWolf's own readers, so it is what an export of this build does.",
            Schema(R"({"type": "object", "properties": {"game": )" + OptStr + "}}"),
            Schema(R"({"type": "object", "properties": {"games": {"type": "array", "items": {"type": "object"}}}})"),
            Annotations(true), GameInfo });
        T.push_back({ "graywolf_read_text", "Read text assets",
            "The text of a zone's assets of one kind, returned here (nothing kept on disk): localize (localized strings, a CSV "
            "of key and text; names are the keys, none for the whole zone's), rawfile (rawfiles, Lua sources), data (string "
            "tables as CSV) or script (scripts; decompile: decompiled to source as an export's are). names: whole asset names; "
            "else name_filter (substrings) and limit (assets, default 20). The files follow one another, each under a "
            "'=== <file> ===' line; a binary file (compiled, not decompiled) is only listed. Paged: at most max_bytes (default "
            "60000) from offset; truncated and next_offset say what is left (pages of one read are kept a while).",
            Schema(R"({"type": "object", "required": ["install", "zone", "kind"], "properties": {
                "install": {"type": "string"}, "zone": {"type": "string"},
                "kind": {"type": "string", "enum": ["localize", "rawfile", "data", "script"]}, "game": )" + OptStr + R"(,
                "names": )" + OptArr + R"(, "name_filter": )" + OptArr + R"(, "limit": {"type": "integer", "default": 20},
                "decompile": {"type": "boolean", "default": false},
                "offset": {"type": "integer", "default": 0}, "max_bytes": {"type": "integer", "default": 60000}}})"),
            Schema(R"({"type": "object", "properties": {"game": {"type": "string"}, "zone": {"type": "string"}, "files": {"type": "array"},
                "total_bytes": {"type": "integer"}, "offset": {"type": "integer"}, "returned_bytes": {"type": "integer"},
                "truncated": {"type": "boolean"}, "next_offset": {"type": ["integer", "null"]}, "text": {"type": "string"}}})"),
            Annotations(true), ReadText });
        T.push_back({ "graywolf_asset_info", "Describe assets",
            "Details of named assets of a zone: model (bones and their names, LOD count, each LOD's meshes, vertices and faces, "
            "the materials with their techset and image names), image (width, height, format, mips, cube), sound (duration, "
            "rate, channels, bits, encoding), anim (frames, fps, duration, bones and their names, type). assets: 1 to 20 "
            "\"kind:name\". The assets are exported alone into a scratch folder under the output root, read back and deleted.",
            Schema(R"({"type": "object", "required": ["install", "zone", "assets"], "properties": {
                "install": {"type": "string"}, "zone": {"type": "string"}, "assets": {"type": "array", "items": {"type": "string"}},
                "game": )" + OptStr + R"(, "max_bones": {"type": "integer", "default": 300}}})"),
            Schema(R"({"type": "object", "properties": {"game": {"type": "string"}, "zone": {"type": "string"},
                "assets": {"type": "array", "items": {"type": "object"}}}})"),
            Annotations(true), AssetInfo });
        return T;
    }

    // Output root: --out, else GRAYWOLF_MCP_OUT, else the mcp_out setting, else
    // %LOCALAPPDATA%\GrayWolf\mcp: per user, writable without rights, never synced (OneDrive
    // moves Documents) nor swept like %TEMP%.
    fs::path PickOutRoot(const CliOptions& Options)
    {
        std::wstring Root = Wide(Options.Out);
        std::vector<wchar_t> Buf(32768);
        if (Root.empty() && GetEnvironmentVariableW(L"GRAYWOLF_MCP_OUT", Buf.data(), (DWORD)Buf.size())) Root = Buf.data();
        if (Root.empty()) Root = Wide(SettingsManager::GetSetting("mcp_out", ""));
        if (!Root.empty()) return FullPath(fs::path(Root));
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", Buf.data(), (DWORD)Buf.size())) return FullPath(fs::path(Buf.data()) / L"GrayWolf" / L"mcp");
        GetTempPathW((DWORD)Buf.size(), Buf.data());
        return FullPath(fs::path(Buf.data()) / L"graywolf-mcp");
    }
}

bool IsMcpRun(int argc, char** argv)
{
    for (int I = 1; I < argc; I++)
        if (std::string(argv[I]) == "mcp") return true;
    return false;
}

int RunMcp(const CliOptions& Options)
{
    // No update code runs in mcp mode, and the children are told so too (GRAYWOLF_NO_UPDATE).
    SetEnvironmentVariableW(L"GRAYWOLF_NO_UPDATE", L"1");
    std::vector<wchar_t> Self(32768);
    GetModuleFileNameW(nullptr, Self.data(), (DWORD)Self.size());
    g_Exe = fs::path(std::wstring(Self.data()));
    g_OutRoot = PickOutRoot(Options);
    if (!Options.CdnDir.empty()) g_CdnDir = CdnObjects::Dir();
    if (!Options.TempDir.empty()) g_TempDir = TempFolder::Dir();
    if (const std::string Problem = TempFolder::Problem(); !Problem.empty()) Mcp::Log(Problem);
    std::error_code Ec;
    fs::create_directories(g_OutRoot, Ec);

    // Every child joins this job: killed when the server ends, even by a crash (the handle closes).
    g_Job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
    Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_Job, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits));

    Mcp::ServerInfo Info;
    Info.Name = "graywolf";
    Info.Title = "GrayWolf";
    Info.Version = Updater::AppVersion();
    Info.Instructions =
        "GrayWolf extracts Call of Duty assets (models, anims, images, sounds, maps, scripts) from the games' files, offline. "
        "Start with graywolf_list_installs, then graywolf_list_zones or graywolf_find_assets (by asset name) for an install, "
        "then graywolf_export. graywolf_game_info says what a game exports and with which options; graywolf_read_text "
        "returns text assets (strings, rawfiles, string tables, scripts) and graywolf_asset_info an asset's details without "
        "exporting it. Exports write under " + Utf8(g_OutRoot) + ". For Black Ops III mod tools use model_format "
        "xmodel_export, anim_format xanim_bin with xanim_rig (the anims' model), and material_gdt / "
        "sound_aliases.";
    Mcp::Log("mcp: GrayWolf " + Info.Version + ", output root " + Utf8(g_OutRoot));

    const int Code = Mcp::Serve(Info, Tools(), [] {
        // the client is gone: cancel every export, kill every child, give the job threads a moment
        {
            std::lock_guard<std::mutex> G(g_JobsLock);
            for (auto& [Id, J] : g_Jobs) J->Cancel.Fire();
        }
        TerminateJobObject(g_Job, 1);
        for (int I = 0; I < 100 && g_JobThreads > 0; I++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    });
    if (g_JobThreads > 0) ExitProcess((UINT)Code);
    CloseHandle(g_Job);
    return Code;
}

void AddMcpCommands(CliCommandBuilders& B)
{
    B["mcp"] = [](CLI::App& App, CliOptions& Options) {
        App.add_subcommand("mcp", "Serve GrayWolf's tools to an AI agent over stdio (Model Context Protocol): "
                                  "claude mcp add graywolf -- <path>\\GrayWolf.exe mcp. Exports go under --out, else "
                                  "GRAYWOLF_MCP_OUT, else the mcp_out setting, else %LOCALAPPDATA%\\GrayWolf\\mcp")
            ->callback([&Options] { Options.Mcp = true; });
    };
}
