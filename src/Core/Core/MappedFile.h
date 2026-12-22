#pragma once

// A file read in place: mapped whole and read-only until destroyed (moved, never copied). What the
// tables kept on disk are read through: the packages' tables, the name and install indexes, the
// material books.

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>

class MappedFile
{
public:
    MappedFile() = default;
    ~MappedFile() { Close(); }
    MappedFile(MappedFile&& O) noexcept : File(O.File), View(O.View), Bytes(O.Bytes)
    {
        O.File = INVALID_HANDLE_VALUE;
        O.View = nullptr;
        O.Bytes = 0;
    }
    MappedFile& operator=(MappedFile&& O) noexcept
    {
        if (this != &O)
        {
            Close();
            File = O.File, View = O.View, Bytes = O.Bytes;
            O.File = INVALID_HANDLE_VALUE, O.View = nullptr, O.Bytes = 0;
        }
        return *this;
    }
    MappedFile(const MappedFile&) = delete;
    MappedFile& operator=(const MappedFile&) = delete;

    // false when it is missing, empty or does not map (another one held before is let go)
    bool Open(const std::filesystem::path& Path)
    {
        Close();
        // the handle is kept as long as the view: without it, another process renaming a new file over this one frees it,
        // and the pages not read yet read as zeros, with no error
        File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER Size{};
        const HANDLE Map = GetFileSizeEx(File, &Size) && Size.QuadPart > 0 ? CreateFileMappingW(File, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
        if (Map != nullptr)
        {
            View = MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(Map);
        }
        if (View == nullptr)
        {
            Close();
            return false;
        }
        Bytes = (size_t)Size.QuadPart;
        return true;
    }
    void Close()
    {
        if (View != nullptr) UnmapViewOfFile(View);
        if (File != INVALID_HANDLE_VALUE) CloseHandle(File);
        File = INVALID_HANDLE_VALUE;
        View = nullptr;
        Bytes = 0;
    }

    const uint8_t* data() const { return static_cast<const uint8_t*>(View); }
    size_t size() const { return Bytes; }
    bool IsOpen() const { return View != nullptr; }

private:
    HANDLE File = INVALID_HANDLE_VALUE;
    void* View = nullptr;
    size_t Bytes = 0;
};
