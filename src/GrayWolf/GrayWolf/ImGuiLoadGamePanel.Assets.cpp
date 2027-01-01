// The "By asset" tab: the install index (every asset of every zone, DiskGame::ZoneIndex) searched
// by name, the assets ticked exported alone with what they need (Context::Only, the dependencies
// pulled as usual), one asset previewed by exporting it alone to a temporary folder the Assets
// browser then shows.

#include "stdafx.h"

#include "ImGuiLoadGamePanel.h"
#include "ImGuiLoadGamePanel.Common.h"
#include "CdnObjects.h"
#include "ImGuiDialogs.h"
#include "PickList.h"
#include "Notes.h"
#include "AppLog.h"
#include "DiskGame.h"
#include "ExportFormats.h"
#include "EffectFiles.h"
#include "ExportNaming.h"
#include "SettingsManager.h"
#include "WraithX.h"

#include "imgui.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;
using namespace LoadGameUi;

namespace
{
    using ExportNaming::Thousands;

    // at most this many rows listed: a search that matches more says so
    constexpr size_t ShownAtMost = 20000;

    std::string Lower(std::string S)
    {
        for (char& C : S) C = (char)tolower((unsigned char)C);
        return S;
    }

    bool Same(const DiskGame::AssetId& A, const DiskGame::AssetId& B) { return A.K == B.K && A.Name == B.Name; }

    // "Oct 26": the day a file was last written
    std::string FileDay(const std::string& Path)
    {
        std::error_code Ec;
        const auto When = fs::last_write_time(Path, Ec);
        if (Ec) return {};
        const time_t T = std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(When));
        tm Local{};
        if (localtime_s(&Local, &T) != 0) return {};
        char B[32];
        strftime(B, sizeof(B), "%b %d", &Local);
        return B;
    }

    // where a film file is kept, for its row: "file", "Battle.net storage", "archive <its zip>"
    std::string WhereText(const Video::Entry& E)
    {
        switch (E.From)
        {
        case Video::Entry::Where::Casc: return "Battle.net storage";
        case Video::Entry::Where::Zip:  return "archive " + Video::Utf8(Video::PathOf(E.Path).filename());
        default:                        return "file";
        }
    }

    // a film's tags from what the index keeps of it: "HDR  " or "HDR+SDR  ", then "CDN  " when only
    // the game's server holds it
    std::string FilmTags(const DiskGame::Weight& W)
    {
        std::string T = !(W.A & DiskGame::FilmHdr) ? "" : W.A & DiskGame::FilmSdrTwin ? "HDR+SDR  " : "HDR  ";
        if (DiskGame::PlaceOf(W.A) == DiskGame::FilmPlace::OnCdn) T += "CDN  ";
        return T;
    }

    // what those tags mean, "" none
    std::string FilmTip(const DiskGame::Weight& W)
    {
        if (W.A & DiskGame::FilmHdr)
            return W.A & DiskGame::FilmSdrTwin ? "An HDR film the game also holds in SDR (1080p): the SDR version is previewed and exported,\n"
                                                 "unless \"HDR films\" is set to HDR in the export options."
                                               : "An HDR film (BT.2100 PQ): previewed and exported mapped to SDR,\n"
                                                 "or kept HDR (MP4 in HDR10) with \"HDR films\" set to HDR in the export options.";
        if (DiskGame::PlaceOf(W.A) == DiskGame::FilmPlace::OnCdn)
            return "Only on the game's server: the film is downloaded when previewed or exported (kept in " + CdnObjects::Dir() + "),\n"
                   "if \"Full-size images from the game's server\" allows it (asked once).";
        return "";
    }

    std::string CdnZoneTip()
    {
        return "Only on the game's server: its zone is downloaded when exported (kept in " + CdnObjects::Dir() + "),\n"
               "if \"Full-size images from the game's server\" allows it (asked once). Named after its zone.";
    }
}

// Worker (the zone list's, an index build's, an export's): the index kept, one row per asset at
// the first zone defining it, each name in lower case for the search, its display name after it
// when the index has one ("sat_camo_prestige_183 (rosette)": a camo found by either), and the weapon,
// operator, camo and level it names (InGameNames: "sat_vm_ar_kite_idle" found by AK-27); and first the film files of the game's
// folder, which need no index (their listing waited for: a second, started with the zone list)
void LoadGamePanel::KeepIndex(std::unique_ptr<DiskGame::ZoneIndex> Ix, std::vector<DiskGame::CdnAsset> Cdn, const std::string& Install)
{
    std::shared_ptr<const DiskGame::ZoneIndex> Shared(std::move(Ix));
    const std::shared_ptr<const FolderFilms> Films = FolderFilmsOf(Install);
    while (!Films->Done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const size_t FileCount = Films->Error.empty() ? Films->Lib.Entries().size() : 0;
    std::shared_ptr<AssetRows> Rows;
    std::string Day;
    if (Shared || FileCount)
    {
        Rows = std::make_shared<AssetRows>();
        Rows->Films = Films;
        for (uint32_t F = 0; F < (uint32_t)FileCount; F++)
        {
            const std::string& Name = Films->Lib.Entries()[F].Name;
            Rows->FilmIds.push_back({ DiskGame::Kind::Video, Name });
            Rows->Rows.emplace_back(AssetRows::InFolder, F);
            Rows->Lower.push_back(Lower(Name));
            Rows->Named.emplace_back();
        }
    }
    if (Shared)
    {
        Rows->Rows.reserve(Shared->Entries + FileCount);
        Rows->Lower.reserve(Shared->Entries + FileCount);
        Rows->Named.reserve(Shared->Entries + FileCount);
        const InGameNames::Table& InGame = Shared->Names();
        const bool Labelled = Shared->Labelled();
        for (size_t Z = 0; Z < Shared->Zones().size(); Z++)
        {
            const auto& Defined = Shared->Defined(Z);
            for (size_t I = 0; I < Defined.size(); I++)
            {
                if (DiskGame::IsEffectField(Defined[I].K, Defined[I].Name)) continue;
                const auto In = Shared->HeldIn(Defined[I]);   // a listed model too (IDiskZone::Listed)
                if (!In.empty() && In.front() != Z) continue;   // listed at its first zone only
                Rows->Rows.emplace_back((uint32_t)Z, (uint32_t)I);
                const std::string Label = Labelled ? Shared->Label(Defined[I]) : std::string();
                Rows->Lower.push_back(Lower(Label.empty() ? Defined[I].Name : Defined[I].Name + " (" + Label + ")"));
                Rows->Named.push_back(InGame.Find(Defined[I].Name));
            }
        }
        // then the models of the zones only the game's CDN holds, as their names tell
        Rows->Cdn = std::move(Cdn);
        for (uint32_t C = 0; C < (uint32_t)Rows->Cdn.size(); C++)
        {
            Rows->Rows.emplace_back(AssetRows::OnCdn, C);
            Rows->Lower.push_back(Lower(Rows->Cdn[C].Id.Name));
            Rows->Named.push_back(InGame.Find(Rows->Cdn[C].Id.Name));
        }
        Day = FileDay(Shared->File);
    }
    std::lock_guard<std::mutex> Lock(Mutex);
    DiskIndex = std::move(Shared);
    DiskAssets = std::move(Rows);
    DiskIndexDate = Day;
}

void LoadGamePanel::RowPicks::Set(uint32_t R, bool Pick)
{
    if (!Rows || R >= Rows->Rows.size()) return;
    if (On.size() != Rows->Rows.size()) On.assign(Rows->Rows.size(), 0);
    if ((On[R] != 0) == Pick) return;
    On[R] = Pick;
    const DiskGame::Kind K = Asset(R).K;
    if (Pick) { Count++; Kinds[K]++; }
    else
    {
        Count--;
        if (--Kinds[K] == 0) Kinds.erase(K);
    }
    Version++;
}

void LoadGamePanel::RowPicks::Clear()
{
    std::fill(On.begin(), On.end(), 0);
    Count = 0;
    Kinds.clear();
    Version++;
}

DiskGame::Selection LoadGamePanel::RowPicks::Rebind(std::shared_ptr<const AssetRows> NewRows, std::shared_ptr<const DiskGame::ZoneIndex> NewIx,
                                                    const DiskGame::Selection& Wanted)
{
    Rows = std::move(NewRows);
    Ix = std::move(NewIx);
    On.clear();
    Count = 0;
    Kinds.clear();
    Version++;
    DiskGame::Selection Unlisted = Wanted;
    if (Wanted.empty() || !Rows) return Unlisted;
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size(); R++)
        if (Wanted.count(Asset(R))) Set(R, true), Unlisted.erase(Asset(R));
    return Unlisted;
}

