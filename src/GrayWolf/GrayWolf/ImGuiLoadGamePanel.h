#pragma once

#include <atomic>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "GameInstalls.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "PreviewCache.h"
#include "SessionStore.h"
#include "UiAsync.h"
#include "VideoLibrary.h"

struct ID3D11Device;

// The camos of the model previewed from Load Game, between the panel, which reads and exports them, and
// the viewport, which offers them (LoadGamePanel::SyncCamos, each frame)
struct PreviewCamos
{
    std::string Model;      // the model previewed, when its game has camos for it; "" none
    std::string Worn;       // the camo it was last written with, "" none
    std::vector<DiskGame::IDiskZone::CamoChoice> List;
    bool Listed = false;    // List read (empty: the model wears none)
    bool Busy = false;      // a worker is reading them, or writing the model with one
    // asked by the viewport, taken by the panel
    bool WantList = false, WantWear = false;
    std::string Wear;
};

// A film of the game's folder (a file, a Battle.net storage's or a zip's: Video::Library) to list in the
// Library and play from where it is stored (nothing extracted): By asset's preview of one
struct ShownFilm
{
    Video::Source Src;
    std::string Path;     // where it is: the file, or <install or archive>\<its name inside>
    std::string Name;     // its file name without the extension
    std::string Format;   // its extension, no dot
    uint64_t Size = 0;
    bool Show = false;    // shown at once (else only listed)
};

// The shell's "Load Game" window: the game (a detected install or a folder, and the disk reader it
// is read with) at the top, then what to export, picked by asset from the install index
// (ImGuiLoadGamePanel.Assets.cpp) or by zone (ImGuiLoadGamePanel.Disk.cpp), and a bar at the
// bottom that exports it through DiskGame's use case, the same as disk-export on the command line.
// No game is named here: a game on the template appears by itself, with its kinds
// (DiskGame::Kinds) and its settings (IDiskGame::Settings).
class LoadGamePanel
{
public:
    // KeepSession: what it holds is restored from the last run and saved as it changes (SessionStore.h)
    explicit LoadGamePanel(bool KeepSession = true);
    ~LoadGamePanel();

    // Draws the whole window. Call once per frame between ImGui::NewFrame and Render. Dev draws the
    // launcher icons of the detected installs.
    void Draw(ID3D11Device* Dev);

