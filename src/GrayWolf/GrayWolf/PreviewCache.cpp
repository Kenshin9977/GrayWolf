#include "stdafx.h"

#include "PreviewCache.h"

#include "ExportNaming.h"
#include "ExportWriters.h"
#include "MemoryBudget.h"
#include "SettingsManager.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>

namespace fs = std::filesystem;

namespace
{
    constexpr const char* Records = ".previews";   // one json per preview remembered
    constexpr const char* Stages = ".staging";     // one folder per running GrayWolf
    constexpr const char* RunLog = "export.log";

    std::string Utf8(const fs::path& P)
    {
        const auto U = P.generic_u8string();
        return std::string(U.begin(), U.end());
    }

    fs::path FromUtf8(const std::string& S) { return fs::path(std::u8string(S.begin(), S.end())); }

    int64_t TimeOf(const fs::path& P)
    {
        std::error_code Ec;
        const auto T = fs::last_write_time(P, Ec);
        return Ec ? 0 : (int64_t)T.time_since_epoch().count();
    }

    // a remembered path stays under Root
    bool Inside(const fs::path& Relative)
    {
        if (Relative.empty() || Relative.is_absolute() || Relative.has_root_name() || Relative.has_root_directory()) return false;
        return std::none_of(Relative.begin(), Relative.end(), [](const fs::path& Part) { return Part == ".."; });
    }

    bool SameBytes(const fs::path& A, const fs::path& B)
    {
        std::error_code Ec;
        const auto Size = fs::file_size(A, Ec);
        if (Ec || fs::file_size(B, Ec) != Size || Ec) return false;
        std::ifstream Left(A, std::ios::binary), Right(B, std::ios::binary);
        if (!Left || !Right) return false;
        std::vector<char> L(1 << 16), R(1 << 16);
        for (uintmax_t Done = 0; Done < Size;)
        {
            const auto Now = (std::streamsize)std::min<uintmax_t>(L.size(), Size - Done);
            if (!Left.read(L.data(), Now) || !Right.read(R.data(), Now)) return false;
            if (!std::equal(L.begin(), L.begin() + Now, R.begin())) return false;
            Done += (uintmax_t)Now;
        }
        return true;
    }

    void AppendLog(const fs::path& Staged, const fs::path& GameDir)
    {
        std::ifstream From(Staged / RunLog, std::ios::binary);
        if (!From || From.peek() == std::ifstream::traits_type::eof()) return;
        std::ofstream To(GameDir / RunLog, std::ios::binary | std::ios::app);
        To << From.rdbuf();
    }

    int Gigabytes(const char* Key, int Default, int Lo, int Hi)
    {
        const std::string V = SettingsManager::GetSetting(Key, std::to_string(Default));
        return V.empty() ? Default : std::clamp(std::atoi(V.c_str()), Lo, Hi);
    }

    nlohmann::json ReadRecord(const fs::path& File)
    {
        std::ifstream In(File, std::ios::binary);
        if (!In) return {};
        auto J = nlohmann::json::parse(In, nullptr, false);
        return J.is_object() && J.contains("files") && J["files"].is_array() ? J : nlohmann::json();
    }
}

namespace PreviewCache
{
    int MemoryGb() { return Gigabytes(MemorySetting, MemoryDefault, 0, MemoryMost); }
    int DiskGb() { return Gigabytes(DiskSetting, DiskDefault, DiskLeast, DiskMost); }

    fs::path Root()
    {
        std::error_code Ec;
        return fs::temp_directory_path(Ec) / "graywolf_preview";
    }

    std::string Fingerprint(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options)
    {
        std::string Out = std::string(Game.Id()) + "\n" + ExportWriters::ExeStamp() + "\n" + Options.Install + "\n" + Options.Cache + "\n" +
                          Options.Profile + "\n" + Options.AudioFormat + "\n" + Options.Languages + "\n" + Options.ActsExe + "\n" +
                          Options.GscToolExe + "\n" + Options.GameExe + "\n";
        for (const auto& [K, V] : Options.Settings) Out += K + "=" + V + "\n";
        // the saved settings a reader or writer may read itself: all but the window's own
        static constexpr const char* Window[] = { "preview_", "viewport_", "assets_", "screenshot_", "update_", "auto_update", "blender_",
                                                  "disk_zone", "disk_name_filter", "disk_out", "disk_kinds", "disk_pick_by",
                                                  "disk_reader", "game_folder" };
        for (const auto& [K, V] : SettingsManager::Snapshot())
            if (std::none_of(std::begin(Window), std::end(Window), [&](const char* P) { return K.starts_with(P); })) Out += K + "=" + V + "\n";
        return Out;
    }

