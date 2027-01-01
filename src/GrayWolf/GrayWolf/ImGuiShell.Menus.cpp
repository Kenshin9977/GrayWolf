#include "stdafx.h"

// The shell's frame around its panels: the main menu bar, the status bar, the dock layout, the filter help.
#include "ImGuiShell.Internal.h"
#include "AppLog.h"           // session log, verbose
#include "UiAsync.h"           // shell opens off the frame
#include "Strings.h"
#include "ImGuiUpdates.h"      // Settings > Updates, the new-version banner
#include "ImGuiBlender.h"      // Settings > Blender
#include "CdnObjects.h"         // the full-size images' question
#include "ImGuiDialogs.h"      // the downloads folder
#include "PreviewCache.h"      // Settings > Previews
#include "SettingsManager.h"   // its sizes
#include "TempFolder.h"
#include "ImGuiFolders.h"      // Settings > Folders
#include "ImGuiLoadGamePanel.h"   // Settings > Export formats
#include "ProjectLinks.h"      // GitHub, Discord, Ko-fi at the bar's right end

#include "imgui.h"
#include "imgui_internal.h"   // DockBuilder* for the initial layout

#include <algorithm>
#include <filesystem>

namespace ShellUi
{
    // Settings > Export formats: what every export writes models, anims, images and sounds as (LoadGamePanel::DrawFormatsWindow)
    // Settings > Folders: every path that can be chosen (ImGuiFolders)
    static void DrawFormatAndFolderSettingsMenu()
    {
        if (!ImGui::BeginMenu("Settings")) return;   // appended to the Settings menu ImGuiUpdates opens
        if (ImGui::MenuItem("Export formats\xE2\x80\xA6")) OpenFormatsWindow();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The files models, animations, images and sounds are written as");
        if (ImGui::MenuItem("Folders\xE2\x80\xA6")) OpenFoldersWindow();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Where exports, downloads, temporary files and screenshots go, and which Blender is used");
        ImGui::EndMenu();
    }