    // True exactly once, on the frame an export that wrote something finishes: the caller rescans
    // ExportOutputDir() (<output folder>/<game id>) into the Assets browser.
    bool ConsumeExportJustFinished() { return DiskJustFinished.exchange(false); }
    std::string ExportOutputDir() const { return DiskExportedTo; }
    // True exactly once, when an asset's preview export is written: the caller lists Dir and shows
    // the asset whose file names Name
    bool ConsumePreview(std::string& Dir, std::string& Name);
    // The previewed model's camos told to C, and what C asks for started
    void SyncCamos(PreviewCamos& C);
    // The film files previewed from By asset, read from where the game keeps them: the caller lists and shows them
    bool ConsumeFilms(std::vector<ShownFilm>& Out)
    {
        Out.clear();
        Out.swap(FilmsAsked);
        return !Out.empty();
    }
    const char* GameId() const { return Disk != nullptr ? Disk->Id() : ""; }
    // The export folder, each game's own in it (setting disk_out); chosen in Settings > Folders too, "" for the default
    std::string OutputRoot() const;
    bool DefaultOutput() const;
    void ChooseOutput(const std::string& Dir);
    // Settings > Export formats: the format rows of Formats & options, all of them, a game read or not. Once a frame.
    void DrawFormatsWindow();
    // "Show in Assets": true once after the button, the caller brings its Assets window forward
    bool ConsumeShowAssets() { return ShowAssets.exchange(false); }
    // ui-record's "loadgame" step (JSON): film (a film's name: its By asset row focused and previewed; a file's name with or without its extension), tab ("asset"/"zone"), query, zonefilter, focus (an asset's name), pick
    // (names), zones (zone names ticked), preview (a name), export, index, options (the popup
    // opened), dismiss (each true), languages (the languages exported: "auto", "all", "auto,en"),
    // languages_open (true: their list dropped down, in the options popup)
    void Script(const std::string& StepJson);
    // A worker runs or is about to (the zone list not read yet, the tab shown): ui-record holds its frames meanwhile
    bool Working();
    // its worker still on a job (reading an install, indexing, exporting)
    bool JobRunning() const { return Busy.load(); }
    // What closing GrayWolf now would stop, "An export is running" or "An index is being made"; empty: nothing that has to be done again
    const char* Stopped() const;
    // The log of the last export of this game to the export folder, empty for none
    std::string ExportLog();
    // The Library's file at Path is the last preview's: exported as By asset's row is, with the formats chosen
    bool PreviewedAt(const std::string& Path) const;
    void ExportPreviewed();
    // the rows By asset has to search in
    size_t AssetsListed() const { std::lock_guard<std::mutex> Lock(Mutex); return DiskAssets ? DiskAssets->Rows.size() : 0; }
    // the index's side files being caught up behind, or their rows still to be read again
    bool CatchUpRunning() const { return CatchingUp.load() || CaughtUp.load(); }
    // A spinner or a progress bar was drawn this frame: ui-record times the waits without one
    bool ShowedProgress() const { return DrewIndicator; }

private:
    // Long operations run on a worker so the UI keeps drawing; Busy gates every control.
    void StartWork(const char* Label, void (LoadGamePanel::*Fn)());
    // A worker runs whose end the controls wait for; the counts read again behind are not (StartWork waits its turn)
    bool Held() const;
    std::pair<const char*, void (LoadGamePanel::*)()> Next{};
    void JoinIfDone();

    // Writes the current choices to the shared settings file so the next session starts where this
    // one left off.
    void Persist();

    // Scans for installed games (registry + common folders) and fills Installs.
    void DoScan();
    // Applies a detected install: its folder, and the disk reader it names.
    void ApplyInstall(const GameInstalls::Install& I);

    // The disk game for GameBuf: the saved "Read with" choice, else detected from its zones, else
    // the picked install's reader; nullptr when none reads it.
    void ChooseDiskGame();
    // The "Read with" combo: one of DiskGame::Games().
    void DrawReadWith();

