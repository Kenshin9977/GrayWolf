#pragma once

// Load Game's "Films" tab: the films of the game's folder wherever it keeps them (Video::Library:
// loose, CASC, zips), read off the frame. A click opens one; the shell lists it in the Library and
// plays it from where it is stored (nothing is extracted).

#include "VideoLibrary.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

class FilmList
{
public:
    struct Film
    {
        Video::Source Src;
        std::string Path;     // where it is: the file, or <install or archive>\<its name inside>
        std::string Name;     // its file name without the extension
        std::string Format;   // its extension, no dot
        uint64_t Size = 0;
        bool Show = false;    // clicked: shown at once (else only listed)
    };

    // The tab's body, Install's films listed at the first call for that folder.
    void Draw(const std::string& Install);
    // The films asked for since the last call; true when there are some.
    bool Consume(std::vector<Film>& Out);
    // Its folder is being listed, for ui-record.
    bool Listing() const { return Now && !Now->Done.load(); }
    // ui-record: the film of that name (its file name, extension or not) opened once the list is in.
    void OpenWhenListed(const std::string& Name) { Wanted = Name; }

private:
    struct Listed
    {
        std::string Install, Error;
        Video::Library Lib;
        std::vector<std::string> Lower;   // beside Lib.Entries(): the names the filter reads
        uint64_t Bytes = 0;
        std::atomic<bool> Done{ false };
    };

    void Ask(const Video::Entry& E, bool Show);
    void Filter();
    void DrawTable();

    std::shared_ptr<Listed> Now;
    std::vector<int> Rows;                // into Lib.Entries(), filtered and sorted
    std::string RowsFor = "\x01";         // the filter and sort Rows answer
    const Listed* RowsIn = nullptr;
    char Query[128]{};
    int SortColumn = 0;
    bool SortDescending = false;
    std::string Opened, Wanted;
    std::vector<Film> Asked;
};
