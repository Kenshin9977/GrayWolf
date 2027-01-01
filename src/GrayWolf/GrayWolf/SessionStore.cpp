#include "stdafx.h"

// The Extract window's session (SessionStore.h): its files, and the thread that writes them.
#include "SessionStore.h"
#include "AppLog.h"
#include "ExportNaming.h"   // SafeFileName

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

namespace Session
{
    namespace
    {
        fs::path Env(const wchar_t* Name)
        {
            wchar_t* Value = nullptr;
            size_t Length = 0;
            fs::path Out;
            if (_wdupenv_s(&Value, &Length, Name) == 0 && Value != nullptr) Out = Value;
            std::free(Value);
            return Out;
        }

        fs::path Root()
        {
            if (const fs::path Set = Env(L"GRAYWOLF_SESSION"); !Set.empty()) return Set;
            fs::path Local = Env(L"LOCALAPPDATA");
            if (Local.empty()) Local = fs::temp_directory_path();
            return Local / "GrayWolf" / "session";
        }

        fs::path ViewFile() { return Root() / "view.json"; }
        fs::path PicksFile(const std::string& Game) { return Root() / ("picks-" + ExportNaming::SafeFileName(Game) + ".json"); }

        // on the disk before it takes the file's name: a power cut leaves the old file or the new one
        bool WriteDurably(const fs::path& Path, const std::string& Content)
        {
            std::error_code Ec;
            fs::create_directories(Path.parent_path(), Ec);
            fs::path Temp = Path;
            Temp += "." + std::to_string(GetCurrentProcessId()) + ".tmp";
            const HANDLE File = CreateFileW(Temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (File == INVALID_HANDLE_VALUE) return false;
            DWORD Written = 0;
            const bool Ok = WriteFile(File, Content.data(), (DWORD)Content.size(), &Written, nullptr) && Written == Content.size()
                            && FlushFileBuffers(File);
            CloseHandle(File);
            // (a scanner may hold the old file open for a moment)
            for (int Attempt = 0; Ok && Attempt < 20; Attempt++)
            {
                if (MoveFileExW(Temp.c_str(), Path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            DeleteFileW(Temp.c_str());
            return false;
        }

        // writes the latest content asked for each file; what a newer one replaces is never written
        class Writer
        {
        public:
            ~Writer()
            {
                {
                    std::lock_guard<std::mutex> Lock(M);
                    Stop = true;
                }
                Wake.notify_all();
                if (Thread.joinable()) Thread.join();
            }

            void Put(const fs::path& Path, std::string Content)
            {
                std::lock_guard<std::mutex> Lock(M);
                Pending[Path] = std::move(Content);
                if (!Thread.joinable()) Thread = std::thread([this] { Run(); });
                Wake.notify_all();
            }

            void Flush()
            {
                std::unique_lock<std::mutex> Lock(M);
                Idle.wait(Lock, [this] { return Pending.empty() && !Writing; });
            }

        private:
            void Run()
            {
                std::unique_lock<std::mutex> Lock(M);
                for (;;)
                {
                    Wake.wait(Lock, [this] { return Stop || !Pending.empty(); });
                    if (Pending.empty()) return;   // stopping, all written
                    const auto Next = Pending.extract(Pending.begin());
                    Writing = true;
                    Lock.unlock();
                    if (!WriteDurably(Next.key(), Next.mapped()))
                        AppLog::Log().warn("session: {} could not be saved", Next.key().string());
                    Lock.lock();
                    Writing = false;
                    Idle.notify_all();
                }
            }

            std::mutex M;
            std::condition_variable Wake, Idle;
            std::map<fs::path, std::string> Pending;
            std::thread Thread;
            bool Stop = false, Writing = false;
        };

        Writer& Out()
        {
            static Writer W;
            return W;
        }

        std::set<fs::path> Unreadable;   // there but not readable: never written over

        // false: none to read
        bool Read(const fs::path& Path, nlohmann::json& J)
        {
            std::error_code Ec;
            if (!fs::exists(Path, Ec)) return false;
            std::stringstream Text;
            {
                std::ifstream In(Path, std::ios::binary);
                if (!In)
                {
                    Unreadable.insert(Path);
                    AppLog::Log().warn("session: {} cannot be read, not saved over this run", Path.string());
                    return false;
                }
                Text << In.rdbuf();
            }
            J = nlohmann::json::parse(Text.str(), nullptr, false);
            if (!J.is_discarded() && J.is_object()) return true;
            // set aside, not written over
            fs::path Aside = Path;
            Aside.replace_extension("unreadable-" + std::to_string((long long)std::time(nullptr)) + ".json");
            fs::rename(Path, Aside, Ec);
            if (Ec) Unreadable.insert(Path);
            AppLog::Log().warn("session: {} is unreadable, kept as {}", Path.string(), Aside.string());
            return false;
        }

        void Write(const fs::path& Path, const nlohmann::json& J)
        {
            if (Unreadable.count(Path)) return;
            // (replace: a name in another code page must not throw here)
            Out().Put(Path, J.dump(1, ' ', false, nlohmann::json::error_handler_t::replace));
        }

        bool KindOf(const std::string& Name, DiskGame::Kind& K)
        {
            for (const auto& Info : DiskGame::Kinds)
                if (Name == Info.Name)
                {
                    K = Info.Id;
                    return true;
                }
            return false;
        }

        // ["model", "name"]; false for anything else (a kind this build has not)
        bool AssetOf(const nlohmann::json& J, DiskGame::AssetId& A)
        {
            if (!J.is_array() || J.size() != 2 || !J[0].is_string() || !J[1].is_string()) return false;
            if (!KindOf(J[0].get<std::string>(), A.K)) return false;
            A.Name = J[1].get<std::string>();
            return !A.Name.empty();
        }

        nlohmann::json AssetJson(const DiskGame::AssetId& A) { return nlohmann::json::array({ DiskGame::KindName(A.K), A.Name }); }
    }

    bool Named() { return !Env(L"GRAYWOLF_SESSION").empty(); }

    bool LoadView(View& V)
    {
        nlohmann::json J;
        if (!Read(ViewFile(), J)) return false;
        try
        {
            View Got;
            Got.Folder = J.value("folder", std::string());
            Got.Reader = J.value("reader", std::string());
            Got.Query = J.value("query", std::string());
            Got.PickedOnly = J.value("picked_only", false);
            Got.NotedOnly = J.value("noted_only", false);
            for (const auto& N : J.value("kinds_off", nlohmann::json::array()))
                if (DiskGame::Kind K; N.is_string() && KindOf(N.get<std::string>(), K)) Got.KindsOff.insert(K);
            V = std::move(Got);
            return true;
        }
        catch (const nlohmann::json::exception& Error)
        {
            AppLog::Log().warn("session: {}: {}", ViewFile().string(), Error.what());
            return false;
        }
    }

    void SaveView(const View& V)
    {
        nlohmann::json Off = nlohmann::json::array();
        for (const DiskGame::Kind K : V.KindsOff) Off.push_back(DiskGame::KindName(K));
        Write(ViewFile(), { { "version", 1 }, { "folder", V.Folder }, { "reader", V.Reader }, { "query", V.Query },
                            { "picked_only", V.PickedOnly }, { "noted_only", V.NotedOnly }, { "kinds_off", std::move(Off) } });
    }

    void LoadPicks(const std::string& Game, Picks& Kept)
    {
        Kept = {};
        nlohmann::json J;
        if (!Read(PicksFile(Game), J)) return;
        if (const auto Focus = J.find("focus"); Focus != J.end() && !AssetOf(*Focus, Kept.Focus)) Kept.Focus = {};
        const auto Read = [&](const char* Key, DiskGame::Selection& Into) {
            if (const auto List = J.find(Key); List != J.end() && List->is_array())
                for (const auto& N : *List)
                    if (DiskGame::AssetId A; AssetOf(N, A)) Into.insert(std::move(A));
        };
        Read("picks", Kept.Assets);
        Read("cleared", Kept.Cleared);
    }

    void SavePicks(const std::string& Game, const Picks& P)
    {
        const auto List = [](const DiskGame::Selection& Of) {
            nlohmann::json Out = nlohmann::json::array();
            for (const DiskGame::AssetId& A : Of) Out.push_back(AssetJson(A));
            return Out;
        };
        nlohmann::json J{ { "version", 1 }, { "game", Game }, { "picks", List(P.Assets) } };
        if (!P.Cleared.empty()) J["cleared"] = List(P.Cleared);
        if (!P.Focus.Name.empty()) J["focus"] = AssetJson(P.Focus);
        Write(PicksFile(Game), J);
    }

    void Flush() { Out().Flush(); }
}
