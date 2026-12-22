#include "stdafx.h"

#include "FileSystems.h"

#include <cstring>
#include <fstream>
#include <vector>

#include "Strings.h"

#include <Windows.h>

namespace
{
    // Empty or ASCII blanks only: a name of nothing
    bool Blank(const std::string& Value)
    {
        return Value.find_first_not_of(" \t\n\v\f\r") == std::string::npos;
    }
}

std::string FileSystems::GetFileName(const std::string& Path)
{
    if (Blank(Path)) { return ""; }

    const auto Separator = Path.find_last_of("\\/:");
    return (Separator == std::string::npos) ? Path : Path.substr(Separator + 1);
}

std::string FileSystems::GetFileNameWithoutExtension(const std::string& Path)
{
    if (Blank(Path)) { return ""; }

    const auto Name = GetFileName(Path);
    return Name.substr(0, Name.find_last_of('.'));
}

std::string FileSystems::GetFileNamePurgeExtensions(const std::string& Path)
{
    if (Blank(Path)) { return ""; }

    const auto Name = GetFileName(Path);
    return Name.substr(0, Name.find_first_of('.'));
}

std::string FileSystems::GetExtension(const std::string& Path)
{
    if (Blank(Path)) { return ""; }

    const auto Dot = Path.find_last_of(".\\/:");
    if (Dot == std::string::npos || Path[Dot] != '.' || Dot == Path.size() - 1) { return ""; }
    return Path.substr(Dot);
}

std::string FileSystems::GetDirectoryName(const std::string& Path)
{
    if (Blank(Path)) { return ""; }

    const auto IsSeparator = [](char Char) { return Char == '\\' || Char == '/'; };
    // "C:\" is a root: what is under it keeps it
    const size_t RootLength = (Path.size() > 2 && Path[1] == ':' && IsSeparator(Path[2])) ? 3 : 0;
    if (Path.size() <= RootLength) { return ""; }

    size_t End = Path.size();
    while (End > RootLength && !IsSeparator(Path[--End]));
    return Path.substr(0, End);
}

std::string FileSystems::GetApplicationPath()
{
    wchar_t Buffer[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, Buffer, MAX_PATH);
    return GetDirectoryName(Strings::ToNormalString(Buffer));
}

bool FileSystems::Replace(const std::filesystem::path& From, const std::filesystem::path& To)
{
    std::error_code Ec;
    const std::wstring Name = std::filesystem::absolute(To, Ec).make_preferred().wstring();
    const HANDLE F = Ec ? INVALID_HANDLE_VALUE
                        : CreateFileW(From.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (F != INVALID_HANDLE_VALUE)
    {
        // a POSIX rename (NTFS, Windows 10 1607): MoveFileEx refuses a file open in place elsewhere
        std::vector<uint8_t> Buffer(sizeof(FILE_RENAME_INFO) + Name.size() * sizeof(wchar_t));
        auto* Info = reinterpret_cast<FILE_RENAME_INFO*>(Buffer.data());
        Info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        Info->FileNameLength = (DWORD)(Name.size() * sizeof(wchar_t));
        std::memcpy(Info->FileName, Name.data(), Info->FileNameLength);
        constexpr auto RenameInfoEx = static_cast<FILE_INFO_BY_HANDLE_CLASS>(22);   // FileRenameInfoEx, past this project's _WIN32_WINNT
        const bool Done = SetFileInformationByHandle(F, RenameInfoEx, Info, (DWORD)Buffer.size()) != 0;
        CloseHandle(F);
        if (Done) return true;
    }
    // another file system
    return MoveFileExW(From.c_str(), To.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

bool FileSystems::WriteReplacing(const std::filesystem::path& Path, const std::function<void(std::ostream&)>& Write)
{
    std::error_code Ec;
    if (Path.has_parent_path()) std::filesystem::create_directories(Path.parent_path(), Ec);
    std::filesystem::path Temp = Path;
    Temp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
    {
        std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
        if (Out) Write(Out);
        if (!Out) Ec = std::make_error_code(std::errc::io_error);
    }
    if (!Ec && Replace(Temp, Path)) return true;
    std::filesystem::remove(Temp, Ec);
    return false;
}
