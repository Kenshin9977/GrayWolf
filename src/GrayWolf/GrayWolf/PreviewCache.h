#pragma once

// What Load Game keeps of its previews for the next ones, each held to a size set in
// Settings > Previews: the zones they read (in memory, parked), and the files they wrote (under
// %TEMP%\graywolf_preview), so the same preview asked again writes nothing.

#include "DiskGame.h"

#include <filesystem>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace PreviewCache
{
    inline constexpr const char* MemorySetting = "preview_cache_ram_gb";
    inline constexpr const char* DiskSetting = "preview_cache_disk_gb";
    inline constexpr int MemoryDefault = 8, MemoryMost = 256;
    inline constexpr int DiskDefault = 5, DiskLeast = 1, DiskMost = 1000;
    int MemoryGb();   // 0: no zone kept
    int DiskGb();

    std::filesystem::path Root();   // %TEMP%\graywolf_preview

    // what besides the zone and the asset decides what a preview reads and writes
    std::string Fingerprint(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options);
    // Path's size and write time, "" when it is not there
    std::string FileStamp(const std::string& Path);
    // Text as 16 hex digits, for a preview's key
    std::string Hash(const std::string& Text);

    // The zones recent previews read, the last used first. One thread at a time.
    class Zones
    {
    public:
        using Held = DiskGame::Context::HeldZone;
        // Path's kept zone, taken out of the cache; an empty one when none is
        std::shared_ptr<Held> Take(const std::string& Fingerprint, const std::string& Path);
        // Kept again (dropped when it holds no zone), the older ones let go past the memory
        // setting. KeepThis: it stays whatever the setting says (a weapon's camos being tried)
        void Put(std::shared_ptr<Held> Zone, bool KeepThis = false);
        void Clear() { Kept.clear(); }

    private:
        struct Entry
        {
            std::string Stamp;   // the zone file's, a game update's is another
            std::shared_ptr<Held> Zone;
        };
        std::list<Entry> Kept;
        std::string For;   // the fingerprint they were read with
    };

    // A preview's files, as remembered
    struct Preview
    {
        std::string Name;      // what the Assets browser selects of them
        bool Listed = false;   // Camos read
        std::vector<DiskGame::IDiskZone::CamoChoice> Camos;
    };

    // Key's preview when every file it wrote is still as it left it (marked used now)
    std::optional<Preview> Find(const std::string& Key);
    // An empty folder for a preview to write into, so that what it wrote is exactly what is there
    std::filesystem::path Staging(const std::string& GameId);
    struct Moved
    {
        std::vector<std::string> Files;   // relative to Root
        bool Whole = true;                // false: one of them could not be moved
    };
    // The staged files moved into the game's folder (one already there with the same bytes is left
    // as it is), its run log appended to that folder's
    Moved Keep(const std::filesystem::path& Staged, const std::string& GameId);
    // Files remembered, as they are now, as Key's preview
    void Remember(const std::string& Key, const std::vector<std::string>& Files, const Preview& Shown);
    // The staged files dropped, the run log kept
    void Drop(const std::filesystem::path& Staged, const std::string& GameId);
    // The oldest previews deleted while the folder is over the disk setting, never Protected's files
    void TrimDisk(const std::vector<std::string>& Protected);
}
