#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

// The files GrayWolf keeps between runs under %TEMP% (greyhound_resume, greyhound_names, ...), named
// by a hash of what they were made from: a change of it (a table, a zone, where the exe is) leaves the
// old file behind, which nothing asks for again. Those unused for temp_cleanup_days are swept here, for every such
// folder (KeptFiles.cpp lists them), unless the setting temp_cleanup is off.
namespace KeptFiles
{
    // A kept file is about to be read or written: its last access is set (at most once an hour; its time
    // written never moves, other names are made from it), so that the sweep leaves it. The first call of
    // a process starts the sweep, in the background, when none was finished for a day.
    void Used(const std::filesystem::path& File);

    // the setting temp_cleanup_days: 30 unless it holds another whole number, 1 to 3650
    unsigned UnusedDays();
    // Text as such a number, 0 for anything else
    unsigned DaysOf(const std::string& Text);

    struct Size
    {
        size_t Files = 0;
        uint64_t Bytes = 0;
    };
    // GrayWolf's own files in the temporary folder Temp, in three groups: those unused for Days, the others,
    // the game indexes. Known folders and file names alone, no link followed.
    struct Sizes { Size Unused, Others, Indexes; };
    struct Groups { bool Unused = false, Others = false, Indexes = false; };
    struct Cleaned { Size Gone, Stayed; };   // Stayed: in use, by this GrayWolf or another
    // Both list every kept file: not for the GUI's thread.
    Sizes Count(const std::filesystem::path& Temp, unsigned Days);
    // Those groups deleted (what was used in the last day stays while another GrayWolf uses Temp: it may be
    // about to read it)
    Cleaned Free(const std::filesystem::path& Temp, unsigned Days, const Groups& Which);
    // Free and Count tried on a folder made for it; empty: right
    std::string SelfTest();
}
