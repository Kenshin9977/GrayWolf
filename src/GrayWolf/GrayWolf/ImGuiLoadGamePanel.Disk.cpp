// The picked game's zones (IDiskGame::ListZones) shown by map, shared content and language, the
// export bar both tabs share, and the workers: the zone list, the install index, the export, the
// picked zones (or the picked assets' zones) resolved (ResolveZones) and exported by
// DiskGame::Export, the use case disk-export runs on the command line.

#include "stdafx.h"

#include "ImGuiLoadGamePanel.h"
#include "ModelAssembly.h"
#include "ModelWhole.h"
#include "ImGuiLoadGamePanel.Common.h"
#include "ImGuiDialogs.h"
#include "ImGuiBlender.h"
#include "PickList.h"
#include "AppLog.h"
#include "DiskGame.h"
#include "ExportFormats.h"
#include "ExportNaming.h"
#include "ModToolsTree.h"
#include "PackedZones.h"
#include "SettingsManager.h"
#include "CdnObjects.h"
#include "Strings.h"
#include "WraithX.h"

#include "imgui.h"
#include "imgui_internal.h"   // OpenPopupEx: the Languages list dropped down by ui-record

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <unordered_map>

namespace fs = std::filesystem;
using namespace LoadGameUi;

namespace
{
    using ExportNaming::Thousands;

    const ImVec4 Amber(1.0f, 0.75f, 0.2f, 1.0f), Red(1.0f, 0.35f, 0.3f, 1.0f);

    // A zone named for one language's text and voices: its first word a language ("en_", "french_")
    // or a rating-safe variant of one ("arasafe_", "k15safe_")
    bool LanguageZone(const std::string& Zone)
    {
        static const char* const Languages[] = {
            "en", "fr", "de", "ge", "es", "it", "ru", "pl", "ja", "jp", "ko", "kr", "zh", "cn", "tw", "pt", "br", "ar", "cz",
            "ea", "mx", "nl", "sa", "english", "french", "german", "spanish", "italian", "russian", "polish", "japanese",
            "korean", "chinese", "portuguese", "arabic", "czech" };
        const std::string Name = fs::path(Zone).filename().string();
        const size_t End = Name.find_first_of("_.");
        if (End == std::string::npos) return false;
        std::string First = Name.substr(0, End);
        for (char& C : First) C = (char)tolower((unsigned char)C);
        if (First.size() > 4 && First.compare(First.size() - 4, 4, "safe") == 0) return true;
        for (const char* L : Languages)
            if (First == L) return true;
        return false;
    }

    // Each zone's group (see DiskZoneGroups): a level's zones share its name, the shortest is the map
    std::vector<int> ZoneGroups(const std::vector<std::string>& Names, const std::vector<std::string>& Levels)
    {
        std::map<std::string, size_t> Base;   // level name -> its shortest zone
        for (size_t i = 0; i < Names.size(); i++)
        {
            if (Levels[i].empty() || LanguageZone(Names[i])) continue;
            const auto It = Base.find(Levels[i]);
            if (It == Base.end() || Names[i].size() < Names[It->second].size()) Base[Levels[i]] = i;
        }
        std::vector<int> Groups(Names.size(), 2);
        for (size_t i = 0; i < Names.size(); i++)
        {
            const auto It = Levels[i].empty() ? Base.end() : Base.find(Levels[i]);
            if (It != Base.end() && It->second == i) Groups[i] = 1;
            else if (!Levels[i].empty() || LanguageZone(Names[i])) Groups[i] = 3;
        }
        return Groups;
    }

    const char* const GroupNames[] = { "All", "Maps", "Shared content", "Languages & map variants" };

    // "1 204 models · 2 810 images · 96 sounds": the three kinds a zone holds most of
    std::string Holds(const std::map<DiskGame::Kind, size_t>& Counts)
    {
        std::vector<std::pair<size_t, DiskGame::Kind>> ByCount;
        for (const auto& [K, N] : Counts) ByCount.emplace_back(N, K);
        std::sort(ByCount.begin(), ByCount.end(), [](const auto& A, const auto& B) { return A.first > B.first; });
        std::string Text;
        for (size_t i = 0; i < ByCount.size() && i < 3; i++) Text += (Text.empty() ? "" : "  ·  ") + KindCount(ByCount[i].second, ByCount[i].first);
        return Text;
    }

    // A coloured box around what follows (EndBanner closes it)
    void BeginBanner(const char* Id, const ImVec4& Fill, const ImVec4& Border)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, Fill);
        ImGui::PushStyleColor(ImGuiCol_Border, Border);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f);
        ImGui::BeginChild(Id, ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
    }

    void EndBanner()
    {
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }

    // "+ Blender script" without its "+": what is written beside others, named where nothing is before it
    std::string Bare(const std::string& Label) { return Label.starts_with("+ ") ? Label.substr(2) : Label; }

    // A setting's value beside its name: "+ MP4 (H.264)" of the list is "Also MP4 (H.264)" where something else is
    // written without it, "Radiant .map (mod tools)" where nothing is
    std::string ShownValue(const DiskGame::Setting& S, const std::string& Value)
    {
        std::string Text = Value;
        bool Alone = false;
        for (const auto& [V, L] : S.Values)
        {
            if (V == Value) Text = L;
            if (V == "off") Alone = L == "None" || L == "No";
        }
        if (!Text.starts_with("+ ")) return Text;
        Text = Bare(Text);
        if (!Alone) return "Also " + Text;
        Text[0] = (char)std::toupper((unsigned char)Text[0]);
        return Text;
    }

    // A format row: its label, then a combo at the settings' column
    bool BeginFormatCombo(const char* Label, const char* Tip, const char* Id, const std::string& Preview)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(Label);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
        ImGui::SameLine(ImGui::GetFontSize() * 12.0f);
        ImGui::SetNextItemWidth(ValueComboWidth());
        return BeginValueCombo(Id, Preview);
    }

    // Models or anims: each format its own on/off setting, several at once (what --model-format a,b sets).
    // XmodelRequired (DiskGame::ModelsNeedXmodel): XMODEL_BIN or XMODEL_EXPORT stays on, XMODEL_BIN
    // shown on when neither is (the run adds it)
    template <size_t N>
    void FormatsRow(const char* Label, const char* Tip, const char* Id, const ExportFormats::Format (&Formats)[N], bool XmodelRequired = false)
    {
        const auto IsXmodel = [](const ExportFormats::Format& F) {
            return std::string(F.Setting) == "export_xmexport" || std::string(F.Setting) == "export_xmbin";
        };
        size_t XmodelsOn = 0;
        for (const auto& F : Formats)
            if (IsXmodel(F) && SettingsManager::GetSetting(F.Setting) == "true") XmodelsOn++;
        const bool Added = XmodelRequired && XmodelsOn == 0;
        const char* Why = "Required by the material GDT (material_gdt on): its xmodel entries name the "
                          "XMODEL_BIN or XMODEL_EXPORT files. With neither ticked, XMODEL_BIN is written.";
        std::string Preview;
        for (const auto& F : Formats)
            if (SettingsManager::GetSetting(F.Setting) == "true" || (Added && std::string(F.Setting) == "export_xmbin"))
                Preview += (Preview.empty() ? "" : " + ") + Bare(F.Label);
        if (Preview.empty()) Preview = "None (not written)";
        if (!BeginFormatCombo(Label, Tip, Id, Preview)) return;
        for (const auto& F : Formats)
        {
            bool On = SettingsManager::GetSetting(F.Setting) == "true";
            // the only xmodel format on (or the one added): not unticked while the GDT needs one
            const bool Locked = XmodelRequired && IsXmodel(F) && ((On && XmodelsOn == 1) || (Added && std::string(F.Setting) == "export_xmbin"));
            if (Locked) On = true;
            // the Blender script goes beside a Cast or glTF model only: greyed without one
            const bool Moot = std::string(F.Setting) == "export_blender_script" && SettingsManager::GetSetting("export_castmdl") != "true" &&
                              SettingsManager::GetSetting("export_gltf") != "true" && SettingsManager::GetSetting("export_glb") != "true";
            ImGui::BeginDisabled(Locked || Moot);
            if (ImGui::Checkbox(F.Label, &On)) SettingsManager::SetSetting(F.Setting, On ? "true" : "false");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", Locked ? Why : Moot ? "Written beside a Cast, glTF or GLB model: tick one of them for the script" : F.Tip);
        }
        ImGui::EndCombo();
    }

    // Images or sounds: one setting naming the format. Forced (DiskGame::ForcedSettings): the value
    // the export writes instead, shown chosen, the others locked, Why their tooltip
    template <size_t N>
    void FormatRow(const char* Label, const char* Tip, const char* Id, const char* Setting, const char* Default,
                   const ExportFormats::Format (&Formats)[N], const DiskGame::Forced* Forced = nullptr)
    {
        const std::string Current = Forced ? Forced->Value : Strings::ToUpper(SettingsManager::GetSetting(Setting, Default));
        std::string Preview = Current;
        for (const auto& F : Formats)
            if (Current == F.Setting) Preview = F.Label;
        if (!BeginFormatCombo(Label, Tip, Id, Preview)) return;
        for (const auto& F : Formats)
        {
            ImGui::BeginDisabled(Forced != nullptr && Current != F.Setting);
            if (ImGui::Selectable(F.Label, Current == F.Setting)) SettingsManager::SetSetting(Setting, F.Setting);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", Forced ? Forced->Why.c_str() : F.Tip);
        }
        ImGui::EndCombo();
    }

    // XANIM_BIN's skeleton (setting xanim_bin_rig, --xanim-rig): the model the anims' GDT entries
    // name, whose bones every frame poses; without it no XANIM_BIN is written
    void XAnimRigRow()
    {
        static char Buf[1024];
        static bool Loaded = false;
        static std::string Checked;
        static bool Exists = false;
        if (!Loaded)
        {
            SetBuf(Buf, sizeof(Buf), SettingsManager::GetSetting("xanim_bin_rig", ""));
            Loaded = true;
        }
        const char* Tip = "XANIM_BIN anims are posed on this model's skeleton: the .xmodel_bin or .xmodel_export their "
                          "GDT entry names as \"model\" (a Mod Tools model_export file, or one exported here). Each frame "
                          "poses the anim's bones (and their parents) on it; an anim's bones it lacks are left out.";
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("XANIM_BIN skeleton");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
        ImGui::SameLine(ImGui::GetFontSize() * 12.0f);
        ImGui::SetNextItemWidth(-1);
        if (ImGui::InputTextWithHint("##xanimrig", ".xmodel_bin or .xmodel_export file", Buf, sizeof(Buf)))
            SettingsManager::SetSetting("xanim_bin_rig", Buf);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Tip);
        if (Checked != Buf)
        {
            Checked = Buf;
            std::error_code Ec;
            Exists = !Checked.empty() && std::filesystem::is_regular_file(std::filesystem::path(Checked), Ec);
        }
        if (!Exists)
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), Buf[0] == 0 ? "No skeleton: no XANIM_BIN is written"
                                                                          : "No such file: no XANIM_BIN is written");
    }

    // a format row found by the settings search: its label, its formats' labels and tips (their extensions)
    template <size_t N>
    bool FormatFound(const std::string& Query, const char* Row, const char* Label, const ExportFormats::Format (&Formats)[N], const char* More = "")
    {
        if (Query.empty()) return true;
        std::string Extra = More;
        for (const auto& F : Formats) Extra += std::string(" ") + F.Setting + " " + F.Label + " " + F.Tip;
        return DiskGame::SearchMatches(Query, DiskGame::SearchText(Row, Label, Extra));
    }

    constexpr const char* TexturesSetting = "exportmodelimg";
    constexpr const char* TexturesLabel = "With their textures";
    bool ModelsFound(const std::string& Query) { return FormatFound(Query, "model_format", "Model format", ExportFormats::Models, TexturesLabel); }

    // The formats the ticked (or picked) kinds are written in: the settings every export reads,
    // the GUI's as the CLI's (--model-format, --anim-format, --image-format, --audio-format).
    // Drawn in Formats & options and in Settings > Export formats.
    // Query: the settings search's, the rows it finds alone (all when empty)
    template <class Pred>
    size_t DrawFormats(const Pred& Concerned, bool XmodelRequired, const std::vector<DiskGame::Forced>& Forcing, const std::string& Query)
    {
        const auto ForcedOf = [&](const char* Key) -> const DiskGame::Forced* {
            for (const auto& F : Forcing)
                if (F.Key == Key) return &F;
            return nullptr;
        };
        using DiskGame::Kind;
        const bool Models = Concerned(Kind::Model) && ModelsFound(Query);
        const bool Anims = Concerned(Kind::Anim) && FormatFound(Query, "anim_format", "Anim format", ExportFormats::Anims);
        const bool Images = (Concerned(Kind::Model) || Concerned(Kind::Image)) && FormatFound(Query, "image_format", "Image format", ExportFormats::Images);
        const bool Sounds = Concerned(Kind::Sound) && FormatFound(Query, "sound_format", "Sound format", ExportFormats::Sounds);
        if (!Models && !Anims && !Images && !Sounds) return 0;
        ImGui::Separator();
        ImGui::TextUnformatted("Formats");
        ImGui::SameLine();
        ImGui::TextDisabled("For every game, from the next export");
        if (Models)
        {
            FormatsRow("Model format", "The files each model is written as; several may be ticked.\nThe Library shows Cast, SEModel and XMODEL_EXPORT models","##fmtmodel", ExportFormats::Models,
                       XmodelRequired);
            const DiskGame::Forced* Forced = ForcedOf(TexturesSetting);
            bool With = Forced || SettingsManager::GetSetting(TexturesSetting, "true") == "true";
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 12.0f - ImGui::GetStyle().WindowPadding.x);   // under the formats
            ImGui::BeginDisabled(Forced != nullptr);
            if (ImGui::Checkbox(TexturesLabel, &With)) SettingsManager::SetSetting(TexturesSetting, With ? "true" : "false");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", Forced ? Forced->Why.c_str() : "Each model's textures are written with it, as the image format below.\n"
                                                                       "Unticked, the models are written alone.");
        }
        if (Anims)
        {
            FormatsRow("Anim format", "The files each animation is written as; several may be ticked.\nThe Library shows Cast and SEAnim anims","##fmtanim", ExportFormats::Anims);
            if (SettingsManager::GetSetting("export_xanimbin") == "true") XAnimRigRow();
        }
        if (Images)
        {
            FormatRow("Image format", "Images, and the textures written beside the models", "##fmtimage", ExportFormats::ImageSetting,
                      ExportFormats::ImageDefault, ExportFormats::Images);
            // the setting --cdn-images turns on for a run
            // (not chosen yet: unticked, and the first download asks)
            bool Cdn = CdnObjects::Setting() == CdnObjects::Mode::On;
            if (ImGui::Checkbox("Full-size images from the game's server##cdnimages", &Cdn)) CdnObjects::Remember(Cdn);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", "Modern Warfare 2019, III, Black Ops 6 and 7 install only an image's low mips (often 256 or 512 pixels):\n"
                                        "the game downloads the others from its own server while it plays. Ticked, GrayWolf fetches them the\n"
                                        "same way and keeps them in the folder below. The game's own cache (xpak_cache) is read either way.\n"
                                        "Modern Warfare 4's Warzone cosmetic zones marked CDN in the zone list are downloaded the same way.");
            CdnFolderRow();
        }
        if (Sounds)
            FormatRow("Sound format", "The files each sound is written as", "##fmtsound", ExportFormats::SoundSetting, ExportFormats::SoundDefault,
                      ExportFormats::Sounds, ForcedOf(ExportFormats::SoundSetting));
        return (size_t)Models + Anims + Images + Sounds;
    }
}

