// The window's lifecycle, the install scan, the game's card and the layout: the card, the two ways
// to pick (ImGuiLoadGamePanel.Assets.cpp, ImGuiLoadGamePanel.Disk.cpp), the export bar.

#include "stdafx.h"

#include "ImGuiLoadGamePanel.h"
#include "ImGuiLoadGamePanel.Common.h"
#include "ImGuiDialogs.h"
#include "LauncherIcons.h"
#include "GameBadges.h"
#include "DiskGame.h"
#include "SettingsManager.h"

#include "imgui.h"
#include "imgui_internal.h"   // ImGuiComboFlags_CustomPreview

#include <cctype>

using namespace LoadGameUi;

namespace
{
    const ImVec4 Green(0.44f, 0.81f, 0.54f, 1.0f), Amber(1.0f, 0.75f, 0.2f, 1.0f);

    // A dot of Color before the text that follows on the line
    void Dot(const ImVec4& Color)
    {
        const float H = ImGui::GetTextLineHeight();
        const ImVec2 P = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(P.x + H * 0.35f, P.y + H * 0.55f), H * 0.25f, ImGui::GetColorU32(Color));
        ImGui::Dummy(ImVec2(H * 0.7f, H));
        ImGui::SameLine(0.0f, 4.0f);
    }
}

static constexpr const char* ScanAgain = "Look for games again";
static constexpr const char* DefaultOut = "exported_files";   // beside the exe

std::string LoadGamePanel::OutputRoot() const { return AbsoluteFolder(DiskOutBuf); }
bool LoadGamePanel::DefaultOutput() const { return OutputRoot() == AbsoluteFolder(DefaultOut); }
void LoadGamePanel::ChooseOutput(const std::string& Dir)
{
    SetBuf(DiskOutBuf, sizeof(DiskOutBuf), AbsoluteFolder(Dir.empty() ? DefaultOut : Dir));
    Persist();
}

LoadGamePanel::LoadGamePanel(bool Keep) : KeepSession(Keep)
{
    // Last session's choices first; they are what the user is most likely to want again.
    SetBuf(GameBuf, sizeof(GameBuf), SettingsManager::GetSetting("game_folder", ""));
    SetBuf(DiskOutBuf, sizeof(DiskOutBuf), AbsoluteFolder(SettingsManager::GetSetting("disk_out", DefaultOut)));
    const std::string Kinds = "," + SettingsManager::GetSetting("disk_kinds", "map,model,image") + ",";   // (a map's zone picked first gives the map)
    for (const DiskGame::KindInfo& K : DiskGame::Kinds)
        DiskKindFlags.push_back(Kinds.find(std::string(",") + K.Name + ",") != std::string::npos);
    SetBuf(DiskNameFilterBuf, sizeof(DiskNameFilterBuf), SettingsManager::GetSetting("disk_name_filter", ""));
    SetBuf(DiskZoneFilterBuf, sizeof(DiskZoneFilterBuf), SettingsManager::GetSetting("disk_zone_filter", ""));
    ExportByAsset = SettingsManager::GetSetting("disk_pick_by", "asset") != "zone";
    WantTab = ExportByAsset ? 0 : 1;
    Status = "No game loaded";
    // the game, the search and the filters as the session left them (the picks: ShowPicks)
    if (KeepSession && Session::LoadView(ViewKept))
    {
        if (!ViewKept.Folder.empty())
        {
            SetBuf(GameBuf, sizeof(GameBuf), ViewKept.Folder);
            InstallPath = ViewKept.Folder;   // read with the same reader: a folder may hold several games
            InstallDiskId = ViewKept.Reader;
        }
        SetBuf(AssetQueryBuf, sizeof(AssetQueryBuf), ViewKept.Query);
        AssetPickedOnly = ViewKept.PickedOnly;
        AssetNotedOnly = ViewKept.NotedOnly;
        AssetKindsOff = ViewKept.KindsOff;
    }
}

LoadGamePanel::~LoadGamePanel()
{
    if (Worker.joinable()) Worker.join();
    // (the side file's catch-up stopped: its zones read so far kept in its partial file, resumed next time)
    CatchUpCancel.store(true);
    if (CatchUp.joinable()) CatchUp.join();
    SaveSession();
    if (KeepSession) Session::Flush();
}