    // The game's card: its title, launcher and folder, "Change game" (the setup in a popup, inline
    // while no game is read) and the install index's state.
    void DrawGameCard(ID3D11Device* Dev);
    void DrawSetup(ID3D11Device* Dev);
    // While no game is read: the detected installs as tiles (icon, title, launcher), one click each
    void DrawInstallTiles(ID3D11Device* Dev);
    // The game folder typed or browsed to, and the "Read with" choice under it
    void DrawFolderField();
    // The two ways to pick: by asset (the install index searched) and by zone or map
    void DrawAssetTab();
    void DrawResultsLine(const DiskGame::ZoneIndex* Ix);
    void DrawZoneTab();
    // The bar at the bottom: what is picked, where it goes, "Formats & options", Export (and why
    // not); the last export's result above it
    void DrawExportBar();
    void DrawOptions();
    // The kinds the tab shown would export: those ticked, or those of the assets picked
    std::set<DiskGame::Kind> KindsWanted() const;
    // By asset with nothing picked: the row highlighted, which Export takes; -1 none
    int HighlightedRow() const;
    // The languages exported (Languages::SettingKey), beside the install's as its launcher says
    void DrawLanguages();
    void DrawLastRun();
    // The index and its rows for search: kept by ReadZoneCounts, under Mutex
    // (with what the zones only the game's CDN hold define, ZoneIndex::OnCdn)
    // and the film files of the game's folder (FolderFilmsOf, waited for), listed with or without an index
    void KeepIndex(std::unique_ptr<DiskGame::ZoneIndex> Ix, std::vector<DiskGame::CdnAsset> Cdn, const std::string& Install);
    struct AssetRows;
    // The search's rows for the query and kinds now, rebuilt when either changes. In the rows and index the
    // caller draws from, never read again here: a worker may publish others in between (KeepIndex), whose
    // hits would be past the end of the caller's.
    void Search(const std::shared_ptr<const AssetRows>& Rows, const DiskGame::ZoneIndex* Ix);
    // Worker: one asset exported alone to the preview folder (PreviewWanted)
    void DoPreview();
    // Worker: the camos the previewed model can wear, its zone read for it and kept for the next one
    void DoListCamos();
    void ListCamos(DiskGame::IDiskZone* Zone);
    void StartPreview(const DiskGame::AssetId& A, const std::string& Zone = {});
    // The export of what the tab shown picks, on the worker
    void StartExport();
    // The picked game's zone list (read when missing), shared by both tabs.
    bool ZonesListed();
    // The running export's progress bar and Cancel, drawn outside the busy-disabled block.
    void DrawDiskProgress();
    void DoListDiskZones();
    void DoDiskExport();
    // Worker: the install index built (every zone opened once), for the zones' asset counts
    void DoIndexDiskZones();
    // Worker: the asset counts of each listed zone from the kept install index, if any
    void ReadZoneCounts(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install);
    // The install index's side file (camos, films, listed weapon parts) caught up behind the panel:
    // ZoneIndex::Kept's upgrade on a thread of its own at background priority, started when a game's
    // counts find it stale (on game select), once per game and install a session, never by a search;
    // the counts read again (DoRecount, by the frame when no worker runs) once it is caught up
    void StartCatchUp(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install);
    void DoRecount();
    std::thread CatchUp;
    std::atomic<bool> CatchingUp{false};
    std::atomic<bool> CaughtUp{false};      // ended with the side file made: the counts to read again
    std::atomic<bool> CatchUpCancel{false};
    std::set<std::string> CatchUpTried;     // "<game>|<install>", under Mutex
    std::string CatchUpStep;                // what it is doing, under Mutex
    // A zone ticked or not by the user (Mutex held): not one kept from last time any more
    void TickZone(size_t Z, bool On);
    // The zone list's table: a zone's tick, its level name, its asset count; sortable, filtered
    void DrawZoneTable(std::vector<uint32_t>& Visible);
    // Worker: a sample of each kind exported and measured (DiskGame::Sizes)
    void MeasureSizes(const DiskGame::IDiskGame& Game, const DiskGame::ExportOptions& Options, const std::string& Install,
                      const DiskGame::ZoneIndex& Ix, const std::set<DiskGame::Kind>* Only = nullptr);
    // Worker: MeasureSizes for the kinds ticked that have no estimate (MeasureMissing), the others
    // kept; started by DrawEstimate's "Estimate the rest", never by itself
    void DoMeasureMissing();
    std::set<DiskGame::Kind> MeasureMissing;
    // the install index's weights of what is picked (Sizes::WeighPicks), and the picks, kinds and
    // formats they are for: worked out again when one of those changes
    std::map<DiskGame::Kind, DiskGame::Sizes::Weighed> PickWeights;
    std::string PickWeightsFor;
    // The export's estimated size for the kinds, zones and formats picked, and the free space of
    // the output folder's drive (Target): computed from the counts and the samples, every frame
    void DrawEstimate(const std::string& Target);

    // Guards Log, Status, Installs and the export's progress against the worker thread.
    mutable std::mutex Mutex;
    std::vector<std::string> Log;
    std::string Status;

    std::thread Worker;
    std::atomic<bool> Busy{false};
    std::atomic<bool> Done{false};
    std::string BusyLabel;

    std::vector<GameInstalls::Install> Installs;
    int InstallIndex = -1;
    bool ScannedOnce = false;
    bool AutoScanStarted = false;
    bool Shown = false;   // the tab drawn this frame (hidden behind Library, no zone list is read)

