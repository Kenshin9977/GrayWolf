#include "stdafx.h"

// ui-test's flows: what a user does, by clicks and keys, and what they then see and get; then every screen
// the flows open, laid out at each size. A new window, dialog or menu: its flow here, its screen in Screens.
#include "UiTest.h"

#ifdef GW_UI_TESTS

#include "UiTest.Internal.h"
#include "CastExport.h"
#include "WraithModel.h"
#include "Updater.h"

#include "CdnObjects.h"
#include "GameInstalls.h"
#include "ImGuiLoadGamePanel.h"
#include "ImGuiShell.Internal.h"
#include "ImGuiTheme.h"
#include "SettingsManager.h"
#include "TempFolder.h"

#include "imgui_internal.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <thread>

namespace fs = std::filesystem;

// a check that says what the screen showed when it fails
#define SEES(Text) IM_CHECK_SILENT(Sees(Ctx, Text))

namespace
{
    UiTests::Session* S = nullptr;

    bool Sees(ImGuiTestContext* Ctx, const std::string& What, double Seconds = 5)
    {
        std::string Shown;
        if (UiTests::WaitFor(Ctx, Seconds, [&] { Shown = S->Text(Ctx); return Shown.find(What) != std::string::npos; })) return true;
        Ctx->LogError("not on the screen: \"%s\"", What.c_str());
        Ctx->LogInfo("the screen's text: %.1500s", Shown.c_str());
        return false;
    }
    bool Shows(ImGuiTestContext* Ctx, const std::string& What) { return S->Text(Ctx).find(What) != std::string::npos; }

    // The setting as the file holds it: a choice not saved is lost at the next start
    std::string Saved(const std::string& Key)
    {
        std::ifstream In(S->Folder() / "graywolf.json");
        const auto J = nlohmann::json::parse(In, nullptr, false);
        return J.is_object() && J.contains(Key) ? J[Key].get<std::string>() : std::string();
    }

    ImGuiWindow* Extract() { return ImGui::FindWindowByName(Theme::ExtractWindow); }
    ImGuiWindow* Library() { return ImGui::FindWindowByName(Theme::LibraryWindow); }
    ImGuiWindow* TopPopup()
    {
        ImGuiContext& G = *ImGui::GetCurrentContext();
        return G.OpenPopupStack.empty() ? nullptr : G.OpenPopupStack.back().Window;
    }
    bool PopupUp(const char* Name) { const ImGuiWindow* W = ImGui::FindWindowByName(Name); return W && W->WasActive && !W->Hidden; }

    void Menu(ImGuiTestContext* Ctx, const char* Path, bool OpenOnly = false)
    {
        Ctx->SetRef("##MainMenuBar");
        if (OpenOnly) Ctx->MenuAction(ImGuiTestAction_Open, Path);
        else Ctx->MenuClick(Path);
        Ctx->Yield(2);
    }

    void OpenFolders(ImGuiTestContext* Ctx)
    {
        if (!PopupUp("Folders")) Menu(Ctx, "Settings/Folders\xE2\x80\xA6");
        IM_CHECK(PopupUp("Folders"));
        Ctx->SetRef("Folders");
    }

    std::string At(const char* Row, const char* Control) { return std::format("**/{}/{}", Row, Control); }

    void Type(ImGuiTestContext* Ctx, const std::string& Ref, const std::string& Text)
    {
        Ctx->ItemInput(Ref.c_str());
        Ctx->KeyCharsReplaceEnter(Text.c_str());
        Ctx->Yield(2);
    }

    bool Same(const std::string& A, const fs::path& B)
    {
        std::error_code Ec;
        return _wcsicmp(fs::weakly_canonical(fs::path(A), Ec).c_str(), fs::weakly_canonical(B, Ec).c_str()) == 0;
    }

    // --- Settings > Folders
    // a drive letter nothing is on: a folder that cannot be made
    std::string NoDrive()
    {
        const DWORD Drives = GetLogicalDrives();
        for (char L = 'Z'; L > 'C'; L--)
            if (!(Drives & (1u << (L - 'A')))) return std::string(1, L) + ":\\graywolf\\nowhere";
        return "C:\\graywolf?\\nowhere";
    }