    std::string FileStamp(const std::string& Path)
    {
        std::error_code Ec;
        const auto Size = fs::file_size(Path, Ec);
        return Ec ? std::string() : std::to_string(Size) + "@" + std::to_string(TimeOf(Path));
    }

    std::string Hash(const std::string& Text) { return ExportNaming::Hex16(ExportNaming::Fnv1a(Text)); }

    std::shared_ptr<Zones::Held> Zones::Take(const std::string& Fingerprint, const std::string& Path)
    {
        if (For != Fingerprint) Kept.clear(), For = Fingerprint;
        for (auto It = Kept.begin(); It != Kept.end(); ++It)
            if (It->Zone->Path == Path)
            {
                auto Zone = It->Stamp == FileStamp(Path) ? std::move(It->Zone) : nullptr;
                Kept.erase(It);
                if (Zone) return Zone;
                break;
            }
        return std::make_shared<Held>();
    }

    void Zones::Put(std::shared_ptr<Held> Zone, bool KeepThis)
    {
        if (!Zone || !Zone->Zone) return;
        Kept.remove_if([&](const Entry& E) { return E.Zone->Path == Zone->Path; });
        std::string Stamp = FileStamp(Zone->Path);
        Kept.push_front({ std::move(Stamp), std::move(Zone) });
        const uint64_t Limit = (uint64_t)MemoryGb() << 30;
        const size_t Stays = KeepThis ? 1 : 0;
        uint64_t Total = 0;
        for (const Entry& E : Kept) Total += E.Zone->Zone->Footprint();
        // past the setting, or the machine itself short of memory
        while (Kept.size() > Stays && (Total > Limit || MemoryBudget::Available() < (4ull << 30)))
        {
            Total -= std::min<uint64_t>(Total, Kept.back().Zone->Zone->Footprint());
            Kept.pop_back();
        }
    }

    std::optional<Preview> Find(const std::string& Key)
    {
        const fs::path File = Root() / Records / (Key + ".json");
        const nlohmann::json J = ReadRecord(File);
        if (J.is_null() || J["files"].empty()) return std::nullopt;
        std::error_code Ec;
        for (const auto& F : J["files"])
        {
            const fs::path Relative = FromUtf8(F.value("path", std::string()));
            if (!Inside(Relative)) return std::nullopt;
            const fs::path Full = Root() / Relative;
            const auto Size = fs::file_size(Full, Ec);
            if (Ec || Size != F.value("size", (uintmax_t)0) || TimeOf(Full) != F.value("time", (int64_t)0)) return std::nullopt;
        }
        fs::last_write_time(File, fs::file_time_type::clock::now(), Ec);
        Preview Out;
        Out.Name = J.value("name", std::string());
        Out.Listed = J.value("listed", false);
        if (J.contains("camos"))
            for (const auto& C : J["camos"])
                Out.Camos.push_back({ C.value("name", std::string()), C.value("display", std::string()), C.value("moves", false), C.value("own", false) });
        return Out;
    }

    fs::path Staging(const std::string& GameId)
    {
        std::error_code Ec;
        const fs::path All = Root() / Stages, Mine = All / std::to_string(GetCurrentProcessId());
        // left by a run that did not end its preview (a crash), a day or more ago
        for (const auto& E : fs::directory_iterator(All, Ec))
            if (std::error_code E2; fs::file_time_type::clock::now() - fs::last_write_time(E.path(), E2) > std::chrono::hours(24) && !E2)
                fs::remove_all(E.path(), E2);
        fs::remove_all(Mine / GameId, Ec);
        fs::create_directories(Mine / GameId, Ec);
        return Mine / GameId;
    }

