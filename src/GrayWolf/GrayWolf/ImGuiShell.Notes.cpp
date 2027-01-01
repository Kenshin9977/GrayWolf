#include "stdafx.h"

// The notes on assets (Notes.h): their file, their lookup, their text box.
#include "Notes.h"
#include "AppLog.h"
#include "ExportNaming.h"   // SafeFileName, Lower

#include "imgui.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace Notes
{
    namespace
    {
        struct Entry
        {
            Asset Of;
            std::string Text;
            long long Updated = 0;
        };

        struct Book
        {
            std::unordered_map<std::string, std::vector<Entry>> All;   // by Key, one entry per game
            std::unordered_map<int, size_t> Kinds;                     // notes per kind (Find's quick no)
            uint64_t Version = 0;
            bool Loaded = false, Dirty = false, ReadOnly = false;
            double ChangedAt = 0;
        };
        Book B;

        // a name as its exported file spells it: separators flattened, case dropped
        std::string Key(const Asset& A)
        {
            return std::to_string((int)A.Kind) + '|' + ExportNaming::Lower(ExportNaming::SafeFileName(A.Name));
        }

        bool SameGame(const std::string& A, const std::string& B_)
        {
            return A.empty() || B_.empty() || ExportNaming::Lower(A) == ExportNaming::Lower(B_);
        }

        // the entry of A's game, else one with no game (or any, for an asset with none)
        Entry* EntryOf(std::vector<Entry>& Of, const std::string& Game)
        {
            for (Entry& E : Of)
                if (ExportNaming::Lower(E.Of.Game) == ExportNaming::Lower(Game)) return &E;
            for (Entry& E : Of)
                if (SameGame(E.Of.Game, Game)) return &E;
            return nullptr;
        }

        fs::path File()
        {
            const auto Env = [](const wchar_t* Name) {
                wchar_t* Value = nullptr;
                size_t Length = 0;
                fs::path Out;
                if (_wdupenv_s(&Value, &Length, Name) == 0 && Value != nullptr) Out = Value;
                std::free(Value);
                return Out;
            };
            if (const fs::path Named = Env(L"GRAYWOLF_NOTES"); !Named.empty()) return Named;
            fs::path Root = Env(L"LOCALAPPDATA");
            if (Root.empty()) Root = fs::temp_directory_path();
            return Root / "GrayWolf" / "notes.json";
        }

        void Load()
        {
            if (B.Loaded) return;
            B.Loaded = true;
            const fs::path Path = File();
            std::error_code Ec;
            if (!fs::exists(Path, Ec)) return;
            std::ifstream In(Path, std::ios::binary);
            if (!In)
            {
                B.ReadOnly = true;   // there but not readable: never written over
                AppLog::Log().warn("notes: {} cannot be read, notes are not saved this run", Path.string());
                return;
            }
            try
            {
                const nlohmann::json J = nlohmann::json::parse(In);
                for (const auto& N : J.at("notes"))
                {
                    Entry E;
                    const std::string Kind = N.value("kind", std::string());
                    bool Known = false;
                    for (const auto& Info : DiskGame::Kinds)
                        if (Kind == Info.Name) E.Of.Kind = Info.Id, Known = true;
                    E.Of.Game = N.value("game", std::string());
                    E.Of.Name = N.value("name", std::string());
                    E.Text = N.value("text", std::string());
                    E.Updated = N.value("updated", 0ll);
                    if (!Known || E.Of.Name.empty() || E.Text.empty()) continue;
                    B.Kinds[(int)E.Of.Kind]++;
                    B.All[Key(E.Of)].push_back(std::move(E));
                }
            }
            catch (const std::exception& Error)
            {
                // set aside, not written over
                In.close();
                fs::path Aside = Path;
                Aside.replace_extension("unreadable-" + std::to_string((long long)std::time(nullptr)) + ".json");
                fs::rename(Path, Aside, Ec);
                if (Ec) B.ReadOnly = true;
                B.All.clear();
                B.Kinds.clear();
                AppLog::Log().warn("notes: {} is unreadable ({}), kept as {}", Path.string(), Error.what(), Aside.string());
            }
        }

        // written beside the file, then renamed over it
        bool Save()
        {
            if (B.ReadOnly) return true;
            nlohmann::json List = nlohmann::json::array();
            std::vector<const Entry*> Sorted;
            for (const auto& [K, Of] : B.All)
                for (const Entry& E : Of) Sorted.push_back(&E);
            std::sort(Sorted.begin(), Sorted.end(), [](const Entry* A, const Entry* C) {
                return std::tie(A->Of.Game, A->Of.Kind, A->Of.Name) < std::tie(C->Of.Game, C->Of.Kind, C->Of.Name);
            });
            for (const Entry* E : Sorted)
                List.push_back({ { "game", E->Of.Game }, { "kind", DiskGame::KindName(E->Of.Kind) }, { "name", E->Of.Name },
                                 { "text", E->Text }, { "updated", E->Updated } });
            const fs::path Path = File();
            fs::path Temp = Path;
            Temp += ".tmp";
            std::error_code Ec;
            fs::create_directories(Path.parent_path(), Ec);
            {
                std::ofstream Out(Temp, std::ios::binary | std::ios::trunc);
                // (replace: a game's name in another code page must not throw here)
                Out << nlohmann::json{ { "version", 1 }, { "notes", std::move(List) } }.dump(1, ' ', false, nlohmann::json::error_handler_t::replace);
                if (!Out.flush()) return false;
            }
            fs::rename(Temp, Path, Ec);
            return !Ec;
        }
    }

    Asset OfFile(const std::string& Path, int ShellKind, const std::string& Game, const std::string& Stem)
    {
        using DiskGame::Kind;
        static constexpr Kind Of[] = { Kind::Model, Kind::Image, Kind::Sound, Kind::Anim, Kind::Map, Kind::Fx, Kind::Video };
        Asset A{ Game, Of[std::clamp(ShellKind, 0, 6)], Stem };
        if (A.Kind == Kind::Model)
        {
            // "<name>_LOD0" is the model <name>
            const size_t At = ExportNaming::Lower(A.Name).rfind("_lod");
            if (At != std::string::npos && At > 0 && At + 4 < A.Name.size() && A.Name.find_first_not_of("0123456789", At + 4) == std::string::npos)
                A.Name.resize(At);
        }
        else if (A.Kind == Kind::Sound || A.Kind == Kind::Fx)
        {
            // these are listed by their folders under the kind's folder
            std::string P = Path;
            std::replace(P.begin(), P.end(), '\\', '/');
            const std::string Low = ExportNaming::Lower(P), Folder = "/" + DiskGame::KindFolder(A.Kind) + "/";
            size_t At = Game.empty() ? std::string::npos : Low.find("/" + ExportNaming::Lower(Game) + Folder);
            At = At != std::string::npos ? At + 1 + Game.size() : Low.find(Folder);
            if (At != std::string::npos)
            {
                A.Name = P.substr(At + Folder.size());
                const size_t Dot = A.Name.find_last_of('.');
                if (Dot != std::string::npos && A.Name.find('/', Dot) == std::string::npos) A.Name.resize(Dot);
            }
        }
        return A;
    }

    const std::string* Find(const Asset& A)
    {
        Load();
        const auto Kind = B.Kinds.find((int)A.Kind);
        if (Kind == B.Kinds.end() || Kind->second == 0) return nullptr;
        const auto It = B.All.find(Key(A));
        if (It == B.All.end()) return nullptr;
        const Entry* E = EntryOf(It->second, A.Game);
        return E ? &E->Text : nullptr;
    }

    void Set(const Asset& A, const std::string& Text)
    {
        Load();
        if (A.Name.empty()) return;
        const std::string K = Key(A);
        auto& Of = B.All[K];
        Entry* E = EntryOf(Of, A.Game);
        if (Text.empty())
        {
            if (E != nullptr)
            {
                Of.erase(Of.begin() + (E - Of.data()));
                B.Kinds[(int)A.Kind]--;
                B.Version++;
                B.Dirty = true;
                B.ChangedAt = ImGui::GetTime();
            }
            if (Of.empty()) B.All.erase(K);
            return;
        }
        if (E == nullptr)
        {
            Of.push_back({ A, {}, 0 });
            E = &Of.back();
            B.Kinds[(int)A.Kind]++;
            B.Version++;
        }
        else if (E->Text == Text) return;
        E->Text = Text;
        E->Updated = (long long)std::time(nullptr);
        B.Dirty = true;
        B.ChangedAt = ImGui::GetTime();
    }

    uint64_t Version() { Load(); return B.Version; }

    void Flush()
    {
        if (!B.Dirty) return;
        if (Save()) B.Dirty = false;
        else AppLog::Log().warn("notes: {} could not be written", File().string());
    }

    void Tick()
    {
        if (!B.Dirty || ImGui::GetTime() - B.ChangedAt < 1.0) return;
        Flush();
        B.ChangedAt = ImGui::GetTime();   // one that failed is tried again a second on
    }

    void Box(const Asset& A, const ImVec2& Size)
    {
        const std::string* Kept = Find(A);
        std::string Text = Kept ? *Kept : std::string();
        // an ID of the asset's own: the box of another asset never takes over what is being typed
        ImGui::PushID(Key(A).c_str());
        ImGui::PushID(A.Game.c_str());
        const auto Grow = [](ImGuiInputTextCallbackData* Data) {
            if (Data->EventFlag == ImGuiInputTextFlags_CallbackResize)
            {
                auto* S = static_cast<std::string*>(Data->UserData);
                S->resize((size_t)Data->BufTextLen);
                Data->Buf = S->data();
            }
            return 0;
        };
        const ImVec2 At = ImGui::GetCursorScreenPos();
        if (ImGui::InputTextMultiline("##note", Text.data(), Text.capacity() + 1, Size,
                                      ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_WordWrap, Grow, &Text))
            Set(A, std::string(Text.c_str()));
        if (ImGui::IsItemDeactivatedAfterEdit()) Flush();
        if (Text.empty() && !ImGui::IsItemActive())
        {
            const ImVec2 Pad = ImGui::GetStyle().FramePadding;
            ImGui::GetWindowDrawList()->AddText(ImVec2(At.x + Pad.x, At.y + Pad.y), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                "Write a note about this asset\xE2\x80\xA6");
        }
        ImGui::PopID();
        ImGui::PopID();
    }
}
