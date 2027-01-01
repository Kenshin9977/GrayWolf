#include "stdafx.h"

#include "ImGuiFolders.h"

#include "AppLog.h"
#include "CdnObjects.h"
#include "DiskGameSizes.h"   // Sizes::Text
#include "ImGuiBlender.h"
#include "ImGuiDialogs.h"
#include "ImGuiLoadGamePanel.h"
#include "ImGuiShell.Internal.h"   // ScreenshotDir
#include "KeptFiles.h"
#include "SettingsManager.h"
#include "TempFolder.h"
#include "UiAsync.h"
#include "UserFolder.h"

#include "imgui.h"
#include "imgui_internal.h"   // GetActiveID

#include <array>
#include <atomic>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace
{
    constexpr const char* Title = "Folders";
    bool OpenAsked = false;

    // Why the folder cannot be written, said as the downloads folder's is; empty: it can. Looks at the disk: on a worker.
    std::string NotWritten(const char* Which, const std::string& Dir)
    {
        const std::filesystem::path P = UserFolder::Of(Dir);
        const std::string Why = UserFolder::Obstacle(P);
        return Why.empty() ? Why : std::format("the {} folder {} cannot be written ({}): choose another one", Which, UserFolder::Utf8(P), Why);
    }

    // The folders' sizes, added up on workers once each time the window opens (Opening), dropped when it closes
    std::atomic<unsigned> Opening{ 0 };

    bool IsLink(const std::filesystem::directory_entry& E)
    {
        const DWORD Attributes = GetFileAttributesW(E.path().c_str());
        return Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    }

    // The bytes of the files under Dir, links not followed; For: the opening they are added up for
    uint64_t BytesUnder(const std::filesystem::path& Dir, unsigned For)
    {
        namespace fs = std::filesystem;
        uint64_t Bytes = 0;
        std::error_code Ec;
        for (auto It = fs::recursive_directory_iterator(Dir, fs::directory_options::skip_permission_denied, Ec);
             !Ec && It != fs::recursive_directory_iterator() && For == Opening.load(); It.increment(Ec))
        {
            std::error_code Unread;
            if (It->is_directory(Unread))
            {
                if (IsLink(*It)) It.disable_recursion_pending();
            }
            else if (const uint64_t Size = It->file_size(Unread); !Unread) Bytes += Size;
        }
        return Bytes;
    }

    UiAsync::Cached<uint64_t> CdnBytes;
    UiAsync::Cached<KeptFiles::Sizes> TempSizes;   // GrayWolf's own alone: Windows' folder holds every program's

    // Of's value for Dir, computed once each time the window opens. Adding: not there yet
    template <class T, class F>
    T Added(UiAsync::Cached<T>& Of, const std::string& Dir, const F& Add, bool& Adding)
    {
        const unsigned For = Opening.load();
        return Of.Get(std::to_string(For) + Dir, 1e30, [Dir, For, Add]() -> T {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);   // (a thread of its own)
            return Add(UserFolder::Of(Dir), For);
        }, &Adding);
    }
    KeptFiles::Sizes SizesIn(const std::string& Temp, bool& Counting)
    {
        const unsigned Days = KeptFiles::UnusedDays();
        return Added(TempSizes, std::to_string(Days) + "|" + Temp, [Temp, Days](const std::filesystem::path&, unsigned) { return KeptFiles::Count(UserFolder::Of(Temp), Days); }, Counting);
    }
    std::string SizeText(uint64_t Bytes, bool Adding) { return Adding ? "\xE2\x80\xA6" : DiskGame::Sizes::Text(Bytes); }

    struct Row
    {
        const char* Name;
        const char* Tip;
        std::string Path;   // as it is now, the default one included
        bool Default;
        std::function<void()> Browse;
        std::function<void(const std::string&)> Choose;   // "" for the default
        std::function<void()> Open;
        std::string Note = {};   // under it, in orange: what does not work
        std::string Size = {};   // what it holds
        const char* SizeTip = "";
    };

    void DrawRow(const Row& R)
    {
        static std::map<std::string, std::array<char, 1024>> Fields;   // what is typed, the path again once it is left
        ImGui::PushID(R.Name);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(R.Name);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", R.Tip);

        ImGui::TableNextColumn();
        auto& Field = Fields[R.Name];
        if (ImGui::GetActiveID() != ImGui::GetID("##path")) SetBuf(Field.data(), Field.size(), R.Path);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputText("##path", Field.data(), Field.size());
        if (ImGui::IsItemDeactivatedAfterEdit()) R.Choose(Field.data());
        if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) ImGui::SetTooltip("%s\n%s", R.Path.c_str(), R.Tip);
        if (!R.Note.empty()) DrawWarning(R.Note);

        ImGui::TableNextColumn();
        if (!R.Size.empty())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(R.Size.c_str());
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", R.SizeTip);
        }

        ImGui::TableNextColumn();
        if (ImGui::Button("Browse\xE2\x80\xA6")) R.Browse();
        ImGui::SameLine();
        ImGui::BeginDisabled(R.Path.empty());
        if (ImGui::Button("Open")) R.Open();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(R.Default);
        if (ImGui::Button("Use default")) R.Choose("");
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    // Asked once per temporary files folder chosen, when it can be used and is not this run's. True: start again now.
    bool AskRestart(const std::string& Temp, bool Usable, const std::string& Running)
    {
        static const char* const Ask = "Restart GrayWolf?";
        static std::string AskedFor = Temp;   // the folder at the first look: this run's
        if (Usable && Temp != AskedFor)
        {
            AskedFor = Temp;
            if (TempFolder::NeedsRestart()) ImGui::OpenPopup(Ask);
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(Ask, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return false;
        ImGui::TextUnformatted("GrayWolf has to restart to use the new temporary files folder. Restart now?");
        if (!Running.empty()) DrawWarning(Running + ": restarting stops it");
        ImGui::Spacing();
        const ImVec2 Size(ImGui::GetFontSize() * 9.0f, 0);
        CentreButtons(2, Size.x);
        const bool Now = ImGui::Button("Restart now", Size);
        ImGui::SameLine();
        if (ImGui::Button("Later", Size) || Now) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return Now;
    }

    // "Free up space": what is ticked deleted on a worker, then said beside the button
    struct FreeUpState
    {
        std::mutex Lock;
        bool Deleting = false, PreviewsGone = false;
        std::string Said;   // how it ended
    };
    FreeUpState& FreeUp = *new FreeUpState;   // (never destroyed: its worker may outlive main)

    void DeleteFiles(const std::string& Dir, const KeptFiles::Groups& Which)
    {
        FreeUp.Deleting = true;
        FreeUp.Said.clear();
        UiAsync::Run("free up space in the temporary files", [Dir, Which, Days = KeptFiles::UnusedDays()] {
            const KeptFiles::Cleaned N = KeptFiles::Free(UserFolder::Of(Dir), Days, Which);
            std::lock_guard<std::mutex> Lock(FreeUp.Lock);
            FreeUp.Deleting = false;
            FreeUp.PreviewsGone = Which.Others;
            FreeUp.Said = DiskGame::Sizes::Text(N.Gone.Bytes) + " freed";
            if (N.Stayed.Files) FreeUp.Said += ", " + DiskGame::Sizes::Text(N.Stayed.Bytes) + " in use, kept";
            TempSizes.Forget();   // counted again
        });
    }

    // The button and its window, the question itself: what each group is, its size, what deleting it costs.
    // Dir: the folder shown above. Working: a job or the index's update reads those files
    void DrawFreeUp(const std::string& Dir, bool Working)
    {
        static const char* const Window = "Free up space";
        static KeptFiles::Groups Ticked;
        std::lock_guard<std::mutex> Lock(FreeUp.Lock);
        if (ImGui::Button("Free up space\xE2\x80\xA6"))
        {
            Ticked = { true, false, false };
            TempSizes.Forget();
            ImGui::OpenPopup(Window);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Shows what GrayWolf's temporary files take and deletes what you tick");
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", FreeUp.Said.c_str());

        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(Window, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        bool Counting = false;
        const KeptFiles::Sizes N = SizesIn(Dir, Counting);
        const float Em = ImGui::GetFontSize();
        ImGui::BeginDisabled(FreeUp.Deleting);
        const auto Group = [&](const std::string& Label, bool& On, const KeptFiles::Size& Of, const char* Cost) {
            ImGui::Checkbox(Label.c_str(), &On);
            ImGui::SameLine(Em * 18.0f);
            ImGui::TextUnformatted(SizeText(Of.Bytes, Counting).c_str());
            ImGui::SameLine(Em * 23.0f);
            ImGui::TextDisabled("%s", Cost);
        };
        const unsigned Days = KeptFiles::UnusedDays();
        Group("Files unused for " + std::to_string(Days) + (Days == 1 ? " day" : " days"), Ticked.Unused, N.Unused, "made again when needed");
        Group("All other temporary files", Ticked.Others, N.Others, "the next exports will be slower once");
        Group("Game indexes", Ticked.Indexes, N.Indexes, "each game has to be read again, this takes minutes");
        ImGui::EndDisabled();
        ImGui::Spacing();
        ImGui::TextDisabled("%s", FreeUp.Deleting ? "Deleting\xE2\x80\xA6"
                                  : Counting      ? "Counting\xE2\x80\xA6"
                                  : Working       ? "GrayWolf is reading a game: wait until it is done."
                                                  : "Exports and downloads stay. A file in use stays too.");
        ImGui::Spacing();
        uint64_t Total = 0;
        size_t Files = 0;
        for (const auto& [On, Of] : { std::pair{ Ticked.Unused, N.Unused }, std::pair{ Ticked.Others, N.Others }, std::pair{ Ticked.Indexes, N.Indexes } })
            if (On) Total += Of.Bytes, Files += Of.Files;
        const ImVec2 Size(Em * 9.0f, 0);
        CentreButtons(2, Size.x);
        static bool Asked = false;   // the deletion this window started
        ImGui::BeginDisabled(FreeUp.Deleting || Counting || Working || Files == 0);
        if (ImGui::Button(((Files ? "Delete " + DiskGame::Sizes::Text(Total) : std::string("Delete")) + "###delete").c_str(), Size))
        {
            DeleteFiles(Dir, Ticked);
            Asked = true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(FreeUp.Deleting);
        const bool Cancel = ImGui::Button("Cancel", Size);
        ImGui::EndDisabled();
        if (Cancel || (Asked && !FreeUp.Deleting))
        {
            Asked = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // "Remove temporary files unused for [30] days", once a day (KeptFiles)
    void DrawUnusedDays()
    {
        bool On = SettingsManager::GetSetting("temp_cleanup", "on") != "off";
        if (ImGui::Checkbox("Remove temporary files unused for", &On)) SettingsManager::SetSetting("temp_cleanup", On ? "on" : "off");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Once a day. The game indexes, thumbnails and previews are not among them: \"Free up space\" deletes those.\n"
                              "Unticked, nothing is removed by itself.");
        ImGui::SameLine();
        static char Days[16] = {};
        if (ImGui::GetActiveID() != ImGui::GetID("##days")) SetBuf(Days, sizeof(Days), std::to_string(KeptFiles::UnusedDays()));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 3.5f);
        ImGui::InputText("##days", Days, sizeof(Days));
        if (ImGui::IsItemDeactivatedAfterEdit() && KeptFiles::DaysOf(Days)) SettingsManager::SetSetting("temp_cleanup_days", Days);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A whole number, 1 to 3650");
        ImGui::SameLine();
        ImGui::TextUnformatted("days");
    }

    // The window closed: what was being added up for it is dropped
    void Closed()
    {
        Opening++;
        std::lock_guard<std::mutex> Lock(FreeUp.Lock);
        FreeUp.Said.clear();
    }

    // True: the temporary files folder can be used, as last looked at
    bool DrawRows(LoadGamePanel& Panel)
    {
        // looked at on workers: a drive may be asleep
        static UiAsync::Cached<std::string> OutState, CdnState, TempState, ShotState;

        const std::string Out = Panel.OutputRoot();
        DrawRow({ "Exports", "What you export goes there, in a folder per game.", Out, Panel.DefaultOutput(),
                  [Out] { UiAsync::PickFolder("loadgame.output", "Select where to export to", Out); },
                  [&Panel](const std::string& Dir) { Panel.ChooseOutput(Dir); }, [Out] { ShowFolder(Out); },
                  OutState.Get(Out, 3.0, [Out] { return NotWritten("exports", Out); }) });

        const std::string Cdn = CdnObjects::Dir();
        bool CdnAdding = false;
        const uint64_t CdnSize = Added(CdnBytes, Cdn, BytesUnder, CdnAdding);
        DrawRow({ "Downloads",
                  "The images, zones and films downloaded from the games' servers.\n"
                  "Those already downloaded stay where they are and are still read from there.",
                  Cdn, CdnObjects::DefaultDir(),
                  [Cdn] { UiAsync::PickFolder("cdn.dir", "Select where to keep the downloaded images, zones and films", Cdn); },
                  [](const std::string& Dir) { CdnObjects::ChooseDir(Dir); }, [Cdn] { ShowFolder(Cdn); },
                  CdnState.Get(Cdn, 3.0, [] { return CdnObjects::DirProblem(); }),
                  SizeText(CdnSize, CdnAdding), "What was downloaded there. It is never removed by GrayWolf: Open to delete it yourself." });

        const std::string Temp = TempFolder::Dir();
        bool TempLooking = false, TempAdding = false;
        const KeptFiles::Sizes Own = SizesIn(Temp, TempAdding);
        const std::string TempProblem = TempState.Get(Temp, 3.0, [] { return TempFolder::DirProblem(); }, &TempLooking);
        DrawRow({ "Temporary files",
                  "The game indexes, extracted zones, previews and other temporary files.\n"
                  "Used from the next start. Nothing is moved: to keep what is already made, close GrayWolf and move\n"
                  "the greyhound_* folders from the old folder to the new one; else they are made again.",
                  Temp, TempFolder::DefaultDir(),
                  [Temp] { UiAsync::PickFolder("temp.dir", "Select where to keep GrayWolf's temporary files", Temp); },
                  [](const std::string& Dir) { TempFolder::ChooseDir(Dir); }, [Temp] { ShowFolder(Temp); },
                  TempFolder::Note(TempProblem), SizeText(Own.Unused.Bytes + Own.Others.Bytes + Own.Indexes.Bytes, TempAdding),
                  "GrayWolf's own files there, the game indexes included. \"Free up space\" deletes them." });

        const std::string Shots = ShellUi::ScreenshotDir();
        DrawRow({ "Screenshots", "The Viewport's screenshots (its camera button, Ctrl+Shift+S).", Shots,
                  SettingsManager::GetSetting("screenshot_dir", "").empty(),
                  [Shots] { UiAsync::PickFolder("screenshots.dir", "Select the screenshots folder", Shots); },
                  [](const std::string& Dir) { SettingsManager::SetSetting("screenshot_dir", Dir); }, [Shots] { ShowFolder(Shots); },
                  ShotState.Get(Shots, 3.0, [Shots] { return NotWritten("screenshots", Shots); }) });

        bool Looking = false;
        const std::string Exe = BlenderPath(Looking);
        DrawRow({ "Blender", "The blender.exe maps and models are opened with. By default it is looked for: the BLENDER\n"
                             "variable, Program Files, Steam, the registry, PATH.",
                  Exe, SettingsManager::GetSetting("blender_path", "").empty(), [Exe] { PickBlender(Exe); },
                  [](const std::string& File) { SettingsManager::SetSetting("blender_path", File); },
                  [Exe] { UiAsync::OpenInShell(Exe, true); }, BlenderProblem() });
        // (a folder chosen in this very frame has not been looked at: not the one just looked at)
        return !TempLooking && TempProblem.empty() && Temp == TempFolder::Dir();
    }
}

void OpenFoldersWindow() { OpenAsked = true; }

bool TakePreviewsGone()
{
    std::lock_guard<std::mutex> Lock(FreeUp.Lock);
    return std::exchange(FreeUp.PreviewsGone, false);
}

void RelaunchApp()
{
    wchar_t Exe[MAX_PATH * 4] = {};
    GetModuleFileNameW(nullptr, Exe, (DWORD)std::size(Exe));
    std::wstring Cmd = L"\"" + std::wstring(Exe) + L"\"";
    STARTUPINFOW Si{};
    Si.cb = sizeof(Si);
    PROCESS_INFORMATION Pi{};
    if (!CreateProcessW(nullptr, Cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &Si, &Pi))
    {
        AppLog::Log().warn("restart: GrayWolf could not be started again (error {})", GetLastError());
        return;
    }
    CloseHandle(Pi.hThread);
    CloseHandle(Pi.hProcess);
}

bool DrawFoldersWindow(LoadGamePanel& Panel)
{
    // (the export folder's is taken by the panel, the downloads' and the temporary files' with the download question)
    if (std::string Picked; UiAsync::Picked("screenshots.dir", Picked)) SettingsManager::SetSetting("screenshot_dir", Picked);
    if (std::string Picked; UiAsync::Picked("blender.exe", Picked)) SettingsManager::SetSetting("blender_path", Picked);

    if (std::exchange(OpenAsked, false)) ImGui::OpenPopup(Title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const float Em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(std::min(Em * 62.0f, ImGui::GetMainViewport()->WorkSize.x * 0.95f), 0));
    bool Stay = true;
    static bool WasOpen = false;
    const bool Open = ImGui::BeginPopupModal(Title, &Stay, ImGuiWindowFlags_NoResize);
    if (WasOpen && !Open) Closed();
    WasOpen = Open;
    if (!Open) return false;
    bool TempUsable = false;
    if (ImGui::BeginTable("##folders", 4, ImGuiTableFlags_SizingFixedFit))
    {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("path", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("size", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("0000 MB").x);   // a set width: nothing moves when a size comes in   // a set width: nothing moves when a size comes in
        ImGui::TableSetupColumn("buttons");
        TempUsable = DrawRows(Panel);
        ImGui::EndTable();
    }
    const bool Restart = AskRestart(TempFolder::Dir(), TempUsable, Panel.Stopped());
    ImGui::Spacing();
    DrawUnusedDays();
    ImGui::SameLine(0, Em * 2.0f);
    DrawFreeUp(TempFolder::Dir(), Panel.JobRunning() || Panel.CatchUpRunning());
    ImGui::TextDisabled("A new folder for temporary files is used from the next start. Changing a folder moves nothing.");
    ImGui::Spacing();
    CentreButtons(1, Em * 8.0f);
    if (ImGui::Button("Close", ImVec2(Em * 8.0f, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return Restart;
}