void LoadGamePanel::RowPicks::Add(const DiskGame::Selection& Assets)
{
    if (Assets.empty() || !Rows) return;
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size(); R++)
        if (Assets.count(Asset(R))) Set(R, true);
}

void LoadGamePanel::ShowPicks(const std::shared_ptr<const AssetRows>& Rows, const std::shared_ptr<const DiskGame::ZoneIndex>& Ix)
{
    SaveSession();   // the picks on screen put by under their game first
    PicksGame = Disk->Id();
    const auto [It, New] = PicksKept.try_emplace(PicksGame);
    if (New && KeepSession) Session::LoadPicks(PicksGame, It->second);
    const Session::Picks& Kept = It->second;
    PicksUnlisted = AssetPicks.Rebind(Rows, Ix, Kept.Assets);
    PicksKeptAt = AssetPicks.Version;   // nothing changed: the same picks
    AssetFocus = -1;
    FocusRestored = -1;
    PreviewQueued = -1;                 // a row number of the old list
    ScrollToFocus = false;
    if (Kept.Focus.Name.empty() || !Rows) return;
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size(); R++)
    {
        const DiskGame::AssetId& A = AssetPicks.Asset(R);
        if (A.K != Kept.Focus.K || A.Name != Kept.Focus.Name) continue;
        AssetFocus = FocusRestored = (int)R;
        ScrollToFocus = true;
        break;
    }
}

DiskGame::Selection LoadGamePanel::RowPicks::Assets() const
{
    DiskGame::Selection S;
    for (uint32_t R = 0; R < (uint32_t)On.size(); R++)
        if (On[R]) S.insert(Asset(R));
    return S;
}

void LoadGamePanel::KeepForUndo()
{
    DiskGame::Selection Now = AssetPicks.Assets();
    Now.insert(PicksUnlisted.begin(), PicksUnlisted.end());
    if (!Now.empty()) PicksKept[PicksGame].Cleared = std::move(Now);
}

// the picks cleared, back beside any made since
void LoadGamePanel::UndoClear()
{
    Session::Picks& Kept = PicksKept[PicksGame];
    DiskGame::Selection Wanted = std::move(Kept.Cleared);
    Kept.Cleared.clear();
    const DiskGame::Selection Now = AssetPicks.Assets();
    Wanted.insert(Now.begin(), Now.end());
    Wanted.insert(PicksUnlisted.begin(), PicksUnlisted.end());
    PicksUnlisted = AssetPicks.Rebind(AssetPicks.Rows, AssetPicks.Ix, Wanted);
}

// The rows matching the query, the kinds on and "picked only"; the counts per kind before the
// kinds are applied (the chips show them). Nothing is done while none of these changed.
void LoadGamePanel::Search(const std::shared_ptr<const AssetRows>& Rows, const DiskGame::ZoneIndex* Ix)
{
    std::string Key = std::string(AssetQueryBuf) + "|" + (AssetPickedOnly ? "picked " + std::to_string(AssetPicks.size()) : std::string()) + "|" +
                      (AssetNotedOnly ? "noted " + std::to_string(Notes::Version()) : std::string()) + "|";
    for (const DiskGame::Kind K : AssetKindsOff) Key += std::to_string((int)K) + ",";
    if (Rows == AssetSearchedIn && Key == AssetSearchedFor) return;
    AssetSearchedIn = Rows;
    AssetSearchedFor = Key;
    AssetHits.clear();
    AssetMatches.clear();
    AssetMatchesPickedAt = ~0ull;
    AssetHitKinds.clear();
    AssetHitsTotal = 0;
    AssetHitZones = 0;
    if (!Rows) return;

    static const InGameNames::Table NoNames;   // film files alone: no index, no name
    const InGameNames::Query Query(Ix ? Ix->Names() : NoNames, AssetQueryBuf);
    std::vector<uint8_t> ZoneSeen(Ix ? Ix->Zones().size() : 0, 0);
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size(); R++)
    {
        if (!Query.Empty() && !Query.Matches(Rows->Lower[R], Rows->Named[R])) continue;
        const uint32_t Z = Rows->Rows[R].first;
        const DiskGame::AssetId& A = Rows->Id(Ix, R);
        if (AssetPickedOnly && !AssetPicks.Has(R)) continue;
        if (AssetNotedOnly && !Notes::Find({ Disk->Id(), A.K, A.Name })) continue;
        AssetHitKinds[A.K]++;
        if (AssetKindsOff.count(A.K)) continue;
        AssetHitsTotal++;
        AssetMatches.push_back(R);
        if (Z == AssetRows::OnCdn) AssetHitZones++;   // a zone of its own each
        else if (Z != AssetRows::InFolder && !ZoneSeen[Z]) { ZoneSeen[Z] = 1; AssetHitZones++; }   // (a film file: in no zone)
        if (AssetHits.size() < ShownAtMost) AssetHits.push_back(R);
    }
    // by kind (models first, as DiskGame::Kinds orders them), then by name
    std::sort(AssetHits.begin(), AssetHits.end(), [&](uint32_t A, uint32_t B) {
        const DiskGame::Kind Ka = Rows->Id(Ix, A).K;
        const DiskGame::Kind Kb = Rows->Id(Ix, B).K;
        if (Ka != Kb) return Ka < Kb;
        return Rows->Lower[A] < Rows->Lower[B];
    });
}