void LoadGamePanel::SaveSession()
{
    if (!KeepSession) return;
    Session::View Now = ViewKept;
    if (!GameEditing && DiskChosenFor == GameBuf)   // not a half-typed folder
    {
        Now.Folder = GameBuf;
        Now.Reader = Disk != nullptr ? Disk->Id() : "";
    }
    Now.Query = AssetQueryBuf;
    Now.PickedOnly = AssetPickedOnly;
    Now.NotedOnly = AssetNotedOnly;
    Now.KindsOff = AssetKindsOff;
    if (!(Now == ViewKept))
    {
        ViewKept = std::move(Now);
        Session::SaveView(ViewKept);
    }
    if (PicksGame.empty()) return;
    Session::Picks& Kept = PicksKept[PicksGame];
    bool Changed = AssetPicks.Version != PicksKeptAt;
    if (Changed)
    {
        Kept.Assets = AssetPicks.Assets();
        Kept.Assets.insert(PicksUnlisted.begin(), PicksUnlisted.end());
        PicksKeptAt = AssetPicks.Version;
    }
    if (AssetPicks.Rows && AssetFocus >= 0 && AssetFocus < (int)AssetPicks.Rows->Rows.size())
    {
        const DiskGame::AssetId& A = AssetPicks.Asset((uint32_t)AssetFocus);
        if (A.K != Kept.Focus.K || A.Name != Kept.Focus.Name) Kept.Focus = A, Changed = true;
    }
    if (Changed) Session::SavePicks(PicksGame, Kept);
}

void LoadGamePanel::Persist()
{
    SettingsManager::SetSetting("game_folder", GameBuf);
    SettingsManager::SetSetting("disk_out", DiskOutBuf);
    std::string Kinds;
    for (size_t i = 0; i < DiskKindFlags.size(); i++)
        if (DiskKindFlags[i]) Kinds += (Kinds.empty() ? "" : ",") + std::string(DiskGame::Kinds[i].Name);
    SettingsManager::SetSetting("disk_kinds", Kinds);
    SettingsManager::SetSetting("disk_name_filter", DiskNameFilterBuf);
    SettingsManager::SetSetting("disk_zone_filter", DiskZoneFilterBuf);
    SettingsManager::SetSetting("disk_pick_by", ExportByAsset ? "asset" : "zone");
    // the ticked zones, per game; not before the list was read, which would clear a saved one
    if (Disk != nullptr && (DiskZonesFor + "|").rfind(std::string(Disk->Id()) + "|" + GameBuf + "|", 0) == 0)
    {
        std::string Zones;
        for (size_t i = 0; i < DiskZoneNames.size(); i++)
            if (DiskZoneFlags[i]) Zones += (Zones.empty() ? "" : ",") + DiskZoneNames[i];
        SettingsManager::SetSetting(std::string("disk_zones_") + Disk->Id(), Zones);
    }
    // SetSetting already flushes the whole settings file on every call.
}

void LoadGamePanel::DoScan()
{
    auto Found = GameInstalls::Detect();

    std::lock_guard<std::mutex> Lock(Mutex);
    Installs = std::move(Found);
    InstallIndex = -1;
    ScannedOnce = true;
    Scans++;
    Status = Installs.empty()
        ? "no game detected - set the folder manually"
        : (std::to_string(Installs.size()) + " game(s) detected");
}

void LoadGamePanel::ApplyInstall(const GameInstalls::Install& I)
{
    SetBuf(GameBuf, sizeof(GameBuf), I.Path);
    InstallDiskId = I.DiskId;
    InstallPath = I.Path;
    DiskChosenFor.clear();
}

bool LoadGamePanel::Held() const { return Busy.load() && BusyLabel != CountsLabel; }

const char* LoadGamePanel::Stopped() const
{
    if (!Busy.load()) return "";
    return BusyLabel == ExportLabel ? "An export is running" : BusyLabel == IndexLabel ? "An index is being made" : "";
}

