#include "stdafx.h"

// IwHeadList.h. The list is read by Wolff's zone format of the profile (iw8: Modern Warfare II's and
// III's {u64 type, u64 header}; iwctx: Black Ops 6's, 7's and Modern Warfare 4's {u32 FNV-1a 32 of the
// type name, u32, u64 header}), the type ids named by the profile's types. The zone is decompressed
// whole: an update patch (.fp) is a diff over the whole zone, and the walk would decompress it anyway.

#include "Games/IW/IwHeadList.h"
#include "FastFile.h"

#include <wolff/ZoneFormat.h>
#include <wolff/ZoneTables.h>

#include <memory>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace IwHeadList
{
    namespace
    {
        // each profile loaded once (its json, types and rules; no tables), nullptr when it does not load
        const wolff::ZoneTables::Profile* ProfileOf(const char* Name)
        {
            static std::mutex Lock;
            static std::unordered_map<std::string, std::unique_ptr<wolff::ZoneTables::Profile>> Loaded;
            const std::lock_guard<std::mutex> G(Lock);
            auto& P = Loaded[Name];
            if (!P)
            {
                auto Read = std::make_unique<wolff::ZoneTables::Profile>();
                std::string Error;
                if (!wolff::ZoneTables::LoadProfile(Name, *Read, Error)) return nullptr;
                P = std::move(Read);
            }
            return P.get();
        }
    }

    bool Counts(const char* Profile, const std::string& Path, const std::vector<std::pair<DiskGame::Kind, const char*>>& Types,
                std::map<DiskGame::Kind, size_t>& Out)
    {
        const wolff::ZoneTables::Profile* P = Profile != nullptr ? ProfileOf(Profile) : nullptr;
        if (P == nullptr) return false;
        const wolff::ZoneTables::IZoneFormat* Format = wolff::ZoneTables::FindZoneFormat(P->Rules.ZoneFormat);
        if (Format == nullptr) return false;
        ZoneBytes Zone;
        std::string Why;
        if (!FastFile::Decompress(Path, Zone, Why) || Zone.size() == 0) return false;
        wolff::ZoneTables::ZoneHead Head;
        try
        {
            Head = Format->Read(wolff::ByteView(Zone.data(), Zone.size()), P->Rules);
        }
        catch (const std::exception&)
        {
            return false;
        }
        // an asset whose type the profile does not know: the list is not trusted
        std::map<std::string, size_t> ByName;
        for (const auto& A : Head.Assets)
        {
            if (A.Type < 0 || (size_t)A.Type >= P->TypeNames.size()) return false;
            ByName[P->TypeNames[A.Type]]++;
        }
        for (const auto& [K, T] : Types)
        {
            const auto It = ByName.find(T);
            Out[K] = It == ByName.end() ? 0 : It->second;
        }
        return true;
    }

    const std::vector<std::pair<DiskGame::Kind, const char*>>& SideTypes()
    {
        static const std::vector<std::pair<DiskGame::Kind, const char*>> Types = {
            { DiskGame::Kind::Camo, "camo" }, { DiskGame::Kind::Video, "movie" }, { DiskGame::Kind::Model, "xmodel" } };
        return Types;
    }
}