void LoadGamePanel::ChooseDiskGame()
{
    // not while the folder is typed: a half-typed "E:\" would be walked for its fast files
    Disk = nullptr;
    if (GameEditing) return;
    Detecting = false;
    {
        // a detected install's folder, however it came here (typed, last session's): that install
        std::lock_guard<std::mutex> Lock(Mutex);
        ChosenAtScan = Scans;
        for (const auto& I : Installs)
            if (!I.DiskId.empty() && _stricmp(I.Path.c_str(), GameBuf) == 0) InstallDiskId = I.DiskId, InstallPath = GameBuf;
    }
    if (GameBuf[0] != 0 && SettingsManager::GetSetting("disk_reader_for", "") == GameBuf
        && (Disk = DiskGame::Find(SettingsManager::GetSetting("disk_reader", ""))) != nullptr)
    {
        DiskChosenFor = GameBuf;
        return;
    }
    // a detected install names its reader: the HQ folder holds several games, its first fast file
    // would tell only one of them
    if (GameBuf[0] != 0 && !InstallDiskId.empty() && InstallPath == GameBuf
        && (Disk = DiskGame::Find(InstallDiskId)) != nullptr)
    {
        DiskChosenFor = GameBuf;
        return;
    }
    if (GameBuf[0] != 0)
    {
        // asked again each frame until the worker's answer is in (DiskChosenFor still differs)
        const std::string Folder = GameBuf;
        Disk = Detected.Get(Folder, 1e30, [Folder] { return DiskGame::Detect(Folder); }, &Detecting);
        if (Detecting) return;
    }
    DiskChosenFor = GameBuf;
}

void LoadGamePanel::DrawReadWith()
{
    if (DiskChosenFor != GameBuf) ChooseDiskGame();
    ImGui::TextUnformatted("Read with");
    ImGui::SetNextItemWidth(-90);
    if (!ImGui::BeginCombo("##readwith", Disk ? Disk->Title() : "select...")) return;
    const DiskGame::IDiskGame* Picked = nullptr;
    for (const DiskGame::IDiskGame* G : DiskGame::Games())
    {
        ImGui::PushID(G->Id());
        if (ImGui::Selectable(G->Title(), Disk == G)) Picked = G;
        // a game tested on part of it only says so on hover (IDiskGame::PartlyTested)
        if (G->PartlyTested() != nullptr && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", G->PartlyTested());
        ImGui::PopID();
    }
    ImGui::EndCombo();
    if (Picked == nullptr) return;
    Disk = Picked;
    SettingsManager::SetSetting("disk_reader_for", GameBuf);
    SettingsManager::SetSetting("disk_reader", Disk->Id());
}

// Worker: the game's zone names, the saved ticks applied, the levels' names (read once from the
// game's strings, then kept) and the asset counts of an install index already built.
void LoadGamePanel::DoListDiskZones()
{
    WraithX::InitializeAPI();
    const DiskGame::IDiskGame* Game = Disk;
    const std::string Install = GameBuf;
    FolderFilmsOf(Install);   // the folder's film files listed meanwhile (KeepIndex waits for them)
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Status = "reading the zone list\xE2\x80\xA6";
        // another game's index is not this one's
        DiskIndex.reset();
        DiskAssets.reset();
        DiskIndexDate.clear();
    }
    std::vector<std::string> Names;
    std::string Error;
    const DiskGame::ExportOptions Options = DiskOptions(*Game, Install);
    const bool Ok = Game->ListZones(Install, Options, Names, Error);
    const std::string Saved = "," + SettingsManager::GetSetting(std::string("disk_zones_") + Game->Id(), "") + ",";

    std::vector<std::string> Levels(Names.size());
    size_t Named = 0;
    bool LevelsToRead = false;
    if (Ok)
    {
        // as they are kept; made or made again behind (StartCatchUp), those of before the game's update meanwhile
        if (const auto Found = DiskGame::LevelNames::Current(*Game, Options, Install, Names))
            for (size_t i = 0; i < Names.size(); i++) Levels[i] = Found->Of(Names[i]);
        else if (Game->LevelNames() != nullptr)
        {
            const auto Kept = DiskGame::LevelNames::Kept(DiskGame::KeptFile(*Game, Options, Install, ".names"));
            const std::map<std::string, std::string> Before(Kept.begin(), Kept.end());
            for (size_t i = 0; i < Names.size(); i++)
                if (const auto It = Before.find(Names[i]); It != Before.end()) Levels[i] = It->second;
            LevelsToRead = true;
        }
        for (const auto& L : Levels) Named += !L.empty();
    }
    std::vector<uint8_t> OnCdn(Names.size());
    size_t CdnZones = 0;
    for (size_t i = 0; i < Names.size(); i++)
        if ((OnCdn[i] = PackedZones::ListedOnCdn(Install, Names[i]) ? 1 : 0) != 0) CdnZones++;

    {
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskZoneGroups = ZoneGroups(Names, Levels);
        DiskZoneNames = std::move(Names);
        DiskZoneLevels = std::move(Levels);
        DiskZoneOnCdn = std::move(OnCdn);
        DiskZoneFlags.assign(DiskZoneNames.size(), 0);
        DiskZoneKept.assign(DiskZoneNames.size(), 0);
        for (size_t i = 0; i < DiskZoneNames.size(); i++)
        {
            DiskZoneFlags[i] = Saved.find("," + DiskZoneNames[i] + ",") != std::string::npos;
            DiskZoneKept[i] = DiskZoneFlags[i] && !ZonesTicked.count(std::string(Game->Id()) + "|" + DiskZoneNames[i]);
        }
        DiskZonesFor = ListedFor(*Game, Options);
        Status = Ok ? std::to_string(DiskZoneNames.size()) + " zones" + (Named ? ", " + std::to_string(Named) + " named maps" : "") +
                          (CdnZones ? ", " + std::to_string(CdnZones) + " on the game's CDN" : "")
                    : Error;
    }
    ReadZoneCounts(*Game, Options, Install);
    if (LevelsToRead) StartCatchUp(*Game, Options, Install);   // (nothing when the index's side files started it: it reads them first)
}

void LoadGamePanel::ReadZoneCounts(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install)
{
    // the index as it is kept; its side file, when stale, caught up behind (StartCatchUp)
    auto Ix = DiskGame::ZoneIndex::Kept(Game, Options, Install);
    if (Ix) DiskGame::CamoIndex::Of(Game, Options, Install, Ix.get());   // (what the previews' lists of camos read of it)
    if (Ix && (!Ix->SideKept() || !Game.CamosKept(Options) || !Ix->EffectsKept() || !Ix->SoundsKept())) StartCatchUp(Game, Options, Install);
    std::vector<std::string> Listed;
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Listed = DiskZoneNames;
    }
    // each listed zone's place in the index: a game's index may open fewer zones than it lists
    // (IndexedZones: Modern Warfare 2019's and MWIII's transient, localized or server zones), the
    // others hold nothing it knows of. An index naming a zone the list does not is another listing's.
    std::vector<size_t> InIndex(Listed.size(), NotIndexed);
    bool Counted = Ix != nullptr;
    if (Ix)
    {
        std::unordered_map<std::string, size_t> Position;
        Position.reserve(Listed.size());
        for (size_t Z = 0; Z < Listed.size(); Z++) Position.emplace(Listed[Z], Z);
        for (size_t I = 0; I < Ix->Zones().size() && Counted; I++)
        {
            const auto It = Position.find(Ix->Zones()[I]);
            if (It == Position.end()) Counted = false;
            else InIndex[It->second] = I;
        }
        if (!Counted)
            AppLog::Log().warn("load game: the {} index of {} names zones the list does not ({} indexed, {} listed): left unread",
                               Game.Id(), Install, Ix->Zones().size(), Listed.size());
    }
    std::vector<std::map<DiskGame::Kind, size_t>> Counts(Listed.size());
    std::vector<uint64_t> Footprints(Listed.size()), OnDisk(Listed.size());
    if (Counted)
        for (size_t Z = 0; Z < Listed.size(); Z++)
        {
            if (InIndex[Z] == NotIndexed) continue;
            for (const auto& A : Ix->Defined(InIndex[Z]))
                if (!DiskGame::IsEffectField(A.K, A.Name)) Counts[Z][A.K]++;
            Footprints[Z] = OnDisk[Z] = Ix->Footprint(InIndex[Z]);
            // an archive, which the index does not weigh: its file
            std::error_code Ec;
            if (const uint64_t Size = Footprints[Z] ? 0 : fs::file_size(fs::path(Install) / Listed[Z], Ec); !Ec && Size) OnDisk[Z] = Size;
        }
    // the size samples measured last time for this install, if any
    DiskGame::Sizes::Calibration Sizes;
    if (Counted) DiskGame::Sizes::Load(DiskGame::KeptFile(Game, Options, Install, ".sizes"), Sizes);
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        // the list read again meanwhile (another game, folder or setting): not this index's
        DiskZoneCounted = Counted = Counted && DiskZoneNames == Listed;
        if (DiskZoneCounted)
        {
            DiskZoneCounts = std::move(Counts);
            DiskZoneFootprints = std::move(Footprints);
            DiskZoneSizes = std::move(OnDisk);
            DiskZoneInIndex = std::move(InIndex);
            DiskSizes = std::move(Sizes);
        }
        else
        {
            DiskZoneCounts.assign(DiskZoneNames.size(), {});
            DiskZoneFootprints.assign(DiskZoneNames.size(), 0);
            DiskZoneSizes.assign(DiskZoneNames.size(), 0);
            DiskZoneInIndex.assign(DiskZoneNames.size(), NotIndexed);
            DiskSizes = {};
        }
    }
    if (Ix)
        AppLog::Log().info("load game: {} install index {}: {} assets in {} zones ({} listed)", Game.Id(), Counted ? "read" : "not used",
                           Ix->Entries, Ix->Zones().size(), Listed.size());
    // the asset tab searches it, and what the zones only the game's CDN hold define (as their names tell)
    std::vector<DiskGame::CdnAsset> Cdn;
    if (Counted) Cdn = Ix->OnCdn(Game, Options, Install);
    KeepIndex(Counted ? std::move(Ix) : nullptr, std::move(Cdn), Install);
}

void LoadGamePanel::StartCatchUp(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install)
{
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        if (CatchingUp.load() || !CatchUpTried.insert(std::string(Game.Id()) + "|" + Install).second) return;
        CatchUpStep = "starting";
    }
    if (CatchUp.joinable()) CatchUp.join();   // (the last one ended: CatchingUp false)
    CatchingUp.store(true);
    CatchUpCancel.store(false);
    DiskGame::ExportOptions O = Options;
    O.IndexInBackground = true;
    CatchUp = std::thread([this, &Game, O, Install]() mutable {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        WraithX::InitializeAPI();
        const auto Start = std::chrono::steady_clock::now();
        AppLog::Log().info("load game: the {} install index caught up in the background", Game.Id());
        const char* What = "map names";
        const auto Step = [&](size_t Done, size_t Count) {
            std::lock_guard<std::mutex> Lk(Mutex);
            CatchUpStep = std::string(What) + ", zone " + std::to_string(std::min(Done + 1, Count)) + "/" + std::to_string(Count);
        };
        // the levels' names first, a few seconds: the zone list and the search have them as soon as they are read
        std::string Why;
        if (const auto Found = DiskGame::LevelNames::For(Game, O, Install, Step, Why); Found && Found->Built) CaughtUp.store(true);
        else if (!Why.empty()) AppLog::Log().warn("load game: no level names for {}: {}", Game.Id(), Why);
        What = "camos, films and weapon parts";
        auto Ix = DiskGame::ZoneIndex::Kept(Game, O, Install, true, Step, &CatchUpCancel);
        Game.KeepCamos(O, Step, &CatchUpCancel);
        bool Made = Ix && Ix->SideKept();
        // then the sounds and the effects, longer reads (most zones hold some): what is made already is
        // listed meanwhile
        const auto Then = [&](const char* Text, bool DiskGame::ExportOptions::*Asked, bool (DiskGame::ZoneIndex::*Has)() const) {
            if (!Made || ((*Ix).*Has)() || CatchUpCancel.load()) return;
            CaughtUp.store(true);
            What = Text;
            O.*Asked = true;
            Ix = DiskGame::ZoneIndex::Kept(Game, O, Install, true, Step, &CatchUpCancel);
            Made = Ix && ((*Ix).*Has)();
        };
        Then("sounds", &DiskGame::ExportOptions::SoundsIndexed, &DiskGame::ZoneIndex::SoundsKept);
        Then("effects", &DiskGame::ExportOptions::EffectsIndexed, &DiskGame::ZoneIndex::EffectsKept);
        AppLog::Log().info("load game: the {} install index caught up: {} in {}", Game.Id(), Made ? "done" : "not made",
                           Clock(std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count()));
        {
            std::lock_guard<std::mutex> Lk(Mutex);
            CatchUpStep.clear();
        }
        if (Made) CaughtUp.store(true);
        CatchingUp.store(false);
    });
}