std::string LoadGamePanel::ExportLog()
{
    if (Disk == nullptr) return {};
    DiskGame::Context Out;
    Out.OutRoot = (std::filesystem::path(OutputRoot()) / Disk->Id()).string();
    const std::string Log = DiskGame::RunLogPath(Out);
    const bool There = LogState.Get(Log, 2.0, [Log] { std::error_code Ec; return std::filesystem::exists(Log, Ec); });
    return There ? Log : std::string();
}

void LoadGamePanel::StartWork(const char* Label, void (LoadGamePanel::*Fn)())
{
    if (Busy.load())
    {
        if (!Held() && Next.second == nullptr) Next = { Label, Fn };   // after the counts
        return;
    }
    if (Worker.joinable()) Worker.join();

    BusyLabel = Label;
    Busy.store(true);
    Done.store(false);
    Worker = std::thread([this, Fn] {
        // an export or an index gets the memory the previews' zones hold
        if (Fn != &LoadGamePanel::DoPreview && Fn != &LoadGamePanel::DoListCamos) PreviewZones.Clear();
        (this->*Fn)();
        Busy.store(false);
        Done.store(true);
    });
}

void LoadGamePanel::JoinIfDone()
{
    if (Done.load() && !Busy.load() && Worker.joinable())
    {
        Worker.join();
        Done.store(false);
    }
}

bool LoadGamePanel::ConsumePreview(std::string& Dir, std::string& Name)
{
    if (!PreviewReady.exchange(false)) return false;
    std::lock_guard<std::mutex> Lock(Mutex);
    Dir = PreviewDir;
    Name = PreviewName;
    return true;
}

