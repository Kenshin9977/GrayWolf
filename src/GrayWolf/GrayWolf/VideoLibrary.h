#pragma once

// The videos of one install, wherever the game keeps them: loose files (.bik .bk2 .webm .mkv .mp4),
// a Battle.net CASC storage's video files (BO4, Cold War, MW 2019, MW2 Campaign Remastered), and
// the RoQ films inside CoD 1 and 2's .pk3 / .iwd zips. Each is read as a Video::Source.
// Per-game sources: graywolf-tools/docs/video.md.

#include "VideoMedia.h"

#include <memory>
#include <string>
#include <vector>

namespace Video
{
    struct Entry
    {
        std::string Name;      // relative to the install (loose), the storage's name (CASC), or <zip>/<entry>
        uint64_t Size = 0;
        enum class Where { Loose, Casc, Zip } From = Where::Loose;
        std::string Path;      // Loose: the file; Zip: the archive
        std::string Inner;     // Zip: the entry's name
    };

    class Library
    {
    public:
        Library();
        ~Library();
        Library(const Library&) = delete;
        Library& operator=(const Library&) = delete;

        // Lists Install's videos (a walk of the install folder, a CASC storage when .build.info is there,
        // the zips of main/). False with Error when the folder does not exist.
        bool Open(const std::string& Install, std::string& Error);
        const std::vector<Entry>& Entries() const { return List; }
        bool HasCasc() const;
        // Where E is, for the user: the file, or its name inside the install or archive.
        std::string DisplayPath(const Entry& E) const;
        // E read in place (CASC: through the storage; zip: the entry inflated on first read).
        Source SourceOf(const Entry& E) const;

        // E written as stored to Root/<its name> (a zip's entry: its name inside), and with Mp4 an MP4
        // beside it (not for an .mp4; AudioTrack: which sound track, 0 the first): what video-export
        // and Load Game's export of a game's film file write
        struct SaveOptions
        {
            bool Mp4 = false;
            int AudioTrack = 0;
            Mp4Options With;
        };
        struct Saved
        {
            std::string Out, Mp4;   // the files written ("" none)
            std::string Error;      // the copy's failure (nothing written), else the MP4's ("" none)
            TranscodeResult Encoded;
        };
        Saved Save(const Entry& E, const std::filesystem::path& Root, const SaveOptions& O) const;

        struct Impl;   // public for the readers in VideoLibrary.cpp

    private:
        std::shared_ptr<Impl> P;
        std::vector<Entry> List;
    };
}