// How many results there are and, on the same line for the list to stay where it is, what the index still
// lacks: its side files catching up behind (StartCatchUp; what they list comes when each ends), or to be asked for
void LoadGamePanel::DrawResultsLine(const DiskGame::ZoneIndex* Ix)
{
    std::string Text = Thousands(AssetHitsTotal) + " results";
    if (AssetHitZones) Text += " in " + Thousands(AssetHitZones) + " zones";
    if (AssetHitsTotal > AssetHits.size()) Text += ": showing the first " + Thousands(AssetHits.size()) + ", type more of the name to narrow it";
    const bool Updating = CatchingUp.load();
    const bool Lacks = !Updating && Ix && (!Ix->EffectsKept() || !Ix->SoundsKept()) && !Held() && !CaughtUp.load();
    if (!Updating && !Lacks) return CutText(Text, ImGui::GetContentRegionAvail().x);

    const std::string Missing = !Ix || Updating ? std::string() : Ix->EffectsKept() ? "sounds" : Ix->SoundsKept() ? "effects" : "sounds and effects";
    std::string Note, Button = Updating ? "Stop##catchup" : "List the " + Missing;
    if (Updating)
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Note = "\xC2\xB7  Updating the index: " + CatchUpStep;
    }
    else Note = "\xC2\xB7  The " + Missing + " are not listed yet.";
    const float Room = ImGui::GetContentRegionAvail().x - ButtonRoom(Button.c_str()) - ImGui::GetStyle().ItemSpacing.x;
    const float NoteRoom = std::min(ImGui::CalcTextSize(Note.c_str()).x, std::max(ImGui::GetFontSize() * 14.0f, Room - ImGui::CalcTextSize(Text.c_str()).x));
    CutText(Text, Room - NoteRoom);
    ImGui::SameLine();
    CutText(Note, NoteRoom);
    ImGui::SameLine();
    const bool Hit = ImGui::SmallButton(Button.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip(Updating ? "What was read is kept: it goes on from there next time" : "Reads the zones once, in the background");
    if (!Hit) return;
    if (Updating) return CatchUpCancel.store(true);
    const std::string Install = GameBuf;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        CatchUpTried.erase(std::string(Disk->Id()) + "|" + Install);
    }
    StartCatchUp(*Disk, DiskOptions(*Disk, Install), Install);
}

