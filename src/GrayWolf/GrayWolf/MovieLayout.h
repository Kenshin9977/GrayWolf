#pragma once

// Where a game's `movie` asset keeps its film (ZonekitZone::ExportsMovies): a Bink file cut into
// package objects of one size (2 MiB), its keys in the file's order. Offsets in the asset, or in the
// stream record one of its pointers leads to.

#include <cstdint>
#include <vector>

struct MovieLayout
{
    // one encoding of the film (Black Ops 7 and Modern Warfare 4 may hold a second, smaller one)
    struct Version
    {
        int64_t Stream = -1;       // the stream record's pointer, in the asset; -1: the asset itself
        int64_t Keys = 0;          // in the stream record: the keys' pointer, their u32 count, a piece's u32 size
        int64_t Count = 0, Piece = 0;
        int64_t Size = 0;          // the file's u64 size, in the asset, or in the stream record (SizeInStream)
        bool SizeInStream = false;
    };
    const char* Type = "movie";
    std::vector<Version> Versions;
    int64_t KeyStride = 8;         // a key's entry, the key first (Black Ops 6's campaign: 0x10)
    int64_t Name = -1;             // its name's string pointer (Modern Warfare 4), else its 63-bit hash at 0 alone
    bool MayBeHdr = false;         // its films may be HDR (Bink 2 header flag 0x4, Modern Warfare 4): headers read for it
};

// One encoding of a film as a movie asset holds it: its pieces' keys, and how many of them the
// install's packages hold and how many only the game's CDN lists (ZonekitZone::MovieFilms)
struct MovieFilm
{
    std::vector<uint64_t> Keys;
    uint64_t Size = 0;
    uint32_t Piece = 0;
    size_t Here = 0, OnCdn = 0;
    bool Whole() const { return Here == Keys.size(); }
    bool Fetchable() const { return OnCdn != 0 && Here + OnCdn == Keys.size(); }
};