    // One row: a path typed, picked, opened, put back
    void Row(ImGuiTestContext* Ctx, const char* Name, const char* Setting, const std::function<std::string()>& Now, const char* File = nullptr)
    {
        const std::string Before = Now();
        fs::path Typed = S->Folder() / (std::string(Name) + " typed"), Picked = S->Folder() / (std::string(Name) + " picked");
        if (File)
            for (fs::path* P : { &Typed, &Picked })
            {
                fs::create_directories(*P);
                std::ofstream(*P /= File) << "x";
            }
        Type(Ctx, At(Name, "##path"), Typed.string());
        IM_CHECK(Same(Now(), Typed));
        IM_CHECK(Same(Saved(Setting), Typed));

        S->AnswerDialogs(Picked.string());
        Ctx->ItemClick(At(Name, "Browse\xE2\x80\xA6").c_str());
        IM_CHECK(UiTests::WaitFor(Ctx, 3, [&] { return Same(Now(), Picked); }));
        IM_CHECK(Same(Saved(Setting), Picked));
        // cancelled: nothing changes
        S->AnswerDialogs("");
        Ctx->ItemClick(At(Name, "Browse\xE2\x80\xA6").c_str());
        Ctx->Yield(3);
        IM_CHECK(Same(Now(), Picked));

        IM_CHECK(UiTests::WaitFor(Ctx, 3, [&] { return Shows(Ctx, Picked.string()); }));   // (Blender is looked for on a worker)
        S->TakeOpened();
        Ctx->ItemClick(At(Name, "Open").c_str());
        std::vector<std::string> Opened;
        IM_CHECK(UiTests::WaitFor(Ctx, 3, [&] { Opened = S->TakeOpened(); return !Opened.empty(); }));
        IM_CHECK(Same(Opened.front(), Picked));

        Ctx->ItemClick(At(Name, "Use default").c_str());
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [&] { return !Same(Now(), Picked); }));
        if (!File) IM_CHECK(Same(Now(), Before));
        // nothing to put back any more
        IM_CHECK((Ctx->ItemInfo(At(Name, "Use default").c_str()).ItemFlags & ImGuiItemFlags_Disabled) != 0);
    }

    void FolderRows(ImGuiTestContext* Ctx)
    {
        OpenFolders(Ctx);
        SEES("Temporary files");
        S->Check(Ctx, "Folders");
        Row(Ctx, "Exports", "disk_out", [] { return S->Panel().OutputRoot(); });
        Row(Ctx, "Downloads", "cdn_dir", [] { return CdnObjects::Dir(); });
        Row(Ctx, "Screenshots", "screenshot_dir", [] { return ShellUi::ScreenshotDir(); });
        Row(Ctx, "Blender", "blender_path", [] { return SettingsManager::GetSetting("blender_path", ""); }, "blender.exe");
        IM_CHECK(!PopupUp("Restart GrayWolf?"));
        Ctx->ItemClick("Close");
        IM_CHECK(UiTests::WaitFor(Ctx, 2, [] { return !PopupUp("Folders"); }));
    }

    void FolderRefused(ImGuiTestContext* Ctx)
    {
        OpenFolders(Ctx);
        const std::string Nowhere = NoDrive();
        for (const auto& [Name, Refused] : { std::pair{ "Exports", "cannot be written" }, std::pair{ "Downloads", "cannot be written" },
                                             std::pair{ "Temporary files", "cannot be used" }, std::pair{ "Screenshots", "cannot be written" },
                                             std::pair{ "Blender", "cannot be used" } })
        {
            Type(Ctx, At(Name, "##path"), Nowhere);
            SEES(Refused);
            S->Check(Ctx, std::string("Folders, ") + Name + " refused");
            // a folder that cannot be used is no reason to restart
            IM_CHECK(!PopupUp("Restart GrayWolf?"));
            Ctx->ItemClick(At(Name, "Use default").c_str());
            IM_CHECK(UiTests::WaitFor(Ctx, 5, [&] { return !Shows(Ctx, Refused); }));
        }
        Ctx->ItemClick("Close");
    }

    // Size bytes in Path, last used Days ago
    void Put(const fs::path& Path, size_t Size, int Days)
    {
        fs::create_directories(Path.parent_path());
        std::ofstream(Path, std::ios::binary) << std::string(Size, 'x');
        const HANDLE H = CreateFileW(Path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        FILETIME T;
        GetSystemTimeAsFileTime(&T);
        const uint64_t At = ((uint64_t)T.dwHighDateTime << 32 | T.dwLowDateTime) - (uint64_t)Days * 24 * 3600 * 10'000'000;
        T = { (DWORD)At, (DWORD)(At >> 32) };
        SetFileTime(H, nullptr, &T, &T);
        CloseHandle(H);
    }

    // The number of days typed: a whole one, 1 to 3650, else the last good one back. The day's own clean-up uses it.
    void FolderDays(ImGuiTestContext* Ctx)
    {
        SettingsManager::SetSetting("temp_cleanup", "off");
        OpenFolders(Ctx);
        SEES("Remove temporary files unused for");
        for (const auto& [Typed, Then] : { std::pair{ "7", "7" }, std::pair{ "0", "7" }, std::pair{ "4000", "7" }, std::pair{ "abc", "7" }, std::pair{ "", "7" },
                                           std::pair{ "3650", "3650" }, std::pair{ "30", "30" } })
        {
            Type(Ctx, "##days", Typed);
            IM_CHECK_STR_EQ(Saved("temp_cleanup_days").c_str(), Then);
            SEES(std::format("{{ {} }}", Then));
        }
        Ctx->ItemClick("Remove temporary files unused for");
        IM_CHECK_STR_EQ(Saved("temp_cleanup").c_str(), "on");
        Ctx->ItemClick("Close");
    }

    // The window watched while the sizes come in: nothing in it moves
    void FolderSizes(ImGuiTestContext* Ctx)
    {
        for (int N = 0; N < 6000; N++) Put(S->Folder() / "temp" / "greyhound_names" / "many" / std::format("{}.gwn", N), 200000, 0);   // seconds to add up, 1.1 GB
        OpenFolders(Ctx);
        const std::string Path = At("Temporary files", "##path");   // (it takes what the size leaves)
        const float Was = Ctx->ItemInfo(Path.c_str()).RectFull.Max.x;
        float Moved = 0;
        bool Waited = false;
        IM_CHECK_NO_RET(UiTests::WaitFor(Ctx, 60, [&] {
            const bool Adding = Shows(Ctx, "\xE2\x80\xA6 |");
            Waited |= Adding;
            Moved = std::max(Moved, std::abs(Ctx->ItemInfo(Path.c_str()).RectFull.Max.x - Was));
            return !Adding;
        }));
        Ctx->Yield(3);
        Moved = std::max(Moved, std::abs(Ctx->ItemInfo(Path.c_str()).RectFull.Max.x - Was));
        IM_CHECK_NO_RET(Waited);
        IM_CHECK_LT_NO_RET(Moved, 1.0f);
        S->Check(Ctx, "Folders, large sizes");
        Ctx->ItemClick("Close");
        std::error_code Ec;
        fs::remove_all(S->Folder() / "temp" / "greyhound_names" / "many", Ec);
    }

    void OpenFreeUp(ImGuiTestContext* Ctx)
    {
        OpenFolders(Ctx);
        Ctx->ItemClick("Free up space\xE2\x80\xA6");
        IM_CHECK(UiTests::WaitFor(Ctx, 2, [] { return PopupUp("Free up space"); }));
        Ctx->SetRef("Free up space");
        IM_CHECK(UiTests::WaitFor(Ctx, 60, [&] { return !Shows(Ctx, "Counting"); }));
    }

    // Each group counted, then deleted when ticked: GrayWolf's own alone
    void FolderCleanup(ImGuiTestContext* Ctx)
    {
        SettingsManager::SetSetting("temp_cleanup", "off");   // not the day's own clean-up
        SettingsManager::SetSetting("temp_cleanup_days", "30");
        const fs::path Temp = S->Folder() / "temp", Down = S->Folder() / "downloaded";
        for (const auto& E : fs::directory_iterator(Temp)) if (E.path().filename().wstring().starts_with(L"gr")) fs::remove_all(E.path());
        const fs::path Old = Temp / "greyhound_names" / "old.gwn", Zone = Temp / "greyhound_s4" / "a.ff", Patch = Temp / "greyhound_s4" / "a.fp";
        const fs::path Young = Temp / "greyhound_names" / "used.gwn", Seen = Temp / "graywolf_preview" / "bo2" / "a.dds";
        const fs::path Index = Temp / "greyhound_index" / "bo2_00000000000000aa.gwi";
        const std::vector<fs::path> Stay = { Temp / "greyhound_names" / "notes.doc", Temp / "another program" / "old.gwn", Temp / "greyhound_index" / "notes.gwi" };
        Put(Old, 3 << 20, 40);
        Put(Zone, 1 << 20, 40);
        Put(Patch, 1 << 20, 40);
        Put(Young, 2 << 20, 3);
        Put(Seen, 2 << 20, 400);   // (its age is not known: a preview is not marked as used)
        Put(Index, 6 << 20, 60);
        for (const fs::path& P : Stay) Put(P, 1000, 400);
        Put(Down / "a" / "b.bin", 7 << 20, 0);
        CdnObjects::ChooseDir(Down.string());

        OpenFolders(Ctx);
        SEES("7.0 MB");   // the downloads
        SEES("15 MB");   // what is GrayWolf's in the temporary files' folder
        S->Check(Ctx, "Folders, sizes");
        OpenFreeUp(Ctx);
        SEES("Files unused for 30 days");
        for (const char* Size : { "5.0 MB", "4.0 MB", "6.0 MB", "Delete 5.0 MB" }) SEES(Size);
        S->Check(Ctx, "Free up space");
        // the total is what is ticked, nothing to delete at nothing
        Ctx->ItemClick("Files unused for 30 days");
        IM_CHECK((Ctx->ItemInfo("###delete").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        Ctx->ItemClick("Files unused for 30 days");
        Ctx->ItemClick("Game indexes");
        SEES("Delete 11 MB");
        Ctx->ItemClick("Game indexes");
        Ctx->ItemClick("Cancel");
        Ctx->Yield(10);
        IM_CHECK(!PopupUp("Free up space"));
        IM_CHECK(fs::exists(Old) && fs::exists(Index));

        OpenFreeUp(Ctx);
        SEES("Delete 5.0 MB");   // as it opens each time
        Ctx->ItemClick("###delete");
        SEES("5.0 MB freed");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [&] { return Shows(Ctx, "10 MB"); }));   // counted again
        S->Check(Ctx, "Folders, space freed");
        IM_CHECK(!fs::exists(Old) && !fs::exists(Zone) && !fs::exists(Patch));
        IM_CHECK(fs::exists(Young) && fs::exists(Seen) && fs::exists(Index));

        // everything, one index read by another program meanwhile
        const fs::path Read = Temp / "greyhound_index" / "bo1_00000000000000bb.gwi";
        Put(Read, 1 << 20, 0);
        const HANDLE F = CreateFileW(Read.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        const HANDLE Map = CreateFileMappingW(F, nullptr, PAGE_READONLY, 0, 0, nullptr);
        const void* View = MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0);
        OpenFreeUp(Ctx);
        Ctx->ItemClick("All other temporary files");
        Ctx->ItemClick("Game indexes");
        SEES("Delete 11 MB");
        S->Check(Ctx, "Free up space, everything ticked");
        Ctx->ItemClick("###delete");
        SEES("10 MB freed");
        SEES("1.0 MB in use, kept");
        S->Check(Ctx, "Folders, space freed but a file in use");
        IM_CHECK(!fs::exists(Young) && !fs::exists(Seen) && !fs::exists(Index) && fs::exists(Read));
        UnmapViewOfFile(View);
        CloseHandle(Map);
        CloseHandle(F);
        for (const fs::path& P : Stay) IM_CHECK(fs::exists(P));
        IM_CHECK(fs::exists(Down / "a" / "b.bin"));
        Ctx->SetRef("Folders");
        Ctx->ItemClick(At("Downloads", "Use default").c_str());
        Ctx->ItemClick("Close");
        fs::remove(Read);
        SettingsManager::SetSetting("temp_cleanup", "on");
    }

    // --- Settings > Export formats
    void OpenFormats(ImGuiTestContext* Ctx)
    {
        if (!PopupUp("Export formats")) Menu(Ctx, "Settings/Export formats\xE2\x80\xA6");
        IM_CHECK(PopupUp("Export formats"));
        Ctx->SetRef("Export formats");
    }

    bool Ticked(ImGuiTestContext* Ctx, const char* Ref) { return (Ctx->ItemInfo(Ref).StatusFlags & ImGuiItemStatusFlags_Checked) != 0; }

    // Every format, whatever is ticked or picked, no game needed
    void Formats(ImGuiTestContext* Ctx)
    {
        OpenFormats(Ctx);
        for (const char* Row : { "Model format", "Anim format", "Image format", "Sound format", "With their textures" }) SEES(Row);
        S->Check(Ctx, "Export formats");
        Ctx->ComboClick("##fmtimage/TGA");
        IM_CHECK_STR_EQ(Saved("exportimg").c_str(), "TGA");
        Ctx->ComboClick("##fmtsound/FLAC (lossless, compressed)");
        IM_CHECK_STR_EQ(Saved("exportsnd").c_str(), "FLAC");
        SEES("{ Cast + Blender script }");
        SettingsManager::SetSetting("export_castmdl", "false");
        SEES("{ Blender script }");   // no "+" with nothing before it
        SettingsManager::SetSetting("export_castmdl", "true");
        IM_CHECK(Ticked(Ctx, "With their textures"));
        Ctx->ItemClick("With their textures");
        IM_CHECK_STR_EQ(Saved("exportmodelimg").c_str(), "false");
        Ctx->ItemClick("With their textures");
        IM_CHECK_STR_EQ(Saved("exportmodelimg").c_str(), "true");
        Ctx->ItemClick("Close");
        IM_CHECK(UiTests::WaitFor(Ctx, 2, [] { return !PopupUp("Export formats"); }));
        // shown again as chosen
        OpenFormats(Ctx);
        SEES("TGA");
        SEES("FLAC");
        Ctx->ComboClick("##fmtimage/PNG");
        Ctx->ComboClick("##fmtsound/Opus (default: small, lossy)");
        Ctx->ItemClick("Close");
        IM_CHECK(UiTests::WaitFor(Ctx, 2, [] { return !PopupUp("Export formats"); }));
    }

    bool AsksRestart(ImGuiTestContext* Ctx) { return UiTests::WaitFor(Ctx, 6, [] { return PopupUp("Restart GrayWolf?"); }); }

    void FolderRestart(ImGuiTestContext* Ctx)
    {
        const int Before = S->Restarts();
        OpenFolders(Ctx);
        Type(Ctx, At("Temporary files", "##path"), (S->Folder() / "temp later").string());
        IM_CHECK(AsksRestart(Ctx));
        SEES("GrayWolf has to restart to use the new temporary files folder");
        S->Check(Ctx, "Restart question");
        Ctx->SetRef("Restart GrayWolf?");
        Ctx->ItemClick("Later");
        Ctx->Yield(2);
        IM_CHECK(!PopupUp("Restart GrayWolf?"));
        IM_CHECK_EQ(S->Restarts(), Before);
        // told all the same, and not asked again for that folder
        SEES("Used from the next start of GrayWolf");
        Ctx->Yield(30);
        IM_CHECK(!PopupUp("Restart GrayWolf?"));

        Ctx->SetRef("Folders");
        Type(Ctx, At("Temporary files", "##path"), (S->Folder() / "temp now").string());
        IM_CHECK(AsksRestart(Ctx));
        Ctx->SetRef("Restart GrayWolf?");
        Ctx->ItemClick("Restart now");
        Ctx->Yield(2);
        IM_CHECK_EQ(S->Restarts(), Before + 1);
        IM_CHECK(Same(Saved("temp_dir"), S->Folder() / "temp now"));

        // back to this run's: nothing to restart for
        Ctx->SetRef("Folders");
        Ctx->ItemClick(At("Temporary files", "Use default").c_str());
        Ctx->Yield(30);
        IM_CHECK(!PopupUp("Restart GrayWolf?"));
        IM_CHECK(!TempFolder::NeedsRestart());
        Ctx->ItemClick("Close");
    }

    // --- Extract
    // No worker, and no index catching up behind: at its end a worker reads the rows again, everything is greyed
    // meanwhile and its line above the list goes, so that a click then falls on nothing or on another row
    bool Idle(ImGuiTestContext* Ctx)
    {
        int Quiet = 0;   // (frames: a worker starts the next one)
        return UiTests::WaitFor(Ctx, 300, [&] {   // seconds; minutes on a loaded machine (a thread of background priority)
            if (S->Panel().JobRunning() || S->Panel().Working() || S->Panel().CatchUpRunning()) Quiet = 0;
            else Quiet++;
            return Quiet > 5;
        });
    }

    void FocusExtract(ImGuiTestContext* Ctx)
    {
        Ctx->PopupCloseAll();
        Ctx->Yield(2);
        IM_CHECK(Extract() != nullptr);
        Ctx->WindowFocus(Extract()->ID);
        Ctx->SetRef(Extract()->ID);
        Ctx->Yield();
    }

    // no game read: the start screen, through "Change game" when one is
    void NoGame(ImGuiTestContext* Ctx)
    {
        FocusExtract(Ctx);
        if (*S->Panel().GameId())
        {
            IM_CHECK(Idle(Ctx));
            Ctx->ItemClick("**/Change game");
            Ctx->Yield(2);
            IM_CHECK(TopPopup() != nullptr);
            Ctx->SetRef(TopPopup()->ID);
            Ctx->ItemInput("##game");
            Ctx->KeyPress(ImGuiMod_Ctrl | ImGuiKey_A);
            Ctx->KeyPress(ImGuiKey_Delete);
            Ctx->KeyPress(ImGuiKey_Enter);
            IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return !*S->Panel().GameId(); }));
            FocusExtract(Ctx);
        }
        SEES("Pick a game");
        IM_CHECK(Idle(Ctx));
    }

    // the game's tile clicked; false: no install to test with (said in the report)
    bool Game(ImGuiTestContext* Ctx)
    {
        std::string Id;
        const std::string Path = S->Install(Id);
        if (Path.empty())
        {
            S->Skip(Ctx, "no small game installed (--install <folder>)");
            return false;
        }
        FocusExtract(Ctx);
        if (Id == S->Panel().GameId()) return true;
        NoGame(Ctx);
        const auto Installs = GameInstalls::Detect();   // the tiles' order
        int Tile = -1;
        for (int I = 0; I < (int)Installs.size(); I++)
            if (Same(Installs[I].Path, Path)) Tile = I;
        if (Tile >= 0) Ctx->ItemClick(std::format("$${}/##tile", Tile).c_str());
        else Type(Ctx, "##game", Path);
        if (!UiTests::WaitFor(Ctx, 15, [&] { return Id == S->Panel().GameId(); }))
            Ctx->LogInfo("the folder saved: \"%s\", the game: \"%s\"", Saved("game_folder").c_str(), S->Panel().GameId());
        IM_CHECK_RETV(Id == S->Panel().GameId(), false);
        IM_CHECK_RETV(Idle(Ctx), false);
        return true;
    }

    void Tab(ImGuiTestContext* Ctx, const char* Label)
    {
        FocusExtract(Ctx);
        Ctx->ItemClick(std::format("##pickby/{}", Label).c_str());
        Ctx->Yield(3);
    }

    void Indexed(ImGuiTestContext* Ctx)
    {
        Tab(Ctx, "By asset");
        if (!Shows(Ctx, "Not indexed yet")) return;
        Ctx->ItemClick("**/Index the install");
        // it says so while it works, unless it is done within a frame
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [&] { return Shows(Ctx, "Indexing") || Shows(Ctx, "Indexed: "); }));
        IM_CHECK(Idle(Ctx));
        SEES("Indexed: ");
        FocusExtract(Ctx);
    }

    // the box of the list's first row (not the header's, which picks them all)
    ImGuiID FirstRow(ImGuiTestContext* Ctx)
    {
        ImGuiTestItemList Items;
        Ctx->GatherItems(&Items, ImGuiTestRef(Extract()->ID));
        const auto InList = [](const ImGuiWindow* W) {
            const std::string_view Name = W->Name;
            return Name.find("##assets") != std::string_view::npos || Name.find("diskzones") != std::string_view::npos;
        };
        for (const auto& I : Items)
            if ((I.StatusFlags & ImGuiItemStatusFlags_Checkable) && std::string_view(I.DebugLabel) != "##all" && I.RectClipped.GetHeight() > 0 &&
                InList(I.Window))
                return I.ID;
        Ctx->LogError("no row in the list");
        return 0;
    }

    // the name of the list's first asset: clicked, it is highlighted, not picked
    ImGuiID FirstName(ImGuiTestContext* Ctx)
    {
        ImGuiTestItemList Items;
        Ctx->GatherItems(&Items, ImGuiTestRef(Extract()->ID));
        ImGuiTestItemInfo Box;
        for (const auto& I : Items)
            if ((I.StatusFlags & ImGuiItemStatusFlags_Checkable) && std::string_view(I.DebugLabel) == "##pick" && I.RectClipped.GetHeight() > 0) { Box = I; break; }
        for (const auto& I : Items)
            if (Box.Window && I.Window == Box.Window && I.ID != Box.ID && std::abs(I.RectFull.GetCenter().y - Box.RectFull.GetCenter().y) < 4 &&
                std::string_view(I.DebugLabel).substr(0, 2) != "##")
                return I.ID;
        Ctx->LogError("no asset in the list");
        return 0;
    }

    void Options(ImGuiTestContext* Ctx)
    {
        IM_CHECK(Idle(Ctx));
        Ctx->ItemClick("Formats & options");
        Ctx->Yield(3);
        IM_CHECK(TopPopup() != nullptr);
        Ctx->SetRef(TopPopup()->ID);
    }

    void ChooseGame(ImGuiTestContext* Ctx)
    {
        NoGame(Ctx);
        SEES("Installed games");
        S->Check(Ctx, "Extract, no game");
        if (!Game(Ctx)) return;
        std::string Id;
        IM_CHECK(Same(Saved("game_folder"), S->Install(Id)));
        S->Check(Ctx, "Extract, not indexed");
    }

    void SearchAssets(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        S->Check(Ctx, "Extract, by asset");
        Type(Ctx, "**/##assetquery", "zzzz-no-such-asset");
        const std::string None = S->Text(Ctx);
        Type(Ctx, "**/##assetquery", "a");
        IM_CHECK(S->Text(Ctx) != None);
        // picked, counted, let go
        Ctx->ItemClick(FirstRow(Ctx));
        SEES("1 asset picked");
        S->Check(Ctx, "Extract, an asset picked");
        Ctx->ItemClick("**/Clear##picks");
        SEES("Nothing picked yet");
        Type(Ctx, "**/##assetquery", "");
    }

    void ChooseOptions(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Tab(Ctx, "By asset");
        Options(Ctx);
        S->Check(Ctx, "Formats & options");
        Type(Ctx, "##settingssearch", "opus");
        SEES("Sound");
        S->Check(Ctx, "Formats & options, searched");
        Ctx->ItemClick("Clear##settingssearch");
        // the same folder as Settings > Folders'
        const fs::path Out = S->Folder() / "exports";
        Type(Ctx, "##diskoutdir", Out.string());
        IM_CHECK(Same(S->Panel().OutputRoot(), Out));
        IM_CHECK(Same(Saved("disk_out"), Out));
        Ctx->PopupCloseAll();
    }

    void ByZone(ImGuiTestContext* Ctx)
    {
        S->Panel().ChooseOutput((S->Folder() / "exports").string());
        Tab(Ctx, "By zone \\/ map");
        IM_CHECK(Idle(Ctx));
        FocusExtract(Ctx);
        IM_CHECK(Sees(Ctx, "| Maps |", 60));   // the levels' names, read once behind the list
        IM_CHECK(Idle(Ctx));
    }

    // The last result whole: on a short panel, its first line alone is shown
    void WholeResult(ImGuiTestContext* Ctx) { if (Shows(Ctx, "[ More ]")) Ctx->ItemClick("**/###more"); }

    // By zone, the first zone alone exported
    void ExportFirstZone(ImGuiTestContext* Ctx)
    {
        Tab(Ctx, "By zone \\/ map");
        IM_CHECK(Idle(Ctx));
        FocusExtract(Ctx);
        const ImGuiID Row = FirstRow(Ctx);
        if (!Shows(Ctx, "1 zone picked")) Ctx->ItemClick(Row);
        Ctx->ItemClick("**/###diskexport");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
        IM_CHECK(Idle(Ctx));
        Ctx->ItemClick(Row);
    }

    // Every zone exporting: long enough to be stopped
    void StartAllZones(ImGuiTestContext* Ctx)
    {
        Tab(Ctx, "By zone \\/ map");
        IM_CHECK(Idle(Ctx));
        FocusExtract(Ctx);
        Ctx->ItemClick("**/##all");
        Ctx->ItemClick("**/###diskexport");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
    }

    // A map picked: its files are among what a first export writes, and a choice without them is said
    void FirstMap(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        ByZone(Ctx);
        Options(Ctx);
        for (const char* Kind : { "**/Models", "**/Images", "**/Maps" }) IM_CHECK_NO_RET(Ticked(Ctx, Kind));
        IM_CHECK(!Ticked(Ctx, "**/Sounds"));
        IM_CHECK(!Shows(Ctx, "{ + "));   // no choice starts with "+"
        S->Check(Ctx, "Formats & options, by zone");
        if (Ticked(Ctx, "**/Maps")) Ctx->ItemClick("**/Maps");
        IM_CHECK(Saved("disk_kinds").find("map") == std::string::npos);
        FocusExtract(Ctx);
        IM_CHECK(!Shows(Ctx, "Maps is not ticked"));   // nothing picked yet
        const ImGuiID Map = FirstRow(Ctx);   // (the maps are first)
        Ctx->ItemClick(Map);
        SEES("Maps is not ticked");
        S->Check(Ctx, "Extract, a map without Maps");
        Ctx->ItemClick("**/Tick Maps");
        IM_CHECK(!Shows(Ctx, "Maps is not ticked"));
        IM_CHECK(Saved("disk_kinds").find("map") != std::string::npos);
        Ctx->ItemClick(Map);
    }

    // What was chosen before and still acts on this export: said beside Export, cleared there
    void KeptChoices(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        ByZone(Ctx);
        const ImGuiID Zone = FirstRow(Ctx);
        Ctx->ItemClick(Zone);
        IM_CHECK(!Shows(Ctx, "Name filter"));
        IM_CHECK(!Shows(Ctx, "last time"));   // ticked just now
        Options(Ctx);
        Type(Ctx, "**/##disknamefilter", "tree,rock");
        FocusExtract(Ctx);
        SEES("Name filter: tree,rock");
        S->Check(Ctx, "Extract, a name filter");
        // the zones ticked as a start finds them: in the settings
        const std::string Key = std::string("disk_zones_") + S->Panel().GameId(), Ticks = Saved(Key);
        IM_CHECK(!Ticks.empty());
        Ctx->ItemClick(Zone);
        SettingsManager::SetSetting(Key, Ticks);
        Ctx->ItemClick("**/###readzones");
        IM_CHECK(Idle(Ctx));
        SEES("1 zone picked");
        SEES("Ticked last time");
        S->Check(Ctx, "Extract, kept from last time");
        Ctx->ItemClick("**/Clear##namefilter");
        IM_CHECK(!Shows(Ctx, "Name filter: "));
        IM_CHECK_STR_EQ(Saved("disk_name_filter").c_str(), "");
        Ctx->ItemClick("**/Clear##zones");
        SEES("Nothing picked yet");
        IM_CHECK_STR_EQ(Saved(Key).c_str(), "");
    }

    size_t FilesIn(const fs::path& Dir)
    {
        std::error_code Ec;
        size_t Files = 0;
        for (const auto& E : fs::recursive_directory_iterator(Dir, Ec)) Files += E.is_regular_file(Ec);
        return Files;
    }

    // A row highlighted, nothing picked: Export takes it. A model, with its textures and without.
    void ExportHighlighted(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        const fs::path With = S->Folder() / "with", Without = S->Folder() / "without";
        Type(Ctx, "**/##assetquery", "airborne");   // a model with textures
        IM_CHECK(Idle(Ctx));
        Ctx->Yield(5);
        Ctx->ItemClick(FirstName(Ctx));   // (the models are first)
        SEES("Export this asset");
        S->Check(Ctx, "Extract, a row highlighted");
        for (const auto& [Out, Off] : { std::pair{ With, false }, std::pair{ Without, true } })
        {
            S->Panel().ChooseOutput(Out.string());
            if (Off)
            {
                OpenFormats(Ctx);
                Ctx->ItemClick("With their textures");
                Ctx->ItemClick("Close");
            }
            FocusExtract(Ctx);
            Ctx->ItemClick("**/###diskexport");
            IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
            IM_CHECK(Idle(Ctx));
            SEES("1 asset exported");
            WholeResult(Ctx);
            IM_CHECK(Shows(Ctx, "without textures") == Off);
            S->Check(Ctx, Off ? "Extract, exported without textures" : "Extract, exported a highlighted row");
        }
        SettingsManager::SetSetting("exportmodelimg", "true");
        // still highlighted, still not picked
        SEES("Export this asset");
        IM_CHECK(!Shows(Ctx, "Picked (1)"));
        Ctx->ItemClick("**/Dismiss");
        Type(Ctx, "**/##assetquery", "");
        IM_CHECK_GT((int)FilesIn(With), (int)FilesIn(Without));
    }

    void ExportZone(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        const fs::path Out = S->Folder() / "exports";
        S->Panel().ChooseOutput(Out.string());
        Tab(Ctx, "By zone \\/ map");
        IM_CHECK(Idle(Ctx));
        FocusExtract(Ctx);
        S->Check(Ctx, "Extract, by zone");
        // nothing picked: Export waits, and says for what
        IM_CHECK((Ctx->ItemInfo("**/###diskexport").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        SEES("Pick a map or a zone above to export it");
        Ctx->ItemClick(FirstRow(Ctx));
        SEES("1 zone picked");
        Ctx->ItemClick("**/###diskexport");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
        IM_CHECK(Idle(Ctx));
        SEES("Show in Library");
        S->Check(Ctx, "Extract, exported");
        std::error_code Ec;
        size_t Files = 0;
        for (const auto& E : fs::recursive_directory_iterator(Out / S->Panel().GameId(), Ec)) Files += E.is_regular_file(Ec);
        Ctx->LogInfo("%d files exported", (int)Files);
        IM_CHECK_GT((int)Files, 0);

        S->TakeOpened();
        WholeResult(Ctx);
        Ctx->ItemClick("**/Open folder");
        IM_CHECK(UiTests::WaitFor(Ctx, 3, [&] { const auto O = S->TakeOpened(); return !O.empty() && Same(O.front(), Out / S->Panel().GameId()); }));
        if (Shows(Ctx, "[ Less ]")) Ctx->ItemClick("**/###more");
        Ctx->ItemClick("**/Show in Library");
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [] { return !S->Shell().Catalog.Walking() && !S->Shell().Catalog.Models.empty(); }));
        IM_CHECK(Library() && !Library()->Hidden);
        S->Check(Ctx, "Library");
    }

    // Everything deleted with the game's list open: its index is in use, and stays; the game goes on working
    void FreeUpWithGame(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        IM_CHECK(Idle(Ctx));
        const size_t Rows = S->Panel().AssetsListed();
        IM_CHECK_GT((int)Rows, 0);
        OpenFreeUp(Ctx);
        Ctx->ItemClick("All other temporary files");
        Ctx->ItemClick("Game indexes");
        Ctx->ItemClick("###delete");
        SEES("freed");
        SEES("in use, kept");
        S->Check(Ctx, "Folders, space freed with a game open");
        Ctx->SetRef("Folders");
        Ctx->ItemClick("Close");
        // the same game searched, previewed, listed again and exported
        FocusExtract(Ctx);
        Tab(Ctx, "By zone \\/ map");
        Ctx->ItemClick("**/###readzones");
        IM_CHECK(Idle(Ctx));
        Tab(Ctx, "By asset");
        IM_CHECK(!Shows(Ctx, "Not indexed yet"));
        IM_CHECK_EQ((int)S->Panel().AssetsListed(), (int)Rows);
        S->Panel().ChooseOutput((S->Folder() / "after").string());
        Type(Ctx, "**/##assetquery", "airborne");
        Ctx->ItemClick(FirstName(Ctx));
        Ctx->ItemClick("**/###diskexport");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
        IM_CHECK(Idle(Ctx));
        SEES("1 asset exported");
        Ctx->ItemClick("**/Dismiss");
        Type(Ctx, "**/##assetquery", "");
    }

    // The two logs and their folder, by the same words from the Help menu, the options and a result
    void Logs(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        const auto Opens = [&](const std::string& End) {
            std::vector<std::string> O;
            if (UiTests::WaitFor(Ctx, 3, [&] { O = S->TakeOpened(); return !O.empty(); }) && O.front().ends_with(End)) return true;
            Ctx->LogError("opened: \"%s\", not %s", O.empty() ? "" : O.front().c_str(), End.c_str());
            return false;
        };
        S->Panel().ChooseOutput((S->Folder() / "logged").string());
        S->TakeOpened();
        // no export there yet: said, not opened
        Menu(Ctx, "Help", true);
        S->Check(Ctx, "Menu Help, no export yet");
        Ctx->SetRef(TopPopup()->ID);
        IM_CHECK((Ctx->ItemInfo("Export log").ItemFlags & ImGuiItemFlags_Disabled) != 0);
        Ctx->PopupCloseAll();
        Menu(Ctx, "Help/App log");
        IM_CHECK(Opens("GrayWolfLog.txt"));
        Menu(Ctx, "Help/Open log folder");
        IM_CHECK(!S->TakeOpened().empty() || UiTests::WaitFor(Ctx, 3, [] { return !S->TakeOpened().empty(); }));
        ExportFirstZone(Ctx);
        WholeResult(Ctx);
        SEES("[ Export log ]");
        Ctx->ItemClick("**/Export log");
        IM_CHECK(Opens("export.log"));
        Options(Ctx);
        for (const char* Word : { "Export folder", "[ Export log ]", "[ App log ]" }) SEES(Word);
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [&] { return (Ctx->ItemInfo("Export log##diskout").ItemFlags & ImGuiItemFlags_Disabled) == 0; }));
        Ctx->ItemClick("Export log##diskout");
        IM_CHECK(Opens("export.log"));
        Ctx->PopupCloseAll();
        UiTests::WaitFor(Ctx, 4, [] { return false; });   // (looked for every few seconds)
        Menu(Ctx, "Help/Export log");
        IM_CHECK(Opens("export.log"));
        FocusExtract(Ctx);
        Ctx->ItemClick("**/Dismiss");
    }

    // One word for one thing, and where the formats are, when they apply
    void Words(ImGuiTestContext* Ctx)
    {
        NoGame(Ctx);
        SEES("Look for games again");
        IM_CHECK_NO_RET(!Shows(Ctx, "Rescan"));
        if (!Game(Ctx)) return;
        ByZone(Ctx);   // (by asset, the picks' formats alone)
        Options(Ctx);
        SEES("For every game, from the next export");
        IM_CHECK_NO_RET(!Shows(Ctx, "Session log"));
        S->Check(Ctx, "Formats & options, when they apply");
        ByZone(Ctx);
        SEES("Read the list again");
        IM_CHECK_NO_RET(!Shows(Ctx, "Rescan"));
        IM_CHECK_NO_RET(!Shows(Ctx, "| 0 B"));   // an archive's size is the file's
        S->Check(Ctx, "Extract, by zone, sizes");
        OpenFolders(Ctx);
        IM_CHECK_NO_RET(!Shows(Ctx, "Change\xE2\x80\xA6"));
        Ctx->ItemClick("Close");
        // a setting for a repository of one's own: not shown for the public one
        Menu(Ctx, "Settings/Updates", true);
        IM_CHECK_NO_RET(!Shows(Ctx, "GitHub CLI"));
        IM_CHECK_NO_RET(Shows(Ctx, "development build"));   // (the tests are in no other)
        S->Check(Ctx, "Menu Updates");
        Ctx->PopupCloseAll();
        const std::string Repo = SettingsManager::GetSetting("update_repo", "");
        SettingsManager::SetSetting("update_repo", "someone/else");
        Menu(Ctx, "Settings/Updates", true);
        SEES("GitHub CLI");
        Ctx->PopupCloseAll();
        SettingsManager::SetSetting("update_repo", Repo);
    }

    // A folder without a game, after a game: said so, and no card of the game before
    void NoGameThere(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        const std::string Title = S->Panel().GameId();
        const fs::path Empty = S->Folder() / "no game here";
        fs::create_directories(Empty);
        Ctx->ItemClick("**/Change game");
        Ctx->Yield(2);
        Ctx->SetRef(TopPopup()->ID);
        Type(Ctx, "##game", Empty.string());
        SEES("No game found there");
        Ctx->PopupCloseAll();
        Ctx->Yield(3);
        S->Check(Ctx, "Extract, no game in the folder");
        IM_CHECK_STR_EQ(S->Panel().GameId(), "");
        SEES("No game found there");
        Ctx->Yield(4);
        const ImGuiWindow* Panel = Extract();
        IM_CHECK_LT_NO_RET(Panel->ScrollMax.y - Panel->Scroll.y, 2.0f);   // it is the last line: on the screen
        SEES("Pick a game");
        FocusExtract(Ctx);
        Type(Ctx, "##game", "");
    }

    // The picks of a game, another game looked at, back: still picked
    void PicksKept(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        std::string Id, Other;
        const std::string Path = S->Install(Id);
        for (const auto& I : GameInstalls::Detect())
            if (Other.empty() && I.DiskId != Id && (I.DiskId == "cod1" || I.DiskId == "cod2" || I.DiskId == "cod4" || I.DiskId == "waw")) Other = I.Path;
        if (Other.empty()) return S->Skip(Ctx, "no second small game installed");
        IM_CHECK(Idle(Ctx));
        Ctx->ItemClick(FirstRow(Ctx));
        SEES("1 asset picked");
        const auto Goto = [&](const std::string& Folder) {
            FocusExtract(Ctx);
            Ctx->ItemClick("**/Change game");
            Ctx->Yield(2);
            Ctx->SetRef(TopPopup()->ID);
            Type(Ctx, "##game", Folder);
            Ctx->PopupCloseAll();
            Ctx->Yield(5);
            IM_CHECK(Idle(Ctx));
        };
        Goto(Other);
        IM_CHECK(Id != S->Panel().GameId());
        IM_CHECK(!Shows(Ctx, "1 asset picked"));   // the other game's are its own
        Goto(Path);
        SEES("1 asset picked");
        S->Check(Ctx, "Extract, picks kept");
        Ctx->ItemClick(FirstRow(Ctx));
        SEES("Nothing picked yet");
    }

    // The index being updated behind: the list neither moves nor greys, whatever the frame a click comes in
    void ListStill(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Tab(Ctx, "By asset");
        if (Shows(Ctx, "Not indexed yet"))
        {
            Ctx->ItemClick("**/Index the install");
            IM_CHECK(UiTests::WaitFor(Ctx, 300, [] { return S->Panel().AssetsListed() > 100 && !S->Panel().JobRunning(); }));
        }
        IM_CHECK(Idle(Ctx));
        // what is updated behind taken away (the files are in use: renamed), then asked for again
        std::vector<fs::path> Side;
        for (const auto& E : fs::directory_iterator(S->Folder() / "temp" / "greyhound_index"))
            if (const std::string Name = E.path().filename().string(); Name.find(".gwi.side") != std::string::npos && !Name.ends_with(".lock")) Side.push_back(E.path());
        for (const auto& P : Side) fs::rename(P, fs::path(P) += ".old");
        Tab(Ctx, "By zone \\/ map");
        const char* const Read = Ctx->ItemExists("**/###readzones") ? "**/###readzones" : "**/Rescan##diskzones";
        Ctx->ItemClick(Read);
        IM_CHECK(Idle(Ctx));
        Tab(Ctx, "By asset");
        for (const char* What : { "List the sounds and effects", "List the sounds", "List the effects" })
            if (!S->Panel().CatchUpRunning() && Shows(Ctx, std::format("[ {} ]", What))) Ctx->ItemClick(std::format("**/{}", What).c_str());
        float First = 0, Most = 0;
        int Grey = 0, Frames = 0, Updating = 0;
        const auto Look = [&] {
            const ImGuiID Row = FirstRow(Ctx);
            const ImGuiTestItemInfo I = Row ? Ctx->ItemInfo(Row, ImGuiTestOpFlags_NoError) : ImGuiTestItemInfo();
            Frames++;
            Updating += S->Panel().CatchUpRunning();
            if (!I.ID) { Grey++; return; }
            if (First == 0) First = I.RectFull.Min.y;
            Most = std::max(Most, std::abs(I.RectFull.Min.y - First));
            Grey += (I.ItemFlags & ImGuiItemFlags_Disabled) != 0;
        };
        bool Captured = false;
        UiTests::WaitFor(Ctx, 300, [&] {
            Look();
            if (!Captured && S->Panel().CatchUpRunning() && Frames > 5) { Captured = true; S->Check(Ctx, "Extract, index being updated"); }
            return !S->Panel().CatchUpRunning() && !S->Panel().JobRunning();
        });
        for (int N = 0; N < 10; N++) { Ctx->Yield(); Look(); }
        Ctx->LogInfo("%d frames, %d while updating, %d greyed, moved by %.0f px", Frames, Updating, Grey, Most);
        if (Updating == 0) S->Skip(Ctx, "this game's index has nothing to update behind (--install a Call of Duty 4 or later)");
        IM_CHECK_EQ_NO_RET(Grey, 0);
        IM_CHECK_LT_NO_RET(Most, 1.0f);
        S->Check(Ctx, "Extract, index updated");
    }

    // A preview: marked in the Library, exported from the Viewport
    void Preview(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        IM_CHECK(Idle(Ctx));
        S->Panel().ChooseOutput((S->Folder() / "previewed").string());
        Type(Ctx, "**/##assetquery", "airborne");
        Ctx->ItemDoubleClick(FirstName(Ctx));
        IM_CHECK(UiTests::WaitFor(Ctx, 60, [] { return S->Shell().Selected >= 0; }));
        IM_CHECK(Idle(Ctx));
        Ctx->WindowFocus(Library()->ID);
        Ctx->Yield(5);
        Ctx->SetRef(Library()->ID);
        Type(Ctx, "**/##filter", "airborne");
        const bool Grid = S->Shell().Assets.GridView;
        S->Shell().Assets.GridView = false;
        SEES("preview airborne");
        S->Check(Ctx, "Library, a preview");
        S->Shell().Assets.GridView = true;
        S->Check(Ctx, "Library, a preview in the grid");
        S->Shell().Assets.GridView = Grid;
        Type(Ctx, "**/##filter", "");
        Ctx->SetRef("Viewport");
        Ctx->ItemClick("**/Export");
        IM_CHECK(UiTests::WaitFor(Ctx, 5, [] { return S->Panel().JobRunning(); }));
        IM_CHECK(Idle(Ctx));
        IM_CHECK_GT((int)FilesIn(S->Folder() / "previewed"), 0);
        FocusExtract(Ctx);
        SEES("1 asset exported");
        S->Check(Ctx, "Extract, a preview exported");
        Ctx->ItemClick("**/Dismiss");
        Type(Ctx, "**/##assetquery", "");
    }

    // A character in pieces, as an export leaves it: its body shows it whole, a piece says whose it is, and the same
    // model in two folders (a preview and an export) is drawn once
    void WholeCharacter(ImGuiTestContext* Ctx)
    {
        const auto Write = [](const fs::path& Dir, const std::string& Name, int Triangles) {
            fs::create_directories(Dir);
            WraithModel M;
            M.AssetName = Name + "_LOD0";
            M.AddBone().TagName = "tag_origin";
            M.AddMaterial().MaterialName = "mtl_" + Name;
            WraithSubmesh& Mesh = M.AddSubmesh();
            Mesh.AddMaterial(0);
            for (int T = 0; T < Triangles; T++)
            {
                for (int V = 0; V < 3; V++)
                {
                    WraithVertex& P = Mesh.AddVertex();
                    P.Position = Vector3((float)(V == 1), (float)T, (float)(V == 2));
                    P.Normal = Vector3(0, 1, 0);
                    P.AddUVLayer(0, 0);
                    P.AddVertexWeight(0, 1.0f);
                }
                Mesh.AddFace(T * 3, T * 3 + 1, T * 3 + 2);
            }
            Cast::ExportCastModel(M, (Dir / (Name + "_LOD0.cast")).string());
        };
        const fs::path Root = S->Folder() / "whole", Again = S->Folder() / "whole_again";
        const fs::path Body = Root / "models" / "c_test_boss";
        Write(Body, "c_test_boss", 2);
        Write(Body, "c_test_boss_COMPLETE", 5);
        std::ofstream(Body / "c_test_boss_COMPLETE.parts.json") << R"({"model": "c_test_boss", "parts": [{"model": "c_test_boss_armor_torso"}]})";
        Write(Root / "models" / "c_test_boss_armor_torso", "c_test_boss_armor_torso", 3);
        Write(Root / "models" / "c_test_plain", "c_test_plain", 4);
        Write(Again / "models" / "c_test_plain", "c_test_plain", 4);
        ShellUi::ShellState& Shell = S->Shell();
        ShellUi::OpenFolder(Shell, Root.string(), true);
        ShellUi::OpenFolder(Shell, Again.string(), false);
        const auto Row = [&](const std::string& Name) {
            for (int k = 0; k < (int)Shell.Catalog.Models.size(); k++)
                if (Shell.Catalog.Models[k].Name == Name) return k;
            return -1;
        };
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Catalog.Walking() && Shell.Catalog.Models.size() == 5; }));
        const auto Triangles = [&](const char* Name, uint32_t Want) {
            ShellUi::LoadSelection(Shell, Row(Name));
            return UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.Valid && Shell.Viewport.Mesh.TriCount == Want; });
        };
        Ctx->SetRef("Viewport");
        IM_CHECK(Triangles("c_test_boss_LOD0", 5));
        SEES("The whole character: the body and the 1 piece it wears");
        S->Check(Ctx, "Viewport, a whole character");
        Ctx->ItemClick("**/Show the body alone");
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.TriCount == 2; }));
        SEES("The body alone, without the 1 piece");
        Ctx->ItemClick("**/Show the whole character");
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.TriCount == 5; }));
        IM_CHECK(Triangles("c_test_boss_armor_torso_LOD0", 3));
        SEES("One piece of a character: c_test_boss wears it.");
        S->Check(Ctx, "Viewport, a character's piece");
        Ctx->ItemClick("**/Show the whole character");
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.TriCount == 5; }));
        IM_CHECK_EQ(Shell.Selected, Row("c_test_boss_LOD0"));
        IM_CHECK(Triangles("c_test_plain_LOD0", 4));   // (8 when its two files were both drawn)
        // (its own lines: a game's asset list left open by an earlier flow may hold the word)
        for (const char* Line : { "The whole character:", "The body alone", "One piece of a character" }) IM_CHECK(!Shows(Ctx, Line));
        std::set<int> Both;
        for (int k = 0; k < (int)Shell.Catalog.Models.size(); k++)
            if (Shell.Catalog.Models[k].Name == "c_test_plain_LOD0") Both.insert(k);
        IM_CHECK_EQ((int)Both.size(), 2);
        ShellUi::LoadMerged(Shell, Both);
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.TriCount == 4; }));
    }

    // Models selected together in the Library: what the viewport shows is saved as one file, a model that does not
    // fit said and left apart
    void JoinedModels(ImGuiTestContext* Ctx)
    {
        const fs::path Root = S->Folder() / "joined";
        const auto Write = [&](const std::string& Name, const std::vector<std::pair<std::string, float>>& Bones, int Triangles) {
            const fs::path Dir = Root / "models" / Name;
            fs::create_directories(Dir);
            WraithModel M;
            M.AssetName = Name + "_LOD0";
            for (const auto& [Tag, Z] : Bones)
            {
                WraithBone& B = M.AddBone();
                B.TagName = Tag, B.BoneParent = (int32_t)M.Bones.size() - 2, B.GlobalPosition = Vector3(0, 0, Z), B.GlobalRotation = Quaternion::Identity();
            }
            M.AddMaterial().MaterialName = "mtl_" + Name;
            WraithSubmesh& Mesh = M.AddSubmesh();
            Mesh.AddMaterial(0);
            for (int T = 0; T < Triangles; T++)
            {
                for (int V = 0; V < 3; V++)
                {
                    WraithVertex& P = Mesh.AddVertex();
                    P.Position = Vector3((float)(V == 1), (float)T, (float)(V == 2));
                    P.Normal = Vector3(0, 1, 0);
                    P.AddUVLayer(0, 0);
                    P.AddVertexWeight(0, 1.0f);
                }
                Mesh.AddFace(T * 3, T * 3 + 1, T * 3 + 2);
            }
            Cast::ExportCastModel(M, (Dir / (Name + "_LOD0.cast")).string());
        };
        Write("t_soldier", { { "tag_origin", 0.0f }, { "j_mainroot", 30.0f }, { "j_spine4", 50.0f } }, 6);
        Write("t_soldier_face", { { "j_spine4", 0.0f } }, 2);
        Write("t_crate", { { "tag_origin", 0.0f } }, 1);
        ShellUi::ShellState& Shell = S->Shell();
        ShellUi::OpenFolder(Shell, Root.string(), true);
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] { return !Shell.Catalog.Walking() && Shell.Catalog.Models.size() == 3; }));
        const auto Together = [&](const std::set<std::string>& Names, uint32_t Want) {
            std::set<int> Rows;
            for (int k = 0; k < (int)Shell.Catalog.Models.size(); k++)
                if (Names.count(Shell.Catalog.Models[k].Name)) Rows.insert(k);
            ShellUi::LoadMerged(Shell, Rows);
            return UiTests::WaitFor(Ctx, 20, [&] {
                return !Shell.Viewport.Loader.Busy() && Shell.Viewport.Mesh.Valid && Shell.Viewport.Mesh.TriCount == Want && Shell.Viewport.Fit && Shell.Viewport.Fit->Done;
            });
        };
        Ctx->SetRef("Viewport");
        IM_CHECK(Together({ "t_soldier_LOD0", "t_crate_LOD0" }, 7));
        SEES("each its own file: these models do not fit on one skeleton");
        IM_CHECK(!Shows(Ctx, "Save as one file"));
        S->Check(Ctx, "Viewport, models that do not fit");
        IM_CHECK(Together({ "t_soldier_LOD0", "t_soldier_face_LOD0", "t_crate_LOD0" }, 9));
        SEES("t_soldier with t_soldier_face on its skeleton");
        SEES("Not part of it, each its own file: t_crate");
        S->Check(Ctx, "Viewport, models that fit one skeleton");
        IM_CHECK(Together({ "t_soldier_LOD0", "t_soldier_face_LOD0" }, 8));
        Ctx->ItemClick("**/###saveone");
        IM_CHECK(UiTests::WaitFor(Ctx, 20, [&] {
            return Shell.Selected >= 0 && Shell.Catalog.Models[Shell.Selected].Name == "t_soldier_ASSEMBLED_LOD0" && !Shell.Viewport.Loader.Busy() &&
                   Shell.Viewport.Mesh.Valid && Shell.Viewport.Mesh.TriCount == 8;
        }));
        IM_CHECK_EQ((int)Shell.Viewport.Drawn.size(), 1);
        S->Check(Ctx, "Viewport, the one file");
    }

    // The window closed during an export: asked. With none: closed at once. Windows shutting down: never asked.
    void CloseAsks(ImGuiTestContext* Ctx)
    {
        const HWND Window = (HWND)ImGui::GetMainViewport()->PlatformHandle;
        const auto Cross = [&] { PostMessageW(Window, WM_CLOSE, 0, 0); Ctx->Yield(5); };
        FocusExtract(Ctx);
        int Closed = S->Closes();
        Menu(Ctx, "File/Exit");
        IM_CHECK_EQ(S->Closes(), ++Closed);
        Cross();
        IM_CHECK_EQ(S->Closes(), ++Closed);
        if (!Game(Ctx)) return;
        S->Panel().ChooseOutput((S->Folder() / "closed").string());
        StartAllZones(Ctx);
        // (only an export or an index is said to stop)
        IM_CHECK_STR_EQ(S->Panel().Stopped(), "An export is running");
        Cross();
        IM_CHECK(PopupUp("Close GrayWolf?"));
        IM_CHECK_EQ(S->Closes(), Closed);
        SEES("An export is running");
        S->Check(Ctx, "Close question");
        Ctx->SetRef("Close GrayWolf?");
        Ctx->ItemClick("Keep open");
        Ctx->Yield(3);
        IM_CHECK(!PopupUp("Close GrayWolf?"));
        IM_CHECK(S->Panel().JobRunning());
        Menu(Ctx, "File/Exit");
        IM_CHECK(PopupUp("Close GrayWolf?"));
        // Windows ends the session: answered yes, asked nothing (called here: a message sent would wait for the shell's thread, stopped meanwhile)
        IM_CHECK_EQ((int)CallWindowProcW((WNDPROC)GetWindowLongPtrW(Window, GWLP_WNDPROC), Window, WM_QUERYENDSESSION, 0, 0), 1);
        Ctx->SetRef("Close GrayWolf?");
        Ctx->ItemClick("Close");
        Ctx->Yield(2);
        IM_CHECK_EQ(S->Closes(), ++Closed);
        FocusExtract(Ctx);
        Ctx->ItemClick("**/Cancel##diskexport");
        IM_CHECK(Idle(Ctx));
        // a list being read: nothing to lose
        Ctx->ItemClick("**/###readzones");
        IM_CHECK_STR_EQ(S->Panel().Stopped(), "");
        IM_CHECK(Idle(Ctx));
        FocusExtract(Ctx);
        Ctx->ItemClick("**/##all");   // let go
        Ctx->ItemClick("**/Dismiss", 0, ImGuiTestOpFlags_NoError);
    }

    // An update ready while an export runs: restarting into it asks as closing does
    void UpdateAsks(ImGuiTestContext* Ctx)
    {
        Updater::Background::View V;
        V.AppVersion = "99.0";
        V.AppStaged = true;
        const char* const Ask = "Restart GrayWolf?";
        const char* const Now = "//##update/**/Restart now";
        Updater::Background::StandIn(V);
        Ctx->Yield(3);
        int Before = S->Restarts();
        if (Game(Ctx))
        {
            S->Panel().ChooseOutput((S->Folder() / "updated").string());
            StartAllZones(Ctx);
            Ctx->ItemClick(Now);
            IM_CHECK_NO_RET(PopupUp(Ask));
            if (PopupUp(Ask))
            {
                SEES("An export is running");
                S->Check(Ctx, "Update question");
                Ctx->SetRef(Ask);
                Ctx->ItemClick("Later");
                Ctx->Yield(3);
                IM_CHECK(!PopupUp(Ask) && S->Panel().JobRunning());
                IM_CHECK_EQ(S->Restarts(), Before);
                // the cross while it asks: that question instead
                Ctx->ItemClick(Now);
                PostMessageW((HWND)ImGui::GetMainViewport()->PlatformHandle, WM_CLOSE, 0, 0);
                Ctx->Yield(5);
                IM_CHECK(PopupUp("Close GrayWolf?") && !PopupUp(Ask));
                Ctx->SetRef("Close GrayWolf?");
                Ctx->ItemClick("Keep open");
                Ctx->Yield(5);
                IM_CHECK(!PopupUp("Close GrayWolf?") && !PopupUp(Ask));
                Ctx->ItemClick(Now);
                Ctx->SetRef(Ask);
                Ctx->ItemClick("Restart now");
                Ctx->Yield(2);
                IM_CHECK_EQ(S->Restarts(), ++Before);
            }
            FocusExtract(Ctx);
            Ctx->ItemClick("**/Cancel##diskexport");
            IM_CHECK(Idle(Ctx));
            Ctx->ItemClick("**/##all");
            Ctx->ItemClick("**/Dismiss", 0, ImGuiTestOpFlags_NoError);
        }
        // nothing running: at once
        Ctx->ItemClick(Now);
        Ctx->Yield(2);
        IM_CHECK_NO_RET(!PopupUp(Ask));
        IM_CHECK_EQ_NO_RET(S->Restarts(), Before + 1);
        Updater::Background::StandIn({});
    }

    // The view's toolbar: inside the view at every width, on one row again when there is room
    void ViewTools(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Indexed(Ctx);
        IM_CHECK(Idle(Ctx));
        Type(Ctx, "**/##assetquery", "airborne");
        Ctx->ItemDoubleClick(FirstName(Ctx));
        IM_CHECK(UiTests::WaitFor(Ctx, 60, [] { return S->Shell().Selected >= 0; }));
        IM_CHECK(Idle(Ctx));
        Type(Ctx, "**/##assetquery", "");
        const ImVec2 Size = ImGui::GetMainViewport()->Size;
        const auto Tools = []() -> const ImGuiWindow* {
            for (const ImGuiWindow* W : ImGui::GetCurrentContext()->Windows)
                if (W->Active && std::string_view(W->Name).find("##viewtools") != std::string_view::npos) return W;
            return nullptr;
        };
        float Row = 0;
        for (const UiTests::Screen Of : { UiTests::Screen{ 1920, 1080, 1.0f }, UiTests::Screen{ 1280, 720, 1.0f }, UiTests::Screen{ 1100, 700, 1.0f }, UiTests::Screen{ 1920, 1080, 1.0f } })
        {
            S->Show(Ctx, Of);
            const ImGuiWindow* T = Tools();
            IM_CHECK(T != nullptr);
            Ctx->LogInfo("%d wide: the toolbar %.0f x %.0f, in %.0f", Of.Width, T->Size.x, T->Size.y, T->ParentWindow->InnerRect.Max.x - T->Pos.x);
            IM_CHECK_LE_NO_RET(T->Pos.x + T->Size.x, T->ParentWindow->InnerRect.Max.x);
            if (Row == 0) Row = T->Size.y;
            if (Of.Width == 1920) IM_CHECK_EQ_NO_RET(T->Size.y, Row);
            if (Of.Width != 1100) S->Check(Ctx, "Viewport, toolbar");
        }
        S->Show(Ctx, { (int)Size.x, (int)Size.y, 1.0f });
    }

    // The result of an export where the panel is short: the list keeps its rows
    void ShortPanel(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        const UiTests::Screen Was{ ImGui::GetMainViewport()->Size.x > 0 ? (int)ImGui::GetMainViewport()->Size.x : 1920, (int)ImGui::GetMainViewport()->Size.y, 1.0f };
        S->Panel().ChooseOutput((S->Folder() / "short").string());
        S->Show(Ctx, { 1280, 720, 1.0f });
        ExportFirstZone(Ctx);
        SEES("Show in Library");
        S->Check(Ctx, "Extract, exported, short panel");
        ImGuiTestItemList Items;
        Ctx->GatherItems(&Items, ImGuiTestRef(Extract()->ID));
        float Rows = 0;
        for (const auto& I : Items)
            if (I.Window && std::string_view(I.Window->Name).find("diskzones") != std::string_view::npos) Rows = I.Window->Size.y / ImGui::GetTextLineHeightWithSpacing();
        Ctx->LogInfo("the list is %.1f lines high", Rows);
        IM_CHECK_GT_NO_RET(Rows, 7.0f);
        // the rest of it a click away
        Ctx->ItemClick("**/###more");
        SEES("Export log");
        S->Check(Ctx, "Extract, exported, short panel opened");
        Ctx->ItemClick("**/Dismiss");
        S->Show(Ctx, Was);
    }

    // The open tab: told from the others by its colour (the accent's), not by a shade
    void OpenTab(ImGuiTestContext* Ctx)
    {
        if (!Game(Ctx)) return;
        Tab(Ctx, "By asset");
        S->Check(Ctx, "Extract, the open tab");
        const ImVec4 Open = ImGui::GetStyleColorVec4(ImGuiCol_TabSelected), Other = ImGui::GetStyleColorVec4(ImGuiCol_Tab);
        IM_CHECK_GT(std::abs(Open.x - Other.x) + std::abs(Open.y - Other.y) + std::abs(Open.z - Other.z), 0.2f);
    }

    // --- every screen at every size
    const UiTests::Screen Sizes[] = { { 1280, 720, 1.0f }, { 1920, 1080, 1.0f }, { 2560, 1440, 1.0f }, { 1920, 1080, 1.5f } };

    void Screens(ImGuiTestContext* Ctx)
    {
        const UiTests::Screen& Size = Sizes[Ctx->Test->ArgVariant];
        S->Show(Ctx, Size);
        NoGame(Ctx);
        S->Check(Ctx, "Extract, no game");
        for (const char* M : { "File", "Settings", "Settings/Updates", "Settings/Blender", "Help" })
        {
            Menu(Ctx, M, true);
            S->Check(Ctx, std::string("Menu ") + M);
            Ctx->PopupCloseAll();
        }
        Menu(Ctx, "Help/Search syntax");
        IM_CHECK(PopupUp("Search syntax"));
        S->Check(Ctx, "Search syntax");
        Ctx->SetRef("Search syntax");
        Ctx->ItemClick("Got it");
        OpenFormats(Ctx);
        S->Check(Ctx, "Export formats");
        Ctx->ItemClick("Close");

        Put(S->Folder() / "temp" / "greyhound_names" / "old.gwn", 1 << 20, 40);
        OpenFolders(Ctx);
        UiTests::WaitFor(Ctx, 20, [&] { return !Shows(Ctx, "\xE2\x80\xA6 |"); });   // the sizes
        S->Check(Ctx, "Folders");
        Type(Ctx, At("Downloads", "##path"), NoDrive());
        SEES("cannot be written");
        S->Check(Ctx, "Folders, a refused one");
        Ctx->ItemClick(At("Downloads", "Use default").c_str());
        Type(Ctx, At("Temporary files", "##path"), (S->Folder() / std::format("temp {}", Ctx->Test->ArgVariant)).string());
        IM_CHECK(AsksRestart(Ctx));
        S->Check(Ctx, "Restart question");
        Ctx->SetRef("Restart GrayWolf?");
        Ctx->ItemClick("Later");
        Ctx->SetRef("Folders");
        Ctx->ItemClick(At("Temporary files", "Use default").c_str());
        OpenFreeUp(Ctx);
        S->Check(Ctx, "Free up space");
        Ctx->ItemClick("###delete");
        SEES("freed");
        UiTests::WaitFor(Ctx, 20, [&] { return !Shows(Ctx, "\xE2\x80\xA6 |"); });
        Ctx->SetRef("Folders");
        S->Check(Ctx, "Folders, space freed");
        Ctx->ItemClick("Close");

        if (!Game(Ctx)) return;
        Indexed(Ctx);
        S->Check(Ctx, "Extract, by asset");
        Ctx->ItemClick(FirstRow(Ctx));
        S->Check(Ctx, "Extract, an asset picked");
        Ctx->ItemClick(FirstRow(Ctx));   // let go
        Ctx->ItemClick(FirstName(Ctx));
        S->Check(Ctx, "Extract, a row highlighted");
        Options(Ctx);
        S->Check(Ctx, "Formats & options");
        FocusExtract(Ctx);
        Ctx->ItemClick("**/Change game");
        Ctx->Yield(2);
        S->Check(Ctx, "Change game");
        Tab(Ctx, "By zone \\/ map");
        IM_CHECK(Idle(Ctx));
        S->Check(Ctx, "Extract, by zone");
        // everything the bar can say at once
        FocusExtract(Ctx);
        Options(Ctx);
        Type(Ctx, "**/##disknamefilter", "tree,rock");
        if (Ticked(Ctx, "**/Maps")) Ctx->ItemClick("**/Maps");
        S->Check(Ctx, "Formats & options, by zone");
        FocusExtract(Ctx);
        const std::string Key = std::string("disk_zones_") + S->Panel().GameId();
        if (Saved(Key).empty()) Ctx->ItemClick(FirstRow(Ctx));
        const std::string Ticks = Saved(Key);
        Ctx->ItemClick(FirstRow(Ctx));
        SettingsManager::SetSetting(Key, Ticks);
        Ctx->ItemClick("**/###readzones");
        IM_CHECK(Idle(Ctx));
        SEES("Ticked last time");
        S->Check(Ctx, "Extract, everything to say");
        Ctx->ItemClick("**/Tick Maps");
        Ctx->ItemClick("**/Clear##namefilter");
        Ctx->ItemClick("**/Clear##zones");

        Ctx->WindowFocus(Library()->ID);
        Ctx->Yield(3);
        S->Check(Ctx, "Library");
    }

    // The full-size images' question: a job asks it from its own thread and waits for the answer. Once a run
    // (the answer holds), so every size on the one dialog.
    void Consent(ImGuiTestContext* Ctx)
    {
        FocusExtract(Ctx);
        SettingsManager::SetSetting("cdn_images", "ask");
        SetEnvironmentVariableW(L"GRAYWOLF_OFFLINE_IMAGES", L"0");   // asks only: nothing is being read
        std::thread Job([] { CdnObjects::Allowed(); });
        const bool Up = UiTests::WaitFor(Ctx, 5, [] { return PopupUp("Full-size images"); });
        for (const auto& Size : Sizes)
        {
            if (!Up) break;
            S->Show(Ctx, Size);
            S->Check(Ctx, "Full-size images");
        }
        Ctx->SetRef("Full-size images");
        if (Up) Ctx->ItemClick("Don't download");
        else CdnObjects::Answer(false);
        Job.join();
        SetEnvironmentVariableW(L"GRAYWOLF_OFFLINE_IMAGES", L"1");
        IM_CHECK(Up);
        IM_CHECK_STR_EQ(Saved("cdn_images").c_str(), "off");
        IM_CHECK(!CdnObjects::Allowed());
    }
}