void LoadGamePanel::DrawAssetTab()
{
    if (!ZonesListed())
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        DrewIndicator = true;
        Loading("Reading " + std::string(Disk->Title()) + ": " + Status);
        return;
    }
    std::shared_ptr<const AssetRows> Rows;
    std::shared_ptr<const DiskGame::ZoneIndex> Ix;
    size_t ZoneCount = 0;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Rows = DiskAssets;
        Ix = DiskIndex;
        ZoneCount = DiskZoneNames.size();
        // the row clicked belongs to the zone list it was clicked in (the picks come along: ShowPicks)
        if (AssetPicksFor != DiskZonesFor)
        {
            AssetFocus = -1;
            TopRow = -1;
            PreviewQueued = -1;
            AssetPicksFor = DiskZonesFor;
            AssetSearchedFor.clear();
        }
    }
    const bool SameGame = PicksGame == Disk->Id();
    // the rows read again behind: not while a click is under way, which goes to the row it began on
    if (SameGame && AssetPicks.Rows && Rows && AssetPicks.Rows != Rows && ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        Rows = AssetPicks.Rows;
        Ix = AssetPicks.Ix;
    }
    // other rows (the start, an index rebuilt, another game): the same assets picked in them
    if (AssetPicks.Rows != Rows || !SameGame)
    {
        const bool Rebuilt = SameGame && AssetPicks.Rows != nullptr;
        ShowPicks(Rows, Ix);
        // (rows read again behind: the list stays where it is, the row highlighted again without scrolling to it)
        if (Rebuilt) FocusRestored = -1, ScrollToFocus = false;
    }
    if (!FilmWanted.empty()) OpenWantedFilm(Rows.get(), Ix.get());
    // the film files of the game's folder are listed without an index
    const bool Listed = Rows && !Rows->Rows.empty();
    // "Index the install", or its progress while it runs
    const auto IndexButton = [&](ImVec2 Size) {
        if (Busy.load() && BusyLabel == IndexLabel)
        {
            std::string Step;
            {
                std::lock_guard<std::mutex> Lock(Mutex);
                Step = DiskStep;
            }
            DrewIndicator = true;
            Loading("Indexing: " + Step);
        }
        else if (ImGui::Button("Index the install", Size))
        {
            DiskCancel.store(false);
            DiskStartedAt = ImGui::GetTime();
            StartWork(IndexLabel, &LoadGamePanel::DoIndexDiskZones);
        }
    };

    // not indexed yet: the one thing to do, and the way around it
    if (ZoneCount == 0 && !Listed)
    {
        // nothing to index: the folder is not the game's, or its reader found nothing in it
        std::string Why;
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            Why = Status;
        }
        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() * 2));
        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "No zone of %s found in this folder", Disk->Title());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(Why.c_str());
        ImGui::TextDisabled("Choose the game's install folder with \"Change game\" above, or another game under \"Read with\".");
        ImGui::PopTextWrapPos();
        return;
    }
    if (!Ix && !Listed)
    {
        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() * 2));
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.35f);
        ImGui::Text("List what %s holds", Disk->Title());
        ImGui::PopFont();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::min(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 40.0f));
        ImGui::Text("GrayWolf opens each of the game's %s zones once to list its models, images, animations and sounds. "
                    "Then you search and pick assets by name.", Thousands(ZoneCount).c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        Theme::PushPrimary();
        IndexButton(ImVec2(ImGui::GetFontSize() * 12.0f, ImGui::GetFrameHeight() * 1.6f));
        Theme::PopPrimary();
        ImGui::TextDisabled("A few minutes the first time, then kept  \xC2\xB7  the game is never launched");
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::TextDisabled("Just want a whole map?");
        ImGui::SameLine();
        if (ImGui::SmallButton("Pick by zone / map")) WantTab = 1;
        ImGui::SameLine();
        ImGui::TextDisabled("(no index needed)");
        return;
    }
    // the folder's film files alone: the rest once the install is indexed
    if (!Ix && ZoneCount > 0)
    {
        IndexButton(ImVec2(0, 0));
        ImGui::SameLine();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Only the game's film files are listed: index the install to list its models, images, animations and sounds too.");
        ImGui::PopTextWrapPos();
    }

    const bool Swapped = AssetSearchedIn && AssetSearchedIn != Rows;
    Search(Rows, Ix.get());
    // the side pane beside the list in a wide window, under it in a narrow one
    const ImVec2 Room = ImGui::GetContentRegionAvail();
    const bool Wide = Room.x > ImGui::GetFontSize() * 50.0f;
    const float Pane = std::min(ImGui::GetFontSize() * 22.0f, Room.x * 0.38f);
    // nothing clicked or picked yet: the list takes the room, a line under it says what to do
    static const char* const Hint = "Tick to pick for export (Shift+click: every row between), click a name to preview it.";
    const float HintRoom = ImGui::CalcTextSize(Hint, nullptr, false, Room.x).y + ImGui::GetStyle().ItemSpacing.y;
    const size_t Undoable = PicksKept[PicksGame].Cleared.size();
    const bool ShowPane = (AssetFocus >= 0 && AssetFocus < (int)Rows->Rows.size()) || !AssetPicks.empty() || Undoable;
    ImGui::BeginChild("##assetlist", !ShowPane ? ImVec2(0, -HintRoom)
                                     : Wide    ? ImVec2(-Pane - ImGui::GetStyle().ItemSpacing.x, 0)
                                               : ImVec2(0, Room.y * 0.62f));
    {
        // the search, "picked only", the kinds as chips with their counts
        const std::string PickedLabel = "Picked only (" + Thousands(AssetPicks.size()) + ")";
        ImGui::SetNextItemWidth(-(ImGui::CalcTextSize(PickedLabel.c_str()).x + ImGui::CalcTextSize("With notes").x +
                                  (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetStyle().ItemSpacing.x) * 2));
        ImGui::InputTextWithHint("##assetquery", "Search by name, weapon, operator, map or camo: AK-47, zombie, nuketown\xE2\x80\xA6", AssetQueryBuf, sizeof(AssetQueryBuf));
        ImGui::SameLine();
        ImGui::Checkbox(PickedLabel.c_str(), &AssetPickedOnly);
        ImGui::SameLine();
        ImGui::Checkbox("With notes", &AssetNotedOnly);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only the assets you have written a note on");
        bool First = true;
        for (const auto& [K, N] : AssetHitKinds)
        {
            const bool On = !AssetKindsOff.count(K);
            const std::string Label = DiskGame::KindFolder(K) + "  " + Thousands(N) + "##chip" + std::to_string((int)K);
            const float Width = ImGui::CalcTextSize(Label.c_str(), nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2;
            if (!First) SameLineIfRoom(Width);
            First = false;
            if (!On)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            }
            if (ImGui::Button(Label.c_str()))
            {
                if (On) AssetKindsOff.insert(K);
                else AssetKindsOff.erase(K);
            }
            if (!On) ImGui::PopStyleColor(2);
        }
        DrawResultsLine(Ix.get());
        // how many results are picked, the ones past the list's cap too (the header's box)
        if (!PicksUnlisted.empty())
            ImGui::TextDisabled("%s of your picks are not in this list (kept for when they are)", Thousands(PicksUnlisted.size()).c_str());
        if (AssetMatchesPickedAt != AssetPicks.Version)
        {
            AssetMatchesPicked = (size_t)std::count_if(AssetMatches.begin(), AssetMatches.end(), [&](uint32_t R) { return AssetPicks.Has(R); });
            AssetMatchesPickedAt = AssetPicks.Version;
        }

        std::string Filters = AssetQueryBuf[0] ? std::string("name containing \"") + AssetQueryBuf + "\"" : std::string();
        if (AssetPickedOnly) Filters += (Filters.empty() ? "" : ", ") + std::string("picked only");
        if (AssetNotedOnly) Filters += (Filters.empty() ? "" : ", ") + std::string("with notes only");
        if (!AssetKindsOff.empty()) Filters += (Filters.empty() ? "" : ", ") + Thousands(AssetKindsOff.size()) + " kinds hidden";
        const ImGuiTableFlags Flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter |
                                      ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
        if (AssetHits.empty() && !Filters.empty())
        {
            if (NoResult(Thousands(Rows->Rows.size()) + (Ix ? " assets indexed" : " films listed") + ", none with " + Filters))
            {
                AssetQueryBuf[0] = 0;
                AssetPickedOnly = false;
                AssetNotedOnly = false;
                AssetKindsOff.clear();
            }
        }
        else if (ImGui::BeginTable("##assets", 4, Flags, ImVec2(0, 0)))
        {
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 1.0f));   // rows a line tall
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("##pick", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 3.0f);
            ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("material").x + ImGui::GetFontSize());
            ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            PickList::HeadersRow(AssetMatchesPicked, AssetMatches.size(), [&](bool On) {
                if (!On && AssetMatchesPicked > 1) KeepForUndo();
                for (const uint32_t R : AssetMatches) AssetPicks.Set(R, On);
            }, "Every result of this search and these kinds");
            const PickList::List Picks{ PickList::Checks, (int)AssetHits.size(), [&](int Row, bool On) { AssetPicks.Set(AssetHits[Row], On); } };
            // other rows came in (the index read again): the one at the top stays there
            if (Swapped && TopRow > 0 && RowHeight > 0)
                for (int Row = 0; Row < (int)AssetHits.size(); Row++)
                    if (Same(Rows->Id(Ix.get(), AssetHits[Row]), TopAsset))
                    {
                        ImGui::SetScrollY(ImGui::GetScrollY() + (float)(Row - TopRow) * RowHeight);
                        break;
                    }
            PickList::Rows(Picks, [&](ImGuiListClipper& Clipper) {
                // the asset clicked last run, scrolled to once
                int ScrollRow = -1;
                if (ScrollToFocus)
                {
                    const auto At = std::find(AssetHits.begin(), AssetHits.end(), (uint32_t)AssetFocus);
                    if (At != AssetHits.end()) Clipper.IncludeItemByIndex(ScrollRow = (int)(At - AssetHits.begin()));
                    ScrollToFocus = false;
                }
                while (Clipper.Step())
                    for (int Row = Clipper.DisplayStart; Row < Clipper.DisplayEnd; Row++)
                    {
                        const uint32_t R = AssetHits[Row];
                        const DiskGame::AssetId& A = Rows->Id(Ix.get(), R);
                        const DiskGame::CdnAsset* Cdn = Rows->CdnOf(R);
                        const Video::Entry* File = Rows->FilmOf(R);
                        ImGui::PushID((int)R);
                        ImGui::TableNextRow();
                        ImGui::TableSetColumnIndex(0);
                        bool Picked = AssetPicks.Has(R);
                        PickList::Item(Row);
                        ImGui::Checkbox("##pick", &Picked);   // the scope applies it
                        ImGui::TableSetColumnIndex(1);
                        const std::string* Note = Notes::Find({ Disk->Id(), A.K, A.Name });
                        const std::string Label = (Note ? std::string(Theme::Icon::Note) + "  " : std::string()) + Rows->Shown(Ix.get(), R) + "###name";
                        if (ImGui::Selectable(Label.c_str(), AssetFocus == (int)R,
                                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick))
                        {
                            // a click previews it; one only on the game's server (a download) takes a double click,
                            // which also previews the focused row again
                            const bool Double = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                            const bool Wanted = Double ? !Busy.load() : (AssetFocus != (int)R || FocusRestored == (int)R) && !Cdn;
                            FocusRestored = -1;
                            if (AssetFocus != (int)R) PreviewQueued = -1;
                            if (Wanted && A.K != DiskGame::Kind::Anim) PreviewQueued = (int)R;
                            AssetFocus = (int)R;
                        }
                        if (Row == ScrollRow) ImGui::SetScrollHereY(0.5f);
                        if (Note && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", Note->c_str());
                        ImGui::TableSetColumnIndex(2);
                        ImGui::TextDisabled("%s", DiskGame::KindName(A.K));
                        ImGui::TableSetColumnIndex(3);
                        // a zone only the game's CDN holds: said so, as the zone list does
                        // a film: its tags (FilmTags) and size; a film file: its size and where it is kept
                        const DiskGame::Weight W = A.K == DiskGame::Kind::Video ? Rows->WeightOf(Ix.get(), R) : DiskGame::Weight();
                        if (File)
                        {
                            ImGui::TextDisabled("%s  %s", DiskGame::Sizes::Text(File->Size).c_str(), WhereText(*File).c_str());
                            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", Rows->Films->Lib.DisplayPath(*File).c_str());
                        }
                        else if (Cdn) ImGui::TextDisabled("CDN  %s", Cdn->Zone.c_str());
                        else if (W.Bytes) ImGui::TextDisabled("%s%s  %s", FilmTags(W).c_str(), DiskGame::Sizes::Text(W.Bytes).c_str(), Rows->Zone(Ix.get(), R).c_str());
                        else ImGui::TextDisabled("%s", Rows->Zone(Ix.get(), R).c_str());
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                            if (const std::string Tip = Cdn ? CdnZoneTip() : FilmTip(W); !Tip.empty()) ImGui::SetTooltip("%s", Tip.c_str());
                        ImGui::PopID();
                    }
                RowHeight = Clipper.ItemsHeight;
            });
            TopRow = RowHeight > 0 && !AssetHits.empty() ? std::clamp((int)(ImGui::GetScrollY() / RowHeight), 0, (int)AssetHits.size() - 1) : -1;
            if (TopRow >= 0) TopAsset = Rows->Id(Ix.get(), AssetHits[TopRow]);
            ImGui::PopStyleVar();
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
    // the last row clicked, once what runs has ended (a preview cancelled drops it)
    if (Busy.load() && DiskCancel.load()) PreviewQueued = -1;
    if (PreviewQueued >= 0 && PreviewQueued < (int)Rows->Rows.size() && !Busy.load())
    {
        const uint32_t R = (uint32_t)std::exchange(PreviewQueued, -1);
        const DiskGame::CdnAsset* Cdn = Rows->CdnOf(R);
        if (Rows->FilmOf(R)) ShowFilm(*Rows, R);
        else StartPreview(Rows->Id(Ix.get(), R), Cdn ? Cdn->Zone : std::string());
    }
    if (!ShowPane)
    {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", Hint);
        ImGui::PopTextWrapPos();
        return;
    }
    if (Wide) ImGui::SameLine();

    // the side pane: the asset clicked (where it is, pick it, preview it), then what is picked
    ImGui::BeginChild("##assetpane", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (AssetFocus < 0 || AssetFocus >= (int)Rows->Rows.size())
        ImGui::TextDisabled("Click an asset to see where it is and preview it.");
    else
    {
        const DiskGame::AssetId A = Rows->Id(Ix.get(), (uint32_t)AssetFocus);
        const DiskGame::CdnAsset* Cdn = Rows->CdnOf((uint32_t)AssetFocus);
        const Video::Entry* File = Rows->FilmOf((uint32_t)AssetFocus);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(Rows->Shown(Ix.get(), (uint32_t)AssetFocus).c_str());
        ImGui::PopTextWrapPos();
        ImGui::TextDisabled("%s", DiskGame::KindName(A.K));
        Notes::Box({ Disk->Id(), A.K, A.Name }, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 2.0f + ImGui::GetStyle().FramePadding.y * 2.0f));
        ImGui::Spacing();
        const auto In = Cdn || File ? std::vector<size_t>() : Ix->HeldIn(A);
        if (File)
        {
            ImGui::TextDisabled("Stored in");
            ImGui::PushTextWrapPos(0.0f);
            ImGui::BulletText("%s", Rows->Films->Lib.DisplayPath(*File).c_str());
            ImGui::TextDisabled("Film of %s in the game's folder (%s), in no zone: played from where it is stored, exported as stored "
                                "to videos\\ (and as MP4 too with \"Video files\" set to \"+ MP4\" in the export options).",
                                DiskGame::Sizes::Text(File->Size).c_str(), WhereText(*File).c_str());
            ImGui::PopTextWrapPos();
        }
        else if (Cdn)
        {
            ImGui::TextDisabled("Stored in");
            ImGui::BulletText("%s (%s)", Cdn->Zone.c_str(), DiskGame::Sizes::Text(Cdn->Bytes).c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Only on the game's server: the zone is downloaded when exported, if \"Full-size images from the game's "
                                "server\" allows it (asked once). Its model is named after the zone%s.",
                                Cdn->Cut ? ", whose name was cut: the '*' stands for the rest" : "");
            ImGui::PopTextWrapPos();
        }
        else
            ImGui::TextDisabled(In.size() == 1 ? "Stored in" : "Stored in %zu zones", In.size());
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            for (size_t k = 0; k < In.size() && k < 6; k++)
            {
                const std::string Level = In[k] < DiskZoneLevels.size() ? DiskZoneLevels[In[k]] : std::string();
                ImGui::BulletText("%s%s%s%s", Ix->Zones()[In[k]].c_str(), Level.empty() ? "" : " (", Level.c_str(), Level.empty() ? "" : ")");
            }
            if (In.size() > 6) ImGui::TextDisabled("and %zu more", In.size() - 6);
        }
        if (const DiskGame::Weight W = A.K == DiskGame::Kind::Video && !Cdn ? Rows->WeightOf(Ix.get(), (uint32_t)AssetFocus) : DiskGame::Weight(); W.Bytes)
        {
            using DiskGame::FilmPlace;
            const FilmPlace P = DiskGame::PlaceOf(W.A);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Film of %s, %s", DiskGame::Sizes::Text(W.Bytes).c_str(),
                                P == FilmPlace::OnDisk  ? "in the install's packages"
                                : P == FilmPlace::OnCdn ? "only on the game's server: downloaded when previewed or exported (then kept), if "
                                                          "\"Full-size images from the game's server\" allows it (asked once)"
                                                        : "in no package of the install (the game streams it)");
            if (W.A & DiskGame::FilmHdr)
                ImGui::TextDisabled("%s", W.A & DiskGame::FilmSdrTwin
                                              ? "HDR, with the game's own SDR version beside it: the SDR version is previewed and exported "
                                                "(\"HDR films\": SDR); set it to HDR for the HDR film, its MP4 in HDR10."
                                              : "HDR (BT.2100 PQ): previewed and exported mapped to SDR (\"HDR films\": SDR); "
                                                "set it to HDR to keep it HDR, its MP4 in HDR10.");
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();
        const bool Picked = AssetPicks.Has((uint32_t)AssetFocus);
        if (ImGui::Button(Picked ? "Unpick" : "Pick", ImVec2(ImGui::GetFontSize() * 6.0f, 0))) AssetPicks.Set((uint32_t)AssetFocus, !Picked);
        ImGui::SameLine();
        ImGui::BeginDisabled(A.K == DiskGame::Kind::Anim);
        if (ImGui::Button("Preview", ImVec2(ImGui::GetFontSize() * 6.0f, 0)))
        {
            if (File) ShowFilm(*Rows, (uint32_t)AssetFocus);
            else StartPreview(A, Cdn ? Cdn->Zone : std::string());
        }
        ImGui::EndDisabled();
        if (A.K == DiskGame::Kind::Anim && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("An animation is not previewed: exported alone, it has no model to play on");
        ImGui::PushTextWrapPos(0.0f);
        if (File) ImGui::TextDisabled("Preview lists it in the Library and plays it in the Viewport (or click its row).");
        else if (A.K == DiskGame::Kind::Camo)
            ImGui::TextDisabled("Preview exports it alone to a temporary folder and shows its main image in the Viewport, the others in the "
                                "Library (or click its row). To see it worn, preview a weapon and choose it with the Camo button.");
        else
            ImGui::TextDisabled("Preview exports it alone to a temporary folder and shows it in the Viewport (or %s its row). "
                                "%s come along, from whichever zone holds them.",
                                Cdn ? "double-click" : "click",
                                A.K == DiskGame::Kind::Fx? "Its materials, images and models, and the effects it starts," : "Its images and materials");
        ImGui::PopTextWrapPos();
    }
    if (!AssetPicks.empty())
    {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Text("Picked (%s)", Thousands(AssetPicks.size()).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear##picks")) KeepForUndo(), AssetPicks.Clear(), PicksUnlisted.clear();
        size_t Shown = 0;
        for (uint32_t R = 0; R < (uint32_t)AssetPicks.On.size() && Shown < 12; R++)
        {
            if (!AssetPicks.On[R]) continue;
            const DiskGame::AssetId& A = AssetPicks.Asset(R);
            ImGui::PushID((int)R);
            const bool Remove = ImGui::SmallButton("x");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", DiskGame::KindName(A.K));
            ImGui::SameLine();
            ImGui::TextUnformatted(A.Name.c_str());
            ImGui::PopID();
            if (Remove) AssetPicks.Set(R, false);
            Shown++;
        }
        if (AssetPicks.size() > 12) ImGui::TextDisabled("and %s more (\"Picked only\" lists them)", Thousands(AssetPicks.size() - 12).c_str());
    }
    if (const size_t Cleared = PicksKept[PicksGame].Cleared.size())
    {
        ImGui::Spacing();
        if (ImGui::SmallButton(("Undo clear (" + Thousands(Cleared) + ")##picks").c_str())) UndoClear();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Picks the assets cleared last again, beside what is picked now");
    }
    ImGui::EndChild();
}

void LoadGamePanel::StartPreview(const DiskGame::AssetId& A, const std::string& Zone)
{
    if (Held()) return;
    PreviewWanted = A;
    PreviewZone = Zone;
    CamoWanted.clear();
    DiskCancel.store(false);
    DiskStartedAt = ImGui::GetTime();
    StartWork(PreviewLabel, &LoadGamePanel::DoPreview);
}

// The film files of Install's folder, their listing started on a thread of its own when another
// folder is asked for (the frame's and the workers' callers share it)
std::shared_ptr<LoadGamePanel::FolderFilms> LoadGamePanel::FolderFilmsOf(const std::string& Install)
{
    std::lock_guard<std::mutex> Lock(Mutex);
    if (Folder && Folder->Install == Install) return Folder;
    Folder = std::make_shared<FolderFilms>();
    Folder->Install = Install;
    UiAsync::Run("list films " + Install, [L = Folder] {
        // Done whatever happens: the zone list's worker waits for it
        struct Ended { std::atomic<bool>& D; ~Ended() { D = true; } } End{ L->Done };
        try
        {
            L->Lib.Open(L->Install, L->Error);
        }
        catch (const std::exception& X) { L->Error = X.what(); }
    });
    return Folder;
}

// A film file previewed: the shell lists it in the Library and plays it from where it is stored
void LoadGamePanel::ShowFilm(const AssetRows& Rows, uint32_t R)
{
    const Video::Entry& E = *Rows.FilmOf(R);
    ShownFilm F;
    F.Src = Rows.Films->Lib.SourceOf(E);
    F.Path = Rows.Films->Lib.DisplayPath(E);
    F.Name = Video::Utf8(Video::PathOf(E.Name).stem());
    const std::string Ext = Video::Utf8(Video::PathOf(E.Name).extension());
    F.Format = Ext.empty() ? Ext : Lower(Ext.substr(1));
    F.Size = E.Size;
    F.Show = true;
    FilmsAsked.push_back(std::move(F));
}

// ui-record's "film": a film file by its file name (extension or not), else the index's film of that
// name (its display name after it or not), focused and previewed
void LoadGamePanel::OpenWantedFilm(const AssetRows* Rows, const DiskGame::ZoneIndex* Ix)
{
    const std::string Want = Lower(FilmWanted);
    FilmWanted.clear();
    if (Rows == nullptr) return;
    int Found = -1;
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size() && Found < 0; R++)
        if (const Video::Entry* E = Rows->FilmOf(R))
        {
            const auto P = Video::PathOf(E->Name);
            if (Lower(Video::Utf8(P.filename())) == Want || Lower(Video::Utf8(P.stem())) == Want) Found = (int)R;
        }
    for (uint32_t R = 0; R < (uint32_t)Rows->Rows.size() && Found < 0; R++)
        if (Rows->Id(Ix, R).K == DiskGame::Kind::Video && (Rows->Lower[R] == Want || Rows->Lower[R].rfind(Want + " (", 0) == 0)) Found = (int)R;
    if (Found < 0) return;
    AssetFocus = Found;
    if (Rows->FilmOf((uint32_t)Found)) ShowFilm(*Rows, (uint32_t)Found);
    else
    {
        const DiskGame::CdnAsset* Cdn = Rows->CdnOf((uint32_t)Found);
        StartPreview(Rows->Id(Ix, (uint32_t)Found), Cdn ? Cdn->Zone : std::string());
    }
}