// The detected installs, the game folder and the reader it is read with
void LoadGamePanel::DrawSetup(ID3D11Device* Dev)
{
    ImGui::TextUnformatted("Detected installs");
    ImGui::SetNextItemWidth(-ButtonRoom(ScanAgain));
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        // where a game was installed from: its launcher's own icon (LauncherIcons), then the label
        const float Line = ImGui::GetTextLineHeight();
        const auto Row = [&](const GameInstalls::Install& I) {
            if (ID3D11ShaderResourceView* Icon = LauncherIcons::For(Dev, I.Source))
                ImGui::Image((ImTextureID)(intptr_t)Icon, ImVec2(Line, Line));
            else
                ImGui::Dummy(ImVec2(Line, Line));
            ImGui::SameLine(0.0f, Line * 0.5f);
            ImGui::TextUnformatted(I.Label.c_str());
        };
        const bool Picked = InstallIndex >= 0 && InstallIndex < (int)Installs.size();
        const char* InstallPreview = !ScannedOnce ? "(not scanned yet)"
            : Installs.empty() ? "(none found)"
            : Picked ? "" : "select...";

        if (ImGui::BeginCombo("##installs", InstallPreview, Picked ? ImGuiComboFlags_CustomPreview : 0))
        {
            for (int i = 0; i < (int)Installs.size(); i++)
            {
                const auto& I = Installs[i];
                // one ID per row, whatever the label: two installs of one game share a title
                ImGui::PushID(i);
                const bool Clicked = ImGui::Selectable("##install", InstallIndex == i, ImGuiSelectableFlags_AllowOverlap, ImVec2(0, Line));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  ·  %s", I.Source.c_str(), I.Path.c_str());
                ImGui::SetCursorScreenPos(ImGui::GetItemRectMin());
                Row(I);
                if (Clicked)
                {
                    InstallIndex = i;
                    ApplyInstall(I);
                    Persist();
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (Picked && ImGui::BeginComboPreview())
        {
            Row(Installs[InstallIndex]);
            ImGui::EndComboPreview();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(ScanAgain)) StartWork("scan", &LoadGamePanel::DoScan);
    DrawFolderField();
}

void LoadGamePanel::DrawFolderField()
{
    ImGui::TextUnformatted("Game folder");
    ImGui::SetNextItemWidth(-ButtonRoom(BrowseLabel));
    ImGui::InputText("##game", GameBuf, sizeof(GameBuf));
    // saved, and the folder's game looked for, once the field is left: not on every key
    GameEditing = ImGui::IsItemActive();
    if (ImGui::IsItemDeactivatedAfterEdit()) Persist();
    ImGui::SameLine();
    if (ImGui::Button("Browse\xE2\x80\xA6##game")) UiAsync::PickFolder("loadgame.folder", "Select the game install folder", GameBuf);
    DrawReadWith();
}

void LoadGamePanel::DrawInstallTiles(ID3D11Device* Dev)
{
    std::lock_guard<std::mutex> Lock(Mutex);
    if (!ScannedOnce)
    {
        DrewIndicator = true;
        Loading("Looking for installed games");
        return;
    }
    ImGui::TextUnformatted("Installed games");
    ImGui::SameLine();
    if (ImGui::SmallButton(ScanAgain)) StartWork("scan", &LoadGamePanel::DoScan);
    if (Installs.empty())
    {
        ImGui::TextDisabled("None found on this machine: choose the game's folder below.");
        return;
    }
    // a tile per install, as many to a row as fit: the game's icon, its title, the launcher
    const float Line = ImGui::GetTextLineHeight();
    const ImVec2 Tile(Line * 14.0f, Line * 3.4f);
    const float Side = Line * 2.2f;
    const float Pad = (Tile.y - Side) * 0.5f;
    ImDrawList* DL = ImGui::GetWindowDrawList();
    for (int i = 0; i < (int)Installs.size(); i++)
    {
        const auto& I = Installs[i];
        if (i > 0) SameLineIfRoom(Tile.x);
        ImGui::PushID(i);
        const ImVec2 Min = ImGui::GetCursorScreenPos();
        // a game no reader reads yet is shown, not offered
        ImGui::BeginDisabled(I.DiskId.empty());
        const bool Clicked = ImGui::Button("##tile", Tile);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        {
            const DiskGame::IDiskGame* Reader = I.DiskId.empty() ? nullptr : DiskGame::Find(I.DiskId);
            const char* Partly = Reader ? Reader->PartlyTested() : nullptr;
            ImGui::SetTooltip("%s\n%s%s%s%s", I.Display.c_str(), I.Path.c_str(), I.DiskId.empty() ? "\nNot supported yet" : "",
                              Partly ? "\n" : "", Partly ? Partly : "");
        }
        GameBadges::DrawInstall(DL, Dev, I.Path, I.Display, ImVec2(Min.x + Pad, Min.y + Pad), Side);
        const ImVec2 Text(Min.x + Pad * 2 + Side, Min.y + Tile.y * 0.5f - Line);
        const ImU32 Ink = ImGui::GetColorU32(I.DiskId.empty() ? ImGuiCol_TextDisabled : ImGuiCol_Text);
        DL->PushClipRect(Min, ImVec2(Min.x + Tile.x - Pad, Min.y + Tile.y), true);
        DL->AddText(Theme::Font().Strong, ImGui::GetFontSize(), Text, Ink, I.Display.c_str());
        // the drive too when another install has the same title
        const std::string Where = I.Source + (I.Label != I.Display ? "  \xC2\xB7  " + I.Path.substr(0, 2) : "");
        DL->AddText(ImVec2(Text.x, Text.y + Line * 1.1f), ImGui::GetColorU32(ImGuiCol_TextDisabled), Where.c_str());
        DL->PopClipRect();
        if (Clicked)
        {
            InstallIndex = i;
            ApplyInstall(I);
            Persist();
        }
        ImGui::PopID();
    }
}

void LoadGamePanel::DrawGameCard(ID3D11Device* Dev)
{
    if (Disk == nullptr)
    {
        Theme::PushTitle();
        ImGui::TextUnformatted("Pick a game");
        Theme::PopFont();
        ImGui::TextDisabled("GrayWolf reads the game's files: the game is never launched.");
        ImGui::Spacing();
        DrawInstallTiles(Dev);
        ImGui::Spacing();
        ImGui::SeparatorText("Or a folder");
        DrawFolderField();
        if (Detecting || !ScannedOnce)
            ImGui::TextDisabled("Looking for the game's files\xE2\x80\xA6");
        else if (GameBuf[0] != 0)
        {
            ImGui::TextWrapped("No game found there. If there is one, pick it under \"Read with\".");
            if (std::exchange(NoGameIn, GameBuf) != GameBuf) NoGameShown = 3;
            if (NoGameShown > 0) { NoGameShown--; ImGui::SetScrollHereY(1.0f); }   // under every tile: brought to the eye, once
        }
        return;
    }

    // the game's own exe icon (looked for once per folder, on a worker), else a badge of the
    // reader's first letters
    const float Side = ImGui::GetTextLineHeight() * 2.4f;
    const ImVec2 At = ImGui::GetCursorScreenPos();
    ImDrawList* Draw = ImGui::GetWindowDrawList();
    const std::string Folder = GameBuf;
    const std::string Exe = GameExeOf.Get(Folder, 1e30, [Folder] { return GameInstalls::GameExe(Folder); });
    if (ID3D11ShaderResourceView* Icon = LauncherIcons::ForFile(Dev, Exe))
        Draw->AddImage((ImTextureID)(intptr_t)Icon, At, ImVec2(At.x + Side, At.y + Side));
    else
    {
        std::string Badge;
        for (const char* C = Disk->Id(); *C != 0 && Badge.size() < 4; C++) Badge += (char)toupper((unsigned char)*C);
        Draw->AddRectFilled(At, ImVec2(At.x + Side, At.y + Side), ImGui::GetColorU32(ImGuiCol_Header), 6.0f);
        const ImVec2 Text = ImGui::CalcTextSize(Badge.c_str());
        Draw->AddText(ImVec2(At.x + (Side - Text.x) * 0.5f, At.y + (Side - Text.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), Badge.c_str());
    }
    ImGui::Dummy(ImVec2(Side, Side));
    ImGui::SameLine(0.0f, 12.0f);

    // the title, the launcher and the folder
    std::string Source;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        for (const auto& I : Installs)
            if (I.Path == GameBuf) Source = I.Source;
    }
    std::string Index;
    bool Indexed = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        if (DiskIndex)
        {
            Indexed = true;
            Index = "Indexed: " + ExportNaming::Thousands(DiskIndex->Entries) + " assets in " + ExportNaming::Thousands(DiskIndex->Zones().size()) + " zones";
            if (!DiskIndexDate.empty()) Index += " (" + DiskIndexDate + ")";
        }
    }
    const float Right = ImGui::CalcTextSize("Change game").x + ImGui::GetStyle().FramePadding.x * 2 + 8.0f;
    const bool Reading = Busy.load() && (BusyLabel == ListLabel || BusyLabel == IndexLabel);
    if (Reading) Index = BusyLabel == IndexLabel ? "Indexing the install..." : "Reading the install...";
    else if (!Indexed) Index = "Not indexed yet";
    const float IndexWidth = ImGui::CalcTextSize(Index.c_str()).x + ImGui::GetTextLineHeight();
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
    ImGui::TextUnformatted(Disk->Title());
    ImGui::PopFont();
    ImGui::TextDisabled("%s%s%s", Source.c_str(), Source.empty() ? "" : "  ·  ", GameBuf);
    // a game tested on part of it only (a beta, its free modes): one muted line, nothing blocked
    if (const char* Partly = Disk->PartlyTested())
    {
        ImGui::TextDisabled("%s", Partly);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("GrayWolf was built and tested on part of this game only: its other modes are read,\n"
                              "but were never checked. If an export looks wrong, a report with its export log\n"
                              "(\"Export log\") is welcome on GrayWolf's GitHub issues.");
    }
    ImGui::EndGroup();

    // the index's state and "Change game", right-aligned while they fit
    const float Avail = ImGui::GetContentRegionMax().x;
    ImGui::SameLine();
    const float X = Avail - Right - IndexWidth - 16.0f;
    if (X > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(X);
    else ImGui::NewLine();   // a narrow window: under the title
    ImGui::BeginGroup();
    ImGui::Dummy(ImVec2(0, Side * 0.5f - ImGui::GetTextLineHeight() * 0.5f - ImGui::GetStyle().ItemSpacing.y));
    if (Reading) { Spinner(); DrewIndicator = true; }
    else Dot(Indexed ? Green : Amber);
    ImGui::TextUnformatted(Index.c_str());
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(Indexed ? "What each zone of the install holds, listed once and kept for next time:\n"
                                    "built again by itself when the install or GrayWolf's tables change"
                                  : "Open \"By asset\" to list what each zone holds (once, kept for next time)");
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + Side * 0.5f - ImGui::GetFrameHeight() * 0.5f);
    if (ImGui::Button("Change game")) ImGui::OpenPopup("##setup");
    ImGui::SetNextWindowSizeConstraints(ImVec2(560, 0), ImVec2(900, FLT_MAX));
    if (ImGui::BeginPopup("##setup"))
    {
        DrawSetup(Dev);
        ImGui::EndPopup();
    }
}

void LoadGamePanel::Draw(ID3D11Device* Dev)
{
    JoinIfDone();
    if (Next.second != nullptr && !Busy.load())
    {
        const auto [Label, Fn] = std::exchange(Next, {});
        StartWork(Label, Fn);
    }
    // the side file caught up behind (StartCatchUp): its counts and rows read again once no worker runs
    if (CaughtUp.load() && !Busy.load())
    {
        CaughtUp.store(false);
        StartWork(CountsLabel, &LoadGamePanel::DoRecount);
    }
    std::string Picked;
    if (UiAsync::Picked("loadgame.folder", Picked)) { SetBuf(GameBuf, sizeof(GameBuf), Picked); Persist(); }
    if (UiAsync::Picked("loadgame.output", Picked)) ChooseOutput(Picked);

    // One automatic scan on the first frame, on the worker so the window still paints: the sweep
    // takes about two seconds.
    if (!ScannedOnce && !AutoScanStarted)
    {
        AutoScanStarted = true;
        StartWork("scan", &LoadGamePanel::DoScan);
    }

    DrewIndicator = false;
    // its tab first in the dock, whichever window came in first: a game is where one starts
    ImGuiWindowClass First;
    First.TabItemFlagsOverrideSet = ImGuiTabItemFlags_Leading;
    ImGui::SetNextWindowClass(&First);
    Shown = ImGui::Begin(Theme::ExtractWindow);
    bool Again = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Again = Disk == nullptr && ChosenAtScan != Scans;
    }
    if (DiskChosenFor != GameBuf || Again) ChooseDiskGame();
    const bool Busyish = Held();

    ImGui::BeginDisabled(Busyish);
    DrawGameCard(Dev);
    ImGui::EndDisabled();

    if (Disk == nullptr)
    {
        ImGui::End();
        return;
    }
    ImGui::Separator();

    // the two ways to pick, above the export bar (its height: last frame's)
    if (ImGui::BeginTabBar("##pickby"))
    {
        const auto Tab = [&](const char* Label, int Which, bool ByAsset, void (LoadGamePanel::*Body)()) {
            const ImGuiTabItemFlags Flags = WantTab == Which ? ImGuiTabItemFlags_SetSelected : 0;
            if (!ImGui::BeginTabItem(Label, nullptr, Flags)) return;
            if (ExportByAsset != ByAsset && WantTab < 0)
            {
                ExportByAsset = ByAsset;
                Persist();
            }
            ImGui::BeginChild("##pick", ImVec2(0, -BarHeight));
            ImGui::BeginDisabled(Busyish);
            (this->*Body)();
            ImGui::EndDisabled();
            ImGui::EndChild();
            ImGui::EndTabItem();
        };
        Tab("By asset", 0, true, &LoadGamePanel::DrawAssetTab);
        Tab("By zone / map", 1, false, &LoadGamePanel::DrawZoneTab);
        ImGui::EndTabBar();
    }
    if (WantTab >= 0)
    {
        ExportByAsset = WantTab == 0;
        WantTab = -1;
    }

    const float Top = ImGui::GetCursorPosY();
    DrawExportBar();
    BarHeight = ImGui::GetCursorPosY() - Top + ImGui::GetStyle().ItemSpacing.y;

    ImGui::End();
    SaveSession();   // what this frame changed, before anything else can go wrong
}
