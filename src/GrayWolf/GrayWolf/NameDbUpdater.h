#pragma once

#include <string>
#include <vector>

// Downloads and converts echo000/cod-name-db's CSV hash lists (github.com/echo000/cod-name-db)
// into the .wni files this codebase's per-game LoadStringCache/PerformInitialSetup code already
// expects under package_index\ - nothing there changes, this just puts the files in place. The
// repo's own CSV names don't always match the expected .wni names (a "v2" suffix vs. prefix,
// "strings" vs. "string") - see the mapping table in the .cpp, not a filename-matching scheme.
namespace NameDbUpdater
{
    // One CSV -> .wni conversion, and its outcome.
    struct FileResult
    {
        std::string WniName;   // "fnv1a_ximages" (no extension)
        bool Downloaded = false;
        bool Converted = false;
        size_t Entries = 0;
        std::string Error;     // set when Downloaded or Converted is false
    };

    // Downloads every mapped CSV from the repo's default branch, merges each into its .wni file
    // under OutputDir (created if missing; the names the file already holds are kept, the CSV's
    // win for a hash both give), and returns one FileResult per mapped file - callers
    // decide what counts as an acceptable partial failure (a network hiccup on one file
    // shouldn't discard the rest). OutputDir is normally <app dir>\package_index.
    std::vector<FileResult> Update(const std::string& OutputDir);

    // Same "hash,name" CSV -> .wni conversion as Update above, but for a file already on disk -
    // no download. Used to bring in a hash database built outside this codebase (a GPU cracking
    // session's own output, say) the same way a downloaded one is brought in. WniName is the
    // output stem (no extension) under OutputDir.
    FileResult ConvertLocalCsv(const std::string& CsvPath, const std::string& WniName,
                               const std::string& OutputDir);

    // hash-slinging-slasher (github.com/KingslayerKyle/hash-slinging-slasher): the names its
    // contributors recovered for Black Ops 4 to Modern Warfare 4, every asset type (effects,
    // technique sets, Lua files... which cod-name-db has no table for). Two files, one per hash
    // family, written whole each time (a name gone upstream goes here too) and loaded before the
    // cod-name-db files, whose names win for a key both give:
    // - HashSlingerTreyarch: Black Ops 4 and Cold War, FNV-1a 64 from 0xCBF29CE484222325;
    // - HashSlingerIw: MWII, MWIII, Black Ops 6 and 7, Modern Warfare 4, FNV-1a 64 from
    //   0x47F5817A5EF961BA (their sound aliases from 0xCBF29CE484222325).
    // Every row's name is hashed under its game's rule and kept only when it gives the row's key
    // (whole, or masked to 63 or 60 bits); it is kept under its 63-bit hash.
    inline constexpr const char* HashSlingerTreyarch = "hash_slinger.wni";
    inline constexpr const char* HashSlingerIw = "hash_slinger_v2.wni";

    struct HashSlingerResult
    {
        bool Converted = false;
        size_t Files = 0, Rows = 0, Rejected = 0;
        size_t Treyarch = 0, Iw = 0;          // unique names written to each file
        std::vector<std::string> Counts;      // "<game> <type> <rows> <kept>", one per game and type
        std::vector<std::string> Rejects;     // the first rows that do not hash to their key
        std::string Error;
    };

    // Reads a checkout of the repository (all_names/<game>/<type>.txt and
    // submissions/<who>[_<GAME>]_<stamp>/<type>_<stamp>.txt, "<hex key>,<name>" lines; a submission
    // without a game is tried under both families) and writes the two files under OutputDir.
    HashSlingerResult ImportHashSlinger(const std::string& Checkout, const std::string& OutputDir);

    // The rule a row of Game's Type is checked by: its FNV-1a 64 of the lower-case name gives Key,
    // whole or masked to 63 or 60 bits. Game is the repository's tag ("blkops04"); false for an
    // unknown game. Set Out to the name's 63-bit hash and Iw to its family when it does.
    bool HashSlingerVerifies(const std::string& Game, const std::string& Type, uint64_t Key,
                             const std::string& Name, uint64_t& Out, bool& Iw);
}