void LoadGamePanel::SyncCamos(PreviewCamos& C)
{
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        if (Camos.Listed || Camos.Model.empty()) C.WantList = false;
        if (Camos.Model.empty()) C.WantWear = false;
    }
    if ((C.WantList || C.WantWear) && !Busy.load() && Disk != nullptr)
    {
        const bool Wear = std::exchange(C.WantWear, false);   // a list asked too: the next time
        if (Wear) CamoWanted = C.Wear;
        else C.WantList = false;
        DiskCancel.store(false);
        DiskStartedAt = ImGui::GetTime();
        StartWork(PreviewLabel, Wear ? &LoadGamePanel::DoPreview : &LoadGamePanel::DoListCamos);
    }
    std::lock_guard<std::mutex> Lock(Mutex);
    if (C.Model != Camos.Model || C.Listed != Camos.Listed || C.Worn != Camos.Worn)
    {
        const PreviewCamos Asked = std::move(C);
        C = Camos;
        C.WantList = Asked.WantList, C.WantWear = Asked.WantWear, C.Wear = Asked.Wear;
    }
    C.Busy = Busy.load();
}

// Worker: the previewed model's zone read for it (its preview written again, unchanged, when the zone is
// not kept), asked for the camos the model can wear, and kept
void LoadGamePanel::DoListCamos()
{
    // (a zone walked for another asset does not know this model's)
    const auto Reads = [&](const auto& Held) { return Held->Zone && (!Held->Only || Held->Only->count(PreviewWanted) != 0); };
    auto Held = PreviewZones.Take(PreviewPrint, PreviewZonePath);
    if (!Reads(Held))
    {
        CamoListing = true;
        DoPreview();
        CamoListing = false;
        Held = PreviewZones.Take(PreviewPrint, PreviewZonePath);
    }
    ListCamos(Reads(Held) ? Held->Zone.get() : nullptr);
    if (Held->Zone && !Held->Zone->Park()) Held->Zone.reset();
    PreviewZones.Put(std::move(Held), true);
}