void UiTests::AddTests(ImGuiTestEngine* Engine, Session& Run)
{
    S = &Run;
    struct Flow { const char* Name; void (*Body)(ImGuiTestContext*); };
    static const Flow Flows[] = {
        { "folders-rows", FolderRows }, { "folders-refused", FolderRefused }, { "folders-restart", FolderRestart },
        { "folders-days", FolderDays }, { "folders-sizes", FolderSizes }, { "folders-free-up", FolderCleanup }, { "formats", Formats },
        { "game-choose", ChooseGame }, { "list-still", ListStill }, { "game-none", NoGameThere }, { "words", Words }, { "open-tab", OpenTab }, { "game-search", SearchAssets }, { "game-options", ChooseOptions },
        { "map-first", FirstMap }, { "map-kept-choices", KeptChoices }, { "game-export", ExportZone }, { "asset-highlighted", ExportHighlighted },
        { "logs", Logs }, { "picks-kept", PicksKept }, { "preview", Preview }, { "short-panel", ShortPanel }, { "free-up-game", FreeUpWithGame },
        { "view-tools", ViewTools }, { "whole-character", WholeCharacter }, { "joined-models", JoinedModels }, { "close-asks", CloseAsks }, { "update-asks", UpdateAsks },
    };
    for (const Flow& F : Flows)
        IM_REGISTER_TEST(Engine, "flows", F.Name)->TestFunc = F.Body;
    static std::vector<std::string> Names;
    Names.reserve(std::size(Sizes));
    for (size_t N = 0; N < std::size(Sizes); N++)
    {
        Names.push_back(std::format("{}x{}{}", Sizes[N].Width, Sizes[N].Height, Sizes[N].Scale == 1.0f ? "" : "-large-font"));
        ImGuiTest* T = IM_REGISTER_TEST(Engine, "layout", Names.back().c_str());
        T->ArgVariant = (int)N;
        T->TestFunc = Screens;
    }
    IM_REGISTER_TEST(Engine, "layout", "full-size-images")->TestFunc = Consent;
}

#endif
