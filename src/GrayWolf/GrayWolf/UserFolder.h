#pragma once

// A folder the user names for GrayWolf to write in: the downloads folder (CdnObjects.h), the
// temporary files' (TempFolder.h).

#include <filesystem>
#include <string>

namespace UserFolder
{
    // The folder a setting names (UTF-8, not empty): a relative one from the exe's folder, no
    // separator at its end
    std::filesystem::path Of(const std::string& Setting);
    std::string Utf8(const std::filesystem::path& P);
    bool Same(const std::filesystem::path& A, const std::filesystem::path& B);
    // Why nothing can be written into Dir (not made yet: into the folder it would be made in), as
    // its drive and rights say, nothing written; empty: it can. Files: files in Dir itself, not only
    // folders. A sleeping drive takes seconds to answer: not for the GUI's thread
    std::string Obstacle(const std::filesystem::path& Dir, bool Files = false);
}
