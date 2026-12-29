#include "stdafx.h"

#include "ImGuiDialogs.h"
#include "CdnObjects.h"
#include "FileSystems.h"
#include "Strings.h"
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
    std::string Problem = State.Get(Dir, 3.0, [] { return CdnObjects::DirProblem(); });
    if (Problem.empty()) return true;
    Problem[0] = (char)std::toupper((unsigned char)Problem[0]);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.3f, 1.0f));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 29.0f);
    ImGui::TextUnformatted(Problem.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
    return false;
}

void TakePickedCdnFolder()
{
    if (std::string Picked; UiAsync::Picked("cdn.dir", Picked)) CdnObjects::ChooseDir(Picked);
}
