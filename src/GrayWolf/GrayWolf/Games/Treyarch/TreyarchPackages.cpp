#include "stdafx.h"

#include "Games/Treyarch/TreyarchPackages.h"

#include "CoDFileSystem.h"
#include "CoDPackageCache.h"
#include "KeptFiles.h"
#include "StageClock.h"

#include <wolff/Packages.h>

#include <filesystem>
#include <memory>
#include <mutex>
#include <regex>

namespace TreyarchPackages
{
    namespace
    {
        CoDFileSystem* FileSystemOf(CoDPackageCache* Packages)
        {
            return Packages != nullptr ? Packages->GetFileSystem() : nullptr;
        }

        // the fast files pulled (or found) in a cache folder, each with its patch: used now
        void MarkUsed(const std::vector<std::string>& Files, const char* PatchExtension)
        {
            for (const std::string& F : Files)
            {
                KeptFiles::Used(F);
                KeptFiles::Used(std::filesystem::path(F).replace_extension(PatchExtension));
            }
        }

        // A title's folder of a Call of Duty HQ install (cod24, cod26, sp26...) whose packages are
        // also shared from the HQ folder above it: that folder, else Install as it is
        std::string PackageRoot(const std::string& Install)
        {
            namespace fs = std::filesystem;
            const fs::path P = fs::path(Install).lexically_normal();
            const fs::path Dir = P.has_filename() ? P : P.parent_path();
            if (!std::regex_match(Dir.filename().string(), std::regex("(cod|sp)\\d\\d", std::regex::icase))) return Install;
            std::error_code Ec;
            for (const auto& E : fs::directory_iterator(Dir.parent_path(), fs::directory_options::skip_permission_denied, Ec))
                if (E.is_regular_file(Ec) && E.path().extension() == ".xsub") return Dir.parent_path().string();
            return Install;
        }
    }

    std::vector<std::string> ListFastFiles(CoDPackageCache* Packages)
    {
        return wolff::Packages::ListFastFiles(FileSystemOf(Packages));
    }

    std::vector<std::string> ExtractFastFiles(CoDPackageCache* Packages, const std::string& Pattern,
                                              const std::string& CacheDir, std::string& Error, const char* PatchExtension)
    {
        auto Out = wolff::Packages::ExtractFastFiles(FileSystemOf(Packages), Pattern, CacheDir, Error, PatchExtension);
        MarkUsed(Out, PatchExtension);
        return Out;
    }

    bool ExtractZones(CoDPackageCache* Packages, const std::string& Install, const std::vector<std::string>& Names,
                      const std::string& CacheDir, std::vector<std::string>& Out, std::string& Error, const char* PatchExtension)
    {
        const bool Ok = wolff::Packages::ExtractZones(FileSystemOf(Packages), Install, Names, CacheDir, Out, Error, PatchExtension);
        MarkUsed(Out, PatchExtension);
        return Ok;
    }

    std::string CommonZoneFile(const std::string& Zone, const std::string& Name, CoDPackageCache* Packages, const std::string& CacheDir)
    {
        std::error_code Ec;
        std::string Error;
        std::string Ff = (std::filesystem::path(Zone).parent_path() / (Name + ".ff")).string();
        if (std::filesystem::exists(Ff, Ec)) return Ff;
        const auto Pulled = Packages ? ExtractFastFiles(Packages, Name + ".ff", CacheDir, Error) : std::vector<std::string>();
        return Pulled.empty() ? std::string() : Pulled.front();
    }

    std::shared_ptr<CoDPackageCache> Open(const std::string& Install, const char* Format, Factory Make)
    {
        // not CoDAssets' package cache: that one is the served zone's, set under the session lock
        // (this runs on the index's workers too, while a served zone's readers read it)
        static std::mutex Lock;
        static std::string Opened;
        static std::shared_ptr<CoDPackageCache> Kept;
        const StageClock::Stage Timed("package tables");
        std::lock_guard<std::mutex> Guard(Lock);
        const std::string Root = PackageRoot(Install);
        const std::string Key = Root + '\n' + Format;
        if (Kept && Opened == Key) return Kept;
        std::shared_ptr<CoDPackageCache> C = Make();
        C->LoadPackageCacheAsync(Root);
        C->WaitForPackageCacheLoad();
        if (C->GetFileSystem() == nullptr) return nullptr;
        Kept = std::move(C);
        Opened = Key;
        return Kept;
    }
}
