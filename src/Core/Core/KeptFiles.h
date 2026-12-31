#pragma once

#include <filesystem>

// The files GrayWolf keeps between runs under %TEMP% (greyhound_resume, greyhound_names, ...), named
// by a hash of what they were made from: a change of it (a table, a zone, where the exe is) leaves the
// old file behind, which nothing asks for again. Swept here, for every such folder (KeptFiles.cpp lists them),
// unless the setting temp_cleanup is off.
namespace KeptFiles
{
    // A kept file is about to be read or written: its last access is set (at most once a day; its time
    // written never moves, other names are made from it), so that the sweep leaves it. The first call of
    // a process starts the sweep, in the background, when none was finished for a day.
    void Used(const std::filesystem::path& File);
}