// Worker: the counts read again for the game and folder shown, once the side file is caught up
void LoadGamePanel::DoRecount()
{
    WraithX::InitializeAPI();
    if (Disk == nullptr) return;
    const std::string Install = GameBuf;
    const DiskGame::ExportOptions Options = DiskOptions(*Disk, Install);
    // the levels' names made meanwhile
    std::vector<std::string> Names;
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Names = DiskZoneNames;
    }
    const auto Found = Names.empty() ? nullptr : DiskGame::LevelNames::Current(*Disk, Options, Install, Names);
    if (Found)
    {
        std::vector<std::string> Levels;
        for (const auto& N : Names) Levels.push_back(Found->Of(N));
        std::vector<int> Groups = ZoneGroups(Names, Levels);
        std::lock_guard<std::mutex> Lk(Mutex);
        if (DiskZoneNames == Names)
        {
            DiskZoneLevels = std::move(Levels);
            DiskZoneGroups = std::move(Groups);
        }
    }
    ReadZoneCounts(*Disk, Options, Install);
    // (another game's were being caught up when this one was listed)
    if (!Found && !Names.empty() && Disk->LevelNames() != nullptr) StartCatchUp(*Disk, Options, Install);
}

// Worker: the picked zones' kinds sampled (the ticked ones and those exported by default, so that
// ticking one later needs no new sample), measured into DiskSizes and kept beside the index.
void LoadGamePanel::MeasureSizes(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install,
                                 const DiskGame::ZoneIndex& Ix, const std::set<DiskGame::Kind>* Only)
{
    std::vector<size_t> Picked;
    std::set<size_t> Levels;
    std::set<DiskGame::Kind> Kinds;
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        // by their place in the index (DiskZoneInIndex), a zone it does not open left out
        for (size_t Z = 0; Z < DiskZoneNames.size() && Z < DiskZoneInIndex.size(); Z++)
        {
            const size_t I = DiskZoneInIndex[Z];
            if (!DiskZoneFlags[Z] || I >= Ix.Zones().size() || Ix.Zones()[I] != DiskZoneNames[Z]) continue;
            Picked.push_back(I);
            if (Game.LevelNames() != nullptr && !DiskZoneLevels[Z].empty()) Levels.insert(I);
        }
        if (Only != nullptr) Kinds = *Only;
        else
            for (size_t K = 0; K < DiskKindFlags.size(); K++)
                if (DiskKindFlags[K] || DiskGame::Kinds[K].ByDefault) Kinds.insert(DiskGame::Kinds[K].Id);
    }
    const auto Start = std::chrono::steady_clock::now();
    size_t Done = 0;
    DiskGame::Sizes::Calibration Kept;   // the sounds' headers read by an earlier count, not read again
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Kept = DiskSizes;
    }
    const DiskGame::Sizes::Calibration Sizes = DiskGame::Sizes::Measure(Game, Options, Install, Ix, Picked, Levels, Kinds, [&](const std::string& What) {
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskFraction = std::min(1.0f, (float)Done++ / (float)(Kinds.size() + 1));
        DiskStep = "size estimate: " + What;
    }, &DiskCancel, &Kept);
    if (DiskCancel.load()) return;
    DiskGame::Sizes::Save(DiskGame::KeptFile(Game, Options, Install, ".sizes"), Sizes);
    std::lock_guard<std::mutex> Lk(Mutex);
    DiskSizes = Sizes;
    Status += ", sizes sampled in " + Clock(std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count());
}

// Worker: the install index, built as an export pulling dependencies builds it, then the counts.
void LoadGamePanel::DoIndexDiskZones()
{
    WraithX::InitializeAPI();
    const DiskGame::IDiskGame& Game = *Disk;
    const std::string Install = GameBuf;
    const DiskGame::ExportOptions Options = DiskOptions(Game, Install);
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskFraction = 0.0f;
        DiskStep = "opening the first zone...";
        Status = DiskStep;
        LastRun = {};
    }
    std::string Error;
    const auto Start = std::chrono::steady_clock::now();
    const auto Ix = DiskGame::ZoneIndex::Build(Game, Options, Install, [&](size_t Done, size_t Count) {
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskFraction = Count ? (float)Done / (float)Count : 0.0f;
        DiskStep = "listing what each zone holds: zone " + std::to_string(std::min(Done + 1, Count)) + "/" + std::to_string(Count);
        Status = DiskStep;
    }, &DiskCancel, Error);
    if (Ix) ReadZoneCounts(Game, Options, Install);
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskFraction = 1.0f;
        Status = Ix ? "install index: " + Thousands(Ix->Entries) + " assets in " + std::to_string(Ix->Zones().size()) + " zones, " +
                          (Ix->Built ? "built in " : "read in ") +
                          Clock(std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count())
                    : "install index not built: " + Error;
        // a build that failed says why where the export's result would be
        if (!Ix && !DiskCancel.load())
        {
            LastRun.Has = true;
            LastRun.Headline = "The install could not be indexed";
            LastRun.ZoneErrors = { Error };
        }
    }
}

void LoadGamePanel::DoMeasureMissing()
{
    WraithX::InitializeAPI();
    const DiskGame::IDiskGame& Game = *Disk;
    const std::string Install = GameBuf;
    const DiskGame::ExportOptions Options = DiskOptions(Game, Install);
    std::shared_ptr<const DiskGame::ZoneIndex> Ix;
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Ix = DiskIndex;
        DiskFraction = 0.0f;
        DiskStep = "size estimate: measuring a sample...";
    }
    if (Ix) MeasureSizes(Game, Options, Install, *Ix, &MeasureMissing);
}

// Worker: the picked zones resolved (or the zones defining the picked assets, the run then limited
// to them), then DiskGame::Export with the progress and the cancel flag.
void LoadGamePanel::DoDiskExport()
{
    WraithX::InitializeAPI();
    const DiskGame::IDiskGame& Game = *Disk;
    const std::string Install = GameBuf;
    const DiskGame::ExportOptions Options = DiskOptions(Game, Install);
    DiskGame::Context C;
    C.OutRoot = (fs::path(AbsoluteFolder(DiskOutBuf)) / Game.Id()).string();
    // film files alone picked: no zone to read
    const bool ReadsZones = !ExportOnly || !ExportOnly->empty();
    if (ExportOnly)
    {
        C.Only = ExportOnly;
        C.JoinPicked = true;
        C.Kinds = ExportKinds;
    }
    else
    {
        if (Game.FiltersByName()) C.NameFilter = DiskNameFilterBuf;
        const std::set<DiskGame::Kind> Exported = Game.Kinds();
        for (size_t i = 0; i < DiskKindFlags.size(); i++)
            if (DiskKindFlags[i] && Exported.count(DiskGame::AllKinds()[i])) C.Kinds.insert(DiskGame::AllKinds()[i]);
    }
    {
        std::lock_guard<std::mutex> Lk(Mutex);
        Log.clear();
        LastRun = {};
        DiskStall.clear();
        DiskFraction = 0.0f;
        DiskStep = "preparing " + std::to_string(DiskZonesToExport.size()) + " zone(s)...";
        Status = DiskStep;
        DiskEta.Reset(C.Kinds);
        DiskEtaText = "estimating...";
    }
    std::vector<std::string> Zones;
    std::string Error;
    const auto Start = std::chrono::steady_clock::now();
    const bool Resolved = !ReadsZones || Game.ResolveZones(Install, DiskZonesToExport, Options, Zones, Error);
    C.ResolveSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
    if (!Resolved)
    {
        AppLog::Log().warn("disk export: the picked zones did not resolve: {}", Error);
        std::lock_guard<std::mutex> Lk(Mutex);
        Status = Error;
        LastRun.Has = true;
        LastRun.Headline = "The picked zones were not found";
        LastRun.ZoneErrors = { Error };
        return;
    }

    const auto OnProgress = [&](const DiskGame::Progress& P) {
        if (P.FromWatchdog)
        {
            std::lock_guard<std::mutex> Lk(Mutex);
            DiskStall = P.Stalled;
            return;
        }
        // a zone's share of the bar: reading it, then each kind in turn, filled as its assets go
        const size_t Kinds = C.Kinds.size();
        const size_t Step = P.Current ? (size_t)std::distance(C.Kinds.begin(), C.Kinds.find(*P.Current)) + 1 : 0;
        const float Within = P.Count ? (float)P.Done / (float)P.Count : 0.0f;
        size_t Written = 0;
        for (const auto& [K, V] : P.Running->Kinds) Written += V.Written;
        std::string Where = !P.Phase.empty() ? P.Phase : P.Current ? DiskGame::KindFolder(*P.Current) : std::string("reading");
        if (P.Count) Where += " " + Thousands(P.Done) + "/" + Thousands(P.Count);
        if (!P.Asset.empty()) Where += " " + P.Asset;
        std::lock_guard<std::mutex> Lk(Mutex);
        DiskFraction = ((float)(P.Zone * (Kinds + 1) + Step) + Within) / (float)(P.Zones * (Kinds + 1));
        DiskStep = P.ZoneName + " (" + std::to_string(P.Zone + 1) + "/" + std::to_string(P.Zones) + "): "
                   + Where + ", " + Thousands(Written) + " files written";
        Status = DiskStep;
        DiskEta.Observe(P);
        DiskEtaText = DiskEta.Text();
    };
    // (before the run: it turns on for itself what its other settings need)
    bool TexturesOff = SettingsManager::GetSetting(TexturesSetting, "true") != "true";
    for (const DiskGame::Forced& F : DiskGame::ForcedSettings(Options, C.Kinds)) TexturesOff = TexturesOff && F.Key != TexturesSetting;
    DiskGame::Totals T;
    if (ReadsZones)
    {
        T = DiskGame::Export(Game, Options, Zones, C, OnProgress, &DiskCancel);
        // pulling dependencies may have built the install index: its counts
        if (!DiskZoneCounted) ReadZoneCounts(Game, Options, Install);
    }
    // the film files picked, each as stored to <out>/<game>/videos/ (and an MP4 beside it with
    // "Video files" on MP4), as video-export writes them
    if (!ExportFilms.empty() && !T.Cancelled)
    {
        Video::Library::SaveOptions So;
        So.Mp4 = DiskGame::VideoMp4.Of(Options.Settings) == "on";
        So.With.Hdr10 = DiskGame::VideoHdr.Of(Options.Settings) == "hdr";
        const fs::path Root = fs::path(C.OutRoot) / DiskGame::KindFolder(DiskGame::Kind::Video);
        auto& Films = T.Kinds[DiskGame::Kind::Video];
        for (size_t F = 0; F < ExportFilms.size(); F++)
        {
            if (DiskCancel.load()) { T.Cancelled = true; break; }
            const Video::Entry& E = ExportFilmsOf->Lib.Entries()[ExportFilms[F]];
            {
                std::lock_guard<std::mutex> Lk(Mutex);
                DiskFraction = (float)F / (float)ExportFilms.size();
                DiskStep = "film " + std::to_string(F + 1) + "/" + std::to_string(ExportFilms.size()) + ": " + E.Name;
                Status = DiskStep;
            }
            const Video::Library::Saved S = ExportFilmsOf->Lib.Save(E, Root, So);
            Films.Written += (S.Out.empty() ? 0 : 1) + (S.Mp4.empty() ? 0 : 1);
            if (!S.Error.empty()) T.Failures.push_back("film " + E.Name + ": " + S.Error);
        }
    }

    size_t Written = 0;
    for (const auto& [K, V] : T.Kinds) Written += V.Written;
    const double Seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - Start).count();
    std::lock_guard<std::mutex> Lk(Mutex);
    std::istringstream Report(DiskGame::Report(T));
    for (std::string Line; std::getline(Report, Line);) Log.push_back(Line);
    Status = std::string(T.Cancelled ? "cancelled: " : "") + std::to_string(T.ZonesWalked) + "/" + std::to_string(T.Zones)
             + " zones read to their end, " + std::to_string(Written) + " files written to " + C.OutRoot + " in " + Clock(Seconds);
    // the banners: what was written, then what did not go
    LastRun.Has = true;
    LastRun.Cancelled = T.Cancelled;
    LastRun.Written = Written;
    if (const auto M = T.Kinds.find(DiskGame::Kind::Model); M != T.Kinds.end()) LastRun.NoTextures = TexturesOff && M->second.Written > 0;
    for (const auto& J : T.Assembled)
        LastRun.Joined += (LastRun.Joined.empty() ? "Also as one file: " : ", ") + J.Name + " (" + J.Body + " with " + std::to_string(J.Pieces.size()) +
                          (J.Pieces.size() == 1 ? " model" : " models") + " on its skeleton)";
    if (std::error_code Ec; T.Assembled.size() == 1)
        if (const fs::path File = fs::path(T.Assembled.front().Folder) / (T.Assembled.front().Name + "_LOD0.cast"); fs::is_regular_file(File, Ec)) LastRun.JoinedFile = File.string();
    if (C.Only && T.Assembled.empty() && !T.Cancelled)
        if (const size_t N = (size_t)std::count_if(C.Only->begin(), C.Only->end(), [](const DiskGame::AssetId& A) { return A.K == DiskGame::Kind::Model; });
            N > 1 && N <= ModelAssembly::AtMost)
            LastRun.Joined = "Each model is its own file: they do not fit on one skeleton";
    LastRun.Failures = T.Failures.size();
    LastRun.Causes = DiskGame::Causes(T.Failures);
    LastRun.Absent = T.Absent.size();
    LastRun.AbsentCauses = DiskGame::Causes(T.Absent);
    LastRun.Warnings = T.Warnings;
    LastRun.ZoneErrors = T.ZoneErrors;
    LastRun.OutDir = C.OutRoot;
    LastRun.RunLog = DiskGame::RunLogPath(C);
    LastRun.ModToolsRoot = T.ModTools.Root;
    LastRun.ModToolsFiles = T.ModTools.Files;
    LastRun.ModToolsNext = T.ModTools.Next;
    if (const auto M = T.Kinds.find(DiskGame::Kind::Map); M != T.Kinds.end() && M->second.Written > 0)
    {
        LastRun.MapFiles = DiskGame::MapFiles(Options.Settings, &Game);
        LastRun.MapAlso = DiskGame::MapAlsoAvailable(Options.Settings, &Game);
    }
    const size_t Picked = C.Only ? C.Only->size() + ExportFilms.size() : 0;
    const std::string Got = T.NotFound ? Thousands(Picked - std::min(Picked, T.NotFound)) + " of " : std::string();
    const std::string What = C.Only ? Got + Thousands(Picked) + (Picked == 1 ? " asset" : " assets")
                                    : std::to_string(T.ZonesWalked) + (T.ZonesWalked == 1 ? " zone" : " zones");
    size_t Pulled = 0;
    for (const auto& [K, N] : T.Pulled) Pulled += N;
    LastRun.Headline = std::string(T.Cancelled ? "Stopped: " : "") + What + " exported"
                       + (Pulled ? ", with " + Thousands(Pulled) + " dependencies" : std::string());
    std::string Kinds;
    for (const auto& [K, V] : T.Kinds)
        if (V.Written) Kinds += (Kinds.empty() ? "" : ", ") + KindCount(K, V.Written);
    LastRun.Detail = (Kinds.empty() ? std::string("Nothing written") : Kinds + " written") + " in " + Clock(Seconds) + "  \xC2\xB7  " + C.OutRoot;
    DiskStall.clear();
    DiskFraction = 1.0f;
    DiskExportedTo = C.OutRoot;
    if (Written > 0) DiskJustFinished.store(true);
}

