#include "stdafx.h"
#include "ByteView.h"

// Modern Warfare 2019 (IW8) on the disk template: a ZonekitZone with the iw8 profile, served to the
// live Modern Warfare readers (GameModernWarfare4.cpp). The install is a Battle.net CASC storage:
// its fast files are pulled with their .fp update patches (Games/IW8/Container.cpp applies them),
// and the streamed meshes and images are read from its .xpak packages (XPAKCache, opened once as
// CoDAssets' package cache). What is IW8's own: the LOD surfaces the game fills in at load time,
// the script strings (inline for -2 and -1), and the zones the game itself refuses.

#include "Games/Common/MeshDecode.h"
#include "CoDAssets.h"
#include "CoDFileSystem.h"
#include "CoDPackageCache.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "ExportWriters.h"
#include "GameModernWarfare4.h"
#include "MapLive.h"
#include "SABSupport.h"
#include "ScriptExport.h"
#include "Games/Common/BakedPages.h"
#include "Games/IW8/EntityKeys.h"
#include "Games/IW8/VfxLayout.h"
#include "Games/IW/IwLevelNames.h"
#include "Games/IW/IWMaterialBooks.h"
#include "Games/IW/IwSky.h"
#include "Games/IW/IwAnimOwners.h"
#include "Games/IW/IwCamoRecord.h"
#include "Games/IW/IwCamoTable.h"
#include "Games/IW/IwSplines.h"
#include "Games/IW/IwWeaponStats.h"
#include "Games/IW/IWZone.h"
#include "Games/IW/IwVision.h"
#include "Games/IW/IwBesideZones.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "XPAKCache.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <miniz/miniz.h>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace
{
    // XModel (0x2b0, MW4XModel): the LOD count u8 at 0xa, six 0x40 LOD records from 0xe0, each its
    // xmodelsurfs at +0 and the surfaces the game copies from it at +8; XModelSurfs (0x60) keeps
    // them at +8
    IWZone::LodLayout ModelLods()
    {
        IWZone::LodLayout L;
        L.Lods = 0xe0, L.LodSize = 0x40, L.LodCount = 0xa, L.LodSurfs = 8;
        L.LodModelSurfs = 0, L.ModelSurfsSurfs = 8;
        return L;
    }

    // GfxImage (0xe8, MW4GfxImage): the name at 0, the in-zone pixels at 0xe0, their size at 0x1c
    constexpr int64_t ImageNameAt = 0, ImageLoadedSizeAt = 0x1c, ImagePixelsAt = 0xe0;

    // XFileVersions (0x73ec7d0 in the dump): the zone version the game accepts for each value of the
    // header's byte 0x12 (0x36a5de0 refuses any other). The .fp's patched header (at 0xc0) holds the
    // version the patched zone has.
    constexpr uint32_t AcceptedVersions[] = { 0x10c1, 0x10c1, 0xff3, 0xff3, 0xff3, 0xff3, 0x10c1, 0xfcd, 0xfcd,
                                              0xfcd,  0xfcd,  0xfcd, 0xfcd, 0xfcd, 0xfcd, 0xfcd,  0xfcd };
    bool Refused(const std::string& FastFilePath, std::string& Why)
    {
        std::ifstream F(FastFilePath, std::ios::binary);
        uint8_t H[0x20] = {};
        if (!F.read(reinterpret_cast<char*>(H), sizeof(H)) || std::memcmp(H, "IWffa100", 8) != 0) return false;
        uint32_t Version = 0;
        std::memcpy(&Version, H + 0xc, 4);
        const uint8_t Index = H[0x12];
        fs::path Patch(FastFilePath);
        Patch.replace_extension(".fp");
        std::ifstream P(Patch, std::ios::binary);
        uint8_t PH[0xd0] = {};
        if (P && P.read(reinterpret_cast<char*>(PH), sizeof(PH)) && std::memcmp(PH, "IWffd100", 8) == 0 &&
            std::memcmp(PH + 0xc0, "IWffa100", 8) == 0)
            std::memcpy(&Version, PH + 0xc0 + 0xc, 4);
        if (Index < std::size(AcceptedVersions) && Version == AcceptedVersions[Index]) return false;
        Why = std::format("the game refuses this zone: version {:#x}, its kind {} wants {:#x}", Version, Index,
                          Index < std::size(AcceptedVersions) ? AcceptedVersions[Index] : 0u);
        return true;
    }

    // Material (0x78, the material table): the image count u8 at 0x1c, the 0x10-byte slots {u32
    // semantic, image* 8} at 0x48, the atlas rows and columns u8 0x22, 0x23 (vfx_fluid_water_drips_loop:
    // 1 x 16 over a 512 x 128 image), the techset at 0x40. A zone's materials are name-only headers
    // (",name"): the game defines them in the techsets_ zones it loads first, the level's own
    // (techsets_<level>) and the common ones.
    IWMaterialBooks::Layout MaterialLayout()
    {
        IWMaterialBooks::Layout L;
        L.Profile = "iw8";
        L.ImageCount = 0x1c, L.Images = 0x48, L.ImageName = ImageNameAt;
        L.AtlasRows = 0x22, L.AtlasCols = 0x23, L.Techset = 0x40;
        // surface flags u32 0xc, sort key u8 0x19, constants {u32 semantic, float4} 0x50, their count u8 0x1d
        L.Surface = 0xc, L.SortKey = 0x19, L.ConstantCount = 0x1d, L.Constants = 0x50;
        return L;
    }
    // how those zones' materials lay a camo's layers (IwCamoRecord), a book of their own
    IWMaterialBooks::Layout PlaceLayout()
    {
        IWMaterialBooks::Layout L;
        L.Profile = "iw8", L.Note = &IwCamoRecord::PlacesModernWarfare2019, L.NoteKey = "_camo1";
        return L;
    }

    // Whether an install keeps its zones as plain files, read where they are: the Steam one (the
    // root, french\, worldwide\), as against Battle.net's CASC storage (.build.info), whose zones are
    // pulled into the cache folder with their .fp patches
    bool InPlace(const std::string& Install)
    {
        std::error_code Ec;
        return !Install.empty() && fs::is_directory(Install, Ec) && !fs::is_regular_file(fs::path(Install) / ".build.info", Ec);
    }

    // the banks a zone's sounds may be in, its patches' first (their entries replace the zone's)
    std::vector<fs::path> BankFiles(const fs::path& Zone)
    {
        const std::string Stem = Zone.stem().string();
        std::vector<fs::path> Out{ Zone.parent_path() / ("patch_" + Stem + ".sabs") };
        if (const size_t Under = Stem.find('_'); Under != std::string::npos)
            Out.push_back(Zone.parent_path() / (Stem.substr(0, Under) + "_patch_" + Stem.substr(Under + 1) + ".sabs"));
        for (const char* Ext : { ".sabs", ".sabl" }) Out.push_back(fs::path(Zone).replace_extension(Ext));
        return Out;
    }

    // A zone of an in-place install by its file name: in its root, else in one of its folders (the
    // language ones); empty when it has none
    std::string InstallZone(const std::string& Install, const std::string& Name)
    {
        std::error_code Ec;
        if (const fs::path P = fs::path(Install) / Name; fs::is_regular_file(P, Ec)) return P.string();
        for (const auto& E : fs::directory_iterator(Install, fs::directory_options::skip_permission_denied, Ec))
            if (E.is_directory(Ec))
                if (const fs::path P = E.path() / Name; fs::is_regular_file(P, Ec)) return P.string();
        return {};
    }

    // A file name against a pattern of * and ? (casc:<pattern>), case ignored
    bool NameMatches(const std::string& Name, const std::string& Pattern)
    {
        const std::string N = ExportNaming::Lower(Name), P = ExportNaming::Lower(Pattern);
        size_t I = 0, J = 0, Star = std::string::npos, Mark = 0;
        while (I < N.size())
        {
            if (J < P.size() && (P[J] == '?' || P[J] == N[I])) I++, J++;
            else if (J < P.size() && P[J] == '*') Star = J++, Mark = I;
            else if (Star != std::string::npos) J = Star + 1, I = ++Mark;
            else return false;
        }
        while (J < P.size() && P[J] == '*') J++;
        return J == P.size();
    }

    // The techsets_ zones defining what a zone's headers name: the zone's own, then the common and
    // global ones, beside the .ff; when missing there, an in-place install's own (a language
    // folder's zone has none beside it), else pulled there from the install's storage (Packages)
    std::vector<fs::path> BookZones(const std::string& Path, CoDPackageCache* Packages, const std::string& Install)
    {
        fs::path Dir = fs::path(Path).parent_path();
        std::error_code Ec;
        if (!fs::exists(Dir / "techsets_common.ff", Ec) && InPlace(Install))
            Dir = Install;
        else if (!fs::exists(Dir / "techsets_common.ff", Ec) && Packages != nullptr)
        {
            std::string Error;
            TreyarchPackages::ExtractFastFiles(Packages, "techsets_*.ff", Dir.string(), Error, ".fp");
        }
        std::vector<fs::path> Out;
        if (const fs::path Own = Dir / ("techsets_" + fs::path(Path).filename().string()); fs::exists(Own, Ec)) Out.push_back(Own);
        for (const fs::path& P : IWMaterialBooks::ZonesMatching(Dir, "techsets_(common|global)[a-z0-9_]*[.]ff")) Out.push_back(P);
        return Out;
    }

    // ---- the weapon stats' layout (Games/IW/IwWeaponStats.h): offsets read off the code of the
    // dump (iw8_flat.exe, RVAs). The weapon table 0x131aa260 holds the weapon assets (0x290), the
    // table 0x131acb00 their definitions (weapon + 8, 0x1740), both indexed by the weapon index
    // (0x35c3cc0 fills entry 0). The getters walk the weapon's attachments (0x35f1d30: the slot
    // lists at weapon 0x30 + slot * 0x10) before the definition. Several MWIII proof functions
    // were found here by their code (mnemonic shape, MWIII's are the same functions one engine later).
    const IwWeaponStats::Layout& StatsLayout()
    {
        static const IwWeaponStats::Layout L = [] {
            using F = IwWeaponStats::Field;
            constexpr auto Def = F::In::Def, Weapon = F::In::Weapon;
            IwWeaponStats::Layout L;
            // weapon (0x290): name 0, definition 8, display name key 0x18 (a string, WEAPON/AR_MIKE4);
            // 15 slots at 0x30 + slot * 0x10 {u32 count 0, attachment ** 8} (0x35f1d30: list[index - 1])
            L.WeaponName = 0, L.WeaponDef = 8, L.WeaponDisplay = 0x18, L.Slots = 0x30, L.SlotList = 8, L.SlotCountAt = 0, L.SlotCount = 15;
            L.DisplayIsKey = true, L.AssetNameAt = 0;
            L.LocalizeHash = [](const std::string& Key) {
                uint64_t H = 0xCBF29CE484222325ull;
                for (const char C : Key) H = (H ^ (uint8_t)std::tolower((unsigned char)C)) * 0x100000001B3ull;
                return H & 0x7FFFFFFFFFFFFFFFull;
            };
            // class i32 0x208 (0x35f2d00; the builtin 0x375e750 names it from the table 0xa1303e0)
            L.DefClass = 0x208, L.ClassNames = { "rifle", "sniper", "mg", "smg", "spread", "pistol", "grenade", "rocketlauncher",
                                                   "turret", "throwingknife", "non-player", "item", "beam", "ball", "none" };
            // base animation package 0x98 (0x35f3540: its time block at 0x10, a u16 per time)
            L.DefAnimPkg = 0x98;
            L.FireTime = F(0x190, Def), L.BurstCount = F(0x21c, Def), L.FireType = F(0x214, Def), L.ClipSize = F(0x1e8, Weapon),
            L.StartAmmo = F(0x41c, Def), L.MaxAmmo = F(0x430, Def), L.ReloadType = F(0x240, Def), L.ExplosionRadius = F(0x74c, Def),
            L.ExplosionRadiusAlt = F(0x7d4, Def), L.ExplosionAlt = F(0xf01, Def), L.SprintOutScale = F(0x1a0, Def);
            // the damage table: records of 0x28 at 0xe8 (profile 0, the player's), i32 damages 0-0x10,
            // f32 ranges 0x14-0x20. The hit location multipliers: 22 floats behind the pointer 0xf28
            // (0x35e3530 returns it, 0xf30 under u8 0x172f; its callers 0x3726f40 and 0x62d8900 index it
            // by the hit location, x 4)
            L.Damage = F(0xe8, Def), L.Hit = F(0xf28, Def), L.HitIsPointer = true;
            // attachment (0x458): name 0, clip scale 0x2b8 (0: none, the code skips it), ammo override
            // block 0x148 (clip i32 at 8, start 4, max 0), explosion override block 0x208 (i32 0,
            // alternate 0x1c)
            L.AttachmentName = 0, L.AttClipScale = 0x2b8, L.AttClipOverride = 0x148, L.AttExplosion = 0x208, L.AttExplosionAlt = 0x1c;
            L.AttZeroScaleIsNone = true;
            // animation package (0x40): time block 0x10, 0xffff a time it has not (0x35f3540); reload 0x46
            // (0x36027d0; 0x48 under a trait), empty 0x4c (0x3601240; 0x4e)
            L.PkgBlock = 0x10, L.PkgReload = 0x46, L.PkgReloadEmpty = 0x4c, L.PkgFfffIsNone = true;
            L.Title = "Modern Warfare (2019) weapon stats";
            L.Columns =
                "\nA value its zone was not read for stays empty: the guns, their attachments and animation packages are\n"
                "in global_stream_mp, the display names in the language's code_post_gfx (fra_code_post_gfx). Export them\n"
                "into the same --out (a .txt list of zone paths works) and the table is rebuilt from every facts file.\n\n"
                "Columns and units (RVAs of iw8_flat.exe, the dump of ModernWarfare.exe). This game keeps no\n"
                "weapontunables asset: one set per weapon, its fields in the weapon (W, 0x290) and its definition (D,\n"
                "behind weapon 8, 0x1740). Each getter takes an attachment's override first (0x35f1d30 lists them).\n"
                "- class: D i32 0x208 (0x35f2d00), named by the table 0xa1303e0 (builtin 0x375e750): rifle, sniper, mg,\n"
                "  smg, spread, pistol, grenade, rocketlauncher, turret, throwingknife, non-player, item, beam, ball, none.\n"
                "- fire_time_ms: D 0x190 (0x35de310, its builtin 0x375ef00 returns it x 0.001; 0x1a4 under u8 D 0x172d\n"
                "  and a player state, 0x198 for another mode, a wind-up ramp from D 0x1334/0x133c, attachments' 0x31c\n"
                "  override and 0x324 scale not applied). rpm = 60000 / fire_time_ms.\n"
                "- fire_type: D i32 0x214 (0x35f38a0; an attachment's block 0xa8 overrides it); the names of the table\n"
                "  0xa130510: 0 Full Auto, 1 Single Shot, 2 Burst, 3 Double Barrel, 4 Double Barrel (Dual Trigger), 5\n"
                "  Beam. burst_count: D 0x21c (0x35f2c70), which the builtin 0x375e5b0 returns only for fire type 2.\n"
                "- clip_size: W 0x1e8 (0x35d8e60). start_ammo: D 0x41c (0x3605420; 0x420 for some weapon types).\n"
                "  max_ammo: D 0x430 (0x35c3cc0 copies it to the table 0x131af3a0 that 0x35fe050 reads).\n"
                "- reload_ms, reload_empty_ms: the base animation package (D 0x98), u16 0x46 and 0x4c of its time block\n"
                "  (0x10; 0x36027d0, 0x3601240; 0x48 and 0x4e under a trait), before attachments and perks; empty\n"
                "  when 0xffff, a time the package has not (0x35f3540).\n"
                "- reload_type: D i32 0x240 (0x35e8cb0; an attachment's block 0x108 overrides it). Its values are\n"
                "  not named for this game (0 for the 870's round-by-round reload too): per-round times not given.\n"
                "- damage_max .. damage_min at range_*: D 0xe8, the player's record (0x28: i32 damages 0-0x10, f32\n"
                "  ranges 0x14-0x20, profile 0; other profiles follow); 0x35e4f70 returns the i32 0 (min) and 0x10\n"
                "  (max) (the min and max damage builtins' common function), 0x35ea6d0 the four ranges (inches / 39.37,\n"
                "  a range of 0 unused); a record whose f32 0x24 is set uses two ranges (0x35e3160), not read here.\n"
                "  The alternate record D 0x168 (u8 D 0x172c) and attachments' records (block 0x150) not applied.\n"
                "- explosion_radius_m: 0x35cf210: D 0x74c, or 0x7d4 when u8 D 0xf01 is set; an attachment's block\n"
                "  0x208 overrides it. Inches / 39.37. Empty when 0.\n"
                "- hit_*: 22 f32 behind the pointer D 0xf28 (0x35e3530 returns it; D 0xf30 under u8 D 0x172f and a\n"
                "  player state, an attachment's 0x2a8 first: not applied), indexed by the hit location (0x3726f40,\n"
                "  0x62d8900: table + location x 4), in the order of the table 0x9beee80. Most weapons share another's\n"
                "  table by a back reference (878 of global_stream_mp's 998 definitions).\n"
                "- Not given for this game (empty): ADS times, muzzle velocity, first raise, raise, drop and reload\n"
                "  add times, the sprint-out times\n"
                "  (0x3604c40 takes u16 0x1ec, or 0x1f8 under a flag it decrypts at run time, then a value of another\n"
                "  table when it has one; 0x1ec is 0 for the MP5 and the M19: not the whole story), movement scales\n"
                "  and speeds, the tunables sets and tags.\n";
            L.AttachmentNotes =
                "\nweapon_attachments.csv: each weapon with one attachment (every slot's list, weapon 0x30 + slot *\n"
                "0x10 {u32 count, list at 8}, as 0x35f1d30 reads them). weapon_loadouts.csv: the lines of loadouts.txt\n"
                "in this folder, each loadout. How the attachments combine (the code):\n"
                "- clip_size: the i32 at 8 of an attachment's block 0x148 when >= 0, else (int)(clip x (1 + sum(attachment\n"
                "  0x2b8 - 1))) (0x35d8e60; a scale of 0 is skipped).\n"
                "- The animation package overrides (D 0x1470), the attachments' ADS and modifier blocks are not read\n"
                "  for this game.\n";
            return L;
        }();
        return L;
    }

    class IW8Zone final : public IWZone
    {
    public:
        IW8Zone(const std::string& Path, std::string CacheDir, std::shared_ptr<CoDPackageCache> Packages, const std::string& Install)
            : IWZone(Path), CamoPlaces(PlaceLayout(), CacheDir, [Path, Packages, Install] { return BookZones(Path, Packages.get(), Install); }),
              Books(MaterialLayout(), std::move(CacheDir), [Path, Packages, Install] { return BookZones(Path, Packages.get(), Install); })
        {
            using namespace DiskGame;
            CamoPackages = Packages;
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            Exports(Kind::Map, [this](const Context& C, Totals& T) { ExportMap(C, T); });
            ExportsScriptFiles(Scripts::GscToolBin("iw8"));
            // rawfiles and Lua files as the earlier titles keep them; the string table its own way:
            // stringtable (0x30) {name, u32 columns 8, rows 0xc, i32 values 0x10, a u16 value index
            // per cell 0x18, the values' u32 hashes 0x20, the values' strings 0x28}
            ExportsIwRawfiles();
            Exports(Kind::Data, [this](const Context& C, Totals& T) {
                ExportStringTables(C, T, "stringtable", [this](int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) {
                    return PooledCells(Pos, Columns, Rows, Cells);
                });
            });
            // the weapon assets as struct dumps: each named by the string at its 0 (no name hash, IdAt
            // -1); weapon (0x290) its definition behind 8 (0x1740), attachment 0x458, animpkg 0x40,
            // suit 0x720; the fields the weapon stats prove named (StatsLayout)
            {
                const auto& L = StatsLayout();
                ExportsStructDumps(Kind::Weapons, { { "weapon", 0, IwWeaponStats::DumpFields(L, "weapon"), -1 },
                                                    { "attachment", 0, IwWeaponStats::DumpFields(L, "attachment"), -1 },
                                                    { "animpkg", 0, IwWeaponStats::DumpFields(L, "animpkg"), -1 },
                                                    { "suit", 0, {}, -1 },
                                                    { "weapontrigger", 0, {}, -1 } });
            }
            // the weapon stats table: this zone's facts, then the table rebuilt from every zone's
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) {
                IwWeaponStats::ZoneView V;
                V.Image = &Image();
                V.Walk = &Walk();
                V.Off = [this](uint64_t A) { return Off(A); };
                V.Text = [this](int64_t Field) { return TextAt(Field); };
                V.LocalizeText = [this](int64_t Pos) {
                    std::string Key, Text;
                    LocalizeEntry(Pos, Key, Text);
                    return Text;
                };
                IwWeaponStats::Export(StatsLayout(), V, fs::path(FastFilePath()).stem().string(), C, T);
            });
            // vfx (ParticleSystemDef) as the vfx core's JSON (Games/IW/Vfx.h); a material's images
            // and atlas from the techsets_ zones' books, the zone's materials being name-only headers
            ExportsFx("vfx", [this](const Context& C, Totals& T) {
                auto Z = EffectView();
                Z.ReadMaterials(C, Treyarch::MaterialReader([](uint64_t A) { return GameModernWarfare4::ReadXMaterial(A); },
                                                            [this](uint64_t A) { return Off(A); }),
                                false);
                Vfx::Counts N;
                ExportEffects(C, T, "vfx", [&](int64_t Pos, const std::string& Name, std::string& J) {
                    if (!Vfx::ReadSystem(Z, IW8::VfxLayout(), Pos, Name, J, &N)) return false;
                    IWMaterialBooks::AddEffectDetails(J, Books);
                    return true;
                });
                // their materials' images, the others needed from the zones holding them
                if (C.WithImages() && !N.Images.empty()) ExportTextures(N.Images, C, T);
                for (const auto& [K, V] : N.Named()) Counter(K) += V;
            });
            ExportsCamos(Camos());
            // the install index their display names are in, read once for all of them
            if (const auto* Written = ExporterOf(Kind::Camo))
                Exports(Kind::Camo, [this, Read = *Written](const Context& C, Totals& T) {
                    if (Owner != nullptr && !this->Install.empty()) CamoLabels = DiskGame::ZoneIndex::Kept(*Owner, Options, this->Install);
                    Read(C, T);
                    CamoLabels.reset();
                });
            // a model's LODs may be another zone's xmodelsurfs (common_mp's viewhands_base_iw8, its
            // mesh in global_stream_mp): those zones are loaded beside first
            if (const auto* Models = ExporterOf(Kind::Model))
                Exports(Kind::Model, [this, Read = *Models](const Context& C, Totals& T) {
                    LoadMeshesBeside(ModelLods(), [&](int64_t Pos) { return C.Wants(DiskGame::Kind::Model, AssetName(DiskGame::Kind::Model, Pos)); }, Transients.End());
                    Read(C, T);
                });
        }

        // camo (0x128, the camo table): its name at 0, its images a list {u32 semantic 0, image* 8} x
        // 0x10 at 0x10 (count u32 0x18), two vfx at 0x100 and 0x120. An image's GfxImage (0xe8): format
        // u8 0x14, the zone's level u16 0x24 x 0x26, four streamed levels {key 0, width u16 0x24,
        // height 0x26} x 0x28 from 0x38 (the largest one with a key its full size)
        CamoLayout Camos()
        {
            CamoLayout L;
            L.Hashed = false;
            L.ImageList = 0x10, L.ImageListCount = 0x18, L.ImageStride = 0x10, L.ImageSemantic = 0, L.ImageRecordImage = 8;
            L.ImageWidth = 0x24, L.ImageHeight = 0x26, L.ImageFormat = 0x14;
            L.Assets = { { "vfx", 0x100 }, { "vfx2", 0x120 } };
            L.FullSize = [this](int64_t Here) {
                std::pair<uint32_t, uint32_t> Best{ 0, 0 };
                if (Here + 0x38 + 4 * 0x28 > (int64_t)Image().size()) return Best;
                for (int64_t Level = 0; Level < 4; Level++)
                {
                    const int64_t M = Here + 0x38 + Level * 0x28;
                    if (At<uint64_t>(Image(), M) != 0) Best = { At<uint16_t>(Image(), M + 0x24), At<uint16_t>(Image(), M + 0x26) };
                }
                return Best;
            };
            // which game it is of (Warzone's global_mp holds Modern Warfare 2019's camos, Vanguard's
            // s4_ and Cold War's t9 ones), what code_post_gfx's camo table says of it (IwCamoTable)
            // (its display name, category's and unlock text as the install index kept them)
            L.Extra = [this](int64_t Camo, nlohmann::ordered_json& J) {
                IwCamoRecord::Describe(Image(), Camo, IwCamoRecord::ModernWarfare2019(), J);
                J["game"] = IwCamoTable::GameOf(J.value("name", std::string()), "Modern Warfare (2019)");
                const auto& Facts = CamoTable();
                IwCamoTable::Describe(Facts, CamoLabels.get(), J);
                if (!CamoTableCounted)
                {
                    CamoTableCounted = true;
                    for (const auto& [K, N] : Facts.Counts) Counter(K) += N;
                }
            };
            return L;
        }
        // a preview's camos, the install's (global_mp's)
        std::unique_ptr<DiskGame::ZoneIndex> CamoLabels;   // while its camos are written
        IwCamoBook::Camos Wearable()
        {
            return { *this, Owner, Options, Install,
                     IwCamoRecord::Wears(IwCamoRecord::ModernWarfare2019(), true, [this](const std::string& Material) {
                         IWMaterialBooks::Extra Own;
                         return CamoPlaces.Details(Material, Own) ? Own.Techset : std::string();
                     }) };
        }
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override { return Wearable().Named(Name); }
        std::vector<CamoChoice> CamosOf(const std::string& Model) override { return Wearable().Of(Model, MaterialsOf(Model)); }
        // code_post_gfx's camo table (IwCamoTable), pulled beside the zone from the packages
        const IwCamoTable::Facts& CamoTable() const
        {
            IwCamoTable::Source S;
            S.Profile = "iw8", S.Install = Install;
            S.Pull = [this](const std::string& N) {
                const fs::path Dir = fs::path(FastFilePath()).parent_path();
                std::error_code Ec;
                if (fs::exists(Dir / N, Ec)) return (Dir / N).string();
                if (InPlace(Install)) return InstallZone(Install, N);
                std::string Error;
                // (an index build's workers pull their zones one at a time)
                std::unique_lock<std::mutex> Pulling;
                if (Options.Indexing) Pulling = std::unique_lock<std::mutex>(DiskGame::IndexPackageLock());
                const auto Got = CamoPackages ? TreyarchPackages::ExtractFastFiles(CamoPackages.get(), N, Dir.string(), Error, ".fp") : std::vector<std::string>{};
                return Got.empty() ? std::string() : Got[0];
            };
            S.Clear = [this](const std::string& Raw) { return Decrypted(Raw); };
            return IwCamoTable::Read(S);
        }
        // its camos' display names, categories' and unlock texts (IwCamoTable), in its language zones
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            std::vector<std::string> Camos;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "camo"))
                    if (std::string N = AssetName(DiskGame::Kind::Camo, I.Pos); !N.empty() && !IsReference(DiskGame::Kind::Camo, N, I.Pos)) Camos.push_back(std::move(N));
            if (!Camos.empty()) IwCamoTable::Asks(CamoTable(), Camos, fs::path(FastFilePath()).stem().string(), Out);
        }


        bool PooledCells(int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) const
        {
            Columns = At<uint32_t>(Image(), Pos + 8), Rows = At<uint32_t>(Image(), Pos + 0xc);
            const int32_t Values = At<int32_t>(Image(), Pos + 0x10);
            const uint64_t All = (uint64_t)Columns * Rows;
            Cells.clear();
            if (All == 0) return true;
            const int64_t Index = Off(PointerAt(Pos + 0x18)), Strings = Off(PointerAt(Pos + 0x28));
            if (All > (1u << 24) || Values <= 0 || Index < 0 || Strings < 0 || (uint64_t)Index + All * 2 > Image().size() ||
                (uint64_t)Strings + (uint64_t)Values * 8 > Image().size())
                return false;
            Cells.reserve((size_t)All);
            for (uint64_t K = 0; K < All; K++)
            {
                const uint16_t V = At<uint16_t>(Image(), Index + (int64_t)K * 2);
                Cells.push_back(V < Values ? TextAt(Strings + (int64_t)V * 8) : std::string());
            }
            return true;
        }

        // its characters' bodies and heads (IwAnimOwners::BodyHeads of its facts document)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return IwAnimOwners::BodyHeads(IwAnimOwners::FromDocuments(Docs));
        }

        // its string tables, and its anim sets, character scripts and weapons for the anim owners
        // (Games/IW/IwAnimOwners.h)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            const IwAnimOwners::Facts F = AnimOwnerFacts();
            if (!F.Empty()) Out.emplace_back(IwAnimOwners::DocumentName, IwAnimOwners::Write(F));
        }
        IwAnimOwners::Facts AnimOwnerFacts() const;

        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;

        // the material headers the techsets_ zones' books filled, and those they did not
        void Measures(DiskGame::Totals& T) const override
        {
            ZonekitZone::Measures(T);
            Books.Measure(T, "materials_from_techsets", "materials_in_no_techsets_zone");
        }

    protected:
        const char* Profile() const override { return "iw8"; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
        // its readers and Fixups work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        // its sounds are its banks' alone (ExportSounds)
        bool BesideZone(DiskGame::Kind K) const override { return K == DiskGame::Kind::Sound; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("IW8"); }
        VirtualGameSession::Handlers Handlers() override { return { SlotString, DiskImage }; }
        // resolve_deref 0x2d961d0: an asset's back reference names the slot holding its pointer
        bool DerefAssetPointers() const override { return true; }
        void Fixups() override
        {
            Served(true);   // opened: the zone the handlers reach
            Slots = InlineScriptStrings(Zone());
            Counter("lods_without_surfaces") += LinkLodSurfaces(ModelLods());
        }
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            DefineImages(Out);
        }
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "_images1+parts1"; }
        // an image's record (MW4GfxImage, 0xe8) and its pixels when the zone holds them are all its
        // export reads: served from the zone's heads, the zone not read
        HeadSpec Heads() const override
        {
            HeadSpec S;
            S.Type = "image";
            S.Size = ImagePixelsAt + 8;
            S.NameAt = ImageNameAt;
            S.Data = { { ImagePixelsAt, [](ByteView R) { return (uint64_t)ExportNaming::At<uint32_t>(R, ImageLoadedSizeAt); }, 256 << 10 } };
            return S;
        }
        // what GameModernWarfare4::LoadXImage writes of an image read from disk: its pixels in the
        // zone, else the largest level the local packages hold
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K != DiskGame::Kind::Image || Pos + (int64_t)sizeof(MW4GfxImage) > (int64_t)Image().size()) return;
            auto I = At<MW4GfxImage>(Image(), Pos);
            if (At<uint64_t>(Image(), Pos + ImagePixelsAt) != 0)
            {
                W = DiskGame::Sizes::ImageWeight(At<uint32_t>(Image(), Pos + ImageLoadedSizeAt), I.LoadedMipWidth, I.LoadedMipHeight);
                return;
            }
            int Best = -1;
            for (int L = 0; L < 4; L++)
                if (I.Mips.Levels[L].HashID != 0 && CoDAssets::GamePackageCache != nullptr && CoDAssets::GamePackageCache->Exists(I.Mips.Levels[L].HashID)) Best = L;
            if (Best >= 0) W = DiskGame::Sizes::ImageWeight(I.Mips.GetImageSize((size_t)Best), I.Mips.Levels[Best].Width, I.Mips.Levels[Best].Height);
        }
        // what other zones' LODs name only (",name") and this one holds (the install index's parts):
        // its xmodelsurfs with surfaces, by the FNV-1a of their lower-case name
        void Parts(std::vector<std::pair<std::string, uint64_t>>& Out) const override
        {
            SurfsParts(ModelLods(), Out);
        }
        void Served(bool On) override
        {
            ImagesServed.reset(), RecordsServed.reset();
            if (On)
            {
                RecordsServed.emplace(GameModernWarfare4::RecordsElsewhere, [this](const std::string& Name, IWMaterialBooks::Extra& Out) { return Books.Details(Name, Out); });
                ImagesServed.emplace(GameModernWarfare4::ImagesElsewhere, [this](const std::string& Name, IWMaterialBooks::ImageList& Out) {
                    return Books.Find(Name, Out);
                });
                MeshZones.Serve();
                Transients.Serve();
            }
        }
        // localize (0x10): the key at 0, the text at 8 encrypted with the string cipher
        // (strings.cipher.txt, DecryptString 0x2642700); a text the table cannot decrypt is left empty
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override
        {
            Key = StringAt(PointerAt(Pos));
            if (!CipherDecrypt(StringAt(PointerAt(Pos + 8)), Text)) Text.clear();
        }

    private:
        // a material's texture: the live reader over the served zone, its streamed levels from the packages
        static std::unique_ptr<XImageDDS> DiskImage(const XImage_t& Image)
        {
            return ServedZone<IW8Zone>() == nullptr ? nullptr : GameModernWarfare4::LoadXImage(Image);
        }

        // the zone's sound banks: <zone>.sabl / <zone>.sabs beside the .ff, pulled from the install's
        // CASC storage (the packages' file system) when they are not there yet. A <zone>.sabs is whole
        // there: the .sabs_1 / .sabs_2 the storage also lists (fra_common_base_mp, mp_br_quarry) are
        // its two spans (the first under the bank's own content key, the second byte for byte its
        // end), not banks of their own.
        // Its patch bank, patch_<zone>.sabs, goes with it: the exe builds both paths from the zone's
        // name (iw8_flat.exe 0x6b63dd0: "%s%s%s" or "%s\%s_%s%s%s", folder, language, "patch_" or "",
        // zone, extension) and the patch bank names the zone in its header; it holds the entries the
        // patch changed (same key, new data) and added (new keys): ExportSoundBanks' Patches.
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            std::vector<std::string> Banks, Patches;
            CoDFileSystem* FS = CoDAssets::GamePackageCache != nullptr ? CoDAssets::GamePackageCache->GetFileSystem() : nullptr;
            const fs::path Zone(FastFilePath());
            const auto Local = [&](const fs::path& Bank, std::vector<std::string>& To) {
                std::error_code Ec;
                if (!fs::exists(Bank, Ec) && FS != nullptr) Pull(*FS, Bank);
                if (fs::exists(Bank, Ec)) To.push_back(Bank.string());
            };
            for (const char* Ext : { ".sabl", ".sabs" })
                Local(fs::path(Zone).replace_extension(Ext), Banks);
            // a language's zone (french\fra_<zone>) has its patch as french\fra_patch_<zone>
            const std::string Stem = Zone.stem().string();
            std::string Patch = "patch_" + Stem;
            const size_t Under = Stem.find('_');
            if (Under != std::string::npos)
            {
                // a zone in a language's folder in the storage; without a storage, the one beside it
                const std::string Language = Stem.substr(0, Under) + "_patch_" + Stem.substr(Under + 1);
                std::error_code Ec;
                if (FS != nullptr ? StorageName(*FS, Stem + ".ff").find_first_of("\\/") != std::string::npos
                                  : fs::exists(Zone.parent_path() / (Language + ".sabs"), Ec))
                    Patch = Language;
            }
            Local(Zone.parent_path() / (Patch + ".sabs"), Patches);
            ExportSoundBanks(Banks, C, T, Patches);
        }

        // its sounds from its banks' tables: beside the zone in a Steam install, else read in the CASC
        // storage where they are, none extracted (ExportSounds pulls them whole: gigabytes)
        bool SoundHeaders(std::vector<std::pair<DiskGame::AssetId, DiskGame::Weight>>& Out, std::vector<int64_t>* = nullptr) const override
        {
            const fs::path Zone(FastFilePath());
            std::unordered_set<std::string> Done;
            for (const fs::path& Bank : BankFiles(Zone))
            {
                std::vector<SABSupport::BankEntry> Entries;
                if (std::error_code Ec; fs::exists(Bank, Ec))
                {
                    std::ifstream In(Bank, std::ios::binary);
                    SABSupport::ListBank([&](uint64_t Offset, void* To, size_t Size) {
                        In.clear();
                        In.seekg((std::streamoff)Offset);
                        In.read((char*)To, (std::streamsize)Size);
                        return (size_t)In.gcount();
                    }, Entries);
                }
                else if (CamoPackages != nullptr && CamoPackages->GetFileSystem() != nullptr)
                {
                    // (the storage, one worker of an index build at a time)
                    const std::lock_guard<std::mutex> G(DiskGame::IndexPackageLock());
                    CoDFileSystem& FS = *CamoPackages->GetFileSystem();
                    const std::string Stored = StoredBank(CamoPackages, Bank.filename().string());
                    const HANDLE H = Stored.empty() ? NULL : FS.OpenFile(Stored, "r");
                    if (H == NULL) continue;
                    SABSupport::ListBank([&](uint64_t Offset, void* To, size_t Size) {
                        FS.Seek(H, Offset, FILE_BEGIN);
                        return FS.Read(H, (uint8_t*)To, 0, Size);   // (its offset is the buffer's)
                    }, Entries);
                    FS.CloseHandle(H);
                }
                for (const auto& E : Entries)
                {
                    DiskGame::SoundHeader H;
                    H.Name = fs::path(SoundBankFile(E.Name, "")).make_preferred().string();
                    if (!Done.insert(H.Name).second) continue;
                    H.Is = DiskGame::SoundHeader::Form::Opus;
                    H.Stored = E.Size, H.Rate = E.Rate, H.Channels = E.Channels, H.Frames = E.Frames;
                    Out.push_back({ { DiskGame::Kind::Sound, H.Name }, DiskGame::Sizes::SoundWeight(H) });
                }
            }
            return true;
        }

        // a bank's name in the storage by its file name ("" when it has none): the storage's banks
        // listed once (each EnumerateFiles goes through all of its names). Under IndexPackageLock
        static std::string StoredBank(const std::shared_ptr<CoDPackageCache>& Packages, const std::string& File)
        {
            static std::weak_ptr<CoDPackageCache> Of;
            static std::unordered_map<std::string, std::string> Banks;
            if (Of.lock() != Packages)
            {
                Of = Packages;
                Banks.clear();
                for (const char* Pattern : { "*.sabs", "*.sabl" })
                    Packages->GetFileSystem()->EnumerateFiles(Pattern, [&](const std::string& N, const size_t) {
                        Banks.emplace(ExportNaming::Lower(fs::path(N).filename().string()), N);
                    });
            }
            const auto It = Banks.find(ExportNaming::Lower(File));
            return It == Banks.end() ? std::string() : It->second;
        }

        // File's name in the storage (its folder with it), "" when it has none
        static std::string StorageName(CoDFileSystem& FS, const std::string& File)
        {
            return InStorage(FS, File).first;
        }
        // The same and its size, once per file while its packages stay open: each EnumerateFiles goes through
        // every name of the storage (0.1 s, for a patch bank most zones do not have)
        static std::pair<std::string, size_t> InStorage(CoDFileSystem& FS, const std::string& File)
        {
            static std::mutex Lock;
            static std::weak_ptr<CoDPackageCache> Of;
            static std::unordered_map<std::string, std::pair<std::string, size_t>> Seen;
            const std::string Want = ExportNaming::Lower(File);
            const auto Packages = CoDAssets::GamePackageCache;
            const bool Keep = Packages != nullptr && Packages->GetFileSystem() == &FS;
            if (Keep)
            {
                const std::lock_guard<std::mutex> G(Lock);
                if (Of.lock() != Packages) Seen.clear(), Of = Packages;
                if (const auto It = Seen.find(Want); It != Seen.end()) return It->second;
            }
            std::pair<std::string, size_t> Out;
            FS.EnumerateFiles("*" + File, [&](const std::string& N, const size_t S) {
                if (ExportNaming::Lower(fs::path(N).filename().string()) == Want) Out = { N, S };
            });
            if (Keep)
            {
                const std::lock_guard<std::mutex> G(Lock);
                if (Of.lock() == Packages) Seen.emplace(Want, Out);
            }
            return Out;
        }

        // Local's file name, from anywhere in the storage (a localized zone's banks are one folder down)
        static void Pull(CoDFileSystem& FS, const fs::path& Local)
        {
            const auto [Name, Size] = InStorage(FS, Local.filename().string());
            if (Name.empty() || Size == 0) return;
            HANDLE H = FS.OpenFile(Name, "r");
            if (H == NULL) return;
            auto Buf = std::make_unique<uint8_t[]>(Size);
            const size_t Got = FS.Read(H, Buf.get(), 0, Size);
            FS.CloseHandle(H);
            if (Got != Size) return;
            const fs::path Temp = fs::path(Local.string() + ".part");
            {
                std::ofstream F(Temp, std::ios::binary | std::ios::trunc);
                F.write(reinterpret_cast<const char*>(Buf.get()), (std::streamsize)Size);
                if (!F) return;
            }
            std::error_code Ec;
            fs::rename(Temp, Local, Ec);
        }

        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            ImageList L;
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "image")) L.Order.push_back(I.Pos);
            L.NameAt = ImageNameAt;
            // what the file is made of: the header past its name (format, sizes, the levels' package
            // keys), the in-zone pixels when there are any, and the extension
            L.KeyOf = [this](int64_t Pos, const std::string& Extension) {
                uint64_t H = 0xcbf29ce484222325ull;
                const auto Mix = [&H](uint8_t V) { H = (H ^ V) * 0x100000001b3ull; };
                const auto& Img = Image();
                for (int64_t K = 8; K < ImagePixelsAt && Pos + K < (int64_t)Img.size(); K++) Mix(Img[(size_t)(Pos + K)]);
                const int64_t Pixels = Off(PointerAt(Pos + ImagePixelsAt));
                const uint32_t Size = At<uint32_t>(Img, Pos + ImageLoadedSizeAt);
                if (Pixels >= 0 && Pixels + (int64_t)Size <= (int64_t)Img.size())
                    for (uint32_t K = 0; K < Size; K++) Mix(Img[(size_t)Pixels + K]);
                for (const char Ch : Extension) Mix((uint8_t)Ch);
                return H ? H : 1;
            };
            L.Decode = [this](int64_t Pos, const std::string& Name) {
                return GameModernWarfare4::LoadXImage(XImage_t(ImageUsageType::Unknown, 0, Live().Addr((uint64_t)Pos), Name));
            };
            L.FailWhy = [this](int64_t Pos) {
                return std::string(Off(PointerAt(Pos + ImagePixelsAt)) >= 0 ? "in zone" : "streamed");
            };
            L.Absent = [this](int64_t Pos) { return std::string(LacksPackages() && Off(PointerAt(Pos + ImagePixelsAt)) < 0 ? StreamedNoInstall : ""); };
            L.OnePerName = true;
            L.NamesChecked = true;
            ExportImageList(C, T, L);
        }

        IWMaterialBooks::Lookup CamoPlaces;   // (before Books, which takes the cache folder's name)
        IWMaterialBooks::Lookup Books;
        std::shared_ptr<CoDPackageCache> CamoPackages;   // where Camos() pulls the camo table's zones from
        bool CamoTableCounted = false;
        IwBeside::Set Transients;   // a level's transient zones, for its world (LoadTransients)

        // A level's transient zones (*_tr.ff beside it; a campaign level keeps most of its world
        // there: hometown's 2 212 world buffers name 8 transient zones, its own 16 buffers), which
        // the game streams in as the player goes. The level holds one fx_map_trzone per transient
        // zone, named as its file (proxywar's are pw_*_tr: no name prefix to go by). Loaded beside,
        // walked and linked (Games/IW/IwBesideZones.h), placed above Above.
        void LoadTransients(uint64_t Above)
        {
            std::string Error;
            const auto* Loaded = ExportWriters::ZoneProfile(Profile(), Error);
            if (Loaded == nullptr) return;
            const fs::path Dir = fs::path(FastFilePath()).parent_path();
            std::error_code Ec;
            std::set<std::string> Names;
            // the level names its transient zones: one fx_map_trzone per zone, named as its file
            // (proxywar's are pw_*_tr)
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, "fx_map_trzone"))
                    if (std::string N = ExportNaming::Lower(StringAt(PointerAt(I.Pos)));
                        N.ends_with("_tr") && N != ExportNaming::Lower(Name()) && fs::exists(Dir / (N + ".ff"), Ec))
                        Names.insert(N);
            Counter("map_transient_zones_listed") += Names.size();
            std::vector<std::string> Paths;
            for (const auto& N : Names) Paths.push_back((Dir / (N + ".ff")).string());
            std::map<std::string, size_t> Counts;
            Transients.Load(Paths, *Loaded, Above, Counts);
            for (const auto& [K, N] : Counts) Counter(K) += N;
            Counter("map_transient_zones_loaded") += Transients.All().size();
        }
        // the readers' lookup into Books while the zone is served (after Books: it ends first)
        std::optional<CoDAssets::Scoped<decltype(GameModernWarfare4::ImagesElsewhere)>> ImagesServed;
        std::optional<CoDAssets::Scoped<decltype(GameModernWarfare4::RecordsElsewhere)>> RecordsServed;
    };

    // ---- the anim owners' facts (Games/IW/IwAnimOwners.h), names as keys (lower case)
    // A character script's first function (main): its string literals in the stack's order, the
    // order of its code (gsc-tool's disassembler reads one per string operand): self setmodel(body),
    // self attach(head, "", 1) (arguments pushed last first: "" then head), self.headmodel = head,
    // self.animtree = tree, self.animationarchetype = archetype, ... The stack: per function u32
    // size, u32 name token (its name follows when 0), then the literals; the first literal that is
    // neither empty nor plain text is the next function's header.
    std::vector<std::string> FirstFunctionLiterals(ByteView GscBin, const std::function<std::string(const std::string&)>& Decrypt)
    {
        std::vector<std::string> Out;
        if (GscBin.size() < 16) return Out;
        const uint32_t Packed = ExportNaming::At<uint32_t>(GscBin, 4), Len = ExportNaming::At<uint32_t>(GscBin, 8);
        if (Len < 8 || Len > (1u << 24) || 16 + (uint64_t)Packed > GscBin.size()) return Out;
        std::vector<uint8_t> Stack(Len);
        mz_ulong Got = Len;
        if (mz_uncompress(Stack.data(), &Got, GscBin.data() + 16, Packed) != MZ_OK || Got != Len) return Out;
        size_t P = 8;
        const auto Next = [&](std::string& S) {
            const auto End = std::find(Stack.begin() + (std::ptrdiff_t)P, Stack.end(), 0);
            if (End == Stack.end()) return false;
            S.assign(Stack.begin() + (std::ptrdiff_t)P, End);
            P = (size_t)(End - Stack.begin()) + 1;
            return true;
        };
        std::string S;
        if (ExportNaming::At<uint32_t>(Stack, 4) == 0 && !Next(S)) return Out;
        while (Out.size() < 32 && Next(S))
        {
            if (!S.empty() && (uint8_t)S[0] >= 0x80) S = Decrypt(S);
            if (!S.empty() && !std::all_of(S.begin(), S.end(), [](char Ch) { return Ch >= 0x20 && Ch < 0x7f; })) break;
            Out.push_back(S);
        }
        return Out;
    }

    // aianimset (0x40): its name at 0, the archetype it animates (script string slot u32 8), its
    // animtree (0xc), its states at 0x10 (u32 count 0x18) of 0x68 {its entries at 0x20 (u32 count
    // 0x10) of 0x40 {anims at 0x10 (u32 count 8) of 0x18 {the anim's slot u32 0, its weight f32 4}}}.
    // A character script (FirstFunctionLiterals): every literal after the first two may be its
    // archetype, the one before it its tree, the ones before those its models; only a set's name
    // makes one of these characters. weapon (0x290): its definition behind 8 (0x1740): the gun's view
    // model 0x10, the view hands 0x90, animation packages 0x98, 0xa0, 0xa8; animpkg (0x40): its name
    // at 0, 652 xanim pointers behind 8 (name-only headers, ",name")
    IwAnimOwners::Facts IW8Zone::AnimOwnerFacts() const
    {
        constexpr int64_t PkgAnims = 652;
        IwAnimOwners::Facts F;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        const auto Inside = [Size](int64_t Pos, uint64_t Count, int64_t Stride) {
            return Pos >= 0 && Count < (1u << 20) && Pos + (int64_t)Count * Stride <= Size;
        };
        const auto Text = [this](uint32_t Slot) {
            return ExportNaming::Lower(Slot > 0 && Slot < Slots.size() ? Decrypted(Slots[Slot]) : std::string());
        };
        const auto Named = [](std::string N) { return ExportNaming::Lower(!N.empty() && N[0] == ',' ? N.substr(1) : N); };
        // by animation package and gun model: the first weapon of the pair
        std::map<std::pair<std::string, std::string>, IwAnimOwners::Direct> Packages;
        const auto WeaponAnims = [&](int64_t Weapon) {
            const int64_t Def = Off(PointerAt(Weapon + 8));
            if (Def < 0 || Def + 0xb0 > Size) return;
            const std::string Gun = Named(ModelAt(PointerAt(Def + 0x10))), Hands = Named(ModelAt(PointerAt(Def + 0x90)));
            if (Gun.empty()) return;
            for (const int64_t At2 : { 0x98, 0xa0, 0xa8 })
            {
                const int64_t Pkg = Off(PointerAt(Def + At2)), List = Pkg < 0 ? -1 : Off(PointerAt(Pkg + 8));
                if (!Inside(List, PkgAnims, 8)) continue;
                const std::string PkgName = Named(StringAt(PointerAt(Pkg)));
                auto [It, New] = Packages.try_emplace({ PkgName, Gun });
                auto& D = It->second;
                if (!New) continue;
                const std::string W = Named(StringAt(PointerAt(Weapon)));
                D.Id = "weapon:" + W, D.Source = "weapon " + W + " (animpkg " + PkgName + ")";
                D.Models.push_back(Gun);
                if (!Hands.empty()) D.Models.push_back(Hands);
                for (int64_t A = 0; A < PkgAnims; A++)
                    if (const int64_t X = Off(PointerAt(List + A * 8)); X >= 0)
                        if (const std::string N = Named(StringAt(PointerAt(X))); !N.empty()) D.Anims.push_back(N);
            }
        };
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0) continue;
            if (OwnerIs(I, "aianimset"))
            {
                IwAnimOwners::Set S{ Text(At<uint32_t>(Img, I.Pos + 8)), std::string(), {} };
                if (!IwAnimOwners::Plain(S.Key)) continue;
                S.Source = "aianimset " + S.Key;
                const int64_t States = Off(PointerAt(I.Pos + 0x10));
                const uint32_t StateCount = At<uint32_t>(Img, I.Pos + 0x18);
                for (uint32_t K = 0; Inside(States, StateCount, 0x68) && K < StateCount; K++)
                {
                    const int64_t State = States + (int64_t)K * 0x68, Entries = Off(PointerAt(State + 0x20));
                    const uint32_t EntryCount = At<uint32_t>(Img, State + 0x10);
                    for (uint32_t E = 0; Inside(Entries, EntryCount, 0x40) && E < EntryCount; E++)
                    {
                        const int64_t Entry = Entries + (int64_t)E * 0x40, Anims = Off(PointerAt(Entry + 0x10));
                        const uint32_t Count = At<uint32_t>(Img, Entry + 8);
                        for (uint32_t A = 0; Inside(Anims, Count, 0x18) && A < Count; A++)
                            if (const std::string N = Text(At<uint32_t>(Img, Anims + (int64_t)A * 0x18)); !N.empty()) S.Anims.push_back(N);
                    }
                }
                if (!S.Anims.empty()) F.Sets.push_back(std::move(S));
            }
            else if (OwnerIs(I, "weapon"))
                WeaponAnims(I.Pos);
            else if (OwnerIs(I, "scriptfile"))
            {
                Scripts::Script Script;
                if (!ReadScriptFile(I.Pos, Script)) continue;
                const auto L = FirstFunctionLiterals(Script.Bytes, [this](const std::string& Raw) { return Decrypted(Raw); });
                const std::string Name = StringAt(PointerAt(I.Pos));
                for (size_t A = 2; A < L.size(); A++)
                {
                    // the tree given again later (self useanimtree(#animtree))
                    if (!IwAnimOwners::Plain(ExportNaming::Lower(L[A])) || !IwAnimOwners::Plain(ExportNaming::Lower(L[A - 1])) ||
                        std::find(L.begin() + (std::ptrdiff_t)A + 1, L.end(), L[A - 1]) == L.end())
                        continue;
                    // the models: a literal after "" an attach's (a head), another setmodel's (the body)
                    IwAnimOwners::Character C{ ExportNaming::Lower(L[A]), ExportNaming::Lower(L[A]), "character script " + Name, {} };
                    std::vector<std::string> Heads;
                    for (size_t M = 0; M + 1 < A; M++)
                    {
                        const std::string Model = ExportNaming::Lower(L[M]);
                        if (!IwAnimOwners::Plain(Model)) continue;
                        auto& To = M > 0 && L[M - 1].empty() ? Heads : C.Models;
                        if (C.Models.empty() || &To == &Heads) To.push_back(Model);
                    }
                    if (C.Models.empty()) continue;
                    for (const auto& H : Heads)
                        if (std::find(C.Models.begin(), C.Models.end(), H) == C.Models.end()) C.Models.push_back(H);
                    F.Characters.push_back(std::move(C));
                }
            }
        }
        for (auto& [Key, D] : Packages)
            if (!D.Anims.empty()) F.Directs.push_back(std::move(D));
        return F;
    }

    // ---- the level (C2M's ModernWarfare4.cs, checked against the gfx_map loader's table)
    // GfxWorld (gfx_map, 0x4610): its base name at 8; GfxWorldDraw inline at 0xc8 (surface count u32
    // 0xc8, buffer count u32 0xcc, 0x28-byte surfaces at 0x100, 88-byte buffer records at 0x148);
    // GfxWorldDpvsStatic inline at 0x190 (model count u32 0x194, 16-byte models at 0x1d0, the
    // XModel at 0; collection count u32 0x198, 16-byte collections at 0x1e0; instance count u32
    // 0x1a0, 24-byte placements at 0x2e0); brush models (count i32 0x3e70, 0x60 each at 0x3e78:
    // first surface u32 84, surface count u32 88).
    constexpr int64_t WorldBaseName = 8, SurfaceCountAt = 0xc8, SurfacesAt = 0x100, BuffersAt = 0x148;
    constexpr int64_t SModelCountAt = 0x194, SModelsAt = 0x1d0, CollectionCountAt = 0x198, CollectionsAt = 0x1e0;
    constexpr int64_t InstanceCountAt = 0x1a0, InstancesAt = 0x2e0;
    constexpr int64_t BrushCountAt = 0x3e70, BrushesAt = 0x3e78, BrushSize = 0x60, BrushFirst = 84, BrushSurfaces = 88;
    // A surface (0x28): its vertex count u16 8, triangle count u16 10, first index u32 12 (into the
    // transient zone's index buffer, its indices counted in its buffer), material 0x10, buffer u32 0x18
    constexpr int64_t SurfaceSize = 0x28, SurfVertices = 8, SurfTris = 10, SurfFirstIndex = 12, SurfMaterial = 0x10, SurfBuffer = 0x18;
    // A buffer record (88): its transient zone i32 0, uv layers i32 4, then byte offsets: the
    // positions (3 floats) in the zone's position data 8, the packed normals (u32) 12, the colours
    // 20 and the uvs (2 floats per layer) 24 in its other data. A colour is 4 bytes, 8 when the
    // buffer has more than four layers (layer k's weight its byte k: mp_shipment's 8 five-layer
    // buffers, 576 vertices: byte 0 always 255, 1-4 vary, 5-7 always 0)
    constexpr int64_t BufferSize = 88, BufLayers = 4, BufPositions = 8, BufNormals = 12, BufColors = 20, BufUvs = 24;
    // GfxWorldTransientZone (gfx_map_trzone, 0x148): position data size u32 0x10, other data size
    // u32 0x14, their pointers 0x18 and 0x20; index count u32 0xa8, the u16 indices at 0xb0
    constexpr int64_t TrPosSize = 0x10, TrAuxSize = 0x14, TrPos = 0x18, TrAux = 0x20, TrIndexCount = 0xa8, TrIndices = 0xb0;
    // The baked light (BakedPages.h; proven on mp_m_king and mp_m_cargo): gfx_map_trzone's lightmap record 0xf0 and
    // its models' light boxes' 0x118; a vertex's lightmap uv (2 floats) in the other data, its offset at 16 of the
    // buffer record; each placement's box, 8 bytes each, in GfxWorldDpvsStatic (0x208)
    constexpr int64_t TrLightmap = 0xf0, TrBoxes = 0x118, BufLightmapUv = 16, InstanceLightsAt = 0x208;

    bool IW8Zone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfx_map");
        const int64_t Tr = Root("gfx_map_trzone");
        if (World < 0) return false;
        const auto& Img = Image();
        const int64_t Size = (int64_t)Img.size();
        FILE* Dbg = Maps::DebugFile();
        Scene.Name = StringAt(PointerAt(World + WorldBaseName));
        if (Scene.Name.empty()) Scene.Name = Name();

        // ---- the world: one transient zone here (a multiplayer map's own), its buffers by number
        const uint32_t SurfaceCount = At<uint32_t>(Img, World + SurfaceCountAt);
        const uint32_t BufferCount = At<uint32_t>(Img, World + SurfaceCountAt + 4);
        const int64_t Surfaces = Off(PointerAt(World + SurfacesAt)), Buffers = Off(PointerAt(World + BuffersAt));
        const int64_t Pos = Tr < 0 ? -1 : Off(PointerAt(Tr + TrPos)), Aux = Tr < 0 ? -1 : Off(PointerAt(Tr + TrAux));
        const int64_t PosSize = Tr < 0 ? 0 : At<uint32_t>(Img, Tr + TrPosSize), AuxSize = Tr < 0 ? 0 : At<uint32_t>(Img, Tr + TrAuxSize);
        const uint32_t IndexCount = Tr < 0 ? 0 : At<uint32_t>(Img, Tr + TrIndexCount);
        const int64_t Indices = Tr < 0 ? -1 : Off(PointerAt(Tr + TrIndices));
        const int32_t BrushCount = At<int32_t>(Img, World + BrushCountAt);
        const int64_t Brushes = Off(PointerAt(World + BrushesAt));
        if (Dbg)
            std::fprintf(Dbg, "[map] %s surfaces %u at %llx buffers %u at %llx positions %llx (%lld) other %llx (%lld) indices %u at %llx brushes %d\n",
                         Scene.Name.c_str(), SurfaceCount, (long long)Surfaces, BufferCount, (long long)Buffers, (long long)Pos,
                         (long long)PosSize, (long long)Aux, (long long)AuxSize, IndexCount, (long long)Indices, BrushCount);
        if (Dbg && Buffers >= 0)
        {
            std::map<int32_t, uint32_t> ByZone;
            for (uint32_t B = 0; B < BufferCount && Buffers + (int64_t)(B + 1) * BufferSize <= Size; B++) ByZone[At<int32_t>(Img, Buffers + (int64_t)B * BufferSize)]++;
            std::fprintf(Dbg, "[map] own transient zone %d '%s'; buffers by transient zone:", Tr < 0 ? -1 : At<int32_t>(Img, Tr + 8),
                         Tr < 0 ? "" : StringAt(PointerAt(Tr)).c_str());
            for (const auto& [Z, N] : ByZone) std::fprintf(Dbg, " %d:%u", Z, N);
            std::fprintf(Dbg, "\n");
        }

        // the transient zones' data by their index (gfx_map_trzone: name 0, index i32 8): this
        // zone's own, and the level's transient zones when its buffers name others (a campaign
        // level: LoadTransients); a buffer whose transient zone is not found reads the own one
        struct TrData
        {
            const uint8_t* Pos = nullptr;
            int64_t PosSize = 0;
            const uint8_t* Aux = nullptr;
            int64_t AuxSize = 0;
            const uint8_t* Idx = nullptr;
            int64_t IndexCount = 0;   // the indices readable
        };
        TrData Own;
        std::vector<BakedPages::Records> LightZones;
        const int32_t OwnIndex = Tr < 0 ? -1 : At<int32_t>(Img, Tr + 8);
        if (Pos >= 0 && Aux >= 0 && Pos <= Size && Aux <= Size)
        {
            Own.Pos = Img.data() + Pos, Own.PosSize = std::min<int64_t>(PosSize, Size - Pos);
            Own.Aux = Img.data() + Aux, Own.AuxSize = std::min<int64_t>(AuxSize, Size - Aux);
        }
        if (Indices >= 0 && Indices <= Size) Own.Idx = Img.data() + Indices, Own.IndexCount = std::min<int64_t>(IndexCount, (Size - Indices) / 2);
        if (Tr >= 0) LightZones.push_back({ (uint32_t)OwnIndex, PointerAt(Tr + TrLightmap), PointerAt(Tr + TrBoxes) });
        std::unordered_map<int32_t, TrData> TrZones;
        bool Elsewhere = false;
        for (uint32_t B = 0; Buffers >= 0 && B < BufferCount && Buffers + (int64_t)(B + 1) * BufferSize <= Size; B++)
            Elsewhere = Elsewhere || At<int32_t>(Img, Buffers + (int64_t)B * BufferSize) != OwnIndex;
        if (Elsewhere)
        {
            if (Transients.Empty())
            {
                LoadTransients(std::max<uint64_t>(Live().Origin() + Img.size(), MeshZones.End()));
                // the placed models whose meshes are the transient zones' (most of a level's props)
                Counter("map_model_lods_transient") += LinkLods(ModelLods(), Transients, LodsElsewhere(ModelLods(), [](int64_t) { return true; }));
                Transients.Serve();
            }
            for (const auto& S : Transients.All())
                for (const auto& I : S->R.Instances)
                {
                    if (I.Owner >= S->R.OwnerNames.size() || S->R.OwnerNames[I.Owner] != "gfx_map_trzone" || (uint64_t)I.Pos + TrIndices + 8 > S->Bytes.size()) continue;
                    const auto Get32 = [&](int64_t At) { return ExportNaming::At<uint32_t>(S->Bytes, I.Pos + At); };
                    const auto Get64 = [&](int64_t At) { return ExportNaming::At<uint64_t>(S->Bytes, I.Pos + At); };
                    TrData D;
                    D.PosSize = Get32(TrPosSize), D.AuxSize = Get32(TrAuxSize), D.IndexCount = Get32(TrIndexCount);
                    D.Pos = Transients.Locate(Get64(TrPos), (uint64_t)std::max<int64_t>(D.PosSize, 1));
                    D.Aux = Transients.Locate(Get64(TrAux), (uint64_t)std::max<int64_t>(D.AuxSize, 1));
                    D.Idx = Transients.Locate(Get64(TrIndices), (uint64_t)std::max<int64_t>(D.IndexCount * 2, 1));
                    const int32_t Index = (int32_t)Get32(8);
                    if (D.Pos != nullptr && D.Aux != nullptr && D.Idx != nullptr && Index != OwnIndex && TrZones.emplace(Index, D).second)
                    {
                        Counter("map_transient_zones_read")++;
                        if ((uint64_t)I.Pos + TrBoxes + 8 <= S->Bytes.size()) LightZones.push_back({ (uint32_t)Index, Get64(TrLightmap), Get64(TrBoxes) });
                    }
                    if (Dbg)
                        std::fprintf(Dbg, "[map] transient zone %d '%s': positions %lld other %lld indices %lld%s\n", Index,
                                     S->Name.c_str(),(long long)D.PosSize, (long long)D.AuxSize, (long long)D.IndexCount,
                                     D.Pos && D.Aux && D.Idx ? "" : " (not located)");
                }
        }
        const auto ZoneOf = [&](int64_t Rec) -> const TrData& {
            if (TrZones.empty()) return Own;
            const auto It = TrZones.find(At<int32_t>(Img, Rec));
            return It == TrZones.end() ? Own : It->second;
        };
        const auto F32 = [](const uint8_t* P) {
            float F;
            std::memcpy(&F, P, 4);
            return F;
        };
        // a vertex: its buffer's number in the high 16 bits, its index in that buffer in the low
        const Maps::WorldBuilder::Fetch Fetch = [&](uint32_t Key, Maps::Vertex& V) {
            const uint32_t B = Key >> 16, I = Key & 0xffff;
            if (B >= BufferCount || Buffers < 0) return false;
            const int64_t Rec = Buffers + (int64_t)B * BufferSize;
            const TrData& Z = ZoneOf(Rec);
            if (Z.Pos == nullptr || Z.Aux == nullptr) return false;
            const int64_t P = At<int32_t>(Img, Rec + BufPositions) + (int64_t)I * 12;
            if (P < 0 || P + 12 > Z.PosSize) return false;
            for (int K = 0; K < 3; K++) V.Pos[K] = F32(Z.Pos + P + K * 4);
            const int64_t N = At<int32_t>(Img, Rec + BufNormals) + (int64_t)I * 4;
            const int32_t Layers = std::max(At<int32_t>(Img, Rec + BufLayers), 1);
            const int64_t Cl = At<int32_t>(Img, Rec + BufColors) + (int64_t)I * (Layers > 4 ? 8 : 4);
            const int64_t Uv = At<int32_t>(Img, Rec + BufUvs) + (int64_t)I * 8 * Layers;
            if (N >= 0 && N + 4 <= Z.AuxSize)
            {
                uint32_t Packed;
                std::memcpy(&Packed, Z.Aux + N, 4);
                const Vector3 Normal = MeshDecode::UnpackPackedQuat(Packed);
                V.Normal[0] = Normal.X, V.Normal[1] = Normal.Y, V.Normal[2] = Normal.Z;
            }
            // (a buffer without colours: 0, its vertices white)
            if (At<int32_t>(Img, Rec + BufColors) > 0 && Cl + 4 <= Z.AuxSize) std::memcpy(V.Color, Z.Aux + Cl, 4);
            if (Uv >= 0 && Uv + 8 <= Z.AuxSize)
                for (int K = 0; K < 2; K++) V.Uv[K] = F32(Z.Aux + Uv + K * 4);
            return true;
        };
        // a blended surface's other UV sets: BufLayers pairs a vertex in a row, the first its Uv
        const Maps::WorldBuilder::FetchUvs MoreUvs = [&](uint32_t Key, float* Out, uint32_t Max) -> uint32_t {
            const uint32_t B = Key >> 16, I = Key & 0xffff;
            if (B >= BufferCount || Buffers < 0) return 0;
            const int64_t Rec = Buffers + (int64_t)B * BufferSize;
            const TrData& Z = ZoneOf(Rec);
            if (Z.Aux == nullptr) return 0;
            const int32_t Layers = std::max(At<int32_t>(Img, Rec + BufLayers), 1);
            const int64_t Uv = At<int32_t>(Img, Rec + BufUvs) + (int64_t)I * 8 * Layers;
            const uint32_t N = std::min((uint32_t)Layers - 1, Max);
            for (uint32_t L = 0; L < N; L++)
                if (Uv >= 0 && Uv + (L + 2) * 8 <= Z.AuxSize) std::memcpy(Out + L * 2, Z.Aux + Uv + (L + 1) * 8, 8);
            return N;
        };
        // the zones' lightmap pages, and a vertex's uv in its zone's
        const BakedPages::Locate LightAt = [this](uint64_t A, uint64_t N) -> const uint8_t* {
            const int64_t P = Off(A);
            if (P >= 0) return (uint64_t)P + N <= Image().size() ? Image().data() + P : nullptr;
            return Transients.Locate(A, N);
        };
        const BakedPages::Counters LightCount = [this](const std::string& N) -> size_t& { return Counter(N); };
        std::map<uint32_t, int> Pages;
        BakedPages::AddLightmaps(Scene, BakedPages::ModernWarfare2019, LightAt, LightZones, Pages, LightCount);
        const Maps::WorldBuilder::FetchLightmapUv LightmapUv = [&](uint32_t Key, float* Out) {
            const uint32_t B = Key >> 16, I = Key & 0xffff;
            if (B >= BufferCount || Buffers < 0) return false;
            const int64_t Rec = Buffers + (int64_t)B * BufferSize;
            const TrData& Z = ZoneOf(Rec);
            const int64_t Uv = At<int32_t>(Img, Rec + BufLightmapUv) + (int64_t)I * 8;
            if (Z.Aux == nullptr || Uv < 0 || Uv + 8 > Z.AuxSize) return false;
            std::memcpy(Out, Z.Aux + Uv, 8);
            return true;
        };
        // a buffer of more than four layers: layers 4 to 7's weights, its colour's second four bytes
        const Maps::WorldBuilder::FetchWeights MoreWeights = [&](uint32_t Key, uint8_t* Out) {
            const uint32_t B = Key >> 16, I = Key & 0xffff;
            if (B >= BufferCount || Buffers < 0) return;
            const int64_t Rec = Buffers + (int64_t)B * BufferSize;
            const TrData& Z = ZoneOf(Rec);
            if (Z.Aux == nullptr) return;
            const int64_t Cl = At<int32_t>(Img, Rec + BufColors) + (int64_t)I * 8 + 4;
            if (At<int32_t>(Img, Rec + BufLayers) > 4 && At<int32_t>(Img, Rec + BufColors) > 0 && Cl + 4 <= Z.AuxSize)
                std::memcpy(Out, Z.Aux + Cl, 4);
        };
        std::unordered_map<uint64_t, std::optional<std::string>> Materials;   // none: never drawn (a surface flag)
        const auto MaterialOf = [&](uint64_t Address) -> const std::optional<std::string>& {
            auto Found = Materials.find(Address);
            if (Found == Materials.end() && Dbg && Off(Address) >= 0)
                std::fprintf(Dbg, "[mat] %llx '%s' images %u table %llx techset %llx\n", (unsigned long long)Address, StringAt(PointerAt(Off(Address))).c_str(),
                             At<uint8_t>(Img, Off(Address) + 0x1c), (unsigned long long)PointerAt(Off(Address) + 0x48), (unsigned long long)PointerAt(Off(Address) + 0x40));
            if (Found == Materials.end())
            {
                std::optional<std::string> Name = std::string();
                if (Off(Address) >= 0)
                {
                    const XMaterial_t M = GameModernWarfare4::ReadXMaterial(Address);
                    if (MaterialDrawn(M)) Name = Maps::AddMaterial(Scene, M);
                    else Name.reset();
                }
                Found = Materials.emplace(Address, std::move(Name)).first;
            }
            return Found->second;
        };
        const auto Range = [&](uint32_t B) {
            const int64_t Brush = Brushes + (int64_t)B * BrushSize;
            const uint32_t First = At<uint32_t>(Img, Brush + BrushFirst);
            return std::make_pair(First, First + At<uint32_t>(Img, Brush + BrushSurfaces));
        };
        const bool Readable = Surfaces >= 0 && Brushes >= 0 && Indices >= 0;
        Maps::BuildWorld(Scene, Readable ? (uint32_t)std::max(BrushCount, 0) : 0, SurfaceCount, Range, Fetch, [&](uint32_t S, Maps::WorldBuilder& Mesh) {
            const int64_t Sf = Surfaces + (int64_t)S * SurfaceSize;
            const uint32_t Buffer = At<uint32_t>(Img, Sf + SurfBuffer);
            const uint16_t Vertices = At<uint16_t>(Img, Sf + SurfVertices), Tris = At<uint16_t>(Img, Sf + SurfTris);
            const uint32_t FirstIndex = At<uint32_t>(Img, Sf + SurfFirstIndex);
            if (Buffer >= BufferCount || Buffer > 0xffff)
            {
                Counter("map_surfaces_unread") += 1;
                return;
            }
            const std::optional<std::string>& Drawn = MaterialOf(PointerAt(Sf + SurfMaterial));
            if (!Drawn)
            {
                Counter("map_surfaces_undrawn") += 1;
                return;
            }
            const std::string& Material = *Drawn;
            const int64_t Rec = Buffers + (int64_t)Buffer * BufferSize;
            const TrData& Z = ZoneOf(Rec);
            const auto Page = Pages.find(&Z == &Own ? (uint32_t)OwnIndex : (uint32_t)At<int32_t>(Img, Rec));
            const int Lightmap = Page == Pages.end() || At<int32_t>(Img, Rec + BufLightmapUv) <= 0 ? -1 : Page->second;
            if (!Pages.empty()) Counter(Lightmap < 0 ? "map_surfaces_without_lightmap" : "map_lightmapped_surfaces") += 1;
            for (uint32_t T = 0; T < Tris; T++)
            {
                const int64_t I = (int64_t)FirstIndex + (int64_t)T * 3;
                if (Z.Idx == nullptr || I + 3 > Z.IndexCount) break;
                uint32_t Key[3];
                bool Inside = true;
                for (int K = 0; K < 3; K++)
                {
                    uint16_t Local;
                    std::memcpy(&Local, Z.Idx + (I + K) * 2, 2);
                    Inside = Inside && Local < Vertices;
                    Key[K] = Buffer << 16 | Local;
                }
                if (!Inside || !Mesh.Triangle(Material, Key[0], Key[1], Key[2], Lightmap)) Counter("map_triangles_unread") += 1;
            }
        }, MoreUvs, Pages.empty() ? Maps::WorldBuilder::FetchLightmapUv() : LightmapUv, MoreWeights);

        // ---- the static models: collections of placements of one model each, a placement its
        // origin (3 i32, 1/4096 units), its rotation (4 u16 over [-1, 1], x y z w) and its scale
        const uint32_t ModelCount = At<uint32_t>(Img, World + SModelCountAt);
        const uint32_t CollectionCount = At<uint32_t>(Img, World + CollectionCountAt);
        const uint32_t InstanceCount = At<uint32_t>(Img, World + InstanceCountAt);
        const int64_t SModels = Off(PointerAt(World + SModelsAt)), Collections = Off(PointerAt(World + CollectionsAt));
        const int64_t Instances = Off(PointerAt(World + InstancesAt));
        const IwSplines::Reader Splines(Img, World + 0x190, IwSplines::ModernWarfare2019(), [this](int64_t Field) { return Off(PointerAt(Field)); });
        for (uint32_t K = 0; SModels >= 0 && Collections >= 0 && Instances >= 0 && K < CollectionCount; K++)
        {
            const int64_t Col = Collections + (int64_t)K * 16;
            const uint32_t FirstInstance = At<uint32_t>(Img, Col), Count = At<uint32_t>(Img, Col + 4);
            const uint16_t Model = At<uint16_t>(Img, Col + 8);
            if (Model >= ModelCount) continue;
            const uint64_t Address = PointerAt(SModels + (int64_t)Model * 16);
            const std::string ModelName = ModelAt(Address);
            if (ModelName.empty()) continue;
            Models.emplace(ModelName, Address);
            for (uint64_t J = FirstInstance; J < (uint64_t)FirstInstance + Count && J < InstanceCount; J++)
            {
                const int64_t P = Instances + (int64_t)J * 24;
                Maps::Instance In = Maps::PackedPlacement(Img, P, false);
                In.Name = "smodel_" + std::to_string(J);
                In.Model = ModelName;
                In.LightIndex = (int64_t)J;
                Splines.Add(Scene, std::move(In), (uint32_t)J);
            }
        }
        BakedPages::AddModelLight(Scene, BakedPages::ModernWarfare2019, LightAt, LightZones, InstanceCount, PointerAt(World + InstancesAt),
                                  PointerAt(World + InstanceLightsAt), false, "Modern Warfare (2019)", LightCount);
        if (Dbg)
            std::fprintf(Dbg, "[map] static models %u collections %u instances %u placed %zu\n", ModelCount, CollectionCount, InstanceCount,
                         Scene.StaticInstances.size());

        // ---- the scriptables (the iw8 tables): map_ents (0x470) holds their instances in a struct
        // inline at 0x200 (0xd8: count u32 +4, 0x48-byte records +0x38: the scriptable 0, origin 8,
        // angles 0x14 (pitch, yaw, roll), C2M's MW4ScriptableInstance); a scriptable (0x70) lists its
        // models at 0x60 (count u32 0x5c, xmodel pointers): the first is placed, as C2M does (the
        // others are its parts and states, a vehicle's wheels and damaged mirrors, which the game
        // attaches to the first one's tags)
        if (const int64_t Ents = Root("map_ents"); Ents >= 0)
        {
            const uint32_t Count = At<uint32_t>(Img, Ents + 0x204);
            const int64_t Records = Off(PointerAt(Ents + 0x238));
            size_t Placed = 0;
            for (uint32_t K = 0; Records >= 0 && K < Count && Records + (int64_t)(K + 1) * 0x48 <= Size; K++)
            {
                const int64_t Rec = Records + (int64_t)K * 0x48, Def = Off(PointerAt(Rec));
                if (Def < 0 || Def + 0x70 > Size)
                {
                    Counter("map_scriptables_without_definition")++;
                    continue;
                }
                float Angles[3];
                Maps::Instance In;
                for (int A = 0; A < 3; A++) In.Origin[A] = At<float>(Img, Rec + 8 + A * 4), Angles[A] = At<float>(Img, Rec + 0x14 + A * 4);
                Maps::AnglesToAxis(Angles, In.Axis);
                const uint32_t ModelsIn = At<uint32_t>(Img, Def + 0x5c);
                const int64_t List = Off(PointerAt(Def + 0x60));
                for (uint32_t M = 0; List >= 0 && M < ModelsIn && M < 1 && List + (int64_t)(M + 1) * 8 <= Size; M++)
                {
                    const uint64_t Address = PointerAt(List + (int64_t)M * 8);
                    const std::string ModelName = ModelAt(Address);
                    if (ModelName.empty())
                    {
                        Counter("map_scriptable_models_unread")++;
                        continue;
                    }
                    Models.emplace(ModelName, Address);
                    In.Name = "scriptable_" + std::to_string(K) + (M ? "_" + std::to_string(M) : std::string());
                    In.Model = ModelName;
                    Scene.DynamicInstances.push_back(In);
                    Placed++;
                }
            }
            Counter("map_scriptables") += Count;
            Counter("map_scriptable_instances") += Placed;
        }

        // ---- ComWorld's lights (com_map: count u32 0x30, 0xa0-byte records at 0x38: the type byte
        // 1, colour 32, direction 44, origin 68, radius 80, cosHalfFovOuter 108, the definition 0x98)
        LightLayout L;
        L.Count = 0x30, L.Array = 0x38, L.Size = 0xa0, L.TypeAt = 1, L.Shadow = 2;
        L.Color = 32, L.Dir = 44, L.Origin = 68, L.Radius = 80, L.CosHalfFov = 108, L.Def = 0x98, L.Intensity = 0x10;
        AddPrimaryLights(Scene, L);
        IwSky::FromMaterial(Scene, 0x9a, 0x84);
        BakedPages::LiveLights(Scene);
        // its vision set, vision/<map>.vision: its metering, its fog
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "rawfile") || StringAt(PointerAt(I.Pos)) != "vision/" + Scene.Name + ".vision") continue;
            std::vector<uint8_t> Bytes;
            if (!RawBytes(I.Pos, { 0xc, 0x10, 8 }, Bytes)) continue;
            Scene.Vision.Name = Scene.Name;
            IwVision::Parse(std::string(Bytes.begin(), Bytes.end()), Scene.Vision);
            break;
        }
        IwVision::Look(Scene, LightCount);
        AddMapEnts(Scene);
        AddVehicleModels(Scene, Models);   // a vehicle kept as a script_model of its model
        // the placed models whose mesh neither this zone nor its transient ones hold: as the model kind's, which
        // may have run on this zone or may run after (what is linked is not looked up again)
        std::set<int64_t> Placed;
        for (const auto& [ModelName, Address] : Models) Placed.insert(Off(Address));
        MeshZonesTried = false;
        LoadMeshesBeside(ModelLods(), [&](int64_t Pos) { return Placed.count(Pos) != 0; }, std::max(Transients.End(), MeshZones.End()));
        MeshZonesTried = false;
        for (const auto& [Number, Key] : IW8Keys::EntityKeys) Scene.EntityKeys[std::to_string(Number)] = Key;
        return true;
    }

    class ModernWarfare2019Game final : public DiskGame::IDiskGame
    {
    public:
        const char* Id() const override { return "mw2019"; }
        const char* Title() const override { return "Call of Duty: Modern Warfare (2019)"; }
        const char* Engine() const override { return "IW8"; }
        const LevelNaming* LevelNames() const override { return IwLevelNames::Presence<>(); }   // PRESENCE/<ZONE>
        std::vector<std::string> Aliases() const override { return { "mw2019-disk-export" }; }
        // the campaign, co-op and the free part's multiplayer and Warzone zones read exactly (their
        // block-5 layout checked against recordings); a few full-game multiplayer zones never recorded
        // still place some reads wrong (58 index names not text)
        const char* PartlyTested() const override { return "Tested on the campaign, co-op and part of multiplayer: a few multiplayer and Warzone zones (mp_wz_island, mp_broadcast2) may misname some models"; }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override { return std::make_unique<IW8Zone>(std::string(), std::string(), nullptr, std::string()); }
        bool ImagesFromCdn() const override { return true; }
        // the char_heads setting (its zones' CharacterHeads)
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> Own{ DiskGame::CharacterHeads };
            return Own;
        }

        // a .ff, a folder of them, or casc:<pattern> pulled from the install (--install) with the .fp patches
        bool Zones(const std::string& Input, const DiskGame::ExportOptions& Options, std::vector<std::string>& Out,
                   std::string& Error) const override
        {
            if (Input.rfind("casc:", 0) != 0) return IDiskGame::Zones(Input, Options, Out, Error);
            if (InPlace(Options.Install))
            {
                // the pattern against the zones' file names, the install's own files
                std::vector<std::string> Names;
                if (!ListZones(Options.Install, Options, Names, Error)) return false;
                for (const auto& N : Names)
                    if (NameMatches(fs::path(N).filename().string(), Input.substr(5))) Out.push_back((fs::path(Options.Install) / N).string());
                if (Out.empty()) Error = "no fast file matches " + Input;
                return !Out.empty();
            }
            const auto P = Packages(Options, Error);
            if (P != nullptr) Out = TreyarchPackages::ExtractFastFiles(P.get(), Input.substr(5), FastFileDir(Options), Error, ".fp");
            if (P != nullptr && Out.empty()) Error = "no fast file matches " + Input + " " + Error;
            return !Out.empty();
        }

        bool ListZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            // Steam's: its files, as any folder install's (the root, french\, worldwide\)
            if (InPlace(Install)) return IDiskGame::ListZones(Install, Options, Names, Error);
            const auto P = TreyarchPackages::Open<XPAKCache>(Install);
            if (P != nullptr) Names = TreyarchPackages::ListFastFiles(P.get());
            if (Names.empty()) Error = "no fast file in " + Install;
            return !Names.empty();
        }

        // the index opens the base and localized zones only: the 25 000 transient (_tr) zones would
        // take hours, and a run exports one of them directly
        bool IndexedZones(const std::string& Install, const DiskGame::ExportOptions& Options, std::vector<std::string>& Names,
                          std::string& Error) const override
        {
            if (!ListZones(Install, Options, Names, Error)) return false;
            std::erase_if(Names, [](const std::string& N) { return N.size() > 6 && N.compare(N.size() - 6, 6, "_tr.ff") == 0; });
            return !Names.empty();
        }

        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const DiskGame::ExportOptions& Options,
                          std::vector<std::string>& Out, std::string& Error) const override
        {
            if (InPlace(Install)) return IDiskGame::ResolveZones(Install, Names, Options, Out, Error);
            return TreyarchPackages::ExtractZones(TreyarchPackages::Open<XPAKCache>(Install).get(), Install, Names, FastFileDir(Options), Out, Error, ".fp");
        }

        // its zones open on the index's workers: their decompression and walk share nothing, its
        // handlers and fixups run under the session lock, ResolveZones is serialized
        bool IndexInParallel() const override { return true; }
        // its sounds listed from the zones' banks (SoundHeaders), beside the index
        bool SoundsBesideIndex() const override { return true; }
        // a zone with no bank beside it has no sound: not opened for them (in a CASC storage the banks are
        // not beside: every zone is read)
        bool HeadCounts(const std::string& Path, std::map<DiskGame::Kind, size_t>& Out) const override
        {
            std::error_code Ec;
            if (!InstallFile(Path)) return false;
            const auto Banks = BankFiles(Path);
            Out[DiskGame::Kind::Sound] = std::any_of(Banks.begin(), Banks.end(), [&](const fs::path& B) { return fs::exists(B, Ec); });
            return true;
        }
        // the zones holding camos (global_mp 639 of 653, its ww_, sa_, kr15_, jp_ twins), which an
        // index of before them reads again
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override
        {
            return K != DiskGame::Kind::Camo || ExportNaming::Lower(std::filesystem::path(Zone).stem().string()).ends_with("global_mp");
        }

        bool MayWearCamo(const std::string& Model) const override { return IwCamoBook::WeaponModel(Model); }
        // (its camos kept beside the index behind the GUI, IwCamoBook)
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return IwCamoBook::Kept(*this, Options); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            IwCamoBook::Keep(*this, Options, Step, Cancel);
        }

        // the string cipher's table published for the install's build (DiskGame::EnsureStringCipher),
        // taken on the exe's build alone: b1 is no hash of the text here, as on Cold War (0 of 86
        // texts of fra_ zones the exact table decrypts pass StringCipher::HashChecks); none rebuilt
        // from the zones (never tried on this game's 25 000 CASC zones)
        const DiskGame::CipherSource* CipherStrings() const override
        {
            static const DiskGame::CipherSource Source = [] {
                DiskGame::CipherSource S;
                S.Profile = "iw8";
                S.Exe = "ModernWarfare.exe";
                S.HashChecked = false;
                S.Rebuilds = false;
                S.Reads = [](const std::string& Zone) { return !ExportNaming::Lower(Zone).ends_with("_tr.ff"); };
                S.Strings = [](const std::string&, ByteView Z, bool Language, std::vector<std::string>& Script, std::vector<std::string>& Localized) {
                    Script = IWZone::InlineScriptStrings(Z);
                    if (Language) IWZone::InlineLocalizeTexts(Z, Localized);
                };
                return S;
            }();
            return &Source;
        }

        // the anims' archetypes (aianimset), the character scripts playing them and the weapons'
        // animation packages, every zone of the run's joined; global_stream_mp's (the guns and their
        // packages) for an anim left without an owner: beside the run's zones, else pulled from the install
        std::vector<std::string> AnimOwnerDocuments() const override { return { IwAnimOwners::DocumentName }; }
        void AnimOwners(const DiskGame::ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            if (Zones.empty()) return;
            const auto Shared = [&]() -> std::vector<std::string> {
                const fs::path Beside = fs::path(Zones[0].Zone).parent_path() / "global_stream_mp.ff";
                std::error_code Ec;
                if (fs::exists(Beside, Ec)) return { Beside.string() };
                if (InPlace(Options.Install))
                {
                    const std::string Own = InstallZone(Options.Install, "global_stream_mp.ff");
                    return Own.empty() ? std::vector<std::string>{} : std::vector<std::string>{ Own };
                }
                std::string Error;
                const auto P = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XPAKCache>(Options.Install);
                return P == nullptr ? std::vector<std::string>{} : TreyarchPackages::ExtractFastFiles(P.get(), "global_stream_mp.ff", FastFileDir(Options), Error, ".fp");
            };
            IwAnimOwners::Fill(*this, Options, Zones, Shared, [](const std::string& Anim) { return ExportNaming::Lower(Anim); }, Out);
        }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const DiskGame::ExportOptions& Options,
                                                  std::string& Error) const override
        {
            if (Refused(Path, Error)) return nullptr;
            // the packages the live readers stream mesh and image data from (--install)
            auto Packages = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XPAKCache>(Options.Install);
            if (!Options.Install.empty() && Packages == nullptr)
            {
                Error = "could not open the packages of " + Options.Install;
                return nullptr;
            }
            auto Zone = std::make_unique<IW8Zone>(Path, (fs::path(FastFileDir(Options)) / "iw8_materials").string(), Packages, Options.Install);
            Zone->ServesPackages(std::move(Packages));
            Zone->SetInstall(this, Options, Options.Install);
            if (!Zone->Open(Error)) return nullptr;
            return Zone;
        }

    private:
        // whether a zone file is a folder install's own (its exe beside it, or above its language folder),
        // not one pulled from a CASC storage into the cache
        static bool InstallFile(const std::string& Path)
        {
            std::error_code Ec;
            const fs::path Dir = fs::path(Path).parent_path();
            return fs::exists(Dir / "ModernWarfare.exe", Ec) || fs::exists(Dir.parent_path() / "ModernWarfare.exe", Ec);
        }
        static std::string FastFileDir(const DiskGame::ExportOptions& Options)
        {
            return !Options.Cache.empty() ? Options.Cache : (fs::temp_directory_path() / "greyhound_iw8ff").string();
        }
        static std::shared_ptr<CoDPackageCache> Packages(const DiskGame::ExportOptions& Options, std::string& Error)
        {
            auto P = Options.Install.empty() ? nullptr : TreyarchPackages::Open<XPAKCache>(Options.Install);
            if (P == nullptr) Error = "casc: zones need --install";
            return P;
        }
    };

    const ModernWarfare2019Game Game;
    const DiskGame::Registration Registered(Game);
}