// Worker: the camos the previewed model can wear, by the zone read for it; none without one
void LoadGamePanel::ListCamos(DiskGame::IDiskZone* Zone)
{
    std::vector<DiskGame::IDiskZone::CamoChoice> List;
    if (Zone != nullptr)
    {
        Zone->Resume();
        List = Zone->CamosOf(PreviewWanted.Name);
    }
    std::lock_guard<std::mutex> Lock(Mutex);
    if (DiskCancel.load()) return;
    Camos.List = std::move(List);
    Camos.Listed = true;
}

void LoadGamePanel::Script(const std::string& StepJson)
{
    const nlohmann::json St = nlohmann::json::parse(StepJson, nullptr, false);
    if (!St.is_object()) return;
    if (St.contains("tab")) WantTab = St["tab"].get<std::string>() == "zone" ? 1 : 0;
    if (St.contains("film")) { WantTab = 0; FilmWanted = St["film"].get<std::string>(); }
    if (St.contains("query")) SetBuf(AssetQueryBuf, sizeof(AssetQueryBuf), St["query"].get<std::string>());
    if (St.contains("zonefilter")) SetBuf(DiskZoneFilterBuf, sizeof(DiskZoneFilterBuf), St["zonefilter"].get<std::string>());
    if (St.contains("search")) SetBuf(SettingsSearchBuf, sizeof(SettingsSearchBuf), St["search"].get<std::string>());
    if (St.contains("dismiss"))
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        LastRun = {};
    }
    std::shared_ptr<const AssetRows> Rows;
    std::shared_ptr<const DiskGame::ZoneIndex> Ix;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Rows = DiskAssets;
        Ix = DiskIndex;
        if (St.contains("zones"))
            for (const auto& Z : St["zones"])
                for (size_t i = 0; i < DiskZoneNames.size(); i++)
                    if (DiskZoneNames[i] == Z.get<std::string>()) DiskZoneFlags[i] = 1;
    }
    // an asset's row by its name (the first of that name; its display name may follow it)
    const auto Row = [&](const std::string& Name) -> int {
        if (!Rows) return -1;
        const std::string Want = Lower(Name);
        for (size_t R = 0; R < Rows->Lower.size(); R++)
            if (Rows->Lower[R] == Want || Rows->Lower[R].rfind(Want + " (", 0) == 0) return (int)R;
        return -1;
    };
    const auto Asset = [&](int R) { return Rows->Id(Ix.get(), (uint32_t)R); };
    const auto ZoneOf = [&](int R) { const DiskGame::CdnAsset* C = Rows->CdnOf((uint32_t)R); return C ? C->Zone : std::string(); };
    if (St.contains("noted")) AssetNotedOnly = St["noted"].get<bool>();
    if (St.contains("focus")) AssetFocus = Row(St["focus"].get<std::string>());
    if (St.contains("pick"))
        for (const auto& N : St["pick"])
            if (const int R = Row(N.get<std::string>()); R >= 0)
            {
                if (Disk != nullptr && (AssetPicks.Rows != Rows || PicksGame != Disk->Id())) ShowPicks(Rows, Ix);
                AssetPicks.Set((uint32_t)R, true);
            }
    if (St.contains("clear") && St["clear"].get<bool>()) KeepForUndo(), AssetPicks.Clear(), PicksUnlisted.clear();
    if (St.contains("undo") && St["undo"].get<bool>()) UndoClear();
    if (St.contains("preview"))
        if (const int R = Row(St["preview"].get<std::string>()); R >= 0)
        {
            if (Rows->FilmOf((uint32_t)R)) ShowFilm(*Rows, (uint32_t)R);
            else StartPreview(Asset(R), ZoneOf(R));
        }
    if (St.contains("export") && St["export"].get<bool>()) StartExport();
    if (St.contains("options")) OpenOptions = St["options"].get<bool>();
    if (St.contains("languages")) SettingsManager::SetSetting(Languages::SettingKey, St["languages"].get<std::string>());
    if (St.contains("languages_open")) OpenLanguages = St["languages_open"].get<bool>();
    if (St.contains("index") && St["index"].get<bool>() && !Busy.load())
    {
        DiskCancel.store(false);
        DiskStartedAt = ImGui::GetTime();
        StartWork(IndexLabel, &LoadGamePanel::DoIndexDiskZones);
    }
}