    // Settings > Previews: how much Load Game keeps for the next preview (PreviewCache)
    static void DrawPreviewSettingsMenu()
    {
        if (!ImGui::BeginMenu("Settings")) return;
        if (ImGui::BeginMenu("Previews"))
        {
            const auto Size = [](const char* Label, const char* Key, int Now, int Lo, int Hi, const char* Tip) {
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
                int V = Now;
                if (ImGui::InputInt(Label, &V, 1, 4) && std::clamp(V, Lo, Hi) != Now)
                    SettingsManager::SetSetting(Key, std::to_string(std::clamp(V, Lo, Hi)));
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
            };
            Size("GB of memory for recent zones", PreviewCache::MemorySetting, PreviewCache::MemoryGb(), 0, PreviewCache::MemoryMost,
                 "Zones already read stay loaded, so the next preview from one is quicker. 0 keeps none.");
            Size("GB of disk for preview files", PreviewCache::DiskSetting, PreviewCache::DiskGb(), PreviewCache::DiskLeast, PreviewCache::DiskMost,
                 "Kept in your temp folder, so a preview seen before opens at once. The oldest are deleted past this.");
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    void DrawMainMenuBar(ID3D11Device* Dev, LoadGamePanel& Panel, bool& OpenHelp, bool& Close, bool& Update)
    {
        if (ImGui::BeginMainMenuBar())
        {
            if (ImGui::BeginMenu("File")) { if (ImGui::MenuItem("Exit")) Close = true; ImGui::EndMenu(); }
            DrawUpdatesMenu();
            DrawBlenderSettingsMenu();
            DrawFormatAndFolderSettingsMenu();
            DrawPreviewSettingsMenu();
            if (ImGui::BeginMenu("Help"))
            {
                if (ImGui::MenuItem("Search syntax")) OpenHelp = true;
                ImGui::Separator();
                const std::string Log = Panel.ExportLog(), App = AppLog::SessionPath();
                if (ImGui::MenuItem("Export log", nullptr, false, !Log.empty())) UiAsync::OpenInShell(Log);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", Log.empty() ? "No export of this game in the export folder yet" : ("What the last export wrote and did not write\n" + Log).c_str());
                if (ImGui::MenuItem("App log")) UiAsync::OpenInShell(App);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("What GrayWolf did since it started\n%s", App.c_str());
                if (ImGui::MenuItem("Open log folder")) UiAsync::OpenInShell(std::filesystem::absolute(App).parent_path().string());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The app log's folder. Each export's log is in its game's export folder.");
                bool Verbose = AppLog::Verbose();
                if (ImGui::MenuItem("Verbose log (every step timed)", nullptr, &Verbose)) AppLog::SetVerbose(Verbose);
                ImGui::EndMenu();
            }
            ProjectLinks::DrawMenuBarIcons(Dev);
            ImGui::EndMainMenuBar();
        }
        // a newer GrayWolf: Download / Later, then Restart now (the helper replaces the files)
        if (DrawUpdateBanner()) Update = true;
    }

    // Bottom status bar (trims the work area before the dockspace claims the rest). Uses the
    // menu-bar idiom so the text is vertically centred in the frame height and never clipped.
    void DrawStatusBar(const ShellState& S)
    {
        const auto& Models = S.Catalog.Models;
        ImGuiViewport* MainVp = ImGui::GetMainViewport();
        if (ImGui::BeginViewportSideBar("##status", MainVp, ImGuiDir_Down, ImGui::GetFrameHeight(),
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar))
        {
            if (ImGui::BeginMenuBar())
            {
                ImGui::Text("%d assets", (int)Models.size() - S.Assets.Hidden);
                ImGui::TextDisabled("|");
                if (S.Selected >= 0 && S.Selected < (int)Models.size()) ImGui::Text("Selected: %s", Models[S.Selected].Name.c_str());
                else ImGui::TextDisabled("No selection");
                const char* Hint = "drag: orbit   \xC2\xB7   middle drag: pan   \xC2\xB7   wheel: zoom";
                ImGui::SameLine(std::max(0.0f, ImGui::GetWindowWidth() - ImGui::CalcTextSize(Hint).x - 14.0f));
                ImGui::TextDisabled("%s", Hint);
                ImGui::EndMenuBar();
            }
        }
        ImGui::End();
    }

    // First frame: split the dockspace so Extract and Library fill the left and Viewport the rest, all
    // filling the window (otherwise ImGui leaves them as small floating windows in the corner).
    void BuildDockLayout(unsigned int DockId)
    {
        static bool LayoutBuilt = false;
        if (LayoutBuilt) return;
        LayoutBuilt = true;
        ImGui::DockBuilderRemoveNode(DockId);
        ImGui::DockBuilderAddNode(DockId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(DockId, ImGui::GetMainViewport()->Size);
        ImGuiID Left = 0, Right = 0;
        ImGui::DockBuilderSplitNode(DockId, ImGuiDir_Left, 0.38f, &Left, &Right);
        // Tabbed together: reading a game and browsing what was exported are the same job seen
        // from two ends, and they never need to be visible at once.
        ImGui::DockBuilderDockWindow(Theme::ExtractWindow, Left);
        ImGui::DockBuilderDockWindow(Theme::LibraryWindow, Left);
        ImGui::DockBuilderDockWindow("Viewport", Right);
        ImGui::DockBuilderFinish(DockId);
    }

    // Filter help dialog (opened from the '?' button or the Help menu)
    void DrawFilterHelp(bool OpenHelp)
    {
        if (OpenHelp) ImGui::OpenPopup("Search syntax");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::BeginPopupModal("Search syntax", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Search matches the asset name");
            ImGui::Separator();
            ImGui::BulletText("space   =   AND  (every term must appear)");
            ImGui::BulletText("!term   =   the term must NOT appear");
            ImGui::BulletText("case-insensitive");
            ImGui::Spacing(); ImGui::TextDisabled("Examples");
            ImGui::BulletText("richtofen              names containing \"richtofen\"");
            ImGui::BulletText("zombie !head           \"zombie\" and not \"head\"");
            ImGui::BulletText("moon militarypolice    both terms");
            ImGui::Spacing();
            ImGui::TextDisabled("Tip: sort by any column by clicking its header.");
            ImGui::TextDisabled("Number ranges (bones, meshes, materials, size) are under Filters in the toolbar.");
            ImGui::Spacing();
            const float Width = ImGui::GetFontSize() * 8.0f;
            CentreButtons(1, Width);
            if (ImGui::Button("Got it", ImVec2(Width, 0))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    // What ends GrayWolf (Asked): true to do it, at once when nothing would be lost, else once answered. It
    // stops an export or an index.
    static bool AskStop(const LoadGamePanel& Panel, bool& Asked, const char* Ask, const char* Doing, const char* Yes, const char* No)
    {
        if (!Asked) return false;
        const std::string Running = Panel.Stopped();
        if (!ImGui::IsPopupOpen(Ask))
        {
            if (Running.empty()) return Asked = false, true;
            ImGui::OpenPopup(Ask);
        }
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal(Ask, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return false;
        if (Running.empty()) ImGui::Text("It is done: nothing is lost by %s.", Doing);
        else ImGui::Text("%s: %s stops it.", Running.c_str(), Doing);
        ImGui::TextDisabled("The files already written stay.");
        ImGui::Spacing();
        const ImVec2 Size(ImGui::GetFontSize() * 9.0f, 0);
        CentreButtons(2, Size.x);
        const bool Do = ImGui::Button(Yes, Size);
        ImGui::SameLine();
        if (ImGui::Button(No, Size) || Do)
        {
            Asked = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return Do;
    }

    // File > Exit or the window's cross
    bool AskClose(const LoadGamePanel& Panel, bool& Asked) { return AskStop(Panel, Asked, "Close GrayWolf?", "closing", "Close", "Keep open"); }
    // The update banner's restart
    bool AskUpdate(const LoadGamePanel& Panel, bool& Asked) { return AskStop(Panel, Asked, "Restart GrayWolf?", "restarting", "Restart now", "Later"); }

    // The question an export or a preview puts when it needs an image mip only the game's server
    // holds and cdn_images is "ask" (CdnObjects): once ever (the answer is saved), the export
    // waiting meanwhile
    void DrawCdnConsent()
    {
        static const bool Attached = (CdnObjects::AttachAsker(), true);
        (void)Attached;
        TakePickedCdnFolder();   // (also picked under the export formats)
        TakePickedTempFolder();
        static const bool Told = [] {
            if (const std::string Problem = TempFolder::Problem(); !Problem.empty()) UiAsync::Notify("Warning: " + Problem, true);
            return true;
        }();
        (void)Told;
        if (const std::string Problem = CdnObjects::TakeDirNotice(); !Problem.empty()) UiAsync::Notify("Not downloaded: " + Problem, true);
        std::string Host;
        const bool Asked = CdnObjects::Question(Host);
        if (Asked && !ImGui::IsPopupOpen("Full-size images")) ImGui::OpenPopup("Full-size images");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (!ImGui::BeginPopupModal("Full-size images", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::TextUnformatted("Full-size images (or zones and films the lists mark CDN) for this game are not on your disk.");
        ImGui::Text("The game downloads them from its own server (%s) while you play.", Host.c_str());
        ImGui::TextUnformatted("Download them now? They are kept in this folder:");
        const bool Writable = CdnFolderRow();
        ImGui::Spacing();
        ImGui::TextDisabled("These choices are saved; the export formats' \"Full-size images\" box and Settings > Folders change them.");
        ImGui::Spacing();
        const auto Close = [](bool Download) {
            CdnObjects::Answer(Download);
            ImGui::CloseCurrentPopup();
        };
        const ImVec2 Size(ImGui::GetFontSize() * 9.0f, 0);
        CentreButtons(2, Size.x);
        ImGui::BeginDisabled(!Writable);
        if (ImGui::Button("Download", Size)) Close(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Don't download", Size)) Close(false);
        // answered elsewhere (none pending any more): nothing left to ask
        if (!Asked && ImGui::IsPopupOpen("Full-size images")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
