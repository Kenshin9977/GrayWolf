#include "stdafx.h"

#include "ImGuiFilmList.h"
#include "ExportNaming.h"
#include "ImGuiLoadGamePanel.Common.h"
#include "UiAsync.h"

#include "imgui.h"

#include <algorithm>
#include <format>

namespace
{
    const char* WhereText(const Video::Entry& E)
    {
        switch (E.From)
        {
        case Video::Entry::Where::Casc: return "Battle.net storage";
        case Video::Entry::Where::Zip:  return "archive";
        default:                        return "file";
        }
    }

    std::string Megabytes(uint64_t Bytes) { return std::format("{:.1f} MB", Bytes / 1048576.0); }

    std::string Extension(const std::string& Name)
    {
        const std::string E = Video::Utf8(Video::PathOf(Name).extension());
        return E.empty() ? E : ExportNaming::Lower(E.substr(1));
    }
}

void FilmList::Ask(const Video::Entry& E, bool Show)
{
    Film F;
    F.Src = Now->Lib.SourceOf(E);
    F.Path = Now->Lib.DisplayPath(E);
    F.Name = Video::Utf8(Video::PathOf(E.Name).stem());
    F.Format = Extension(E.Name);
    F.Size = E.Size;
    F.Show = Show;
    if (Show) Opened = E.Name;
    Asked.push_back(std::move(F));
}

bool FilmList::Consume(std::vector<Film>& Out)
{
    Out.clear();
    Out.swap(Asked);
    return !Out.empty();
}

void FilmList::Filter()
{
    const std::string Key = std::format("{}|{}|{}", Query, SortColumn, SortDescending);
    if (RowsIn == Now.get() && RowsFor == Key) return;
    RowsIn = Now.get();
    RowsFor = Key;
    Rows.clear();
    const auto& All = Now->Lib.Entries();
    const std::string Want = ExportNaming::Lower(Query);
    for (int I = 0; I < (int)All.size(); I++)
        if (Want.empty() || Now->Lower[I].find(Want) != std::string::npos) Rows.push_back(I);
    std::stable_sort(Rows.begin(), Rows.end(), [&](int A, int B) {
        if (SortDescending) std::swap(A, B);
        if (SortColumn == 1) return All[A].Size < All[B].Size;
        if (SortColumn == 2) return All[A].From < All[B].From;
        return Now->Lower[A] < Now->Lower[B];
    });
}

void FilmList::DrawTable()
{
    const auto& All = Now->Lib.Entries();
    const ImGuiTableFlags Flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Sortable | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV;
    if (!ImGui::BeginTable("##films", 3, Flags)) return;
    const float Em = ImGui::GetFontSize();
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Film", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort);
    ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, Em * 6.0f);
    ImGui::TableSetupColumn("Kept in", ImGuiTableColumnFlags_WidthFixed, Em * 10.0f);
    ImGui::TableHeadersRow();
    if (ImGuiTableSortSpecs* Sort = ImGui::TableGetSortSpecs(); Sort != nullptr && Sort->SpecsDirty)
    {
        if (Sort->SpecsCount > 0)
        {
            SortColumn = Sort->Specs[0].ColumnIndex;
            SortDescending = Sort->Specs[0].SortDirection == ImGuiSortDirection_Descending;
        }
        Sort->SpecsDirty = false;
        Filter();
    }
    ImGuiListClipper Clip;
    Clip.Begin((int)Rows.size());
    while (Clip.Step())
        for (int R = Clip.DisplayStart; R < Clip.DisplayEnd; R++)
        {
            const Video::Entry& E = All[Rows[R]];
            ImGui::PushID(Rows[R]);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(E.Name.c_str(), Opened == E.Name, ImGuiSelectableFlags_SpanAllColumns)) Ask(E, true);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Megabytes(E.Size).c_str());
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", WhereText(E));
            ImGui::PopID();
        }
    ImGui::EndTable();
}

void FilmList::Draw(const std::string& Install)
{
    if (!Now || Now->Install != Install)
    {
        Now = std::make_shared<Listed>();
        Now->Install = Install;
        Opened.clear();
        UiAsync::Run("list films " + Install, [L = Now] {
            // Done whatever happens: the tab would wait for ever
            struct Ended { std::atomic<bool>& D; ~Ended() { D = true; } } End{ L->Done };
            try
            {
                if (!L->Lib.Open(L->Install, L->Error)) return;
                for (const auto& E : L->Lib.Entries()) { L->Lower.push_back(ExportNaming::Lower(E.Name)); L->Bytes += E.Size; }
            }
            catch (const std::exception& X) { L->Error = X.what(); }
        });
    }
    if (!Now->Done.load()) { LoadGameUi::Loading("Looking for the game's films"); return; }
    if (!Now->Error.empty()) { ImGui::TextWrapped("The films could not be listed: %s", Now->Error.c_str()); return; }

    const auto& All = Now->Lib.Entries();
    if (!Wanted.empty())
    {
        const std::string Want = ExportNaming::Lower(Wanted);
        Wanted.clear();
        for (const auto& E : All)
        {
            const auto P = Video::PathOf(E.Name);
            if (ExportNaming::Lower(Video::Utf8(P.filename())) != Want && ExportNaming::Lower(Video::Utf8(P.stem())) != Want) continue;
            Ask(E, true);
            break;
        }
    }
    if (All.empty())
    {
        ImGui::TextUnformatted("No film found in this game's folder.");
        return;
    }
    const float Em = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(Em * 18.0f);
    ImGui::InputTextWithHint("##film_query", "Film name", Query, sizeof(Query));
    Filter();
    ImGui::SameLine();
    const std::string Add = Rows.size() == 1 ? "List it in the Library" : std::format("List {} in the Library", Rows.size());
    ImGui::BeginDisabled(Rows.empty());
    if (ImGui::Button((Add + "###film_add").c_str()))
        for (const int R : Rows) Ask(All[R], false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s films, %s", ExportNaming::Thousands(All.size()).c_str(), Megabytes(Now->Bytes).c_str());
    if (Rows.empty())
    {
        if (LoadGameUi::NoResult(Query)) Query[0] = 0;
        return;
    }
    DrawTable();
}