// The picture a camo previewed is shown by, among the images just written for it under Root: the largest of its colour
// maps, else of its other ones (a camo of light alone has a 1x1 colour), by the name the Library lists it by; "" when
// there is none, why in Why
static std::string CamoPicture(const fs::path& Root, const std::string& Camo, std::string& Why)
{
    std::ifstream In(Root / DiskGame::KindFolder(DiskGame::Kind::Camo) / (ExportNaming::SafeFileName(Camo) + ".json"), std::ios::binary);
    const nlohmann::json J = nlohmann::json::parse(In, nullptr, false);
    if (!J.is_object() || !J.contains("images") || !J["images"].is_array() || J["images"].empty())
    {
        Why = "the game gives this camo no image: there is nothing to show";
        return {};
    }
    Why = "the camo was read, but none of its images is in the install's packages (\"Full-size images from the game's server\" may have them)";
    constexpr uint32_t Swatch = 16;   // a side no longer than this is one flat colour
    std::string Best;
    std::pair<int, uint64_t> BestRank{ -1, 0 };
    for (const auto& I : J["images"])
    {
        const std::string Name = I.is_object() && I.contains("image") && I["image"].is_string() ? ExportNaming::SafeFileName(I["image"].get<std::string>()) : std::string();
        if (Name.empty()) continue;
        // (a DDS: height and width at 12)
        uint32_t Side[2] = {};
        std::ifstream Dds(Root / DiskGame::KindFolder(DiskGame::Kind::Image) / (Name + ".dds"), std::ios::binary);
        if (!Dds.seekg(12) || !Dds.read(reinterpret_cast<char*>(Side), sizeof(Side))) continue;
        const std::string Usage = I.contains("usage") && I["usage"].is_string() ? I["usage"].get<std::string>() : std::string();
        const bool Flat = Side[0] <= Swatch && Side[1] <= Swatch;
        const std::pair<int, uint64_t> Rank{ Flat ? 0 : Usage == "colour" ? 3 : Usage == "emissive" ? 2 : 1, (uint64_t)Side[0] * Side[1] };
        if (Rank > BestRank) BestRank = Rank, Best = Name;
    }
    return Best;
}