bool LoadGamePanel::Working()
{
    if (Busy.load() || Detecting || !ScannedOnce) return true;
    if (Disk == nullptr || !Shown) return false;
    if (!FilmWanted.empty()) return true;   // By asset opens it once its rows are in
    std::lock_guard<std::mutex> Lock(Mutex);
    return DiskZonesFor != ListedFor(*Disk, DiskOptions(*Disk, GameBuf));
}

// The zone list, read for the game, folder and settings shown (a worker reads it when missing)
bool LoadGamePanel::ZonesListed()
{
    bool Listed = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Listed = DiskZonesFor == ListedFor(*Disk, DiskOptions(*Disk, GameBuf));
    }
    if (Listed && !(Busy.load() && BusyLabel == ListLabel)) return true;
    if (!Busy.load()) StartWork(ListLabel, &LoadGamePanel::DoListDiskZones);
    return false;
}

void LoadGamePanel::DrawZoneTab()
{
    if (!ZonesListed())
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        DrewIndicator = true;
        Loading("Reading " + std::string(Disk->Title()) + ": " + Status);
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("A zone is one of the game's packages: a map, content the modes share, or one language's text and voices. "
                        "Exporting a zone writes all it holds of the kinds ticked in Formats & options.");
    ImGui::PopTextWrapPos();

    // the filter, the groups with their counts, and the index when the counts are missing
    bool Counted = false;
    size_t InGroup[4] = {};
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Counted = DiskZoneCounted && DiskZoneCounts.size() == DiskZoneNames.size();
        InGroup[0] = DiskZoneNames.size();
        for (size_t i = 0; i < DiskZoneGroups.size(); i++) InGroup[DiskZoneGroups[i]]++;
    }
    static const char* const Again = "Read the list again###readzones";
    ImGui::SetNextItemWidth(-ButtonRoom(Again));
    ImGui::InputTextWithHint("##diskzonefilter", "Filter by map or zone name, e.g. nuketown", DiskZoneFilterBuf, sizeof(DiskZoneFilterBuf));
    if (ImGui::IsItemDeactivatedAfterEdit()) Persist();
    ImGui::SameLine();
    if (ImGui::Button(Again)) StartWork(ListLabel, &LoadGamePanel::DoListDiskZones);
    for (int G = 0; G < 4; G++)
    {
        if (G == 1 && InGroup[1] == 0) continue;   // a game that names no level
        if (G > 0) ImGui::SameLine();
        const bool On = ZoneGroup == G;
        if (!On) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const std::string Label = std::string(GroupNames[G]) + "  " + Thousands(InGroup[G]) + "##zonegroup" + std::to_string(G);
        if (ImGui::Button(Label.c_str())) ZoneGroup = G;
        if (!On) ImGui::PopStyleColor();
    }
    if (!Counted)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("  Asset counts per zone:");
        ImGui::SameLine();
        if (ImGui::SmallButton("Index the install"))
        {
            DiskCancel.store(false);
            DiskStartedAt = ImGui::GetTime();
            StartWork(IndexLabel, &LoadGamePanel::DoIndexDiskZones);
        }
    }

    std::vector<uint32_t> Visible;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        for (uint32_t i = 0; i < (uint32_t)DiskZoneNames.size(); i++)
            if ((ZoneGroup == 0 || DiskZoneGroups[i] == ZoneGroup) &&
                (ContainsNoCase(DiskZoneNames[i], DiskZoneFilterBuf) || ContainsNoCase(DiskZoneLevels[i], DiskZoneFilterBuf)))
                Visible.push_back(i);
    }
    if (Visible.empty() && InGroup[0] > 0)
    {
        std::string Filters = DiskZoneFilterBuf[0] ? std::string("name containing \"") + DiskZoneFilterBuf + "\"" : std::string();
        if (ZoneGroup != 0) Filters += (Filters.empty() ? "" : ", ") + std::string(GroupNames[ZoneGroup]) + " only";
        if (NoResult(Thousands(InGroup[0]) + " zones, none with " + Filters))
        {
            DiskZoneFilterBuf[0] = 0;
            ZoneGroup = 0;
            Persist();
        }
    }
    else
        DrawZoneTable(Visible);

    const size_t Selected = (size_t)std::count(DiskZoneFlags.begin(), DiskZoneFlags.end(), 1);
    ImGui::TextDisabled("%s / %s zones picked", Thousands(Selected).c_str(), Thousands(DiskZoneNames.size()).c_str());
}

void LoadGamePanel::TickZone(size_t Z, bool On)
{
    DiskZoneFlags[Z] = On;
    DiskZoneKept[Z] = 0;
    const std::string Key = std::string(Disk->Id()) + "|" + DiskZoneNames[Z];
    if (On) ZonesTicked.insert(Key);
    else ZonesTicked.erase(Key);
}

void LoadGamePanel::DrawZoneTable(std::vector<uint32_t>& Visible)
{
    // the counts are rewritten by a worker (an index built, an export's)
    std::lock_guard<std::mutex> Lock(Mutex);
    const ImGuiTableFlags Flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_BordersOuter | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
    const float Height = std::max(ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing(), ImGui::GetTextLineHeight() * 6);
    if (!ImGui::BeginTable("diskzones", 4, Flags, ImVec2(0, Height))) return;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 1.0f));   // rows a line tall
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Map / content", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_DefaultSort, 2.2f);
    ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthStretch, 1.8f);
    ImGui::TableSetupColumn("Holds", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_PreferSortDescending, 2.6f);
    ImGui::TableSetupColumn("On disk", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_PreferSortDescending,
                            ImGui::CalcTextSize("On disk").x + ImGui::GetFontSize() * 2.5f);
    const size_t PickedShown = (size_t)std::count_if(Visible.begin(), Visible.end(), [&](uint32_t Z) { return DiskZoneFlags[Z] != 0; });
    PickList::HeadersRow(PickedShown, Visible.size(), [&](bool On) {
        for (const auto Z : Visible) TickZone(Z, On);
        Persist();
    }, "Every zone listed (this group and filter)");
    if (ImGuiTableSortSpecs* Specs = ImGui::TableGetSortSpecs(); Specs != nullptr && Specs->SpecsCount > 0)
    {
        DiskZoneSortColumn = Specs->Specs[0].ColumnIndex;
        DiskZoneSortDescending = Specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
        Specs->SpecsDirty = false;
    }
    const bool Counted = DiskZoneCounted && DiskZoneCounts.size() == DiskZoneNames.size();
    // the maps first, then the shared content, then the languages; in each by the column picked
    const auto Label = [&](uint32_t Z) -> const std::string& { return DiskZoneGroups[Z] == 1 ? DiskZoneLevels[Z] : DiskZoneNames[Z]; };
    std::stable_sort(Visible.begin(), Visible.end(), [&](uint32_t A, uint32_t B) {
        const int Ga = DiskZoneGroups[A], Gb = DiskZoneGroups[B];
        if (Ga != Gb) return Ga < Gb;
        if (Counted && DiskZoneSortColumn == 2 && Total(DiskZoneCounts[A]) != Total(DiskZoneCounts[B]))
            return (Total(DiskZoneCounts[A]) < Total(DiskZoneCounts[B])) != DiskZoneSortDescending;
        if (Counted && DiskZoneSortColumn == 3 && DiskZoneSizes[A] != DiskZoneSizes[B])
            return (DiskZoneSizes[A] < DiskZoneSizes[B]) != DiskZoneSortDescending;
        const int Order = DiskZoneSortColumn == 1 ? _stricmp(DiskZoneNames[A].c_str(), DiskZoneNames[B].c_str())
                                                  : _stricmp(Label(A).c_str(), Label(B).c_str());
        return DiskZoneSortDescending && DiskZoneSortColumn < 2 ? Order > 0 : Order < 0;
    });
    // a group's header row before its first zone (-1 - group), when every group is shown
    std::vector<int64_t> Rows;
    Rows.reserve(Visible.size() + 3);
    int Last = 0;
    for (const uint32_t Z : Visible)
    {
        const int G = DiskZoneGroups[Z];
        if (ZoneGroup == 0 && G != Last) Rows.push_back(-1 - G);
        Last = G;
        Rows.push_back(Z);
    }

    // a header row is no zone: a range over it skips it
    bool Changed = false;
    const PickList::List Picks{ PickList::Checks, (int)Rows.size(), [&](int Row, bool On) {
        if (Rows[Row] >= 0) { TickZone((size_t)Rows[Row], On); Changed = true; }
    } };
    PickList::Rows(Picks, [&](ImGuiListClipper& Clipper) {
        while (Clipper.Step())
            for (int Row = Clipper.DisplayStart; Row < Clipper.DisplayEnd; Row++)
            {
                ImGui::TableNextRow();
                if (Rows[Row] < 0)
                {
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(ImVec4(0.62f, 0.71f, 0.83f, 1.0f), "%s", GroupNames[-1 - Rows[Row]]);
                    continue;
                }
                const uint32_t Idx = (uint32_t)Rows[Row];
                ImGui::PushID((int)Idx);
                ImGui::TableSetColumnIndex(0);
                bool Checked = DiskZoneFlags[Idx] != 0;
                PickList::Item(Row);
                ImGui::Checkbox(Label(Idx).c_str(), &Checked);   // the scope applies it
                ImGui::TableSetColumnIndex(1);
                if (DiskZoneGroups[Idx] == 1 || DiskZoneLevels[Idx].empty()) ImGui::TextDisabled("%s", DiskZoneNames[Idx].c_str());
                else ImGui::TextDisabled("of %s", DiskZoneLevels[Idx].c_str());   // a variant: its name is in the first column
                ImGui::TableSetColumnIndex(2);
                if (!Counted)
                    ImGui::TextDisabled("\xE2\x80\x93");   // not indexed yet
                else
                {
                    const auto& Counts = DiskZoneCounts[Idx];
                    ImGui::TextDisabled("%s", Counts.empty() ? "\xE2\x80\x93" : Holds(Counts).c_str());
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && !Counts.empty())
                    {
                        std::string Tip;
                        for (const auto& [K, N] : Counts) Tip += (Tip.empty() ? "" : "\n") + KindCount(K, N);
                        ImGui::SetTooltip("%s\n(from the install index: the assets stored in this zone)", Tip.c_str());
                    }
                }
                ImGui::TableSetColumnIndex(3);
                if (Counted && Idx < DiskZoneInIndex.size() && DiskZoneInIndex[Idx] != NotIndexed)
                    ImGui::TextDisabled("%s", DiskZoneSizes[Idx] ? DiskGame::Sizes::Text(DiskZoneSizes[Idx]).c_str() : "\xE2\x80\x93");
                else if (Idx < DiskZoneOnCdn.size() && DiskZoneOnCdn[Idx])
                {
                    ImGui::TextDisabled("CDN");
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("Only on the game's server: downloaded when exported (kept in %s),\n"
                                                "if \"Full-size images from the game's server\" allows it (asked once). Not in the install index.", CdnObjects::Dir().c_str());
                }
                ImGui::PopID();
            }
    });
    ImGui::PopStyleVar();
    ImGui::EndTable();
    if (Changed) Persist();
}