    Moved Keep(const fs::path& Staged, const std::string& GameId)
    {
        std::error_code Ec;
        const fs::path GameDir = Root() / GameId;
        fs::create_directories(GameDir, Ec);
        std::vector<fs::path> Files;
        for (auto It = fs::recursive_directory_iterator(Staged, Ec); !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
            if (std::error_code E2; It->is_regular_file(E2) && It->path().filename() != RunLog) Files.push_back(It->path());

        Moved Out;
        for (const fs::path& File : Files)
        {
            const fs::path Under = File.lexically_relative(Staged), To = GameDir / Under;
            std::error_code E2;
            fs::create_directories(To.parent_path(), E2);
            if (!SameBytes(File, To))
            {
                fs::rename(File, To, E2);
                if (E2)
                {
                    E2.clear();
                    fs::copy_file(File, To, fs::copy_options::overwrite_existing, E2);
                    if (E2) Out.Whole = false;
                }
            }
            if (fs::exists(To, E2)) Out.Files.push_back(Utf8(fs::path(GameId) / Under));
            else Out.Whole = false;
        }
        AppendLog(Staged, GameDir);
        fs::remove_all(Staged, Ec);
        return Out;
    }

    void Remember(const std::string& Key, const std::vector<std::string>& Files, const Preview& Shown)
    {
        std::error_code Ec;
        auto Listed = nlohmann::json::array();
        for (const std::string& Path : Files)
        {
            const fs::path Full = Root() / FromUtf8(Path);
            const auto Size = fs::file_size(Full, Ec);
            if (Ec) return;
            Listed.push_back({ { "path", Path }, { "size", Size }, { "time", TimeOf(Full) } });
        }
        if (Listed.empty()) return;
        auto Camos = nlohmann::json::array();
        for (const auto& C : Shown.Camos)
            Camos.push_back({ { "name", C.Name }, { "display", C.Display }, { "moves", C.Moves }, { "own", C.Own } });
        const nlohmann::json J = { { "name", Shown.Name }, { "listed", Shown.Listed }, { "camos", Camos }, { "files", Listed } };
        fs::create_directories(Root() / Records, Ec);
        std::ofstream Record(Root() / Records / (Key + ".json"), std::ios::binary | std::ios::trunc);
        Record << J.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }

    void Drop(const fs::path& Staged, const std::string& GameId)
    {
        std::error_code Ec;
        fs::create_directories(Root() / GameId, Ec);
        AppendLog(Staged, Root() / GameId);
        fs::remove_all(Staged, Ec);
    }

    void TrimDisk(const std::vector<std::string>& Protected)
    {
        const fs::path Top = Root();
        const uint64_t Limit = (uint64_t)DiskGb() << 30;
        std::error_code Ec;

        // every preview file there, by its path under Root (the logs and our own folders apart)
        struct File
        {
            uint64_t Size = 0;
            int64_t Time = 0;
            size_t Records = 0;   // how many remembered previews wrote it
        };
        std::map<std::string, File> Files;
        uint64_t Total = 0;
        for (auto It = fs::recursive_directory_iterator(Top, fs::directory_options::skip_permission_denied, Ec);
             !Ec && It != fs::recursive_directory_iterator(); It.increment(Ec))
        {
            std::error_code E2;
            const auto Name = It->path().filename();
            if (It->is_directory(E2) && (Name == Records || Name == Stages)) { It.disable_recursion_pending(); continue; }
            if (!It->is_regular_file(E2) || It->is_symlink(E2) || Name == RunLog) continue;
            const auto Size = It->file_size(E2);
            if (E2) continue;
            Files[Utf8(It->path().lexically_relative(Top))] = { Size, TimeOf(It->path()), 0 };
            Total += Size;
        }
        if (Total <= Limit) return;

        // what goes, oldest first: a remembered preview (by when it was last used), or a file none has
        struct Unit
        {
            int64_t Time = 0;
            fs::path Record;                  // empty: a file alone
            std::vector<std::string> Holds;
        };
        std::vector<Unit> Units;
        for (const auto& E : fs::directory_iterator(Top / Records, Ec))
        {
            Unit U{ TimeOf(E.path()), E.path(), {} };
            const nlohmann::json J = ReadRecord(E.path());
            if (!J.is_null())
                for (const auto& F : J["files"])
                    if (const auto Found = Files.find(F.value("path", std::string())); Found != Files.end())
                    {
                        Found->second.Records++;
                        U.Holds.push_back(Found->first);
                    }
            Units.push_back(std::move(U));
        }
        for (const auto& [Path, F] : Files)
            if (F.Records == 0) Units.push_back({ F.Time, {}, { Path } });
        std::sort(Units.begin(), Units.end(), [](const Unit& A, const Unit& B) { return A.Time < B.Time; });

        const std::set<std::string> Stays(Protected.begin(), Protected.end());
        for (const Unit& U : Units)
        {
            if (Total <= Limit) break;
            if (std::any_of(U.Holds.begin(), U.Holds.end(), [&](const std::string& P) { return Stays.count(P) != 0; })) continue;
            for (const std::string& Path : U.Holds)
            {
                File& F = Files[Path];
                if (F.Records != 0 && --F.Records != 0) continue;   // another preview's too
                std::error_code E2;
                const fs::path Full = Top / FromUtf8(Path);
                if (!fs::remove(Full, E2) || E2) continue;
                Total -= std::min<uint64_t>(Total, F.Size);
                // and the folders it leaves empty, up to the game's
                for (fs::path Dir = Full.parent_path(); Dir.parent_path() != Top && fs::is_empty(Dir, E2) && !E2; Dir = Dir.parent_path())
                    if (!fs::remove(Dir, E2)) break;
            }
            if (!U.Record.empty())
            {
                std::error_code E2;
                fs::remove(U.Record, E2);
            }
        }
    }
}