// Worker: PreviewWanted exported alone, with what it needs, to a temporary folder handed to the
// shell (ConsumePreview), which lists it and shows the asset
void LoadGamePanel::DoPreview()
{
    WraithX::InitializeAPI();
    const DiskGame::IDiskGame& Game = *Disk;
    const std::string Install = GameBuf;
    DiskGame::ExportOptions Options = DiskOptions(Game, Install);
    Options.Settings[DiskGame::ModToolsOutput.Key] = "off";   // a preview never writes into a mod tools tree
    Options.Settings[DiskGame::GdtMaterials.Key] = "off";     // nor writes a GDT
    Options.Settings[DiskGame::CharacterHeads.Key] = "off";   // nor joins a body with its heads (the export does)
    Options.Settings[DiskGame::ModelHitboxes.Key] = "off";    // nor writes its hitboxes
    Options.Settings[DiskGame::SplitMaps.Key] = "off";        // nor splits maps: the viewer reads the sidecar's
    Options.Settings[DiskGame::VideoMp4.Key] = "off";         // nor encodes a film: the viewer plays its Bink file
    const DiskGame::AssetId A = PreviewWanted;
    std::shared_ptr<const DiskGame::ZoneIndex> Ix;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Ix = DiskIndex;
        LastRun = {};
        DiskFraction = 0.0f;
        DiskStep = "preview: " + A.Name;
        DiskStall.clear();
    }
    const auto Failed = [&](const std::string& Why) {
        std::lock_guard<std::mutex> Lock(Mutex);
        LastRun.Has = true;
        LastRun.Headline = "The preview of " + A.Name + " was not written";
        LastRun.ZoneErrors = { Why };
    };
    // its zone: the index's, or one only the game's CDN holds (downloaded as an export would)
    const std::string Named = PreviewZone;
    const auto In = Ix && Named.empty() ? Ix->HeldIn(A) : std::vector<size_t>();
    if (In.empty() && Named.empty()) return Failed("no zone of the install index holds it");
    std::vector<std::string> Zones;
    std::string Error;
    if (!Game.ResolveZones(Install, { Named.empty() ? Ix->Zones()[In.front()] : Named }, Options, Zones, Error)) return Failed(Error);

    DiskGame::Context C;
    const fs::path GameDir = PreviewCache::Root() / Game.Id();
    C.Only = std::make_shared<DiskGame::Selection>(DiskGame::Selection{ A });
    C.Kinds = { A.K };
    const bool Dressable = A.K == DiskGame::Kind::Model && Game.MayWearCamo(A.Name);
    C.Camo = CamoWanted.empty() && Dressable ? "none" : CamoWanted;
    bool CamosKnown = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        CamosKnown = A.K == DiskGame::Kind::Model && Camos.Model == A.Name;
        if (!CamosKnown) Camos = {};
    }
    const bool Listing = Dressable && !CamosKnown && CamoWanted.empty();   // its camos listed too, while its zone is read
    PreviewPrint = PreviewCache::Fingerprint(Game, Options);
    PreviewZonePath = Zones.front();
    // the preview asked before, its files still as written: shown as they are
    std::string Asked = PreviewPrint;
    for (const auto& Z : Zones) Asked += Z + " " + PreviewCache::FileStamp(Z) + "\n";
    const std::string Key = PreviewCache::Hash(Asked + std::to_string((int)A.K) + "\n" + A.Name + "\n" + C.Camo);
    // what is shown once its files are there
    const auto Show = [&](const std::string& Name, const char* How) {
        std::lock_guard<std::mutex> Lock(Mutex);
        PreviewDir = GameDir.string();
        PreviewName = Name;
        Status = "preview of " + A.Name + How + PreviewDir;
        if (Dressable) Camos.Model = A.Name, Camos.Worn = CamoWanted;
        else Camos = {};
    };
    if (!CamoListing)
        if (const auto Had = PreviewCache::Find(Key))
        {
            Show(Had->Name, " written before, in ");
            {
                std::lock_guard<std::mutex> Lock(Mutex);
                if (Dressable && !Camos.Listed && Had->Listed) Camos.List = Had->Camos, Camos.Listed = true;
            }
            PreviewReady.store(true);
            return;
        }
    // written aside first, so that what it wrote is known (PreviewCache::Keep moves it in place)
    const fs::path Staged = PreviewCache::Staging(Game.Id());
    C.OutRoot = Staged.string();
    C.Held = PreviewZones.Take(PreviewPrint, PreviewZonePath);
    // the zone kept for the next preview (a weapon's camos being tried, whatever the memory setting)
    const auto KeepZone = [&] { PreviewZones.Put(C.Held, CamoListing || !CamoWanted.empty()); };
    // the images as the game stores them (DDS), whatever the export setting: no full size decode
    // and PNG encode for the viewer to decode again (Cold War's skybox: 1.9 s -> 0.6 s)
    SettingsManager::SetRunSetting("exportimg", "DDS");
    // and the models and anims in Cast alone, which the viewer reads, whatever formats the export
    // writes (Formats & options may have Cast off: OBJ alone would leave nothing to show)
    const auto CastOnly = [](const auto& Family, bool Set) {
        for (const ExportFormats::Format& F : Family)
            if (!Set) SettingsManager::ClearRunSetting(F.Setting);
            else SettingsManager::SetRunSetting(F.Setting, &F == &Family[0] ? "true" : "false");   // Cast first
    };
    CastOnly(ExportFormats::Models, true);
    CastOnly(ExportFormats::Anims, true);
    const DiskGame::Totals T = DiskGame::Export(Game, Options, Zones, C, [&](const DiskGame::Progress& P) {
        if (P.FromWatchdog) return;
        std::lock_guard<std::mutex> Lock(Mutex);
        DiskFraction = P.Count ? (float)P.Done / (float)P.Count : DiskFraction;
        // (a step of its own: a film downloaded from the game's server, its MB)
        if (!P.Phase.empty() && P.Count) DiskStep = "Preview: " + P.Phase + std::format(" ({} of {} MB)", P.Done, P.Count);
        else DiskStep = "Preview: " + A.Name + (P.Current ? " (" + DiskGame::KindFolder(*P.Current) + ")" : std::string(" (reading the zone)"));
    }, &DiskCancel);
    SettingsManager::ClearRunSetting("exportimg");
    CastOnly(ExportFormats::Models, false);
    CastOnly(ExportFormats::Anims, false);
    size_t Written = 0;
    // (a file the same as one already in the preview folder, from an earlier preview, is kept as is: shown)
    for (const auto& [K, V] : T.Kinds) Written += V.Written + V.Known;
    if (T.Cancelled || Written == 0)
    {
        KeepZone();
        PreviewCache::Drop(Staged, Game.Id());
        if (T.Cancelled) return;
        return Failed(!T.ZoneErrors.empty() ? T.ZoneErrors.front() : !T.Failures.empty() ? T.Failures.front() : "its reader wrote no file for it");
    }
    std::string NoPicture;
    const std::string Picture = A.K == DiskGame::Kind::Camo ? CamoPicture(Staged, A.Name, NoPicture) : std::string();
    if (!NoPicture.empty() && Picture.empty())
    {
        KeepZone();
        PreviewCache::Drop(Staged, Game.Id());
        return Failed(NoPicture);
    }
    const PreviewCache::Moved Files = PreviewCache::Keep(Staged, Game.Id());
    PreviewCache::Preview Shown;
    // (a name cut short: its first characters, which the Assets browser finds the file by)
    // (an effect: its file, under its folders)
    Shown.Name = !Picture.empty() ? Picture
                 : A.K == DiskGame::Kind::Fx ? (fs::path(DiskGame::KindFolder(A.K)) / DiskGame::EffectFile(A.Name)).generic_string()
                 : A.Name.ends_with('*')   ? A.Name.substr(0, A.Name.size() - 1)
                                           : A.Name;
    Show(Shown.Name, " written to ");
    if (!CamoListing) PreviewReady.store(true);
    // (shown already; without the install's camos kept, their zones are read only when the list is asked: DoListCamos)
    if (Listing && C.Held->Zone && Game.CamosKept(Options))
    {
        ListCamos(C.Held->Zone.get());
        if (!C.Held->Zone->Park()) C.Held->Zone.reset();
    }
    KeepZone();
    // one that did not go whole is written again the next time
    if (Files.Whole && T.Failures.empty() && T.ZoneErrors.empty())
    {
        if (Dressable)
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            Shown.Listed = Camos.Listed, Shown.Camos = Camos.List;
        }
        PreviewCache::Remember(Key, Files.Files, Shown);
    }
    PreviewCache::TrimDisk(Files.Files);
}