// The output folder, the kinds a zone export writes, the game's settings, the name filter
void LoadGamePanel::DrawOptions()
{
    const std::string Target = (fs::path(AbsoluteFolder(DiskOutBuf)) / Disk->Id()).string();
    // compact: small frames and checkboxes, the rows close together
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));

    // the settings search: the rows it finds alone (by label, value, file name or another word for
    // it: DiskGame::SearchText), a folded section holding one opened; empty, the panel as it is
    std::string Query = SettingsSearchBuf;
    Query.erase(0, Query.find_first_not_of(' '));
    Query.erase(Query.find_last_not_of(' ') + 1);
    const bool Searching = !Query.empty();
    {
        const float ClearW = ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SetNextItemWidth(Searching ? -(ClearW + ImGui::GetStyle().ItemSpacing.x) : -1.0f);
        ImGui::InputTextWithHint("##settingssearch", "Search settings: .map, d3dbsp, entities, navmesh, gdt, opus...", SettingsSearchBuf,
                                 sizeof(SettingsSearchBuf));
        if (ImGui::IsItemHovered() && !ImGui::IsItemActive())
            ImGui::SetTooltip("Finds a setting by its name, its values, the files it writes (.map, .cast, _navmesh.json) or another word for it");
        if (Searching)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear##settingssearch")) SettingsSearchBuf[0] = 0;
        }
        ImGui::PushTextWrapPos(0.0f);
        for (const std::string& Note : DiskGame::SearchNotes(Query)) ImGui::TextColored(Amber, "%s", Note.c_str());
        ImGui::PopTextWrapPos();
    }
    const auto Finds = [&](const std::string& Text) { return !Searching || DiskGame::SearchMatches(Query, Text); };
    const ImVec4 FoundColour(1.0f, 0.82f, 0.35f, 1.0f);
    // a row's label, in the found colour while searching
    const auto RowLabel = [&](const char* Label) {
        if (Searching) ImGui::TextColored(FoundColour, "%s", Label);
        else ImGui::TextUnformatted(Label);
    };
    size_t Shown = 0;   // the rows the search shows

    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Export folder");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-ButtonRoom(BrowseLabel));
    ImGui::InputText("##diskoutdir", DiskOutBuf, sizeof(DiskOutBuf));
    if (ImGui::IsItemDeactivatedAfterEdit()) Persist();
    if (ImGui::IsItemHovered() && !ImGui::IsItemActive()) ImGui::SetTooltip("Exports go to %s", Target.c_str());
    ImGui::SameLine();
    if (ImGui::Button("Browse\xE2\x80\xA6##diskout"))
        UiAsync::PickFolder("loadgame.output", "Select where to export to", AbsoluteFolder(DiskOutBuf));
    // the last runs' log: phases timed, slowest assets, stalls (DiskGame::Export)
    DiskGame::Context Out;
    Out.OutRoot = Target;
    const std::string RunLog = DiskGame::RunLogPath(Out);
    // the output folder may be on a slow or sleeping drive: looked up on a worker, the frame
    // reads the last answer (refreshed every few seconds, at once after an export)
    if (DiskJustFinished.load()) OutputState.Refresh();
    const auto [HasTarget, HasRunLog] = OutputState.Get(Target, 3.0, [Target, RunLog] {
        std::error_code Ec;
        return std::make_pair(fs::is_directory(Target, Ec), fs::exists(RunLog, Ec));
    });
    // the folder's buttons, its full path in their tooltip
    const auto PathTip = [](const std::string& Path) {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", Path.c_str());
    };
    ImGui::BeginDisabled(!HasTarget);
    if (ImGui::SmallButton("Open folder##diskout")) UiAsync::OpenInShell(Target);
    ImGui::EndDisabled();
    PathTip(Target);
    ImGui::SameLine();
    ImGui::BeginDisabled(!HasRunLog);
    if (ImGui::SmallButton("Export log##diskout")) UiAsync::OpenInShell(RunLog);
    ImGui::EndDisabled();
    PathTip(RunLog);
    ImGui::SameLine();
    if (ImGui::SmallButton("App log##diskout")) UiAsync::OpenInShell(AppLog::SessionPath());
    PathTip(AppLog::SessionPath());
    ImGui::Separator();

    // the kinds the game's readers export, in even columns: the assets, then the data dumps folded
    // under one node; the others named in a tooltip
    const std::set<DiskGame::Kind> Exported = Disk->Kinds();
    // a kind found by the search: its label, name, folder
    const auto KindFound = [&](size_t i) {
        const DiskGame::KindInfo& K = DiskGame::Kinds[i];
        return Finds(DiskGame::SearchText(std::string("kind:") + K.Name, K.Label, std::string(K.Name) + " " + K.Folder));
    };
    size_t KindsFound = 0, DumpsFound = 0;
    for (size_t i = 0; i < std::size(DiskGame::Kinds); i++)
        if (Exported.count(DiskGame::Kinds[i].Id) && KindFound(i)) (DiskGame::Kinds[i].Research ? DumpsFound : KindsFound)++;
    Shown += KindsFound + DumpsFound;
    if (KindsFound + DumpsFound > 0)
    {
        ImGui::TextUnformatted("Kinds exported by zone / map");
        ImGui::SameLine();
        ImGui::TextDisabled(ExportByAsset ? "(not used by asset: your picks are exported)" : "(not used by asset)");
    }
    const auto KindBoxes = [&](bool Research, int Columns) {
        if (!ImGui::BeginTable(Research ? "##diskdumpkinds" : "##diskkinds", Columns, ImGuiTableFlags_SizingStretchSame)) return;
        for (size_t i = 0; i < std::size(DiskGame::Kinds); i++)
        {
            if (DiskGame::Kinds[i].Research != Research || !Exported.count(DiskGame::Kinds[i].Id) || !KindFound(i)) continue;
            ImGui::TableNextColumn();
            bool On = DiskKindFlags[i] != 0;
            if (Searching) ImGui::PushStyleColor(ImGuiCol_Text, FoundColour);
            if (ImGui::Checkbox(DiskGame::Kinds[i].Label, &On)) { DiskKindFlags[i] = On; Persist(); }
            if (Searching) ImGui::PopStyleColor();
        }
        ImGui::EndTable();
    };
    if (KindsFound > 0) KindBoxes(false, 4);
    size_t Dumps = 0, DumpsOn = 0;
    std::string Missing;
    for (size_t i = 0; i < std::size(DiskGame::Kinds); i++)
    {
        if (!Exported.count(DiskGame::Kinds[i].Id)) Missing += std::string(Missing.empty() ? "" : "\n") + DiskGame::Kinds[i].Label;
        else if (DiskGame::Kinds[i].Research) { Dumps++; DumpsOn += DiskKindFlags[i] != 0; }
    }
    if (Searching) Missing.clear();
    bool Folded = false;
    if (Dumps && DumpsFound > 0)
    {
        const std::string Node = "Data dumps (" + std::to_string(DumpsOn) + " of " + std::to_string(Dumps) + " ticked)###diskdumps";
        // a dump the search finds: shown under the section's name while it searches (its fold kept)
        if (Searching)
        {
            RowLabel("Data dumps");
            KindBoxes(true, 2);
        }
        else if (ImGui::TreeNode(Node.c_str()))
        {
            ImGui::Unindent();
            KindBoxes(true, 2);
            ImGui::Indent();
            ImGui::TreePop();
        }
        else Folded = true;
    }
    if (!Missing.empty())
    {
        if (Folded) ImGui::SameLine();
        ImGui::TextDisabled("(%zu kinds not exported for %s)", std::count(Missing.begin(), Missing.end(), '\n') + 1, Disk->Title());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Not supported for this game yet:\n%s", Missing.c_str());
    }

    if (Finds(DiskGame::SearchText("languages", "Languages")))
    {
        DrawLanguages();
        Shown++;
    }

    // a kind ticked (by zone) or picked (by asset)
    const std::set<DiskGame::Kind> Wanted = KindsWanted();
    const auto Concerned = [&](DiskGame::Kind K) { return Wanted.count(K) != 0; };

    const DiskGame::ExportOptions Opts = DiskOptions(*Disk, GameBuf);
    const std::map<std::string, std::string>& Values = Opts.Settings;
    std::set<DiskGame::Kind> Going;
    for (DiskGame::Kind K : Exported)
        if (Concerned(K)) Going.insert(K);
    Shown += DrawFormats([&](DiskGame::Kind K) { return Going.count(K) != 0; }, DiskGame::ModelsNeedXmodel(Values),
                         DiskGame::ForcedSettings(Opts, Going), Searching ? Query : std::string());
    // the models' GDT: where it goes (into the Mod Tools: said by ModToolsWhere below), or why there is none
    if (!Searching && Going.count(DiskGame::Kind::Model))
    {
        const DiskGame::ModelGdt Gdt = DiskGame::ModelGdtOf(Values);
        const bool Tree = DiskGame::PlacesInModTools(Values) && (DiskGame::GdtMaterials.Of(Values) == "on" || DiskGame::ModToolsOutput.Of(Values) == "on");
        const char* Line = Gdt == DiskGame::ModelGdt::NoImages ? "No .gdt for APE: the model textures are off"
                           : Gdt == DiskGame::ModelGdt::Written && !Tree
                               ? "For APE: copy the export's source_data .gdt, or pick \"Into the BO3 Mod Tools\""
                               : nullptr;
        if (Line)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", Line);
            ImGui::PopTextWrapPos();
        }
    }

    // the game's settings, each while one of the kinds it concerns is ticked or picked; with a map,
    // "Map format" first (DiskGame::Targets), the settings it drives and the expert ones folded
    // under "Advanced". Searching, those it finds alone; those it finds whose kind is not ticked
    // named below them (Unticked), with the kinds that show them
    std::vector<const DiskGame::Setting*> Plain, Expert;
    std::string Unticked;
    std::set<DiskGame::Kind> ShownBy;
    const auto Untick = [&](const char* Label, const std::set<DiskGame::Kind>& Kinds) {
        // only for a kind this game exports
        if (std::none_of(Kinds.begin(), Kinds.end(), [&](DiskGame::Kind K) { return Exported.count(K) != 0; })) return;
        Unticked += (Unticked.empty() ? "" : ", ") + std::string(Label);
        for (DiskGame::Kind K : Kinds)
            if (Exported.count(K)) ShownBy.insert(K);
    };
    const bool MapKind = Exported.count(DiskGame::Kind::Map) != 0;
    const bool Maps = MapKind && Concerned(DiskGame::Kind::Map);
    // the map format row: by the targets' names, labels and tips, the map files (DiskGame::MapOutputs)
    std::string TargetWords;
    for (const DiskGame::Target& T : DiskGame::Targets()) TargetWords += std::string(" ") + T.Name + " " + T.Label + " " + T.Tip;
    const bool MapFormatFound = Finds(DiskGame::SearchText("map_format", "Map format", TargetWords));
    if (Searching && MapKind && !Maps && MapFormatFound) Untick("Map format", { DiskGame::Kind::Map });
    for (const DiskGame::Setting* Each : Disk->AllSettings())
    {
        if (DiskGame::Hidden(*Each) || !Finds(DiskGame::SearchText(*Each))) continue;
        bool Concerns = false;
        for (DiskGame::Kind K : Each->Concerns) Concerns = Concerns || Concerned(K);
        if (Concerns) (Maps && DiskGame::Advanced(*Each) ? Expert : Plain).push_back(Each);
        else if (Searching) Untick(Each->Label, Each->Concerns);
    }
    if (Searching)
    {
        using DiskGame::Kind;
        if (!Concerned(Kind::Model) && ModelsFound(Query)) Untick("Model format", { Kind::Model });
        if (!Concerned(Kind::Anim) && FormatFound(Query, "anim_format", "Anim format", ExportFormats::Anims)) Untick("Anim format", { Kind::Anim });
        if (!Concerned(Kind::Model) && !Concerned(Kind::Image) && FormatFound(Query, "image_format", "Image format", ExportFormats::Images))
            Untick("Image format", { Kind::Image, Kind::Model });
        if (!Concerned(Kind::Sound) && FormatFound(Query, "sound_format", "Sound format", ExportFormats::Sounds)) Untick("Sound format", { Kind::Sound });
    }
    // mod_tools on: the tree it writes into, or why there is none
    const auto ModToolsWhere = [&] {
        if (!DiskGame::PlacesInModTools(Values)) return;
        bool Looking = false;
        const std::string Found = ModToolsFound.Get("bo3", 30.0, [] {
            std::string Why;
            const std::string Root = ModToolsTree::Resolve(std::string(), Why);
            return Root.empty() ? "!" + Why : Root;
        }, &Looking);
        ImGui::PushTextWrapPos(0.0f);
        if (Found.empty() || Looking) ImGui::TextDisabled("Looking for the Black Ops III Mod Tools...");
        else if (Found[0] == '!') ImGui::TextColored(Amber, "%s; the files stay in the export folder", Found.c_str() + 1);
        else ImGui::TextDisabled("Into %s (map_source\\graywolf, model_export\\graywolf, source_data\\graywolf_*.gdt); "
                                 "a .map, GDT or alias CSV already there is kept as .bak", Found.c_str());
        ImGui::PopTextWrapPos();
    };
    const auto Row = [&](const DiskGame::Setting& S) {
        const std::string Key = SettingKey(*Disk, S);
        const std::string Value = SettingsManager::GetSetting(Key, S.Default);
        RowLabel(S.Label);
        ImGui::SameLine(ImGui::GetFontSize() * 12.0f);
        ImGui::SetNextItemWidth(ValueComboWidth());
        if (BeginValueCombo(("##disksetting_" + Key).c_str(), ShownValue(S, Value)))
        {
            for (const auto& [V, L] : S.Values)
                if (ImGui::Selectable(L.c_str(), V == Value)) SettingsManager::SetSetting(Key, V);
            ImGui::EndCombo();
        }
        if (!Maps && std::string(S.Key) == DiskGame::ModToolsOutput.Key) ModToolsWhere();
    };
    const bool MapFormat = Maps && MapFormatFound;
    if (!Plain.empty() || !Expert.empty() || MapFormat)
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Settings");
    }
    if (MapFormat)
    {
        // each target's label names its files
        const DiskGame::Target* Now = DiskGame::TargetOf(Values);
        RowLabel("Map format");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("What a map is written as (--target on the command line). Every one writes the .glb, its Blender\n"
                              "script and the map's entities (.map_ents); Radiant and the Mod Tools add the .map source.");
        ImGui::SameLine(ImGui::GetFontSize() * 12.0f);
        ImGui::SetNextItemWidth(ValueComboWidth());
        if (BeginValueCombo("##disktarget", Now ? Now->Label : "Custom"))
        {
            for (const DiskGame::Target& T : DiskGame::Targets())
            {
                if (ImGui::Selectable(T.Label, &T == Now))
                    for (const auto& [Key, Value] : DiskGame::TargetValues(T, *Disk))
                        if (Value != "auto" || Values.at(Key) == "on")   // an "off" chosen stays
                            SettingsManager::SetSetting(SettingKey(*Disk, Key), Value);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", T.Tip);
            }
            if (Now == nullptr) ImGui::TextDisabled("Custom: set under Advanced");
            ImGui::EndCombo();
        }
        // what a map export with these settings writes (DiskGame::MapOutputs)
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Writes: %s", DiskGame::MapFiles(Values, Disk).c_str());
        ImGui::PopTextWrapPos();
        ModToolsWhere();
        Shown++;
    }
    for (const DiskGame::Setting* S : Plain) Row(*S);
    Shown += Plain.size() + Expert.size();
    if (!Expert.empty() && Searching)
    {
        // the rows found under the folded section, shown under its name (its fold kept)
        RowLabel("Advanced");
        ImGui::Indent();
        for (const DiskGame::Setting* S : Expert) Row(*S);
        ImGui::Unindent();
    }
    else if (!Expert.empty())
    {
        constexpr const char* OpenKey = "disk_settings_advanced";
        const bool WasOpen = SettingsManager::GetSetting(OpenKey, "false") == "true";
        ImGui::SetNextItemOpen(WasOpen, ImGuiCond_Once);
        const bool Open = ImGui::CollapsingHeader("Advanced##disksettings");
        if (Open != WasOpen) SettingsManager::SetSetting(OpenKey, Open ? "true" : "false");
        if (Open)
            for (const DiskGame::Setting* S : Expert) Row(*S);
    }
    const bool NameFilter = !ExportByAsset && Finds(DiskGame::SearchText("name_filter", "Name filter"));
    Shown += NameFilter;
    if (Searching)
    {
        ImGui::PushTextWrapPos(0.0f);
        if (!Unticked.empty())
        {
            std::string Kinds;
            for (DiskGame::Kind K : ShownBy) Kinds += (Kinds.empty() ? "" : " or ") + std::string(DiskGame::Info(K).Label);
            ImGui::TextDisabled("Also found, shown once %s is %s: %s", Kinds.c_str(), ExportByAsset ? "picked" : "ticked", Unticked.c_str());
        }
        else if (Shown == 0 && DiskGame::SearchNotes(Query).empty())
            ImGui::TextDisabled("No setting matches \"%s\"", Query.c_str());
        ImGui::PopTextWrapPos();
    }

    // the name filter, for a zone export of a game whose readers can filter
    if (NameFilter)
    {
        ImGui::Separator();
        ImGui::TextUnformatted("Name filter");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1);
        ImGui::BeginDisabled(!Disk->FiltersByName());
        ImGui::InputTextWithHint("##disknamefilter", "All assets, or a,b: names containing a or b", DiskNameFilterBuf, sizeof(DiskNameFilterBuf));
        if (ImGui::IsItemDeactivatedAfterEdit()) Persist();
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip(Disk->FiltersByName() ? "Only the assets whose name contains one of these (comma-separated),\nor of a weapon by its whole in-game name (AK-27)"
                                                    : "This game's reader writes each kind whole: every asset is exported");
    }

    // the maps exported to this folder, each opened in Blender
    DrawMapsInBlender(Target);
    ImGui::PopStyleVar(2);
}

