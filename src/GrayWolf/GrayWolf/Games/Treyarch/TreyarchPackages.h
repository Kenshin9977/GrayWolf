#pragma once

#include <memory>
#include <string>
#include <typeinfo>
#include <vector>

class CoDPackageCache;

// The Treyarch titles' streamed-data packages in a Battle.net CASC install (the fast files pulled out
// by Wolff's wolff::Packages over the cache's file system), which the live model,
// image and sound readers take streamed data from (CoDAssets' package cache while a zone holding
// them is served: ZonekitZone::ServesPackages). Each game
// names its own package format: Black Ops 4 its .xpak (XPAKCache), Cold War its .xsub (XSUBCache).
namespace TreyarchPackages
{
    // The fast file names (".ff") in the install's packages' file system (CASC), sorted.
    std::vector<std::string> ListFastFiles(CoDPackageCache* Packages);

    // Pulls the fast files matching Pattern (e.g. "*.ff", "zm_*.ff", or one file name) out of the
    // packages' file system into CacheDir, each with its update patch (PatchExtension: .fd, Modern
    // Warfare 2019's .fp) when there is one; returns the .ff paths. A file already there at the
    // same size is not extracted again.
    std::vector<std::string> ExtractFastFiles(CoDPackageCache* Packages, const std::string& Pattern,
                                              const std::string& CacheDir, std::string& Error,
                                              const char* PatchExtension = ".fd");
    // IDiskGame::ResolveZones through ExtractFastFiles: each of Names pulled into CacheDir and its
    // path added to Out; false with Error when none is (Install names the install there)
    bool ExtractZones(CoDPackageCache* Packages, const std::string& Install, const std::vector<std::string>& Names,
                      const std::string& CacheDir, std::vector<std::string>& Out, std::string& Error,
                      const char* PatchExtension = ".fd");

    // A common zone's fast file: beside Zone, else pulled from Packages into CacheDir; "" when neither has it
    std::string CommonZoneFile(const std::string& Zone, const std::string& Name, CoDPackageCache* Packages, const std::string& CacheDir);

    using Factory = std::unique_ptr<CoDPackageCache> (*)();

    // nullptr if the install cannot be opened (a title's folder of a Call of Duty HQ install, cod26,
    // opens the HQ folder, whose packages it shares). Loaded synchronously, once per install and format:
    // the last one opened is kept here, and what a caller got stays alive while it holds it (an
    // Open of another install meanwhile replaces only the one kept here)
    std::shared_ptr<CoDPackageCache> Open(const std::string& Install, const char* Format, Factory Make);

    template <class Cache>
    std::shared_ptr<CoDPackageCache> Open(const std::string& Install)
    {
        return Open(Install, typeid(Cache).name(), []() -> std::unique_ptr<CoDPackageCache> { return std::make_unique<Cache>(); });
    }
}
