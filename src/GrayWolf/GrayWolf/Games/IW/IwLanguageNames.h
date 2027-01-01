#pragma once

// A localized sound's name by its language. Black Ops 6 and 7 hash a sound by its path, codec,
// rate and language ("iw9/op/nicki/dx_op_niki_ping_..._opg2.snn.20.48000.english"), the language
// the zone's: Black Ops 7's operator voices are "english" in fra_global_stream_cfwd_mp (the name
// index's) and "english_safe" in ens_ (not in it). A hash no index knows is tried against every
// index name ending in one of the game's languages (or "all"), its last part replaced by each of
// them; a name is kept only when its hash is the asset's. The stems (86 286 of the 2.1 M names Black
// Ops 7 loads, ~10 MB) are hashed once a run (one pass over the name index); a hash is then looked
// up among them with each language undone from it (FNV-1a runs backwards): an install index asks it
// of every zone, one at a time (hashing every stem with every language took 0.3 s a zone).

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Games/IW/IwctxReaders.h"

class IwLanguageNames
{
public:
    // Languages: the game's language names, read from its executable's language table
    explicit IwLanguageNames(std::vector<std::string_view> Languages);

    // The names found for Unknown (63-bit asset hashes, IwctxReaders::AssetHash), by hash
    std::unordered_map<uint64_t, std::string> Name(const std::unordered_set<uint64_t>& Unknown);
    // Names the sounds no index named (Found[k] "xsound_<hex>", its hash Hashes[k], bit 63 ignored);
    // how many it named
    // Only, when the zone was read for a few assets alone (a preview): its sounds' names, as the asset list has them
    // (without the language), tried first with each language; the stems (5 s to gather) only for one this does not find
    size_t Rename(const std::vector<uint64_t>& Hashes, std::vector<IwctxReaders::SoundEntry>& Found, const DiskGame::Selection* Only = nullptr);

private:
    struct Stem
    {
        uint32_t At, Length;    // the stem in Pool (copied: CoDAssets::CleanUpGame clears the index)
    };
    std::string Pool;
    std::vector<std::string_view> Suffixes;    // the languages and "all"
    std::unordered_map<uint64_t, Stem> Stems;   // by the FNV-1a state after the stem ("<path>.<codec>.<rate>."), 63 bits
    std::vector<bool> Held = std::vector<bool>(1u << 22);   // by a stem's state modulo its size (512 KB): most lookups end here
    std::once_flag Built;
    void Build();
    size_t RenameAsked(const std::vector<uint64_t>& Hashes, std::vector<IwctxReaders::SoundEntry>& Found, const DiskGame::Selection& Only, bool& All) const;
};