std::set<DiskGame::Kind> LoadGamePanel::KindsWanted() const
{
    std::set<DiskGame::Kind> K;
    if (const int Row = HighlightedRow(); Row >= 0) K.insert(AssetPicks.Asset((uint32_t)Row).K);
    else if (ExportByAsset)
        for (const auto& [Each, N] : AssetPicks.Kinds) K.insert(Each);
    else
        for (size_t i = 0; i < DiskKindFlags.size(); i++)
            if (DiskKindFlags[i]) K.insert(DiskGame::Kinds[i].Id);
    return K;
}

int LoadGamePanel::HighlightedRow() const
{
    const bool Any = ExportByAsset && AssetPicks.empty() && AssetPicks.Rows && AssetFocus >= 0 && AssetFocus < (int)AssetPicks.Rows->Rows.size();
    return Any ? AssetFocus : -1;
}

static bool FormatsAsked = false;
void OpenFormatsWindow() { FormatsAsked = true; }

void LoadGamePanel::DrawFormatsWindow()
{
    static const char* const Title = "Export formats";
    if (std::exchange(FormatsAsked, false)) ImGui::OpenPopup(Title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const float Em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(std::min(Em * 40.0f, ImGui::GetMainViewport()->WorkSize.x * 0.95f), 0));
    bool Stay = true;
    if (!ImGui::BeginPopupModal(Title, &Stay, ImGuiWindowFlags_NoResize)) return;
    ImGui::TextDisabled("Also in Formats & options, beside Export.");
    // what the game's own settings impose on the export picked now, as Formats & options shows it
    bool XmodelRequired = false;
    std::vector<DiskGame::Forced> Forcing;
    if (Disk != nullptr)
    {
        const DiskGame::ExportOptions Opts = DiskOptions(*Disk, GameBuf);
        std::set<DiskGame::Kind> Going;
        for (DiskGame::Kind K : KindsWanted())
            if (Disk->Kinds().count(K)) Going.insert(K);
        XmodelRequired = Going.count(DiskGame::Kind::Model) && DiskGame::ModelsNeedXmodel(Opts.Settings);
        Forcing = DiskGame::ForcedSettings(Opts, Going);
    }
    DrawFormats([](DiskGame::Kind) { return true; }, XmodelRequired, Forcing, std::string());
    ImGui::Spacing();
    CentreButtons(1, Em * 8.0f);
    if (ImGui::Button("Close", ImVec2(Em * 8.0f, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// The languages exported: the install's (auto), all, or a set; the install's as its launcher says
void LoadGamePanel::DrawLanguages()
{
    const std::string Folder = GameBuf;
    const Languages::Detected Found = InstallLanguage.Get(Folder, 10.0, [Folder] { return Languages::OfInstall(Folder); });
    // the saved option as words: "auto", "all", codes
    const std::string Saved = SettingsManager::GetSetting(Languages::SettingKey, Languages::GuiDefault);
    std::vector<std::string> Words;
    {
        std::stringstream In(ExportNaming::Lower(Saved));
        for (std::string W; std::getline(In, W, ',');)
        {
            W.erase(0, W.find_first_not_of(' '));
            W.erase(W.find_last_not_of(' ') + 1);
            if (W == "auto" || W == "all") Words.push_back(W);
            else if (std::string C = Languages::CodeOf(W); !C.empty()) Words.push_back(C);
        }
    }
    const auto Has = [&](const std::string& W) { return std::find(Words.begin(), Words.end(), W) != Words.end(); };
    const bool All = Has("all") || Words.empty();
    const bool Auto = Has("auto");
    const std::string Own = Found.Main().empty() ? std::string() : Languages::NameOf(Found.Main());
    const auto Save = [&](std::vector<std::string> W) {
        std::string Text;
        for (const auto& Each : W)
            if (!Each.empty()) Text += (Text.empty() ? "" : ",") + Each;
        SettingsManager::SetSetting(Languages::SettingKey, Text.empty() ? std::string("all") : Text);
    };

    // what is exported, in a few words
    std::string Preview;
    if (All || (Auto && Own.empty())) Preview = "All languages";
    else
    {
        if (Auto) Preview = Own + " (the install's)";
        for (const auto& W : Words)
            if (W != "auto" && !(Auto && W == Found.Main())) Preview += (Preview.empty() ? "" : " + ") + Languages::NameOf(W);
    }
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Languages");
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("The localized sounds and zones exported (voices, subtitles); what belongs to no language is always exported.\n"
                          "A zone you pick is exported whatever its language.");
    ImGui::SameLine(ImGui::GetFontSize() * 12.0f);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12.5f);
    if (std::exchange(OpenLanguages, false)) ImGui::OpenPopupEx(ImHashStr("##ComboPopup", 0, ImGui::GetID("##disklanguages")));
    if (BeginValueCombo("##disklanguages", Preview, ImGuiComboFlags_HeightLarge))
    {
        const std::string AutoLabel = Own.empty() ? std::string("The install's (not known: all)") : "The install's: " + Own;
        if (ImGui::Selectable(AutoLabel.c_str(), Auto && Words.size() == 1)) Save({ "auto" });
        if (ImGui::Selectable("All languages", All)) Save({ "all" });
        ImGui::Separator();
        ImGui::TextDisabled("Or these:");
        bool AutoOn = Auto && !All;
        if (ImGui::Checkbox(("The install's" + (Own.empty() ? std::string() : " (" + Own + ")") + "##langauto").c_str(), &AutoOn))
        {
            std::vector<std::string> W;
            if (AutoOn) W.push_back("auto");
            for (const auto& Each : Words)
                if (Each != "auto" && Each != "all") W.push_back(Each);
            Save(W);
        }
        for (const Languages::Language& L : Languages::All())
        {
            bool On = !All && Has(L.Code);
            const bool Installed = std::find(Found.Installed.begin(), Found.Installed.end(), L.Code) != Found.Installed.end();
            const std::string Label = std::string(L.Name) + (Installed ? "  (installed)" : "") + "##lang" + L.Code;
            if (ImGui::Checkbox(Label.c_str(), &On))
            {
                std::vector<std::string> W;
                for (const auto& Each : Words)
                    if (Each != "all" && Each != L.Code) W.push_back(Each);
                if (On) W.push_back(L.Code);
                Save(W);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (Own.empty()) ImGui::TextDisabled("install: not known");
    else ImGui::TextDisabled("install: %s", Languages::Describe(Found).c_str());
    if (ImGui::IsItemHovered())
    {
        std::string Installed;
        for (const auto& L : Found.Installed) Installed += (Installed.empty() ? "" : ", ") + Languages::NameOf(L);
        if (Found.Source.empty())
            ImGui::SetTooltip("Neither Battle.net's .product.db nor a Steam app manifest names this install's language:\n"
                              "\"the install's\" exports every language");
        else
            ImGui::SetTooltip("As %s's files say (%s)%s%s", Found.Source.c_str(), Found.Raw.c_str(),
                              Installed.empty() ? "" : "\nInstalled: ", Installed.c_str());
    }
}

// The last export's result: what was written (open it, show it in Assets), then what did not go
void LoadGamePanel::DrawLastRun()
{
    LastRunInfo R;
    std::vector<std::string> Lines;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        if (!LastRun.Has) return;
        R = LastRun;
        Lines = Log;
    }
    bool Dismiss = false;
    // a short panel: one line, the rest behind "More", so that the list above keeps its room
    const bool Short = !R.OutDir.empty() && ImGui::GetWindowHeight() < ImGui::GetFontSize() * 45.0f;
    // the next button: on the line if it fits there, else on the next
    const auto Beside = [](const char* Label) {
        ImGui::SameLine();
        if (ImGui::GetContentRegionAvail().x + ImGui::GetStyle().ItemSpacing.x < ButtonRoom(Label)) ImGui::NewLine();
    };
    if (Short && !ResultOpen)
    {
        const bool Ok = R.Written > 0, Bad = !R.ZoneErrors.empty() || R.Failures > 0;
        BeginBanner("##lastrun_ok", Ok ? ImVec4(0.12f, 0.23f, 0.17f, 1.0f) : ImVec4(0.17f, 0.18f, 0.20f, 1.0f),
                    Ok ? ImVec4(0.18f, 0.42f, 0.29f, 1.0f) : ImVec4(1, 1, 1, 0.08f));
        ImGui::AlignTextToFramePadding();
        if (Bad || R.NoTextures)
        {
            ImGui::TextColored(Amber, "%s", Bad ? "Not all written" : "Without textures");
            ImGui::SameLine();
        }
        const float Room = ImGui::GetContentRegionAvail().x - (Ok ? ButtonRoom("Show in Library") : 0.0f) - ButtonRoom("More") - ButtonRoom("Dismiss");
        CutText(R.Headline, Room, ImGuiCol_Text);
        ImGui::SameLine();
        if (Ok)
        {
            if (ImGui::Button("Show in Library")) ShowAssets.store(true);
            ImGui::SameLine();
        }
        if (ImGui::Button("More###more")) ResultOpen = true;
        ImGui::SameLine();
        if (ImGui::Button("Dismiss"))
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            LastRun = {};
        }
        EndBanner();
        return;
    }
    if (!R.OutDir.empty())
    {
        const bool Ok = R.Written > 0;
        BeginBanner("##lastrun_ok", Ok ? ImVec4(0.12f, 0.23f, 0.17f, 1.0f) : ImVec4(0.17f, 0.18f, 0.20f, 1.0f),
                    Ok ? ImVec4(0.18f, 0.42f, 0.29f, 1.0f) : ImVec4(1, 1, 1, 0.08f));
        ImGui::TextUnformatted(R.Headline.c_str());
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", R.Detail.c_str());
        if (!R.Joined.empty()) ImGui::TextUnformatted(R.Joined.c_str());
        ImGui::PopTextWrapPos();
        if (R.NoTextures)
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(Amber, "Models written without textures: \"%s\" is off (Settings > Export formats)", TexturesLabel);
            ImGui::PopTextWrapPos();
        }
        // maps: each one's files, and what else a map export writes (DiskGame::MapOutputs)
        if (!R.MapFiles.empty())
        {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("Each map, in %s/: %s", DiskGame::KindFolder(DiskGame::Kind::Map).c_str(), R.MapFiles.c_str());
            if (!R.MapAlso.empty()) ImGui::TextDisabled("Also available: %s", R.MapAlso.c_str());
            ImGui::PopTextWrapPos();
        }
        if (Ok)
        {
            if (ImGui::Button("Show in Library")) ShowAssets.store(true);
            Beside("Open folder");
        }
        if (ImGui::Button("Open folder")) UiAsync::OpenInShell(R.OutDir);
        if (!R.MapFiles.empty())
        {
            Beside("Open maps folder");
            if (ImGui::Button("Open maps folder")) UiAsync::OpenInShell((fs::path(R.OutDir) / DiskGame::KindFolder(DiskGame::Kind::Map)).string());
        }
        Beside("Export log");
        if (ImGui::Button("Export log")) UiAsync::OpenInShell(R.RunLog);
        if (Short)
        {
            Beside("Less");
            if (ImGui::Button("Less###more")) ResultOpen = false;
        }
        Beside("Dismiss");
        if (ImGui::Button("Dismiss")) Dismiss = true;
        if (!Lines.empty() && ImGui::TreeNode("Details##lastrun"))
        {
            ImGui::BeginChild("##lastrunlog", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 8), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
            for (const auto& Line : Lines) ImGui::TextUnformatted(Line.c_str());
            ImGui::EndChild();
            ImGui::TreePop();
        }
        EndBanner();
    }
    // written into the mod tools: where, and what is left to do there
    if (!R.ModToolsRoot.empty())
    {
        BeginBanner("##lastrun_modtools", ImVec4(0.13f, 0.17f, 0.24f, 1.0f), ImVec4(0.25f, 0.36f, 0.52f, 1.0f));
        ImGui::TextUnformatted(("Written into the Black Ops III Mod Tools: " + R.ModToolsRoot).c_str());
        ImGui::PushTextWrapPos(0.0f);
        for (const auto& F : R.ModToolsFiles) ImGui::BulletText("%s", F.c_str());
        if (!R.ModToolsNext.empty()) ImGui::TextUnformatted("Left to do:");
        for (const auto& N : R.ModToolsNext) ImGui::BulletText("%s", N.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("Open mod tools folder")) UiAsync::OpenInShell(R.ModToolsRoot);
        ImGui::SameLine();
        if (ImGui::Button("Copy steps"))
        {
            std::string All = "Black Ops III Mod Tools: " + R.ModToolsRoot + "\n";
            for (const auto& F : R.ModToolsFiles) All += "  " + F + "\n";
            for (const auto& N : R.ModToolsNext) All += "- " + N + "\n";
            ImGui::SetClipboardText(All.c_str());
        }
        EndBanner();
    }
    // what the install does not hold (a texture the game streams on demand, a pack not installed):
    // not written, not a failure
    if (!R.Warnings.empty())
    {
        BeginBanner("##lastrun_warn", ImVec4(0.24f, 0.20f, 0.10f, 1.0f), ImVec4(0.52f, 0.42f, 0.16f, 1.0f));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted((std::to_string(R.Warnings.size()) + (R.Warnings.size() == 1 ? " warning" : " warnings") +
                                " (written, but past what the target's tools take; see the export log)").c_str());
        for (size_t K = 0; K < R.Warnings.size() && K < 6; K++) ImGui::BulletText("%s", R.Warnings[K].c_str());
        ImGui::PopTextWrapPos();
        EndBanner();
    }
    if (R.Absent > 0)
    {
        BeginBanner("##lastrun_absent", ImVec4(0.16f, 0.16f, 0.18f, 1.0f), ImVec4(0.32f, 0.32f, 0.36f, 1.0f));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted((Thousands(R.Absent) + (R.Absent == 1 ? " asset is" : " assets are") +
                                " not in this install, so not written (see the export log)").c_str());
        for (size_t K = 0; K < R.AbsentCauses.size() && K < 3; K++)
            ImGui::BulletText("%s %s", Thousands(R.AbsentCauses[K].first).c_str(), R.AbsentCauses[K].second.c_str());
        ImGui::PopTextWrapPos();
        EndBanner();
    }
    if (!R.ZoneErrors.empty() || R.Failures > 0)
    {
        BeginBanner("##lastrun_err", ImVec4(0.23f, 0.13f, 0.14f, 1.0f), ImVec4(0.48f, 0.23f, 0.25f, 1.0f));
        if (!R.ZoneErrors.empty())
        {
            ImGui::TextColored(Red, "%s", R.OutDir.empty() ? R.Headline.c_str()
                                          : (std::to_string(R.ZoneErrors.size()) + (R.ZoneErrors.size() == 1 ? " zone" : " zones") + " did not open").c_str());
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(R.ZoneErrors.front().c_str());
            ImGui::PopTextWrapPos();
            if (R.ZoneErrors.size() > 1) ImGui::TextDisabled("and %zu more (see the export log)", R.ZoneErrors.size() - 1);
            if (ImGui::SmallButton("Copy errors"))
            {
                std::string All;
                for (const auto& E : R.ZoneErrors) All += E + "\n";
                ImGui::SetClipboardText(All.c_str());
            }
        }
        if (R.Failures > 0)
        {
            ImGui::TextColored(Amber, "%s could not be written (see the export log)", (Thousands(R.Failures) + (R.Failures == 1 ? " asset" : " assets")).c_str());
            // the causes, the largest first (the log has each one)
            ImGui::PushTextWrapPos(0.0f);
            for (size_t K = 0; K < R.Causes.size() && K < 4; K++)
                ImGui::BulletText("%s %s", Thousands(R.Causes[K].first).c_str(), R.Causes[K].second.c_str());
            if (R.Causes.size() > 4) ImGui::TextDisabled("and %zu more causes", R.Causes.size() - 4);
            ImGui::PopTextWrapPos();
        }
        if (R.OutDir.empty())
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Dismiss##err")) Dismiss = true;
        }
        EndBanner();
    }
    if (Dismiss)
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        LastRun = {};
    }
}

// The export of what the tab shown picks, on the worker
void LoadGamePanel::StartExport()
{
    ResultOpen = false;
    DiskZonesToExport.clear();
    ExportOnly.reset();
    ExportKinds.clear();
    ExportFilmsOf.reset();
    ExportFilms.clear();
    if (ExportByAsset)
    {
        // nothing picked: the row highlighted, picked for the time of this list
        const int Row = HighlightedRow();
        if (Row >= 0) AssetPicks.Set((uint32_t)Row, true);
        // the zones defining the picked assets, each once, in the install's order; the run
        // limited to the picks (Context::Only), their dependencies pulled as usual
        std::shared_ptr<const DiskGame::ZoneIndex> Ix;
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            Ix = DiskIndex;
        }
        // each from its first zone of the run's languages (or of none), else its first zone
        DiskGame::ExportOptions Options = DiskOptions(*Disk, GameBuf);
        Languages::Choice Spoken;
        std::string Why;
        if (!DiskGame::RunLanguages(*Disk, Options, std::string(), Spoken, Why)) Spoken = Languages::Choice();
        std::set<size_t> Zones;
        // a pick of a zone only the game's CDN holds: that zone (downloaded by the run, as an
        // export of the zone is)
        std::set<std::string> OnCdn;
        // a film file of the game's folder: written as stored, in no zone
        auto Assets = std::make_shared<DiskGame::Selection>();
        for (uint32_t R = 0; R < (uint32_t)AssetPicks.On.size(); R++)
        {
            if (!AssetPicks.On[R]) continue;
            if (const DiskGame::CdnAsset* C = AssetPicks.Rows->CdnOf(R)) OnCdn.insert(C->Zone);
            if (AssetPicks.Rows->FilmOf(R))
            {
                ExportFilmsOf = AssetPicks.Rows->Films;
                ExportFilms.push_back(AssetPicks.Rows->Rows[R].second);
            }
            else Assets->insert(AssetPicks.Asset(R));
        }
        for (const auto& A : *Assets)
        {
            ExportKinds.insert(A.K);
            const auto In = Ix->HeldIn(A);
            const auto Kept = std::find_if(In.begin(), In.end(), [&](size_t Z) { return Spoken.Wants(Disk->LanguageOfZone(Ix->Zones()[Z])); });
            if (!In.empty()) Zones.insert(Kept != In.end() ? *Kept : In.front());
        }
        for (const size_t Z : Zones) DiskZonesToExport.push_back(Ix->Zones()[Z]);
        DiskZonesToExport.insert(DiskZonesToExport.end(), OnCdn.begin(), OnCdn.end());
        ExportOnly = std::move(Assets);
        if (Row >= 0) AssetPicks.Set((uint32_t)Row, false);
    }
    else
        for (size_t i = 0; i < DiskZoneNames.size(); i++)
            if (DiskZoneFlags[i]) DiskZonesToExport.push_back(DiskZoneNames[i]);
    DiskCancel.store(false);
    DiskStartedAt = ImGui::GetTime();
    StartWork(ExportLabel, &LoadGamePanel::DoDiskExport);
}

