#include "stdafx.h"

#include "ImGuiDialogs.h"
#include "CdnObjects.h"
#include "FileSystems.h"
#include "SettingsManager.h"
#include "Strings.h"
#include "TempFolder.h"
#include "UiAsync.h"

#include "imgui.h"
#ifdef GW_UI_TESTS
#include "imgui_internal.h"
#endif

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

void ShowFolder(const std::string& Dir)
{
    UiAsync::Run("create " + Dir, [Dir] {
        std::error_code Ec;
        std::filesystem::create_directories(Strings::ToUnicodeString(Dir), Ec);
        UiAsync::OpenInShell(Dir);
    });
}

void SameLineIfRoom(float Width)
{
    // (looked at from the line's start: a SameLine taken back would count its space in the window's width)
    const float Right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + Width <= Right) ImGui::SameLine();
}

float ValueComboWidth() { return std::min(ImGui::GetFontSize() * 20.0f, ImGui::GetContentRegionAvail().x); }

#ifdef GW_UI_TESTS
std::vector<CutCombo>& CutCombos()
{
    static std::vector<CutCombo> Cut;
    std::erase_if(Cut, [](const CutCombo& C) { return C.Frame < ImGui::GetFrameCount() - 1; });
    return Cut;
}
#endif

bool BeginValueCombo(const char* Id, const std::string& Value, int Flags)
{
    const ImGuiStyle& St = ImGui::GetStyle();
    const ImVec2 At = ImGui::GetCursorScreenPos();
    const float Width = ImGui::CalcItemWidth();
    const float Over = ImGui::CalcTextSize(Value.c_str()).x - (Width - ImGui::GetFrameHeight() - St.FramePadding.x);   // (the arrow's square)
#ifdef GW_UI_TESTS
    if (Over > 1.0f) CutCombos().push_back({ ImGui::GetCurrentWindow()->RootWindow->Name, Value, Over, At.x, At.y, At.x + Width, At.y + ImGui::GetFrameHeight(), ImGui::GetFrameCount() });
#else
    (void)At;
#endif
    const bool Open = ImGui::BeginCombo(Id, Value.c_str(), Flags);
    if (!Open && Over > 1.0f && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Value.c_str());
    return Open;
}

void CentreButtons(int Count, float Width)
{
    const float Row = Width * (float)Count + ImGui::GetStyle().ItemSpacing.x * (float)(Count - 1);
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - Row) * 0.5f);
}

void DrawWarning(std::string Text)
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
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(Dir.c_str());
    ImGui::PopTextWrapPos();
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

void TakePickedTempFolder()
{
    if (std::string Picked; UiAsync::Picked("temp.dir", Picked)) TempFolder::ChooseDir(Picked);
}
