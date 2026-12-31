#include "stdafx.h"

#include "UserFolder.h"

#include "FileSystems.h"
#include "Strings.h"

#include <format>
#include <stdexcept>

std::filesystem::path UserFolder::Of(const std::string& Setting)
{
    std::filesystem::path P;
    try { P = Strings::ToUnicodeString(Setting); }
    catch (const std::range_error&) { P = Setting; }
    if (P.has_root_name() && !P.has_root_directory()) P = P.root_name() / L"/" / P.relative_path();   // "E:"
    if (P.is_relative()) P = std::filesystem::path(FileSystems::GetApplicationPath()) / P;
    P = P.lexically_normal();
    return P.has_filename() || !P.has_relative_path() ? P : P.parent_path();
}

std::string UserFolder::Utf8(const std::filesystem::path& P) { return Strings::ToNormalString(P.wstring()); }

bool UserFolder::Same(const std::filesystem::path& A, const std::filesystem::path& B)
{
    return _wcsicmp(A.c_str(), B.c_str()) == 0;
}

std::string UserFolder::Obstacle(const std::filesystem::path& Dir, bool Files)
{
    const auto Why = [](DWORD Error) -> std::string {
        switch (Error)
        {
        case ERROR_ACCESS_DENIED: return "access is denied";
        case ERROR_WRITE_PROTECT: return "it is write-protected";
        case ERROR_NOT_READY: return "the drive is not ready";
        case ERROR_INVALID_NAME: return "it is not a folder's name";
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
        const DWORD Access = FILE_ADD_SUBDIRECTORY | (Files && At == Dir ? FILE_ADD_FILE : 0);
        const HANDLE H = CreateFileW(At.c_str(), Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (H == INVALID_HANDLE_VALUE) return Why(GetLastError());
        CloseHandle(H);
        return std::string();
    }
}