bool LoadGamePanel::PreviewedAt(const std::string& Path) const
{
    if (Held() || Disk == nullptr || PreviewWanted.Name.empty() || !AssetPicks.Rows || DiskOutBuf[0] == 0) return false;
    return ContainsNoCase(Path, (std::string("\\graywolf_preview\\") + Disk->Id() + "\\").c_str()) &&
           ContainsNoCase(Path, ExportNaming::SafeFileName(PreviewWanted.Name).c_str());
}

bool LoadGamePanel::PreviewsAt(const std::vector<std::string>& Files) const
{
    if (Held() || Disk == nullptr || !AssetPicks.Rows || DiskOutBuf[0] == 0) return false;
    const std::string Models = std::string("\\") + Disk->Id() + "\\" + DiskGame::KindFolder(DiskGame::Kind::Model) + "\\";
    bool Preview = false;
    for (const auto& F : Files)
    {
        if (!ContainsNoCase(F, Models.c_str())) return false;
        Preview = Preview || ContainsNoCase(F, ("\\graywolf_preview" + Models).c_str());
    }
    return Preview;
}

void LoadGamePanel::ExportPreviewed(const std::vector<std::string>& Together)
{
    // picked alone for the time of this list, as the row highlighted is
    const DiskGame::Selection Picked = AssetPicks.Assets();
    const bool ByAsset = std::exchange(ExportByAsset, true);
    AssetPicks.Clear();
    if (Together.empty()) AssetPicks.Add({ PreviewWanted });
    else
    {
        // each file by its model's name as its reader spells it (a whole character's is its body's)
        std::set<std::string> Names;
        for (const auto& F : Together)
        {
            std::string Name = ModelWhole::Bare(fs::path(F).stem().string());
            if (Name.ends_with(ModelWhole::Suffix)) Name.erase(Name.size() - std::strlen(ModelWhole::Suffix));
            Names.insert(ExportNaming::Lower(Name));
        }
        for (uint32_t R = 0; R < (uint32_t)AssetPicks.Rows->Rows.size(); R++)
            if (const auto& A = AssetPicks.Asset(R); A.K == DiskGame::Kind::Model && Names.count(ExportNaming::Lower(ExportNaming::SafeFileName(A.Name)))) AssetPicks.Set(R, true);
    }
    if (!AssetPicks.empty()) StartExport();
    AssetPicks.Clear();
    AssetPicks.Add(Picked);
    ExportByAsset = ByAsset;
}