    // The disk game GameBuf is read with (see ChooseDiskGame) and the GameBuf it was chosen for.
    const DiskGame::IDiskGame* Disk = nullptr;
    std::string DiskChosenFor;
    // DiskGame::Detect walks the folder for its first fast file: on a worker, keyed by the folder
    UiAsync::Cached<const DiskGame::IDiskGame*> Detected;
    UiAsync::Cached<std::string> GameExeOf;      // the game's exe in GameBuf, for its icon (GameInstalls::GameExe)
    bool Detecting = false;
    bool GameEditing = false;      // the game folder's field has the keyboard
    // the output folder exists, its export log too: looked up on a worker, never by the frame
    UiAsync::Cached<std::pair<bool, bool>> OutputState;
    UiAsync::Cached<bool> LogState;   // the Help menu's, likewise
    // the install's languages as its launcher's files say (Languages::OfInstall), read on a worker
    UiAsync::Cached<Languages::Detected> InstallLanguage;
    // the Black Ops III Mod Tools tree the mod_tools setting writes into (ModToolsTree::Resolve), or
    // "!" and why there is none, looked for on a worker
    UiAsync::Cached<std::string> ModToolsFound;
    std::string InstallDiskId;     // the disk reader the detected install names (GameInstalls)
    int Scans = 0, ChosenAtScan = 0;   // looked for games so many times (under Mutex): a folder no game was found in is looked at again
    std::string InstallPath;       // that install's folder: its reader holds while the folder is unchanged

    char GameBuf[512]{};           // ImGui needs writable char buffers
    std::string NoGameIn;          // the folder already said to hold no game,
    int NoGameShown = 0;           // the frames left to scroll to it (the panel's height is known a frame later)
    char DiskOutBuf[512]{};
    std::vector<uint8_t> DiskKindFlags;          // parallel to DiskGame::Kinds
    // The zone list, a flag per zone, and the "<game>|<folder>|<settings>" it was read for: another
    // game, folder or setting reads it again.
    std::vector<std::string> DiskZoneNames;
    std::vector<uint8_t> DiskZoneFlags;
    // parallel to DiskZoneNames: its level name (DiskGame::LevelNames, "" for none) and what the
    // install index lists in it per kind (DiskZoneCounted: an index was found or built)
    std::vector<std::string> DiskZoneLevels;
    // parallel to DiskZoneNames: ticked as the settings had it, not by the user since GrayWolf started
    // (ZonesTicked: those that were, "<game>|<zone>", for a list read again)
    std::vector<uint8_t> DiskZoneKept;
    std::set<std::string> ZonesTicked;
    // parallel to DiskZoneNames: its group in the list, 1 a level's own zone (the shortest name of
    // the zones that level names), 2 shared content, 3 a language or a variant of a level's zone
    std::vector<int> DiskZoneGroups;
    std::vector<std::map<DiskGame::Kind, size_t>> DiskZoneCounts;
    bool DiskZoneCounted = false;
    std::vector<uint64_t> DiskZoneFootprints;    // parallel to DiskZoneNames, from the install index
    std::vector<uint64_t> DiskZoneSizes;         // the same, an archive's the file's own (the list's last column)
    // parallel to DiskZoneNames: a zone only the game's CDN holds (PackedZones::ListedOnCdn),
    // downloaded when exported, never indexed
    std::vector<uint8_t> DiskZoneOnCdn;
    // parallel to DiskZoneNames: the zone's place in the install index, NotIndexed for one the index
    // does not open (IDiskGame::IndexedZones: MW2019's and MWIII's transient zones)
    static constexpr size_t NotIndexed = (size_t)-1;
    std::vector<size_t> DiskZoneInIndex;
    DiskGame::Sizes::Calibration DiskSizes;      // the size samples (kept beside the index), under Mutex
    UiAsync::Cached<uint64_t> FreeSpace;         // the output drive's free bytes, looked up on a worker
    int DiskZoneSortColumn = 0;                  // 0 zone, 1 level, 2 assets
    bool DiskZoneSortDescending = false;
    std::string DiskZonesFor;
    char DiskZoneFilterBuf[128]{};
    char DiskNameFilterBuf[256]{};               // Context::NameFilter, saved
    char SettingsSearchBuf[128]{};               // the settings search (DiskGame::SearchText), not saved
    std::vector<std::string> DiskZonesToExport;  // snapshotted for the worker
    std::string DiskExportedTo;                  // <out>/<game id> of the last export
    std::atomic<bool> DiskCancel{false};
    std::atomic<bool> DiskJustFinished{false};
    std::atomic<bool> ShowAssets{false};

