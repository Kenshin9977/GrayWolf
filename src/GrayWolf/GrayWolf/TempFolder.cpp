#include "stdafx.h"

#include "TempFolder.h"

#include "AppLog.h"
#include "SettingsManager.h"
#include "UserFolder.h"

#include <algorithm>
#include <format>
#include <system_error>

namespace fs = std::filesystem;

namespace
{
    constexpr const char* DirSetting = "temp_dir";
    // the system's folder, for the GrayWolf a redirected one starts (it gets the TMP set here)
    constexpr const wchar_t* SystemVariable = L"GRAYWOLF_SYSTEM_TEMP";
    // Windows' own calls stop at 260 characters, and the previews' and pulled zones' names come after it
    constexpr size_t MostCharacters = 120;

    fs::path System;      // the system's folder
    fs::path Used;        // this run's
    fs::path AtStart;     // the one chosen when it started
    std::string Failed;   // why Used is not AtStart

    fs::path Folder()
    {
        const std::string Setting = SettingsManager::GetSetting(DirSetting, "");
        return Setting.empty() ? System : UserFolder::Of(Setting);
    }

    fs::path Current()
    {
        std::error_code Ec;
        fs::path P = fs::temp_directory_path(Ec);
        return Ec || P.has_filename() || !P.has_relative_path() ? P : P.parent_path();
    }

    // both, in the C runtime's copy of the environment and in the process' (what Windows and children read)
    void SetVariables(const fs::path& Dir)
    {
        _wputenv_s(L"TMP", Dir.c_str());
        _wputenv_s(L"TEMP", Dir.c_str());
    }

    // The folder as the many places that hold a path in the code page's characters can say it: its
    // short name when it has others than ASCII; empty when they cannot. It exists.
    fs::path Sayable(const fs::path& Dir)
    {
        const auto Ascii = [](const std::wstring& S) { return std::all_of(S.begin(), S.end(), [](wchar_t C) { return C < 128; }); };
        if (Ascii(Dir.wstring())) return Dir;
        wchar_t Short[MAX_PATH] = {};
        if (const DWORD N = GetShortPathNameW(Dir.c_str(), Short, MAX_PATH); N > 0 && N < MAX_PATH && Ascii(Short)) return Short;
        try
        {
            if (fs::path(Dir.string()) == Dir) return Dir;
        }
        catch (const std::system_error&) {}   // a character the code page has not
        return {};
    }

    // why Dir cannot be used, as its name, drive and rights say; empty: it can
    std::string Refusal(const fs::path& Dir)
    {
        if (const size_t N = Dir.native().size(); N > MostCharacters) return std::format("its path has {} characters, {} at most", N, MostCharacters);
        return UserFolder::Obstacle(Dir, true);
    }

    // makes Dir and has this process use it; why not otherwise
    std::string Use(const fs::path& Dir)
    {
        if (std::string Why = Refusal(Dir); !Why.empty()) return Why;
        std::error_code Ec;
        fs::create_directories(Dir, Ec);
        if (!fs::is_directory(Dir, Ec)) return "it cannot be made";
        if (std::string Why = Refusal(Dir); !Why.empty()) return Why;   // made in a folder that lets no one write files
        const fs::path Said = Sayable(Dir);
        if (Said.empty()) return "its name has characters this Windows' language settings cannot write";
        SetVariables(Said);
        if (UserFolder::Same(Current(), Said)) return {};
        SetVariables(System);   // a service's process: Windows gives it its own folder, whatever TMP says
        return "Windows does not let this process change it";
    }

    std::string Sentence(const fs::path& Dir, const std::string& Why)
    {
        return std::format("the temporary files folder {} cannot be used ({})", UserFolder::Utf8(Dir), Why);
    }
}

void TempFolder::Start(const std::string& ThisRun)
{
    wchar_t Before[MAX_PATH + 1] = {};
    if (const DWORD N = GetEnvironmentVariableW(SystemVariable, Before, (DWORD)std::size(Before)); N > 0 && N < std::size(Before)) SetVariables(Before);
    Used = System = Current();
    if (!ThisRun.empty())
    {
        std::error_code Ec;
        const fs::path Whole = fs::absolute(ThisRun, Ec);
        SettingsManager::SetRunSetting(DirSetting, UserFolder::Utf8(Ec ? fs::path(ThisRun) : Whole));
    }
    AtStart = Folder();
    if (UserFolder::Same(AtStart, System)) return;
    if (const std::string Why = Use(AtStart); !Why.empty())
    {
        Failed = Sentence(AtStart, Why) + std::format(": this run uses {} instead. Choose another one (Settings > Folders, the setting "
                                                      "temp_dir, or --temp-dir)", UserFolder::Utf8(System));
        AppLog::Log().warn("{}", Failed);
        return;
    }
    SetEnvironmentVariableW(SystemVariable, System.c_str());
    Used = AtStart;
    AppLog::Log().info("temporary files: {}", UserFolder::Utf8(Used));
}

std::string TempFolder::Problem() { return Failed; }

std::string TempFolder::ReportLines()
{
    return Failed.empty() ? std::string() : "temp_dir_problem=" + Failed + "\nwarning " + Failed + "\n";
}

std::string TempFolder::Dir() { return UserFolder::Utf8(Folder()); }

bool TempFolder::DefaultDir() { return UserFolder::Same(Folder(), System); }

void TempFolder::ChooseDir(const std::string& Utf8Dir)
{
    SettingsManager::SetSetting(DirSetting, Utf8Dir.empty() ? std::string() : UserFolder::Utf8(UserFolder::Of(Utf8Dir)));
}

bool TempFolder::NeedsRestart() { return !UserFolder::Same(Folder(), AtStart); }

std::string TempFolder::DirProblem()
{
    const fs::path Dir = Folder();
    if (UserFolder::Same(Dir, System)) return {};
    const std::string Why = Refusal(Dir);
    return Why.empty() ? Why : Sentence(Dir, Why);
}

std::string TempFolder::Note(const std::string& DirProblem)
{
    const fs::path Dir = Folder();
    if (UserFolder::Same(Dir, AtStart) && !Failed.empty()) return Failed;
    if (!DirProblem.empty() || UserFolder::Same(Dir, Used)) return DirProblem;
    return "Used from the next start of GrayWolf. Until then: " + UserFolder::Utf8(Used);
}