void LoadGamePanel::DrawExportBar()
{
    ImGui::Separator();
    DrawLastRun();
    DrawDiskProgress();
    const bool Busyish = Held();

    // what is picked, where it goes, and why Export is not ready when it is not
    const std::string Target = (fs::path(AbsoluteFolder(DiskOutBuf)) / Disk->Id()).string();
    std::string Picked, Note, Why;
    bool Ready = false;
    bool HaveIndex = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        HaveIndex = DiskAssets != nullptr;   // the index's assets, or the folder's film files alone
    }
    const int Highlighted = HaveIndex ? HighlightedRow() : -1;
    size_t Zones = 0, KeptZones = 0;
    bool MapWithoutMaps = false;
    if (ExportByAsset)
    {
        Picked = Highlighted >= 0   ? "Highlighted: " + AssetPicks.Rows->Shown(AssetPicks.Ix.get(), (uint32_t)Highlighted)
                 : AssetPicks.empty() ? std::string("Nothing picked yet")
                                    : Thousands(AssetPicks.size()) + (AssetPicks.size() == 1 ? " asset picked" : " assets picked");
        Note = "Their images, materials and other dependencies are exported too, from whichever zone holds them";
        if (!HaveIndex) Why = "Index the install above to pick assets, or export a whole map by zone";
        else if (AssetPicks.empty() && Highlighted < 0) Why = "Pick assets in the list to export them";
        Ready = HaveIndex && (!AssetPicks.empty() || Highlighted >= 0);
    }
    else
    {
        Zones = (size_t)std::count(DiskZoneFlags.begin(), DiskZoneFlags.end(), 1);
        const std::set<DiskGame::Kind> Exported = Disk->Kinds();
        std::string Kinds;
        for (size_t i = 0; i < DiskKindFlags.size(); i++)
            if (DiskKindFlags[i] && Exported.count(DiskGame::Kinds[i].Id)) Kinds += (Kinds.empty() ? "" : ", ") + DiskGame::KindFolder(DiskGame::Kinds[i].Id);
        KeptZones = (size_t)std::count(DiskZoneKept.begin(), DiskZoneKept.end(), 1);
        if (Exported.count(DiskGame::Kind::Map) && !DiskKindFlags[(size_t)DiskGame::Kind::Map])
            for (size_t Z = 0; Z < DiskZoneFlags.size() && Z < DiskZoneGroups.size(); Z++) MapWithoutMaps = MapWithoutMaps || (DiskZoneFlags[Z] && DiskZoneGroups[Z] == 1);
        Picked = Zones == 0 ? std::string("Nothing picked yet") : Thousands(Zones) + (Zones == 1 ? " zone picked" : " zones picked");
        Note = Kinds.empty() ? std::string("no kind ticked") : Kinds;
        if (Zones == 0) Why = "Pick a map or a zone above to export it";
        else if (Kinds.empty()) Why = "Tick at least one kind of asset in Formats & options";
        Ready = Zones > 0 && !Kinds.empty();
    }
    if (Ready && DiskOutBuf[0] == 0)
    {
        Why = "Choose an export folder in Formats & options";
        Ready = false;
    }

    const float ExportWidth = ImGui::GetFontSize() * 9.0f;
    const float OptionsWidth = ImGui::CalcTextSize("Formats & options").x + ImGui::GetStyle().FramePadding.x * 2;
    const float Buttons = ExportWidth + OptionsWidth + ImGui::GetStyle().ItemSpacing.x * 2;
    // the text beside the buttons when the panel is wide, above them when it is narrow; the note
    // (the dependencies, the kinds ticked) in the first line's tooltip
    const bool Beside = ImGui::GetContentRegionAvail().x - Buttons >= ImGui::GetFontSize() * 22.0f;
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(Beside ? ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - Buttons : 0.0f);
    ImGui::TextUnformatted(Picked.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", Note.c_str());
    if (!ExportByAsset && !Note.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("\xC2\xB7 %s", Note.c_str());
    }
    // by zone, what an earlier choice changes in this export, each with the button that ends it
    // (not while an export runs: it reads them)
    if (!ExportByAsset && !Busyish)
    {
        const float Room = ImGui::GetContentRegionAvail().x - (Beside ? Buttons : 0.0f);
        const auto Notice = [&](const std::string& Text, const char* Button) {
            ImGui::TextColored(Amber, "%s", Text.c_str());
            if (ImGui::CalcTextSize(Text.c_str()).x + ButtonRoom(Button) <= Room) ImGui::SameLine();
            return ImGui::SmallButton(Button);
        };
        if (KeptZones > 0 && Notice(KeptZones == Zones ? "Ticked last time" : Thousands(KeptZones) + " of them ticked last time", "Clear##zones"))
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            for (size_t Z = 0; Z < DiskZoneFlags.size(); Z++)
                if (DiskZoneKept[Z]) TickZone(Z, false);
            Persist();
        }
        if (Zones > 0 && DiskNameFilterBuf[0] != 0 && Disk->FiltersByName() &&
            Notice(std::string("Name filter: ") + DiskNameFilterBuf + " (nothing else is exported)", "Clear##namefilter"))
        {
            DiskNameFilterBuf[0] = 0;
            Persist();
        }
        if (MapWithoutMaps && Notice("Maps is not ticked: the map itself is not exported", "Tick Maps"))
        {
            DiskKindFlags[(size_t)DiskGame::Kind::Map] = 1;
            Persist();
        }
    }
    if (!Why.empty() && !Busyish) ImGui::TextColored(Amber, "%s", Why.c_str());
    else if (ExportByAsset)
    {
        ImGui::TextDisabled("to %s", Target.c_str());
        if (const auto M = AssetPicks.Kinds.find(DiskGame::Kind::Model); M != AssetPicks.Kinds.end() && M->second > 1 && M->second <= ModelAssembly::AtMost)
            ImGui::TextDisabled("Each model as its own file, and those that fit on one skeleton together as one file too.");
    }
    else DrawEstimate(Target);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();

    if (Beside) ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - Buttons));
    else ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - Buttons));
    ImGui::BeginDisabled(Busyish);
    const float Tall = ImGui::GetFrameHeight() * 1.5f;
    if (ImGui::Button("Formats & options", ImVec2(OptionsWidth, Tall)) || OpenOptions) ImGui::OpenPopup("##diskoptions");
    const ImVec2 OptionsAt = ImGui::GetItemRectMin();
    OpenOptions = false;
    ImGui::SameLine();
    ImGui::BeginDisabled(!Ready);
    if (Ready) Theme::PushPrimary();   // not ready: a plain button, the accent kept for what can be done
    const std::string Label = ExportByAsset && !AssetPicks.empty()
        ? "Export " + Thousands(AssetPicks.size()) + (AssetPicks.size() == 1 ? " asset" : " assets")
        : std::string(Highlighted >= 0 ? "Export this asset" : "Export");
    if (ImGui::Button((Label + "###diskexport").c_str(), ImVec2(ExportWidth, Tall))) StartExport();
    if (Ready) Theme::PopPrimary();
    ImGui::EndDisabled();
    ImGui::EndDisabled();

    // a set width, at most the room above the button high (scrolled past that), its bottom held on
    // the button every frame: a long path, many kinds or a box ticked that grows it does not push it
    // off the screen (placed once, where it opened, it grew down past the window)
    const float OptionsW = ImGui::GetFontSize() * 34.0f;
    const ImGuiViewport* Vp = ImGui::GetMainViewport();
    const float Gap = ImGui::GetStyle().ItemSpacing.y;
    const float Room = std::max(ImGui::GetFontSize() * 10.0f, std::min(Vp->WorkSize.y * 0.8f, OptionsAt.y - Vp->WorkPos.y - Gap * 2));
    const float Left = std::clamp(OptionsAt.x + OptionsWidth - OptionsW, Vp->WorkPos.x + Gap, Vp->WorkPos.x + Vp->WorkSize.x - OptionsW - Gap);
    ImGui::SetNextWindowSizeConstraints(ImVec2(OptionsW, 0), ImVec2(OptionsW, Room));
    ImGui::SetNextWindowPos(ImVec2(Left, OptionsAt.y - Gap), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    if (ImGui::BeginPopup("##diskoptions"))
    {
        DrawOptions();
        ImGui::EndPopup();
    }
}

void LoadGamePanel::DrawEstimate(const std::string& Target)
{
    namespace Sizes = DiskGame::Sizes;
    // what is picked now, from the counts and samples kept (nothing is read here)
    Sizes::Picks P;
    bool Have = false;
    Sizes::Calibration Samples;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Have = DiskZoneCounted && DiskZoneCounts.size() == DiskZoneNames.size() && DiskZoneFootprints.size() == DiskZoneNames.size() &&
               DiskZoneFlags.size() == DiskZoneNames.size();
        if (Have)
        {
            Samples = DiskSizes;
            for (size_t Z = 0; Z < DiskZoneNames.size(); Z++)
            {
                if (!DiskZoneFlags[Z]) continue;
                P.Zones++;
                for (const auto& [K, N] : DiskZoneCounts[Z]) P.Counts[K] += N;
                P.Footprint += DiskZoneFootprints[Z];
                P.Picked.emplace_back(DiskZoneNames[Z], DiskZoneFootprints[Z]);
                if (!DiskZoneLevels[Z].empty())
                {
                    P.Levels++;
                    P.LevelFootprint += DiskZoneFootprints[Z];
                }
            }
        }
    }
    const std::set<DiskGame::Kind> Exported = Disk->Kinds();
    for (size_t i = 0; i < DiskKindFlags.size(); i++)
        if (DiskKindFlags[i] && Exported.count(DiskGame::Kinds[i].Id)) P.Kinds.insert(DiskGame::Kinds[i].Id);
    P.LevelsKnown = Disk->LevelNames() != nullptr;
    P.Settings = DiskOptions(*Disk, GameBuf).Settings;
    P.Formats = Sizes::FormatsNow();
    if (Have)
    {
        std::shared_ptr<const DiskGame::ZoneIndex> Ix;
        std::vector<size_t> Zones;
        std::string Key = P.Formats + "|";
        {
            std::lock_guard<std::mutex> Lock(Mutex);
            Ix = DiskIndex;
            for (size_t Z = 0; Z < DiskZoneFlags.size(); Z++)
                if (DiskZoneFlags[Z]) Zones.push_back(Z);
        }
        for (DiskGame::Kind K : P.Kinds) Key += std::to_string((int)K) + ",";
        Key += "|" + std::to_string(ExportNaming::Fnv1a(std::string(reinterpret_cast<const char*>(Zones.data()), Zones.size() * sizeof(size_t))));
        // the languages exported: the saved choice, "auto" as the install's launcher says (read on a worker)
        const std::string Folder = GameBuf;
        const Languages::Detected Found = InstallLanguage.Get(Folder, 10.0, [Folder] { return Languages::OfInstall(Folder); });
        Languages::Choice Spoken;
        std::string Why;
        if (!Languages::Resolve(SettingsManager::GetSetting(Languages::SettingKey, Languages::GuiDefault), Found, Spoken, Why)) Spoken = Languages::Choice();
        Key += "|" + Spoken.Text();
        if (Ix && Key != PickWeightsFor)
        {
            PickWeights = Sizes::WeighPicks(*Ix, Zones, P.Kinds, P.Formats, Spoken);
            PickWeightsFor = Key;
        }
        P.Weights = PickWeights;
    }

    const uint64_t Free = FreeSpace.Get(Target, 5.0, [Target] { return Sizes::FreeBytes(Target); });
    std::string Size;
    Sizes::Estimate E;
    // the kinds ticked that neither the index's weights nor a sample estimate: named, measured
    // only when asked (a sample is a real export, a level's minutes long)
    std::set<DiskGame::Kind> Missing;
    if (Have && P.Zones > 0 && !P.Kinds.empty())
    {
        E = Sizes::Compute(Samples, P);
        std::string Names;
        for (const auto& [K, R] : E.Kinds)
            if (R.Unknown)
            {
                Missing.insert(K);
                Names += (Names.empty() ? "" : ", ") + DiskGame::KindFolder(K);
            }
        const bool Measuring = Busy.load() && BusyLabel == SizesLabel;
        if (Missing.size() < E.Kinds.size()) Size = (E.Approx ? "\xE2\x89\x88 " : "") + Sizes::Text(E.Bytes);
        if (!Missing.empty())
            Size += (Size.empty() ? "" : " + ") + Names + (Measuring ? " (measuring\xE2\x80\xA6)" : " (not estimated)");
    }
    const bool Over = !Size.empty() && Free > 0 && E.Bytes > Free, Near = !Size.empty() && Free > 0 && E.Bytes > Free / 10 * 8;
    const std::string Line = (Size.empty() ? std::string() : Size + "  ·  ") + "to " + Target +
                             (Free > 0 ? "  (" + Sizes::Text(Free) + " free" + (Over ? ": not enough)" : ")") : std::string());
    if (Over || Near) ImGui::TextColored(Over ? Red : Amber, "%s", Line.c_str());
    else ImGui::TextDisabled("%s", Line.c_str());
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        std::string Tip;
        if (Size.empty())
            Tip = "The size estimate needs the install index's counts and sizes: index the install";
        else
        {
            Tip = "What the export would write, kind by kind (\xE2\x89\x88: an approximation):\n";
            for (const auto& [K, R] : E.Kinds)
                Tip += "\n" + DiskGame::KindFolder(K) + ": " + (R.Unknown ? std::string("?") : (R.Approx ? "\xE2\x89\x88 " : "") + Sizes::Text(R.Bytes)) +
                       "\n    " + R.Basis;
            Tip += "\n\nImages and sounds: what the install index weighed of each (its size, its format), each once.\n"
                   "Other kinds: the index's counts times a sample of each kind exported for real, taken only\n"
                   "when you ask (\"Estimate the rest\"; another format converted by a typical ratio). What the\n"
                   "assets need from other zones, pulled as dependencies, comes on top.";
        }
        ImGui::SetTooltip("%s", Tip.c_str());
    }
    // what would make the estimate whole, each on demand and on its own line (beside the wrapped
    // text above, a button would sit under "Formats & options" and take its clicks)
    bool Unweighed = false;
    {
        std::lock_guard<std::mutex> Lock(Mutex);
        Unweighed = DiskIndex && !DiskIndex->Weighed;   // an index of before the weights
    }
    if (Busy.load() || (Missing.empty() && !Unweighed)) return;
    if (!Missing.empty())
    {
        if (ImGui::SmallButton("Estimate the rest"))
        {
            MeasureMissing = Missing;
            DiskCancel.store(false);
            DiskStartedAt = ImGui::GetTime();
            StartWork(SizesLabel, &LoadGamePanel::DoMeasureMissing);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Exports a sample of each kind not estimated yet to a temporary folder and measures it:\n"
                              "seconds per kind, minutes for a map (a whole level is exported)");
        if (Unweighed) ImGui::SameLine();
    }
    if (Unweighed)
    {
        if (ImGui::SmallButton("Index again for exact sizes"))
        {
            DiskCancel.store(false);
            DiskStartedAt = ImGui::GetTime();
            StartWork(IndexLabel, &LoadGamePanel::DoIndexDiskZones);
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("This index was built before image and sound sizes were recorded: rebuilt (a few minutes),\n"
                              "the estimate adds up their own sizes instead of sampling a few");
    }
}

void LoadGamePanel::DrawDiskProgress()
{
    std::lock_guard<std::mutex> Lock(Mutex);
    if (!Busy.load() || (BusyLabel != ExportLabel && BusyLabel != IndexLabel && BusyLabel != PreviewLabel && BusyLabel != SizesLabel)) return;
    ImGui::ProgressBar(DiskFraction, ImVec2(-90, 0), DiskStep.c_str());
    DrewIndicator = true;
    ImGui::SameLine();
    ImGui::BeginDisabled(DiskCancel.load());
    if (ImGui::Button("Cancel##diskexport", ImVec2(80, 0))) DiskCancel.store(true);
    ImGui::EndDisabled();
    if (BusyLabel == ExportLabel) ImGui::TextDisabled("%s elapsed  \xC2\xB7  %s", Clock(ImGui::GetTime() - DiskStartedAt).c_str(), DiskEtaText.c_str());
    else ImGui::TextDisabled("%s elapsed", Clock(ImGui::GetTime() - DiskStartedAt).c_str());
    if (!DiskStall.empty()) ImGui::TextColored(Amber, "%s", DiskStall.c_str());
    if (DiskCancel.load()) ImGui::TextDisabled("Stopping after the current step\xE2\x80\xA6");
}