    // The film files of a game's folder (Video::Library: loose, a Battle.net storage's, zips'), listed
    // once per folder on a thread of their own (about a second): By asset's video rows with or without
    // an index. FolderFilmsOf starts the listing (Folder: under Mutex)
    struct FolderFilms
    {
        std::string Install, Error;
        Video::Library Lib;
        std::atomic<bool> Done{ false };
    };
    std::shared_ptr<FolderFilms> Folder;
    std::shared_ptr<FolderFilms> FolderFilmsOf(const std::string& Install);

    // By asset: the install index kept in memory, one row per asset (the first zone defining it)
    // with its name in lower case for the search, under Mutex
    struct AssetRows
    {
        // (zone, its index in ZoneIndex::Defined(zone)), or (OnCdn, its index in Cdn)
        std::vector<std::pair<uint32_t, uint32_t>> Rows;
        std::vector<std::string> Lower;
        std::vector<InGameNames::Found> Named;   // beside Lower: the weapon, operator, camo and level each names (ZoneIndex::Names)
        // the assets of the zones only the game's CDN holds (ZoneIndex::OnCdn), after the index's
        static constexpr uint32_t OnCdn = 0xFFFFFFFFu;
        std::vector<DiskGame::CdnAsset> Cdn;
        // and the film files of the game's folder (kind video, named as their Video::Entry), (InFolder,
        // their index in Films->Lib.Entries()): the only rows when there is no index (Ix nullptr)
        static constexpr uint32_t InFolder = 0xFFFFFFFEu;
        std::shared_ptr<const FolderFilms> Films;
        std::vector<DiskGame::AssetId> FilmIds;   // beside Films->Lib.Entries()
        const DiskGame::CdnAsset* CdnOf(uint32_t R) const { return Rows[R].first == OnCdn ? &Cdn[Rows[R].second] : nullptr; }
        const Video::Entry* FilmOf(uint32_t R) const { return Rows[R].first == InFolder ? &Films->Lib.Entries()[Rows[R].second] : nullptr; }
        // Ix: the index the rows were made from (nullptr: film files only)
        const DiskGame::AssetId& Id(const DiskGame::ZoneIndex* Ix, uint32_t R) const
        {
            const auto [Z, I] = Rows[R];
            return Z == OnCdn ? Cdn[I].Id : Z == InFolder ? FilmIds[I] : Ix->Defined(Z)[I];
        }
        // its name, its display name after it when the index has one
        std::string Shown(const DiskGame::ZoneIndex* Ix, uint32_t R) const
        {
            return Rows[R].first == InFolder || Ix == nullptr ? Id(Ix, R).Name : Ix->Shown(Id(Ix, R));
        }
        // what the index keeps of its weight (a film's size and place), none for a CDN zone's asset or a file
        DiskGame::Weight WeightOf(const DiskGame::ZoneIndex* Ix, uint32_t R) const
        {
            const auto [Z, I] = Rows[R];
            if (Z == OnCdn || Z == InFolder) return {};
            const auto& W = Ix->Weights(Z);
            return I < W.size() ? W[I] : DiskGame::Weight();
        }
        const std::string& Zone(const DiskGame::ZoneIndex* Ix, uint32_t R) const
        {
            static const std::string None;
            const auto [Z, I] = Rows[R];
            return Z == OnCdn ? Cdn[I].Zone : Z == InFolder ? None : Ix->Zones()[Z];
        }
    };
    std::shared_ptr<const DiskGame::ZoneIndex> DiskIndex;
    std::shared_ptr<const AssetRows> DiskAssets;
    std::string DiskIndexDate;                   // the kept index's file date, "Oct 26"
    char AssetQueryBuf[128]{};
    std::set<DiskGame::Kind> AssetKindsOff;      // kind chips switched off
    bool AssetPickedOnly = false;
    bool AssetNotedOnly = false;                 // only the assets with a note (Notes.h)
    std::vector<uint32_t> AssetHits;             // indices into DiskAssets->Rows
    std::map<DiskGame::Kind, size_t> AssetHitKinds;
    size_t AssetHitsTotal = 0;                   // before the cap
    std::vector<uint32_t> AssetMatches;          // every hit, past the cap too (the header's box)
    size_t AssetMatchesPicked = 0;               // how many of them are picked, as of
    uint64_t AssetMatchesPickedAt = ~0ull;       // this AssetPicks.Version
    size_t AssetHitZones = 0;                    // the zones the hits are in
    std::string AssetSearchedFor;                // the query and chips AssetHits answer
    std::shared_ptr<const AssetRows> AssetSearchedIn;   // held: other rows cannot come at its address
    // what the asset tab exports: a flag per row of the rows they were made in (300k picked at once
    // is a pass over bytes, not 300k set inserts), the kinds counted as they change
    struct RowPicks
    {
        std::shared_ptr<const AssetRows> Rows;
        std::shared_ptr<const DiskGame::ZoneIndex> Ix;
        std::vector<uint8_t> On;
        size_t Count = 0;
        std::map<DiskGame::Kind, size_t> Kinds;
        uint64_t Version = 0;   // bumped on every change
        bool Has(uint32_t R) const { return R < On.size() && On[R] != 0; }
        bool empty() const { return Count == 0; }
        size_t size() const { return Count; }
        const DiskGame::AssetId& Asset(uint32_t R) const { return Rows->Id(Ix.get(), R); }
        void Set(uint32_t R, bool Pick);
        void Clear();
        void Add(const DiskGame::Selection& Assets);
        // onto other rows: the assets of Wanted picked in them; returns those they do not list
        DiskGame::Selection Rebind(std::shared_ptr<const AssetRows> NewRows, std::shared_ptr<const DiskGame::ZoneIndex> NewIx,
                                   const DiskGame::Selection& Wanted);
        DiskGame::Selection Assets() const;
    };
    RowPicks AssetPicks;
    // the first row shown, for the list to stay where it is when other rows come in
    DiskGame::AssetId TopAsset;
    int TopRow = -1;
    float RowHeight = 0.0f;
    int AssetFocus = -1;                         // the row shown in the side pane (index into Rows)
    int PreviewQueued = -1;                      // the row clicked, previewed once no other work runs
    bool ExportByAsset = true;                   // the tab shown: what the bar exports
    int WantTab = -1;                            // a tab to select on the next frame (0 asset, 1 zone)
    // a film file's row previewed: listed in the shell's Library and played from where it is stored
    void ShowFilm(const AssetRows& Rows, uint32_t R);
    std::vector<ShownFilm> FilmsAsked;           // taken by ConsumeFilms
    // ui-record's "film": its row focused and previewed once By asset's rows are in
    std::string FilmWanted;
    void OpenWantedFilm(const AssetRows* Rows, const DiskGame::ZoneIndex* Ix);
    int ZoneGroup = 0;                           // 0 all, 1 maps, 2 shared, 3 languages
    bool ResultOpen = false;                     // a short panel: the last result shown whole
    float BarHeight = 120.0f;                    // the export bar's height, last frame's
    bool OpenOptions = false;
    bool OpenLanguages = false;   // the Languages list dropped down at its next draw (ui-record)
    bool DrewIndicator = false;                  // a spinner or progress bar this frame (ShowedProgress)                    // "Formats & options" opened on the next frame (ui-record)
    std::string AssetPicksFor;                   // the zone list (DiskZonesFor) AssetFocus is a row of
    // The session (SessionStore.h). Picks are put by per game and picked again in whatever rows
    // list them, so another game, folder or setting loses none.
    const bool KeepSession;
    Session::View ViewKept;                      // as saved last
    std::map<std::string, Session::Picks> PicksKept;   // per game, as saved last
    std::string PicksGame;                       // the game AssetPicks are of
    DiskGame::Selection PicksUnlisted;           // its picks the rows do not list (not indexed, or gone from it)
    uint64_t PicksKeptAt = ~0ull;                // the AssetPicks.Version saved
    int FocusRestored = -1;                      // a row focused by the restore: a click still previews it
    bool ScrollToFocus = false;                  // the list scrolled to it once
    // AssetPicks moved onto Rows, the current game's picks picked in them and its clicked asset focused
    void ShowPicks(const std::shared_ptr<const AssetRows>& Rows, const std::shared_ptr<const DiskGame::ZoneIndex>& Ix);
    // once a frame: what changed is saved
    void SaveSession();
    // before picks are removed all at once: put by for UndoClear
    void KeepForUndo();
    void UndoClear();
    // what the asset tab's export runs with, snapshotted for the worker: the index's assets, and the
    // film files picked (their index in ExportFilmsOf->Lib.Entries()), written as stored (Library::Save)
    std::shared_ptr<const DiskGame::Selection> ExportOnly;
    std::shared_ptr<const FolderFilms> ExportFilmsOf;
    std::vector<uint32_t> ExportFilms;
    std::set<DiskGame::Kind> ExportKinds;
    // the preview: what to export, and the folder and file name handed to the shell once written
    DiskGame::AssetId PreviewWanted;
    std::string PreviewZone;   // its zone when the index does not hold it (a zone only the game's CDN holds)
    std::string PreviewDir, PreviewName;
    // the previewed model's camos (under Mutex), the one its next preview wears
    PreviewCamos Camos;
    std::string CamoWanted;
    bool CamoListing = false;   // DoPreview only to have the zone read: nothing to show
    // the zones previews read, kept for the next ones (the worker's; dropped by any other job), and
    // the last preview's: where its camos are listed from
    PreviewCache::Zones PreviewZones;
    std::string PreviewPrint, PreviewZonePath;
    std::atomic<bool> PreviewReady{false};
    // the last export's result, for the banners above the bar (under Mutex)
    struct LastRunInfo
    {
        bool Has = false, Cancelled = false;
        std::string Headline, Detail, OutDir, RunLog;
        std::vector<std::string> ZoneErrors;
        size_t Failures = 0, Written = 0;
        bool NoTextures = false;   // models written, their textures turned off
        // by cause (DiskGame::Causes): what did not go, and what the install does not hold (not a failure)
        size_t Absent = 0;
        std::vector<std::pair<size_t, std::string>> Causes, AbsentCauses;
        std::vector<std::string> Warnings;   // written, past what the target's tools take (Totals::Warnings)
        // written into a Black Ops III Mod Tools tree: its root, the files to open there, the steps left
        std::string ModToolsRoot;
        std::vector<std::string> ModToolsFiles, ModToolsNext;
        // maps written: their files by the run's settings, and the outputs not asked for
        // (DiskGame::MapFiles, MapAlsoAvailable)
        std::string MapFiles, MapAlso;
    } LastRun;
    float DiskFraction = 0.0f;                   // the running export's progress, under Mutex
    std::string DiskStep;
    std::string DiskStall;                       // the run watchdog's warning, under Mutex
    double DiskStartedAt = 0;                    // ImGui::GetTime() when the export started
    DiskGame::Eta DiskEta;                       // this run's ETA, fed under Mutex too
    std::string DiskEtaText = "estimating...";
};

// Shows Settings > Export formats from the next frame (the Settings menu's entry)
void OpenFormatsWindow();
