#include "stdafx.h"

#include "ImGuiDialogs.h"
#include "CdnObjects.h"
#include "FileSystems.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "TempFolder.h"
#include "UiAsync.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>


void SetBuf(char* Buf, size_t Size, const std::string& Value)
{
    strncpy_s(Buf, Size, Value.c_str(), _TRUNCATE);
}

std::string AbsoluteFolder(const std::string& Folder)
{
    std::filesystem::path P(Folder);
    if (!Folder.empty() && P.is_relative()) P = std::filesystem::path(FileSystems::GetApplicationPath()) / P;
    return P.lexically_normal().string();
}

bool ContainsNoCase(const std::string& Haystack, const char* Needle)
{
    if (Needle == nullptr || *Needle == 0) return true;
    const auto It = std::search(Haystack.begin(), Haystack.end(), Needle, Needle + strlen(Needle),
        [](char A, char B) { return tolower((unsigned char)A) == tolower((unsigned char)B); });
    return It != Haystack.end();
}

// a sentence that says what does not work, in orange, wrapped
static void DrawWarning(std::string Text)
{
    Text[0] = (char)std::toupper((unsigned char)Text[0]);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.3f, 1.0f));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 29.0f);
    ImGui::TextUnformatted(Text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

bool CdnFolderRow()
{
    static UiAsync::Cached<std::string> State;
    const std::string Dir = CdnObjects::Dir();
    const char* const Tip = "Where the images, zones and films downloaded from the games' servers are kept, on any drive.\n"
                            "Those already downloaded stay where they are and are still read from there.";
    if (ImGui::SmallButton("Downloads folder\xE2\x80\xA6##cdndir"))
        UiAsync::PickFolder("cdn.dir", "Select where to keep the downloaded images, zones and films", Dir);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
    if (!CdnObjects::DefaultDir())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Use default##cdndir")) CdnObjects::ChooseDir("");
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(Dir.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", Dir.c_str(), Tip);
    // looked at on a worker: the drive may be asleep
    const std::string Problem = State.Get(Dir, 3.0, [] { return CdnObjects::DirProblem(); });
    if (Problem.empty()) return true;
    DrawWarning(Problem);
    return false;
}

void TakePickedCdnFolder()
{
    if (std::string Picked; UiAsync::Picked("cdn.dir", Picked)) CdnObjects::ChooseDir(Picked);
}

void TempFolderRow()
{
    static UiAsync::Cached<std::string> State;
    const std::string Dir = TempFolder::Dir();
    const char* const Tip = "Where GrayWolf keeps its install indexes, extracted zones, previews and other temporary files, on any drive.\n"
                            "Used from the next start. Nothing is moved: to keep what is already made, close GrayWolf and move\n"
                            "the greyhound_* folders from the old folder to the new one; else they are made again.";
    if (ImGui::SmallButton("Temporary files folder\xE2\x80\xA6##tempdir"))
        UiAsync::PickFolder("temp.dir", "Select where to keep GrayWolf's temporary files", Dir);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
    if (!TempFolder::DefaultDir())
    {
        ImGui::SameLine();
        if (ImGui::SmallButton("Use default##tempdir")) TempFolder::ChooseDir("");
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(Dir.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\n%s", Dir.c_str(), Tip);
    // looked at on a worker: the drive may be asleep
    const std::string Problem = State.Get(Dir, 3.0, [] { return TempFolder::DirProblem(); });
    if (const std::string Note = TempFolder::Note(Problem); !Note.empty()) DrawWarning(Note);

    bool Cleanup = SettingsManager::GetSetting("temp_cleanup", "on") != "off";
    if (ImGui::Checkbox("Clean up old temporary files##tempcleanup", &Cleanup)) SettingsManager::SetSetting("temp_cleanup", Cleanup ? "on" : "off");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("%s", "Once a day, remove the temporary files not used for 30 days, and the oldest ones of a folder that grew too large.\n"
                                "The install indexes always stay. Unticked, nothing old is removed: the folder only grows.");
}

void TakePickedTempFolder()
{
    if (std::string Picked; UiAsync::Picked("temp.dir", Picked)) TempFolder::ChooseDir(Picked);
}
