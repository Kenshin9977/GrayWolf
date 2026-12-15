#pragma once

// A zone held as an object of a package rather than as a file of its own: Modern Warfare 4 keeps its
// cosmetic zones (operator bodies, heads, arms, weapon and attachment models, charms) as whole fast
// files inside its *_tr.xpak packages, their bytes in the <package>-NNNNN.xsub files beside it. Such a
// zone's path is <package .xpak>\<object key, 16 hex digits>\<name>.ff: its bytes are read from the
// package's .xsub (its own object table), or from the game's CDN for a package only it holds, and
// handed in memory to the fast file's container (Wolff), never copied to disk (a zone from the CDN
// is kept in GrayWolf's CDN cache as downloaded). What names them and lists them is the game's (Games/BO7/PackedZones.cpp); the
// engine knows only this path.

#include "FastFile.h"

#include <cstdint>
#include <string>
#include <vector>

namespace PackedZones
{
    // The path of the zone Name held as object Key of Package (an .xpak)
    std::string Path(const std::string& Package, uint64_t Key, const std::string& Name);
    // Whether Path is such a zone: its package and object key
    bool Of(const std::string& Path, std::string& Package, uint64_t& Key);
    bool Is(const std::string& Path);

    // The objects a package's .xsub files hold (those on the CDN, listed by no .xsub, left out), in
    // their tables' order; a package only the CDN holds (OnCdn): its index's
    struct Object
    {
        uint64_t Key = 0;
        uint32_t Size = 0;
    };
    bool Objects(const std::string& Package, std::vector<Object>& Out, std::string& Error);

    // A zone's bytes as decompressed: a packed zone's from its package, any other's from its file
    // (FastFile::Decompress). A zone of a package only the game's CDN holds (a *_cdn.xpak or
    // *_cdn_stub.xpak index, no .xsub: Warzone's wz26_tr_cdn) is GrayWolf's kept copy, else
    // downloaded when the CDN setting allows it (CdnObjects::Allowed: the GUI asks); otherwise an
    // Error saying it needs a download, and it is counted (NotDownloaded)
    bool Read(const std::string& Path, ZoneBytes& Zone, std::string& Error);
    // Whether a zone (its path; as an install lists it) is one only the game's CDN holds
    bool OnCdn(const std::string& Path);
    bool ListedOnCdn(const std::string& Install, const std::string& Name);
    // the zones this run did not read because they need a download it was not allowed
    size_t NotDownloaded();

    // Whether a zone as an install lists it (Name, relative to Install: <package>\<zone>.ff) is one
    // held in a package: its folder is a file. Such a zone is no level and holds no string the cipher
    // reads (as a transient .ff)
    bool Listed(const std::string& Install, const std::string& Name);
}
