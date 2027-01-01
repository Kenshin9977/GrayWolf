#include "stdafx.h"

// Black Ops 4 (T8) on the disk template: a ZonekitZone with the bo4 profile, served to BO4's live
// readers (its string table decrypted, images read the disk way). What is BO4's own: zones from
// CASC with their .fd patches, the 1080/4k UI sets, names from the hash index, images through
// Bo4DiskExport (in-zone or CASC-streamed), and sounds from the zone's own .sabl banks.

#include "Bo4Camos.h"
#include "CamoLook.h"
#include "Bo4DiskExport.h"
#include "Bo4EffectNames.h"
#include "Bo4MapLook.h"
#include "DBGameAssets.h"
#include "DiskGame.h"
#include "DiskGameSizes.h"
#include "FileSystems.h"
#include "GameBlackOps4.h"
#include "Games/Treyarch/TreyarchAir.h"
#include "Games/Treyarch/TreyarchAnimOwners.h"
#include "Games/Treyarch/TreyarchCamos.h"
#include "Games/Treyarch/TreyarchEffects.h"
#include "Games/Treyarch/TreyarchHashNames.h"
#include "Games/Treyarch/TreyarchLevelNames.h"
#include "Games/Treyarch/TreyarchMaps.h"
#include "Games/Treyarch/TreyarchProbeLight.h"
#include "Games/Treyarch/TreyarchMeshes.h"
#include "Games/Treyarch/TreyarchPackages.h"
#include "Games/Treyarch/TreyarchScriptBundles.h"
#include "Games/Treyarch/TreyarchWeaponStats.h"
#include "XPAKCache.h"
#include "LiveExport.h"
#include "MapLive.h"
#include "MapSplines.h"
#include "CoDXModelTranslator.h"
#include "WraithX.h"
#include "ZonekitZone.h"
#include "WraithNameIndex.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <unordered_map>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;

namespace
{
    constexpr uint64_t HashMask = 0x0FFFFFFFFFFFFFFFull;   // the 60-bit asset name hash

    std::string KnownName(uint64_t Hash);
    std::string NameOf(uint64_t Hash, bool Full);
    std::string FullName(uint64_t Hash) { return NameOf(Hash, true); }

    // An effect's name: the asset name cache's, else Black Ops III's name of the same hash (its
    // folders kept, as Black Ops III names it: Bo4EffectNames.h), else fx_<hash>. The effects'
    // files and the references to them both, so a reference finds its file.
    std::string EffectName(uint64_t Hash)
    {
        Hash &= HashMask;
        const auto& Names = GameBlackOps4::AssetNameCache.NameDatabase;
        if (Names.find(Hash) != Names.end()) return Bo4DiskExport::LiveName(Hash, "fx");
        if (const char* N = Bo4EffectNames::Find(Hash)) return N;
        return Bo4DiskExport::LiveName(Hash, "fx");
    }

    using DiskGame::ExportOptions;

    // An asset's full name (its folders and extension kept) from the name index, else <prefix>_<hash>
    std::string HashedName(uint64_t Hash, const char* Prefix)
    {
        const auto& Names = GameBlackOps4::AssetNameCache.NameDatabase;
        if (const auto It = Names.find(Hash); It != Names.end()) return It->second;
        return std::format("{}_{:x}", Prefix, (unsigned long long)Hash);
    }

    // The 1080_ and 4k_ zones hold the same UI images at two sizes (Bo4DiskExport::KeepZoneForUiRes).
    const DiskGame::Setting UiRes{ "ui_res", "UI textures", { { "4k", "4K" }, { "1080", "1080p" }, { "all", "both" } },
                                   "4k", { DiskGame::Kind::Image } };

    std::shared_ptr<CoDPackageCache> Packages(const ExportOptions& Options)
    {
        return Options.Install.empty() ? nullptr : TreyarchPackages::Open<XPAKCache>(Options.Install);
    }

    std::string CacheDir(const ExportOptions& Options, const char* Default)
    {
        return !Options.Cache.empty() ? Options.Cache : (fs::temp_directory_path() / Default).string();
    }

    class Bo4Zone final : public ZonekitZone, public Treyarch::ICamoZone
    {
    public:
        Bo4Zone(const std::string& Path, std::shared_ptr<CoDPackageCache> P, std::vector<std::shared_ptr<const Treyarch::MaterialBook>> Common)
            : ZonekitZone(Path), Pkg(P), CommonMaterials(std::move(Common))
        {
            using namespace DiskGame;
            ServesPackages(std::move(P));
            Exports(Kind::Image, [this](const Context& C, Totals& T) { ExportImages(C, T); });
            Exports(Kind::Sound, [this](const Context& C, Totals& T) { ExportSounds(C, T); });
            // without --install, the models whose mesh is in the packages are left out (Unwritable),
            // told once rather than as one runtime_error per model
            Exports(Kind::Model, [this](const Context& C, Totals& T) {
                const size_t Before = Pkg ? 0 : Counter(NeedInstall);
                LoadMeshesElsewhere(C, T, Kind::Model);
                ExportLive(Kind::Model, ModelType(), C, T);
                if (!Pkg) TellNeedInstall(Kind::Model, Counter(NeedInstall) - Before, T);
            });
            Exports(Kind::Map, [this](const Context& C, Totals& T) {
                const size_t Before = Pkg ? 0 : Counter(NeedInstall);
                LoadMeshesElsewhere(C, T, Kind::Map);
                ExportMap(C, T);
                if (!Pkg) TellNeedInstall(Kind::Map, Counter(NeedInstall) - Before, T);
            });
            // scriptparsetree {XHash name, buffer 0x10, i32 len 0x18}: a GSCOBJ of the T8 VM, decompiled by acts
            Exports(Kind::Script, [this](const Context& C, Totals& T) {
                ExportScripts(C, T, Scripts::Acts, { { "scriptparsetree", [this](int64_t Pos, Scripts::Script& S) {
                                  S.Compiled = true;
                                  return BytesAt(PointerAt(Pos + 0x10), At<uint32_t>(Image(), Pos + 0x18), S.Bytes);
                              } } });
            });
            ExportsGdt();
            ExportsAssetRefs();
            // Material: its techset (a hash), images and constants as JSON, its images by the image
            // kind. A header takes them from the common zone's book (ImagesElsewhere), so no
            // material is another zone's and the install index needs not list them.
            ExportsMaterials("material", Treyarch::MaterialKind(Treyarch::MaterialReader([](uint64_t A) { return GameBlackOps4::ReadXMaterial(A); },
                                                                                        [this](uint64_t A) { return Off(A); })),
                             false);
            // fx (0xa0, elements 0x280) as JSON, Black Ops III's shape; with the images, each
            // material's (common zones' through their books) and those images
            ExportsFx("fx", [this](const Context& C, Totals& T) {
                auto Z = EffectView();
                // names: an effect as the effects are named (EffectName); a sound by the asset name
                // cache, else the string hashes (its alias: pfx_spark_med); the others by the cache
                Z.Hashed = [](uint64_t H, const char* Prefix) {
                    if (std::strcmp(Prefix, "fx") == 0) return EffectName(H);
                    if (std::strcmp(Prefix, "sound") == 0)
                        if (std::string N = KnownName(H & HashMask); !N.empty()) return N;
                    return Bo4DiskExport::LiveName(H & HashMask, Prefix);
                };
                std::set<std::string> Images;
                auto Read = Treyarch::MaterialReader([](uint64_t A) { return GameBlackOps4::ReadXMaterial(A); }, [this](uint64_t A) { return Off(A); });
                if (C.WithImages())
                    Z.Material = [&Images, Read](uint64_t A, Treyarch::EffectZone::MaterialInfo& M) {
                        if (!Read(A, M)) return false;
                        for (const auto& I : M.Images) Images.insert(I.Name);
                        return true;
                    };
                ExportEffects(C, T, "fx", [&](int64_t Pos, const std::string& N, std::string& J) {
                    return Treyarch::ReadEffect(Z, Treyarch::EffectLayout::Bo4, Pos, N, J);
                });
                ExportMaterialImages(Images, C, T);
            });
            // the weapon assets as struct dumps: weapon (WeaponDef 0x1550, its name hash at 0), its
            // tunables (0x1218, the name hash at 0x40, acts' bo4_unlinker_weapon_tunables), attachments;
            // their fields named by the gdt weapon layouts
            ExportsStructDumps(Kind::Weapons, { { "weapon" }, { "weapon_tunables", -1, {}, 0x40 }, { "attachment" }, { "attachment_unique" } },
                               nullptr, "weapon");
            // the attachments (Rifling games/bo4.md, BlackOps4_dump.exe): the fire time getter 0x7ff7916d8640
            // takes up to 7 attachments, the slot of each from the weapon id's 6-bit fields (>> 0xa, 0x10,
            // 0x16 ...; slot 0 none), from the WeaponDef's table at 0xa40, and multiplies fireTime by each
            // one's 0x310; the others alike: damage / range scales 0x78 / 0x90 (0x7ff7916d7860), the global
            // range 0x68 (0x7ff7916e0e00), clip 0x358 (0x7ff7916cce00), pellets 0x354 (0x7ff7916cd350); the
            // unique of the same slot (0xa48): hit locations 0x500 (0x7ff7916e16c0), damage 0x508 / 0x520
            // (0x7ff7916e0bc0), clip 0x914
            static const Treyarch::WeaponStats::AttachmentLayout Attachments = [] {
                Treyarch::WeaponStats::AttachmentLayout L;
                L.List = 0xa40, L.Uniques = 0xa48;
                L.RangeScale = 0x68, L.DamageScales = 0x78, L.RangeScales = 0x90, L.FireTimeScale = 0x310, L.ClipScale = 0x358, L.ShotCount = 0x354;
                L.UniqueLocations = 0x500, L.UniqueDamage = 0x508, L.UniqueRanges = 0x520, L.UniqueClip = 0x914;
                L.Notes = "Black Ops 4 (BlackOps4_dump.exe, Rifling games/bo4.md): every scale is a product over the weapon's up\n"
                          "to 7 attachments, so one at a time each row is exact; a set of attachments multiplies their scales.\n"
                          "The fire time getter 0x7ff7916d8640 takes each attachment's slot from the weapon id's 6-bit fields (slot\n"
                          "0 none) in the table at WeaponDef 0xa40 and multiplies by 0x310. Damage / range scales 0x78 / 0x90\n"
                          "(0x7ff7916d7860), global range 0x68 (0x7ff7916e0e00), clip 0x358 and the unique's clip 0x914\n"
                          "(0x7ff7916cce00), pellets 0x354 (0x7ff7916cd350); the unique (WeaponDef 0xa48, same slot): hit\n"
                          "locations 0x500 (0x7ff7916e16c0), damage table 0x508 / 0x520 (GetDamage 0x7ff7916e0bc0).\n"
                          "Zombies scripts add their own (FMJ x 1.1 against bosses, zm_ai_utility.gsc): not here.\n";
                return L;
            }();
            // the shot cycle (Rifling games/bo4.md, Shot cycle, BlackOps4_dump.exe): fire delay, bolt-action
            // rechamber, the pause after a burst, intro shots, charge; each offset's function in Notes
            static const char* const FireTypes[] = { "Full Auto", "Single Shot", "Burst", "Auto Burst", "Stacked Fire", "All Locked", "Minigun",
                                                     "Charge Shot", "Charge Shot Burst", "Charge Shot Auto Burst", "Jetgun", "Melee", "Aim Only",
                                                     "None", "Legacy Single", "AP Single" };
            static const Treyarch::WeaponStats::CycleLayout Cycle = [] {
                Treyarch::WeaponStats::CycleLayout Y;
                Y.Tunables = 0xa58;
                Y.WeaponType = 0x5c0, Y.FireDelay = 0xd08, Y.DelayInCycle = 0x11a4, Y.BoltAction = 0x10db, Y.ShotsBeforeRechamber = 0xe30, Y.NoRechamberEachShot = 0x11e0;
                Y.RechamberTime = 0xdb4, Y.RechamberBoltTime = 0xdb0, Y.BurstDelay = 0xcb0, Y.BurstDelayStep = 0xcb4, Y.BurstDelayMin = 0xcb8;
                Y.IntroLength = 0xd3c, Y.IntroFireTime = 0xd40, Y.ChargeHold = 0xd2c, Y.ChargeLevels = 0x1084, Y.ChargeTime = 0x108c;
                Y.AttRechamberScale = 0x2ec, Y.AttRechamberBoltScale = 0x2f0, Y.AttBurstDelayScale = 0x314, Y.AttBurstDelayStep = 0x318,
                Y.AttBurstDelayMin = 0x31c, Y.AttShotsBeforeRechamber = 0x37c, Y.AttIntroLengthScale = 0x30c, Y.AttIntroFireTimeScale = 0x308;
                Y.AttFireTypeSet = 0x66, Y.AttFireType = 0x44, Y.AttBurstCount = 0x350;
                Y.FireTypes = FireTypes, Y.FireTypeCount = 16;
                Y.Notes = "Black Ops 4 (BlackOps4_dump.exe, tunables = WeaponDef 0xa58): fire_delay_ms 0xd08 (the shot start\n"
                          "0x7ff7916ca430 through 0x7ff7916a5d00 into the weapon delay ps+0xe4c, the weapon frame 0x7ff7916caa30\n"
                          "counting it down beside the weapon time ps+0xe48), fire_delay_in_cycle u8 0x11a4; bolt_action u8\n"
                          "0x10db, shots_before_rechamber 0xe30 (0x7ff7916deba0, attachment 0x37c), no_rechamber_each_shot u8\n"
                          "0x11e0; the rechamber 0x7ff7916bef60 (state 0xa): rechamber_ms 0xdb4 x attachment 0x2ec\n"
                          "(0x7ff7916dd840), rechamber_bolt_ms 0xdb0 x 0x2f0 (0x7ff7916dd7b0); burst_delay_ms 0xcb0 x 0x314\n"
                          "(0x7ff7916d71a0), step 0xcb4 / min 0xcb8 (attachments 0x318 / 0x31c); intro_shots 0xd3c x 0x30c,\n"
                          "intro_fire_time_ms 0xd40 x 0x308 (0x7ff7916d9ee0 / 0x7ff7916d9ef0); charge hold 0xd2c, levels\n"
                          "0x1084, time 0x108c (0x7ff7916b66f8); an attachment's fire type: u8 0x66 set, int 0x44\n"
                          "(0x7ff7916d87d0, the exe's names rdata 0x7ff792325730), its burst count 0x350 (0x7ff7916d7080).\n";
                return Y;
            }();
            Exports(Kind::WeaponStats, [this](const Context& C, Totals& T) { Treyarch::WeaponStats::Export(*this, C, T, "Black Ops 4", &Attachments, &Cycle); });
            Exports(Kind::MapEnts, [this](const Context& C, Totals& T) { Treyarch::ExportMapEnts(C, T, Name(), EntityString()); });
            // material (BO4XMaterial): its image records at 0x38 (0x20 each {image 0, semantic hash u32
            // 8}, BO4XMaterialImage), their u8 count at 0x130; an image {hash 0x20, format u32 0x64, width
            // u16 0x68, height 0x6a} (Bo4DiskExport::DescribeZone); an xmodel's materials: a list of
            // 0x18 per LOD at 0xb8 (u32 LOD count 0xc8, the bo4 table's xmodel_e3)
            {
                MaterialLinkLayout M;
                M.SlotCount = 0x130, M.Slots = -1, M.Images = 0x38;
                M.RecordSize = 0x20, M.RecordSemantic = 8, M.RecordImage = 0;
                M.ImageHash = 0x20, M.ImageWidth = 0x68, M.ImageHeight = 0x6a, M.ImageFormat = 0x64, M.WideFormat = true;
                M.ModelLods = offsetof(BO4XModel, MaterialHandlesPtr), M.ModelLodCount = offsetof(BO4XModel, NumLods), M.ModelLodStride = 0x18;
                ExportsMaterialLinks(M);
            }
            // the weapon camos (weapon_camo: one weapon's camos by index, Bo4Camos.h), one JSON per camo
            // and its images by the image kind (ExportCamos)
            Exports(Kind::Camo, [this](const Context& C, Totals& T) { ExportCamos(C, T); });
            // sound (SndBank 0x130, acts' bo4 sound): aliases at 0x38 (u32 count 0x30) of 0x28 {name hash
            // 0, entries 0x10, i32 count 0x18}, an entry (SndAlias) 0x1c0 holding its file's hash (assetId) at 0x48
            ExportsSoundLinks({ 0x38, 0x30, 0x28, 0, 0x10, 0x18, 0x1c0, 0x48, "sound", true });
            // no mapinfo asset: the map tables hold each map's settings (MapTable 0x30 {name, u32 count,
            // MapTableEntry list: names, loading images, objectives, accolades... acts' bo4 map_table}),
            // and aitype (0xf00, acts' bo4 aitype: weapons, characters, behaviour, its settings bundle)
            // is a flat struct, not a bundle: both as struct dumps
            ExportsStructDumps(Kind::MapInfo, { { "maptable" }, { "maptable_list" } });
            ExportsStructDumps(Kind::AiTypes, { { "aitype" } });
            // scriptbundle (0x40, acts' bo4 unlinker): bundles/<zone>/<settings type>/<name>.json
            Exports(Kind::ScriptBundles, [this](const Context& C, Totals& T) {
                const Treyarch::BundleZone Z{ &Image(), [this](uint64_t A) { return Off(A); },
                                              [this](uint32_t I) {
                                                  const auto& Strings = Bo4DiskExport::ZoneStringTable(Zone());
                                                  return I < Strings.size() ? Strings[I] : std::string();
                                              },
                                              [this](uint64_t H) { return KnownName(H); }, HashMask };
                ExportJsonAssets(Kind::ScriptBundles, C, T, "scriptbundle", [&](int64_t Pos, const std::vector<std::pair<int64_t, int64_t>>& Reads, std::string& Folder, std::string& Json) {
                    return Treyarch::ReadScriptBundle(Z, Treyarch::BundleLayout::Bo4, Pos, Reads, Folder, Json);
                });
            });
            // rawfile and luafile (0x20) {XHash name, i32 len 0x10, buffer 0x18 (len + 1 read)}
            Exports(Kind::Rawfile, [this](const Context& C, Totals& T) {
                const RawfileReader Plain = [this](int64_t Pos, std::string&, std::vector<uint8_t>& Bytes) { return RawBytes(Pos, { 0x10, 0x18 }, Bytes); };
                ExportRawfiles(C, T, { { "rawfile", Plain }, { "luafile", [this](int64_t Pos, std::string& Name, std::vector<uint8_t>& Bytes) {
                                                                if (!RawBytes(Pos, { 0x10, 0x18 }, Bytes)) return false;
                                                                NameLua(Name, Bytes);
                                                                return true;
                                                            } } });
            });
            Exports(Kind::Data, [this](const Context& C, Totals& T) {
                ExportStringTables(C, T, "stringtable", [this](int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) {
                    return TypedCells(Pos, Columns, Rows, Cells);
                });
            });
        }
        // the material headers the common zones' books filled, and those they did not
        void Measures(DiskGame::Totals& T) const override
        {
            ZonekitZone::Measures(T);
            CommonMaterials.Measure(T, Name(), [this](uint64_t H) { return HashName(H); });
        }

        // its characters' bodies and heads, from its anim owners' facts (TreyarchAnimOwners::BodyHeads)
        std::vector<std::pair<std::string, std::vector<std::string>>> CharacterHeads() override
        {
            std::vector<std::pair<std::string, std::string>> Docs;
            Documents(Docs);
            return TreyarchAnimOwners::BodyHeads(Docs);
        }

        // with its anim owners' facts (TreyarchAnimOwners.h): aitype (0xf00: its name a string at 0x10,
        // characters 0xa08, animmappingtables 0xa70), character (bodies and heads at 0x68-0x80),
        // xmodelalias (models from 0x10), animmappingtable {XHash, entries 0x10, count 0x18} of entries
        // 0x20 {alias XHash, xanim XHash[] 0x10, count 0x18}, weapon (view models' list 0xa70, szXAnims
        // 0x8b8, its 128 attachment_uniques 0xa48 with theirs at 0x490)
        void Documents(std::vector<std::pair<std::string, std::string>>& Out) const override
        {
            ZonekitZone::Documents(Out);
            TreyarchAnimOwners::Layout L;
            L.AiText = 0x10, L.Characters = 0xa08, L.AnimMaps = 0xa70;
            L.Body = 0x68, L.BodyAlias = 0x70, L.Head = 0x78, L.HeadAlias = 0x80;
            L.AliasModels = 0x10, L.AliasSlots = 50;
            L.EntrySize = 0x20, L.EntryAnims = 0x10, L.EntryCount = 0x18, L.AnimsHashed = true, L.AnimStride = 16;
            L.GunModel = 0xa70, L.WeaponAnims = { { 0x8b8, 340 } };
            L.Uniques = 0xa48, L.UniqueSlots = 128, L.UniqueAnims = { { 0x490, 340 } };
            TreyarchAnimOwners::ZoneView V;
            V.Image = &Image();
            V.Off = [this](uint64_t A) { return Off(A); };
            V.Assets = [this](const char* Type) {
                std::vector<int64_t> P;
                for (const auto& I : Walk().Instances)
                    if (I.Parent < 0 && OwnerIs(I, Type)) P.push_back(I.Pos);
                return P;
            };
            V.Model = [this](int64_t P) { return AssetName(DiskGame::Kind::Model, P); };
            V.Anim = [this](int64_t P) { return AssetName(DiskGame::Kind::Anim, P); };
            V.AnimHash = [](uint64_t H) { return Bo4DiskExport::LiveName(H, "xanim"); };
            V.Hashed = [](uint64_t H, const char* Prefix) { return Bo4DiskExport::LiveName(H, Prefix); };
            V.Text = [this](uint64_t A) { return StringAt(A); };
            V.HashMask = HashMask;
            V.Key = IndexKey();
            Out.emplace_back(TreyarchAnimOwners::DocumentName, TreyarchAnimOwners::Text(TreyarchAnimOwners::Read(V, L)));
        }

        // with the images that are not name-only headers
        void DefinesAt(std::vector<std::pair<DiskGame::AssetId, int64_t>>& Out) const override
        {
            ZonekitZone::DefinesAt(Out);
            for (const auto& I : Assets.Images)
                if (!Bo4DiskExport::IsReference(I)) Out.push_back({ { DiskGame::Kind::Image, I.Name }, I.Pos });
            // its camos (an index across its weapon_camo, at no one place: the resume index does not
            // list them, a run asking for one reads the zone whole). Those its tables name only: a zone
            // without them (mp_common, zm_*, core_frontend: their own weapons' weapon_camo) would list
            // ~300 camo_index_<k> each, the same camos core_common names
            for (const auto& C : CamoNames())
                if (C.Name.rfind("camo_index_", 0) != 0) Out.push_back({ { DiskGame::Kind::Camo, C.Name }, -1 });
        }
        // its camos' display names (their localized keys, core_common's tables: Bo4Camos): the texts of
        // <lang>_core_bootstrap (en_core_bootstrap: localize_b3d791eb05ec296 "Dark Matter"), the
        // English one after when it differs ("Materia oscura / Dark Matter"): the install index's labels
        void Labels(std::vector<LabelAsk>& Out) const override
        {
            for (const auto& C : CamoNames())
                if (!C.DisplayKey.empty() && C.Name.rfind("camo_index_", 0) != 0)
                {
                    LabelAsk A{ { DiskGame::Kind::Camo, C.Name }, "name", { C.DisplayKey }, { "core_bootstrap" } };
                    A.English = true;
                    Out.push_back(std::move(A));
                }
        }
        // The camos of the install (Treyarch::CamoBook), on the weapons of this zone; what it says of them itself
        std::shared_ptr<const Materials::ICamo> CamoNamed(const std::string& Name) override;
        std::vector<CamoChoice> CamosOf(const std::string& Model) override;
        Treyarch::CamoPart OwnCamos() override;
        Treyarch::CamoPart::Look LookOf(const Treyarch::CamoPart::Material& M, uint32_t Camo) const override;
        std::shared_ptr<const Materials::ICamo> Undressed() override { return std::make_shared<Bo4Camos::Bare>(); }
        // the game and options it was opened with: the install index its camos' names are read from
        void SetIndex(const DiskGame::IDiskGame* G, const DiskGame::ExportOptions& O) { Owner = G, IndexOptions = O; }
        // an image as Bo4DiskExport::BuildDds writes it: its largest streamed mip (its size and
        // DXGI format make it), else its pixels in the zone (an array's first layer)
        void Weigh(DiskGame::Kind K, int64_t Pos, DiskGame::Weight& W) const override
        {
            if (K != DiskGame::Kind::Image) return;
            const auto It = std::find_if(Assets.Images.begin(), Assets.Images.end(), [Pos](const auto& I) { return I.Pos == Pos; });
            if (It == Assets.Images.end()) return;
            const Bo4DiskExport::ImageInfo& I = *It;
            const bool Cube = I.MapType == 4 || I.MapType == 5;
            if (!I.Streamed && I.PayloadPos >= 0)
            {
                const uint32_t Layers = (!Cube && I.MapType != 3 && I.Depth > 1) ? I.Depth : 1;
                W = DiskGame::Sizes::ImageWeight(I.PayloadSize / Layers, I.Width, I.Height, Cube ? 6 : 1);
            }
            else if (I.MipHash != 0 && I.MipSize != 0)
                W = DiskGame::Sizes::ImageWeight(I.MipWidth, I.MipHeight, I.Format, 1, Cube ? 6 : 1);
        }
        // its readers and DescribeZone work from the walk's instances: a partial walk serves them
        bool OpensPartially() const override { return true; }
        // its sounds are its banks' alone, in the packages, by the zone's name (ExportSounds)
        bool BesideZone(DiskGame::Kind K) const override { return K == DiskGame::Kind::Sound; }
        // what a partial open walks decides, not how many assets are asked: a map's dependencies
        // ask core_common for ~1,000-2,300 models and images, which reach 2,300-4,300 of its
        // 108,868 assets, walked in 0.2-0.4 s where the whole zone takes 4.5-6 s (Release). A few
        // assets reaching much cost more a walk: 50 spread over the zone reach 13,000 in 4.3 s,
        // hence a cap on the walks
        PartialLimits Partially() const override { return { SIZE_MAX, 8000 }; }
        // an image (0x88, the profile's image table) as DescribeZone reads it: its record and its own
        // reads (its in-zone pixels, its mips' records), which find its data, not its pointers. Its
        // pixels kept up to 64 KB, an image with more read from its zone: 256 KB would make
        // core_common's heads 59 MB instead of 54, 4k_core_ui's 85 instead of 11
        HeadSpec Heads() const override
        {
            HeadSpec S;
            S.Type = "image";
            S.Size = 0x88;
            S.Reads = true;
            S.ReadsMax = 64 << 10;
            return S;
        }

    private:
        void ExportImages(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            using DiskGame::Kind;
            const auto S = Bo4DiskExport::ExportImages(Zone(), Assets, C.KindDir(Kind::Image),
                [&](const std::string& N) { return C.Wants(Kind::Image, N); }, Pkg.get(),
                [&](size_t Done, size_t Count, const std::string& N) { return C.Advance(Done, Count, N); },
                [&](const std::string& N) { C.Needs(Kind::Image, N); });
            auto& Kt = T.Kinds[DiskGame::Kind::Image];
            Kt.Seen += S.Images - S.References;
            Kt.Written += S.Written;
            Kt.Linked += S.Linked;
            Kt.References += S.References;
            Counter("images_from_packages") += S.FromPackages;
            if (S.Runtime) Counter("images_filled_at_runtime") += S.Runtime;   // nothing on disk to write
            if (S.Missing + S.Failed)
                T.Fail(Name(), DiskGame::Kind::Image, "", std::to_string(S.Missing) + " without pixels, " + std::to_string(S.Failed) + " not written");
            for (const auto& M : S.MissingSamples) T.Fail(Name(), DiskGame::Kind::Image, M, "without pixels");
        }

        // A model one of whose LODs has its mesh outside the zone (its mesh info's status, bit 0
        // set: MeshDecode::StreamedMesh) is read from the install's packages
        static constexpr const char* NeedInstall = "models_need_install";
        bool MeshInPackages(int64_t Pos) const
        {
            const uint32_t Lods = std::min<uint32_t>(At<uint32_t>(Image(), Pos + offsetof(BO4XModel, NumLods)), 8);
            for (uint32_t I = 0; I < Lods; I++)
            {
                // a LOD or mesh info outside the zone is not loaded either
                const int64_t Lod = Off(At<uint64_t>(Image(), Pos + offsetof(BO4XModel, ModelLodPtrs) + 8 * I));
                const int64_t Mesh = Lod < 0 ? -1 : Off(At<uint64_t>(Image(), Lod + offsetof(BO4XModelLod, XModelMeshPtr)));
                if (Mesh < 0 || (At<uint8_t>(Image(), Mesh) & 1) != 0) return true;
            }
            return false;
        }
        const char* Unwritable(DiskGame::Kind K, int64_t Pos) const override
        {
            return K == DiskGame::Kind::Model && Pkg == nullptr && MeshInPackages(Pos) ? NeedInstall : nullptr;
        }
        // xmodelmesh (table f2e35290, 0x58) and the mesh info it points to (f2e35770, 0x200 bytes):
        // its vertex buffer at 0x20 (u32 size 0x28), its blend shapes' pairs at 0x1f0 (u32 count 0x1e0)
        static Treyarch::MeshLayout MeshPlaces()
        {
            Treyarch::MeshLayout L;
            L.ModelLods = offsetof(BO4XModel, ModelLodPtrs), L.ModelLodCount = offsetof(BO4XModel, NumLods);
            L.LodSize = sizeof(BO4XModelLod), L.Surfaces = offsetof(BO4XModelLod, XSurfacePtr), L.SurfaceCount = offsetof(BO4XModelLod, NumSurfs);
            L.SurfaceSize = sizeof(BO4XModelSurface), L.Info = offsetof(BO4XModelLod, XModelMeshPtr);
            L.InfoSize = 0x200, L.Buffer = 0x20, L.BufferSize = 0x28, L.ShapeCount = 0x1e0, L.Shapes = 0x1f0;
            return L;
        }
        // The meshes the models to export name and another zone defines, copied from the common zones
        // and served beside this one, the models' LODs pointed at them (TreyarchMeshes.h). A model left
        // without fails (GameBlackOps4::LoadXModel). The models wanted; all of them for a map, or when
        // bodies are joined with their heads.
        void LoadMeshesElsewhere(const DiskGame::Context& C, DiskGame::Totals& T, DiskGame::Kind K)
        {
            if (Pkg == nullptr || IndexOptions.ZoneAlone) return;
            const bool Every = K == DiskGame::Kind::Map || DiskGame::CharacterHeads.Of(C.Settings) != "off";
            Treyarch::MeshesElsewhere::User U;
            U.Image = Image(), U.Origin = Live().Origin();
            U.Profile = Profile(), U.DerefAssetPointers = DerefAssetPointers();
            for (const auto& I : Walk().Instances)
                if (OwnerIs(I, ModelType()) && (Every || C.Wants(DiskGame::Kind::Model, AssetName(DiskGame::Kind::Model, I.Pos)))) U.Models.push_back(I.Pos);
            U.CommonZones = [this] { return Bo4DiskExport::CommonZoneFiles(FastFilePath(), Pkg.get(), CacheDir(IndexOptions, "greyhound_bo4ff")); };
            U.BookDir = CacheDir(IndexOptions, "greyhound_bo4mat");
            U.StringTable = [](ByteView Zone) { return Bo4DiskExport::ZoneStringTable(Zone); };
            U.Intern = [this](std::string Text) {
                MeshStrings.push_back(std::move(Text));
                return Bo4DiskExport::BesideString | (uint32_t)(MeshStrings.size() - 1);
            };
            U.Poke = [this](uint64_t Field, uint64_t Address) { Live().Poke(Field, Address); };
            U.ServeAgain = [this] { Served(true); };
            U.Fail = [&](const std::string& Zone, const std::string& Why) { T.Fail(Name(), K, "", "the models' meshes in " + Zone + " not read: " + Why); };
            const auto [Asked, Missing] = Meshes.Load(U);
            if (Asked != 0) Counter("model_meshes_elsewhere") += Asked;
            if (Missing != 0) Counter("model_meshes_in_no_common_zone") += Missing;
        }
        void TellNeedInstall(DiskGame::Kind K, size_t Models, DiskGame::Totals& T) const
        {
            if (Models > 0)
                T.Fail(Name(), K, "", std::to_string(Models) + " models not written: their mesh is in the install's packages, add --install <Black Ops 4 folder>");
        }

        // not in the zone: the install's banks named after it (zm_red.all.sabl, zm_red.fr.sabs...)
        void ExportSounds(const DiskGame::Context& C, DiskGame::Totals& T)
        {
            auto& Kt = T.Kinds[DiskGame::Kind::Sound];
            if (Pkg == nullptr)
            {
                T.Fail(Name(), DiskGame::Kind::Sound, "", "sounds need --install");
                return;
            }
            WraithX::InitializeAPI();
            const auto S = Bo4DiskExport::ExportSounds(Pkg.get(), Name(), C.KindDir(DiskGame::Kind::Sound),
                [&](const std::string& N) { return C.Wants(DiskGame::Kind::Sound, N); },
                [&](size_t Done, size_t Count, const std::string& N) { return C.Advance(Done, Count, N); },
                C.OnSoundHeader, C.Only.get());
            if (S.ListBytes) Counter("sound_bank_lists_kb") += S.ListBytes >> 10;
            if (C.OnSoundHeader) T.Counters["sound_headers"] = 1;
            Kt.Seen += S.Images;
            Kt.Written += S.Written;
            Counter("sounds_without_samples") += S.Empty;
            for (const auto& M : S.MissingSamples) T.Fail(Name(), DiskGame::Kind::Sound, M, "");
        }

        // stringtable (0x40) {XHash name, i32 columns 0x10, rows 0x14, the cells at 0x28 of 0x18 bytes
        // {16-byte value, u32, type u8 0x14}}: as acts writes them, 1 a string, 2 a hash (#name), 4
        // an int, 5 a float, 6 a bool, 7 a localized hash (&#name), 8 a raw hash (8#name), 3 and 9
        // unknown (their value as hex), 0 nothing
        bool TypedCells(int64_t Pos, uint32_t& Columns, uint32_t& Rows, std::vector<std::string>& Cells) const
        {
            const int32_t Cols = At<int32_t>(Image(), Pos + 0x10), Count = At<int32_t>(Image(), Pos + 0x14);
            Columns = Rows = 0;
            Cells.clear();
            if (Cols <= 0 || Count <= 0) return Cols >= 0 && Count >= 0;
            const uint64_t All = (uint64_t)Cols * (uint64_t)Count;
            const int64_t At0 = Off(PointerAt(Pos + 0x28));
            if (At0 < 0 || All > (1u << 24) || (uint64_t)At0 + All * 0x18 > Image().size()) return false;
            Columns = (uint32_t)Cols, Rows = (uint32_t)Count;
            const auto Hash = [this](const char* Prefix, uint64_t H) {
                const std::string N = KnownName(H & HashMask);
                return std::string(Prefix) + (N.empty() ? std::format("{:x}", (unsigned long long)(H & HashMask)) : N);
            };
            for (uint64_t K = 0; K < All; K++)
            {
                const int64_t Cell = At0 + (int64_t)K * 0x18;
                const uint64_t V = At<uint64_t>(Image(), Cell);
                switch (At<uint8_t>(Image(), Cell + 0x14))
                {
                case 1: Cells.push_back(TextAt(Cell)); break;
                case 2: Cells.push_back(Hash("#", V)); break;
                case 4: Cells.push_back(std::to_string(At<int32_t>(Image(), Cell))); break;
                case 5: Cells.push_back(std::format("{}", At<float>(Image(), Cell))); break;
                case 6: Cells.push_back(At<uint8_t>(Image(), Cell) ? "TRUE" : "FALSE"); break;
                case 7: Cells.push_back(Hash("&#", V)); break;
                case 8: Cells.push_back(Hash("8#", V)); break;
                case 0: Cells.emplace_back(); break;
                default: Cells.push_back(std::format("u{}?{:x}", At<uint8_t>(Image(), Cell + 0x14), (unsigned long long)V)); break;
                }
            }
            return true;
        }

    protected:
        const char* Profile() const override { return "bo4"; }
        std::string HashName(uint64_t Hash) const override { return KnownName(Hash); }
        uint64_t HashBits() const override { return HashMask; }
        const ICoDGame& LiveGame() const override { return LiveGames::Get("T8"); }
        VirtualGameSession::Handlers Handlers() override { return Bo4DiskExport::LiveHandlers(); }
        // the zone the game loads: the .ff decompressed, with its .fd update patch applied
        bool LoadBytes(ZoneBytes& Zone, std::string& Error) override
        {
            return Bo4DiskExport::LoadZone(FastFilePath(), Zone, Error);
        }
        std::vector<std::string> SourceFiles() const override
        {
            // a .ff's update patch beside it, which LoadZone reads instead
            fs::path Patch(FastFilePath());
            const bool FastFile = ExportNaming::Lower(Patch.extension().string()) == ".ff";
            Patch.replace_extension(".fd");
            std::error_code Ec;
            if (FastFile && fs::exists(Patch, Ec)) return { FastFilePath(), Patch.string() };
            return { FastFilePath() };
        }
        // an asset pointer's back reference goes through resolve_asset (0x2eba2b0), which reads
        // the pointer at the referenced place: another material's image slot, not an image
        bool DerefAssetPointers() const override { return true; }
        bool MaterialDrawn(const XMaterial_t& M) const override { return !M.NoDraw; }
        void Fixups() override
        {
            Bo4DiskExport::DescribeZone(Zone(), Walk(), Assets);
            Served(true);
        }
        void Served(bool On) override
        {
            ElsewhereServed.reset();
            LiveServed.reset();
            if (!On) return;
            LiveServed.emplace(Zone(), Assets);
            // a material header takes its images from the common zone that defines it
            ElsewhereServed.emplace(GameBlackOps4::ImagesElsewhere, [this](uint64_t Hash, Treyarch::MaterialElsewhere& Out) { return CommonMaterials.Find(Hash, Out); });
            Meshes.Serve();
            Bo4DiskExport::ServeBesideStrings(&MeshStrings);
        }
        // the effects named from Black Ops III's names (EffectName): an index of before lists them
        // as fx_<hash>
        std::string IndexKey() const override { return ZonekitZone::IndexKey() + "+fxnames1"; }
        std::string AssetName(DiskGame::Kind K, int64_t Pos) const override
        {
            if (K == DiskGame::Kind::Anim)
                return Bo4DiskExport::LiveName(At<uint64_t>(Zone(), Pos + offsetof(BO4XAnim, NamePtr)) & HashMask, "xanim");
            if (K == DiskGame::Kind::Script) return HashedName(At<uint64_t>(Zone(), Pos) & HashMask, "script");
            if (K == DiskGame::Kind::Fx) return EffectName(At<uint64_t>(Zone(), Pos));
            if (K == DiskGame::Kind::Material) return Bo4DiskExport::LiveName(At<uint64_t>(Zone(), Pos) & HashMask, "xmaterial");
            if (K == DiskGame::Kind::Rawfile || K == DiskGame::Kind::Data)
            {
                // a path, with its extension, by the package index's names and strings
                const uint64_t H = At<uint64_t>(Zone(), Pos) & HashMask;
                const std::string N = FullName(H);
                return !N.empty() ? N : std::format("{}_{:x}", K == DiskGame::Kind::Rawfile ? "rawfile" : "stringtable", (unsigned long long)H);
            }
            return Bo4DiskExport::LiveName(At<uint64_t>(Zone(), Pos) & HashMask, "xmodel");
        }
        // a name-only header (no LOD and no bone; no frame and no bone): another zone defines it
        bool IsReference(DiskGame::Kind K, const std::string&, int64_t Pos) const override
        {
            if (K == DiskGame::Kind::Script) return Off(PointerAt(Pos + 0x10)) < 0 || At<int32_t>(Image(), Pos + 0x18) <= 0;
            // a rawfile or a string table whose data another zone holds (its pointer not in this one)
            if (K == DiskGame::Kind::Rawfile) return At<int32_t>(Image(), Pos + 0x10) > 0 && Off(PointerAt(Pos + 0x18)) < 0;
            if (K == DiskGame::Kind::Data)
                return At<int32_t>(Image(), Pos + 0x10) > 0 && At<int32_t>(Image(), Pos + 0x14) > 0 && Off(PointerAt(Pos + 0x28)) < 0;
            // a material header is completed from the common zones' books (ReadXMaterial)
            if (K == DiskGame::Kind::Material) return false;
            // an effect without elements here (fx 0xa0: counts at 0x24, elements at 0x30)
            if (K == DiskGame::Kind::Fx)
                return At<uint16_t>(Image(), Pos + 0x24) + At<uint16_t>(Image(), Pos + 0x26) + At<uint16_t>(Image(), Pos + 0x28) == 0 ||
                       Off(PointerAt(Pos + 0x30)) < 0;
            if (K == DiskGame::Kind::Anim)
                return At<uint16_t>(Zone(), Pos + offsetof(BO4XAnim, NumFrames)) == 0 &&
                       At<uint64_t>(Zone(), Pos + offsetof(BO4XAnim, BoneIDsPtr)) == 0;
            return At<uint32_t>(Zone(), Pos + 0xc8) == 0 && At<uint8_t>(Zone(), Pos + 0x14b) == 0;
        }
        // LocalizeEntry (0x18): the text pointer at +0, the name hash at +8. The text is the
        // game's encrypted string when its first byte is 10xxxxxx (cipher id, then the length),
        // decrypted as the string table is (Bo4DiskExport::ReadZoneStrings).
        const char* LocalizeType() const override { return "localize_entry"; }
        void LocalizeEntry(int64_t Pos, std::string& Key, std::string& Text) const override
        {
            const uint64_t Addr = At<uint64_t>(Image(), Pos);
            if (Addr < VirtualGameSession::Base || Addr >= VirtualGameSession::Base + Zone().size()) return;
            const auto& Z = Zone();
            size_t End = 0;
            Text = Bo4DiskExport::ZoneString(Z, (size_t)(Addr - VirtualGameSession::Base), End);
            // GRAYWOLF_BO4_LOCALIZE_HASHES=1: every key as the zone stores it (all 64 bits, the top 4
            // not masked), even those the name index knows
            static const bool HashesOnly = [] { char V[4] = {}; return GetEnvironmentVariableA("GRAYWOLF_BO4_LOCALIZE_HASHES", V, sizeof(V)) > 0 && V[0] == '1'; }();
            const uint64_t Stored = At<uint64_t>(Z, Pos + 8);
            Key = HashesOnly ? std::format("localize_{:x}", (unsigned long long)Stored) : Bo4DiskExport::LiveName(Stored & HashMask, "localize");
        }

        bool ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models) override;
        void CompleteMapMaterials(Maps::MapScene& Scene) override
        {
            Treyarch::SkyOfModel(Scene, [](const std::string& Techset) { return Techset.empty() ? nullptr : Materials::ShadingRecipe("bo4", "0x" + Techset); });
            if (const size_t Left = Bo4MapLook::SkyBands(Assets, Scene)) Counter("map_sky_clouds_unread") += Left;
        }
        // Count entities (LinkerSpawnVar, 0x30) at Array as map_ents text, their hashes named where
        // the name dbs can, Model giving one its "model" (Treyarch::EntityText)
        std::string Entities(int64_t Count, uint64_t Array, const std::function<std::string(uint64_t, int32_t)>& Model);
        // the entity_list's entities, then the trigger_list's, as the map_ents text ("" without them)
        std::string EntityString();
        // the camo kind (below, after the map ents): the zone as Bo4Camos reads it (ImageAt: its
        // images by position), its weapon_camo, string tables and camos as they name them (read once)
        void ExportCamos(const DiskGame::Context& C, DiskGame::Totals& T);
        Bo4Camos::ZoneView CamoView(const std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*>& ImageAt) const;
        std::vector<int64_t> WeaponCamos() const;
        std::vector<Bo4Camos::Table> CamoTables() const;
        const std::vector<Bo4Camos::Named>& CamoNames() const;
        mutable std::optional<std::vector<Bo4Camos::Named>> CamosNamed;
        mutable std::mutex CamosLock;
        // the install's camos, whichever zone this is; one of them as the zone's models wear it
        std::shared_ptr<const Treyarch::CamoBook> Camos();
        std::unique_ptr<Bo4Camos::Wear> Worn(std::shared_ptr<const Treyarch::CamoBook> Book, const Treyarch::CamoPart::Camo& Camo, std::string Display);
        std::unordered_map<std::string, uint64_t> ImagesHere;   // the images it defines, where they are served
        const DiskGame::IDiskGame* Owner = nullptr;
        DiskGame::ExportOptions IndexOptions;

    private:
        std::shared_ptr<CoDPackageCache> Pkg;
        Bo4DiskExport::ZoneAssets Assets;
        Treyarch::MaterialsElsewhere CommonMaterials;   // the material headers the common zones' books fill
        Treyarch::MeshesElsewhere Meshes{ MeshPlaces() };   // the meshes other zones define (LoadMeshesElsewhere)
        std::vector<std::string> MeshStrings;   // their blend shapes' names, from their own zones' string tables
        // the readers pointed at this zone while it is served (after what they read: they end first)
        std::optional<Bo4DiskExport::ServedZone> LiveServed;
        std::optional<CoDAssets::Scoped<decltype(GameBlackOps4::ImagesElsewhere)>> ElsewhereServed;
    };

    // GfxWorld (gfxworld, 0x1ab0): the fields C2M's BO4 reader uses, their places from the
    // the zonekit table (GfxWorldDraw at 0xd8, GfxWorldDpvsStatic at 0x1b8, both embedded).
    constexpr int64_t WorldName = 0x10, WorldSurfaceCount = 0x18;
    constexpr int64_t WorldVertexCount = 0xf8, WorldPositions = 0x100, WorldVertexData = 0x128;
    constexpr int64_t WorldIndexCount = 0x150, WorldIndices = 0x158;
    constexpr int64_t WorldModelCount = 0x180, WorldModels = 0x188, BrushModelSize = 80;
    constexpr int64_t WorldSurfaces = 0x3f8;
    constexpr int64_t WorldSModelCount = 0x1bc, WorldSModels = 0x400, WorldSModelPlaces = 0x408, SModelSize = 0x38;
    // its spline models: a model's number among them u16 0x2e (0xffff: none), the two buffers' records
    constexpr int64_t SModelSpline = 0x2e, WorldSplines = 0x460, WorldSplineSegments = 0x468;
    // ComWorld: its primary lights (600 bytes each); clipMap: two dynamic entity lists (0x188 each)
    constexpr int64_t ComLightCount = 0x14, ComLights = 0x18;
    constexpr int64_t ClipDynCount = 0x148, ClipDyns = 0x150, DynSize = 0x188;
    // lighting: its states (0x14c0 each, table f2e1c560) hold four 0x28-byte sky entries from
    // 0x1308 (table f2e1c1d0), an XModel* first.
    constexpr int64_t LightingStateCount = 0x10, LightingStates = 0x18, StateSunYaw = 0x54, StateSky = 0x1308, StateSkyStride = 0x28;
    // a sky entry's image at +0x18 (null for the light state: its sky material samples none, its
    // technique set is the Bruneton scattering shader, earth radius 6360 km at state +0x150)
    constexpr int64_t SkyImage = 0x18;

    // entity_list (0x20): the entity count at 0x10, the entities at 0x18 (Treyarch::EntityText)
    constexpr int64_t EntCount = 0x10, Ents = 0x18;
    // trigger_list (0x50): MapTriggers at 0x10 (Maps::ReadTriggers), its entities' count (u64) at
    // 0x40 and array at 0x48
    constexpr int64_t TriggerModelCount = 0x10, TriggerEntCount = 0x40, TriggerEnts = 0x48;

    // clipMap_t (clipmap 0x2d8), its brushes in the table embedded at 0x260 (f2e143c0). A brush's sides are a run of the table's
    // planes, its pointers back references; materials have flags and no name.
    Maps::ClipLayout ClipLayout()
    {
        Maps::ClipLayout C;
        C.InfoAt = 0x260;
        C.Info.PlaneCount = 0, C.Info.Planes = 8, C.Info.LeafBrushNodeCount = 0x10, C.Info.LeafBrushNodes = 0x18;
        C.Info.BrushCount = 0x50, C.Info.Brushes = 0x58, C.Info.BrushCountBytes = 4, C.Info.MaterialCount = 0x60, C.Info.Materials = 0x68;
        C.MaterialSize = 8, C.MaterialName = -1, C.MaterialSurface = 0, C.MaterialContents = 4;
        C.BrushSize = 0x40, C.BrushSides = 0, C.BrushMins = 0x10, C.BrushContents = 0x1c, C.BrushMaxs = 0x20, C.AxialMaterial = 0x2c;
        C.BrushSideCount = 0x3a, C.BrushSideCountBytes = 2;
        C.SideSize = 0x14, C.SidePlane = 0, C.SidePlaneInline = true, C.SideMaterial = 0x10, C.SideMaterialBytes = 2;
        C.BackRefs = true;
        C.ModelCount = 0xb0, C.Models = 0xb8, C.ModelSize = 88, C.ModelLeafBrushNode = 0x48;
        C.NodeSize = 0x20, C.NodeCount = 4, C.NodeBrushes = 0x10, C.NodeChildren = 0x18, C.NodeWide = true;
        C.VertexCount = 0x70, C.Vertices = 0x78, C.TriangleCount = 0x80, C.Triangles = 0x88, C.TriangleIndexBytes = 4;
        // the triangles' materials: the collision leaves at 0x90/0x98 (0x24 each, a flat list the
        // two trees at 0xa0/0xa8 index): mins 0, maxs 0xc, first triangle u32 0x18, triangle count
        // u8 0x20, material u16 0x22 (the brush table's materials: the loader remaps it with the
        // brushes' at rva 0x287618b, the traces test its contents, the second word, at 0x28766a0
        // and 0x287cb15)
        C.AabbCount = 0x90, C.Aabbs = 0x98, C.AabbSize = 0x24, C.AabbChildCount = -1, C.AabbMinMax = true;
        C.AabbOrigin = 0, C.AabbHalfSize = 0xc, C.AabbFirstTri = 0x18, C.AabbTriCount = 0x20, C.AabbMaterial = 0x22;
        return C;
    }

    std::string KnownName(uint64_t Hash) { return NameOf(Hash, false); }

    // A hash's name: the asset name cache, else the string hashes (script_sound...), else ""; with
    // its extension (a rawfile's path) or without (an asset's name)
    std::string NameOf(uint64_t Hash, bool Full)
    {
        static const WraithNameIndex Strings = [] {
            WraithNameIndex I;
            I.LoadIndex((std::filesystem::path(FileSystems::GetApplicationPath()) / "package_index\\fnv1a_string.wni").string());
            return I;
        }();
        Hash &= 0x0FFFFFFFFFFFFFFFull;
        const auto& Assets = GameBlackOps4::AssetNameCache.NameDatabase;
        if (const auto It = Assets.find(Hash); It != Assets.end()) return Full ? It->second : FileSystems::GetFileNamePurgeExtensions(It->second);
        if (const auto It = Strings.NameDatabase.find(Hash); It != Strings.NameDatabase.end()) return It->second;
        return std::string();
    }

    std::string Bo4Zone::Entities(int64_t Count, uint64_t Array, const std::function<std::string(uint64_t, int32_t)>& Model)
    {
        const auto& Img = Image();
        Treyarch::EntityCounts N;
        const std::string S = Treyarch::EntityText(Img, Off(Array), (uint64_t)Count, [this](uint64_t A) { return Off(A); },
                                                   [this](uint64_t A) { return StringAt(A); }, KnownName, N, Model);
        Counter("map_ents") += Count;
        Counter("map_ents_keys") += N.Keys;
        Counter("map_ents_keys_named") += N.KeysNamed;
        Counter("map_ents_hashes") += N.Hashes;
        Counter("map_ents_hashes_named") += N.HashesNamed;
        return S;
    }

    Bo4Camos::ZoneView Bo4Zone::CamoView(const std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*>& ImageAt) const
    {
        Bo4Camos::ZoneView Z;
        Z.Image = &Image();
        Z.Off = [this](uint64_t A) { return Off(A); };
        Z.Pointer = [this](int64_t P) { return PointerAt(P); };
        Z.ImageName = [&ImageAt](int64_t P) {
            const auto It = ImageAt.find(P);
            return It != ImageAt.end() ? It->second->Name : std::string();
        };
        Z.MaterialName = [this](int64_t P) { return Bo4DiskExport::LiveName(At<uint64_t>(Image(), P) & HashMask, "xmaterial"); };
        return Z;
    }

    std::vector<int64_t> Bo4Zone::WeaponCamos() const
    {
        std::vector<int64_t> Out;
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && OwnerIs(I, "weapon_camo")) Out.push_back(I.Pos);
        return Out;
    }

    std::vector<Bo4Camos::Table> Bo4Zone::CamoTables() const
    {
        std::vector<Bo4Camos::Table> Out;
        for (const auto& I : Walk().Instances)
        {
            if (I.Parent >= 0 || !OwnerIs(I, "stringtable")) continue;
            Bo4Camos::Table Tb;
            if (!TypedCells(I.Pos, Tb.Columns, Tb.Rows, Tb.Cells) || Tb.Rows == 0) continue;
            Tb.Name = AssetName(DiskGame::Kind::Data, I.Pos);
            Out.push_back(std::move(Tb));
        }
        return Out;
    }

    // the indexes some weapon_camo fills, named by the zone's tables; none after a partial open (its
    // walk holds some weapon_camo and no table)
    const std::vector<Bo4Camos::Named>& Bo4Zone::CamoNames() const
    {
        static const std::vector<Bo4Camos::Named> None;
        if (OpenedPartially()) return None;
        const std::lock_guard<std::mutex> G(CamosLock);
        if (CamosNamed) return *CamosNamed;
        std::vector<bool> Filled;
        const std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*> NoImages;
        const Bo4Camos::ZoneView Z = CamoView(NoImages);
        for (const int64_t P : WeaponCamos()) Bo4Camos::Filled(Z, P, Filled);
        CamosNamed = Filled.empty() ? std::vector<Bo4Camos::Named>() : Bo4Camos::Names(CamoTables(), Filled);
        return *CamosNamed;
    }

    // What the zone says of its camos, for the install's book: its records, and its tables' names, those of
    // the indexes it fills not too (another zone's weapons may)
    Treyarch::CamoPart Bo4Zone::OwnCamos()
    {
        Treyarch::CamoPartMaker M;
        std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*> ImageAt;
        for (const auto& I : Assets.Images) ImageAt.emplace(I.Pos, &I);
        const Bo4Camos::ZoneView Z = CamoView(ImageAt);
        M.BaseName = Z.MaterialName, M.ImageName = Z.ImageName;
        M.Material = [this](int64_t P) { return Treyarch::PartMaterial(GameBlackOps4::ReadXMaterial(Live().Addr((uint64_t)P))); };
        for (const int64_t P : WeaponCamos())
        {
            std::map<std::pair<uint32_t, uint32_t>, std::vector<Treyarch::CamoPartMaker::Raw>> Sets;
            Bo4Camos::Each(Z, P, [&](uint32_t K, uint32_t Set, const Bo4Camos::Raw& R) {
                auto& To = Sets[{ K, Set }].emplace_back();
                To.Base = R.Base, To.Mask = R.Mask, To.Detail = R.Detail, To.Material = R.Material;
                Bo4Camos::Channel C;
                if (R.Channel >= 0) Bo4Camos::Lay(Image(), R.Channel, C);
                std::copy_n(C.Translation, 2, To.Lay.Translation), std::copy_n(C.Scale, 2, To.Lay.Scale);
                To.Lay.Rotation = C.Rotation, To.Lay.NormalBlend = C.NormalBlend, To.Lay.GlossBlend = C.GlossBlend, To.Lay.DetailHeight = C.DetailHeight;
            });
            for (const auto& [At, Records] : Sets) M.Add(At.first, Records);
        }
        std::set<std::string> Names;
        std::set<size_t> Said;
        const auto Say = [&](const Bo4Camos::Named& N) {
            const bool Known = N.Name.rfind("camo_index_", 0) != 0;
            if (Said.insert(N.Index).second && (Names.insert(ExportNaming::Lower(N.Name)).second || !Known)) M.Out.Camos.push_back({ (uint32_t)N.Index, N.Name, Known });
        };
        for (const auto& N : CamoNames()) Say(N);
        for (const auto& N : Bo4Camos::Names(CamoTables(), std::vector<bool>(4096, true)))
            if (N.Name.rfind("camo_index_", 0) != 0) Say(N);
        return std::move(M.Out);
    }

    Treyarch::CamoPart::Look Bo4Zone::LookOf(const Treyarch::CamoPart::Material& M, uint32_t Camo) const { return Bo4Camos::Listed(M, Camo); }

    std::shared_ptr<const Treyarch::CamoBook> Bo4Zone::Camos()
    {
        return Treyarch::CamoBook::For(*this, Owner, IndexOptions, [](uint64_t H, bool Material) {
            const auto& Names = GameBlackOps4::AssetNameCache.NameDatabase;
            const auto It = Names.find(H & HashMask);
            return It == Names.end() ? std::string() : Material ? FileSystems::GetFileNamePurgeExtensions(It->second) : It->second;
        });
    }

    std::unique_ptr<Bo4Camos::Wear> Bo4Zone::Worn(std::shared_ptr<const Treyarch::CamoBook> Book, const Treyarch::CamoPart::Camo& Camo, std::string Display)
    {
        // an image the zone defines is written from it, another one from the zone that does
        if (ImagesHere.empty())
            for (const auto& I : Assets.Images)
                if (!Bo4DiskExport::IsReference(I)) ImagesHere.emplace(I.Name, Live().Addr((uint64_t)I.Pos));
        const auto Here = [this](const std::string& Image) {
            const auto It = ImagesHere.find(Image);
            return It != ImagesHere.end() ? It->second : ExportWriters::ImageElsewhere;
        };
        std::vector<std::vector<Bo4Camos::Channel>> Sets;
        for (auto& Records : Book->Sets(Camo.Number))
        {
            auto& Set = Sets.emplace_back();
            for (auto& R : Records)
            {
                Bo4Camos::Channel C;
                C.Base = std::move(R.Base), C.Mask = std::move(R.Mask), C.Detail = std::move(R.Detail), C.MaterialAddress = R.Material;
                if (!C.Mask.empty()) C.MaskAddress = Here(C.Mask);
                std::copy_n(R.Lay.Translation, 2, C.Translation), std::copy_n(R.Lay.Scale, 2, C.Scale);
                C.Rotation = R.Lay.Rotation, C.NormalBlend = R.Lay.NormalBlend, C.GlossBlend = R.Lay.GlossBlend, C.DetailHeight = R.Lay.DetailHeight;
                Set.push_back(std::move(C));
            }
        }
        return std::make_unique<Bo4Camos::Wear>(Camo.Number, Camo.Name, std::move(Display), std::move(Sets), [Book = std::move(Book), Here](uint64_t Id) { return Book->Material(Id, Here); });
    }

    std::shared_ptr<const Materials::ICamo> Bo4Zone::CamoNamed(const std::string& Name)
    {
        const auto Book = Camos();
        const auto Display = Treyarch::CamoDisplay(Owner, IndexOptions);
        const Treyarch::CamoPart::Camo* K = Book ? Book->Named(Name, Display) : nullptr;
        return K ? Worn(Book, *K, Display(K->Name)) : nullptr;
    }

    std::vector<DiskGame::IDiskZone::CamoChoice> Bo4Zone::CamosOf(const std::string& Model)
    {
        const auto Book = Camos();
        if (!Book) return {};
        const auto Display = Treyarch::CamoDisplay(Owner, IndexOptions);
        return Book->Of(MaterialsOf(Model), *this, "T8", Display);
    }

    // weapon_camo, the weapons pointing to it (WeaponDef 0xa28) and the zone's string tables, which
    // name the camo indexes (Bo4Camos.h); each camo's images by the image kind
    void Bo4Zone::ExportCamos(const DiskGame::Context& C, DiskGame::Totals& T)
    {
        using DiskGame::Kind;
        auto& Kt = T.Kinds[Kind::Camo];
        Bo4Camos::Source S;
        S.Zone = Name();
        for (const auto& N : CamoNames())
            if (C.Wants(Kind::Camo, N.Name)) S.Camos.push_back(N);
        if (S.Camos.empty()) return;
        const auto& Img = Image();
        std::unordered_map<int64_t, const Bo4DiskExport::ImageInfo*> ImageAt;
        std::unordered_map<std::string, const Bo4DiskExport::ImageInfo*> ImageNamed;
        for (const auto& I : Assets.Images)
        {
            ImageAt.emplace(I.Pos, &I);
            auto [It, New] = ImageNamed.emplace(I.Name, &I);
            if (!New && Bo4DiskExport::IsReference(*It->second) && !Bo4DiskExport::IsReference(I)) It->second = &I;
        }
        const Bo4Camos::ZoneView Z = CamoView(ImageAt);
        const auto Named = [](uint64_t H, const char* Prefix) {
            const std::string N = KnownName(H & HashMask);
            return !N.empty() ? N : std::format("{}_{:x}", Prefix, (unsigned long long)(H & HashMask));
        };
        std::unordered_map<int64_t, std::vector<std::string>> Users;
        for (const auto& I : Walk().Instances)
            if (I.Parent < 0 && OwnerIs(I, "weapon"))
                if (const int64_t P = Off(PointerAt(I.Pos + 0xa28)); P >= 0) Users[P].push_back(Named(At<uint64_t>(Img, I.Pos), "weapon"));
        for (const int64_t P : WeaponCamos())
        {
            Bo4Camos::WeaponCamo W;
            W.Name = Named(At<uint64_t>(Img, P), "weapon_camo");
            if (!Bo4Camos::Read(Z, P, W))
            {
                T.Fail(Name(), Kind::Camo, W.Name, "its camos are not in the zone");
                continue;
            }
            if (const auto It = Users.find(P); It != Users.end()) W.Weapons = It->second;
            std::sort(W.Weapons.begin(), W.Weapons.end());
            S.Weapons.push_back(std::move(W));
        }
        S.Material = Treyarch::MaterialReader([](uint64_t A) { return GameBlackOps4::ReadXMaterial(A); }, [this](uint64_t A) { return Off(A); });
        S.ImageNamed = [&ImageNamed](const std::string& N, Bo4Camos::ImageFacts& Out) {
            const auto It = ImageNamed.find(N);
            if (It == ImageNamed.end()) return false;
            const auto& I = *It->second;
            Out.Hash = I.Hash, Out.Width = I.Width, Out.Height = I.Height, Out.Format = I.Format, Out.Here = !Bo4DiskExport::IsReference(I);
            return true;
        };
        const auto Index = Owner != nullptr && !IndexOptions.Install.empty() ? DiskGame::ZoneIndex::Kept(*Owner, IndexOptions, IndexOptions.Install) : nullptr;
        S.Display = [&Index](const std::string& N) { return Index ? Index->Label({ Kind::Camo, N }) : std::string(); };
        const auto Found = Bo4Camos::Camos(S, [](const std::string&) { return true; });
        const fs::path Dir = Found.empty() ? fs::path() : fs::path(C.KindDir(Kind::Camo));
        std::set<std::string> Images;
        for (size_t N = 0; N < Found.size(); N++)
        {
            const auto& Camo = Found[N];
            if (!C.Advance(N, Found.size(), Camo.Name)) break;
            Kt.Seen++;
            const std::string Text = Camo.Json.dump(1, '\t', false, nlohmann::json::error_handler_t::replace) + "\n";
            if (ExportWriters::WriteBytes(Dir / (ExportNaming::SafeFileName(Camo.Name) + ".json"), reinterpret_cast<const uint8_t*>(Text.data()), Text.size()))
                Kt.Written++;
            else T.Fail(Name(), Kind::Camo, Camo.Name, "write failed");
            Images.insert(Camo.Images.begin(), Camo.Images.end());
        }
        C.Advance(Found.size(), Found.size());
        Counter("camo_weapon_camos") += S.Weapons.size();
        Counter("camo_images") += Images.size();
        ExportMaterialImages(std::move(Images), C, T);
    }

    std::string Bo4Zone::EntityString()
    {
        const auto& Img = Image();
        std::string Text;
        if (const int64_t List = Root("entity_list"); List >= 0)
            Text = Entities((int64_t)At<uint64_t>(Img, List + EntCount), At<uint64_t>(Img, List + Ents),
                            [](uint64_t, int32_t Index) { return Index > 0 ? "*" + std::to_string(Index) : std::string(); });
        if (const int64_t List = Root("trigger_list"); List >= 0)
        {
            const uint32_t Volumes = At<uint32_t>(Img, List + TriggerModelCount);
            Text += Entities((int64_t)At<uint64_t>(Img, List + TriggerEntCount), At<uint64_t>(Img, List + TriggerEnts),
                             [Volumes](uint64_t E, int32_t) { return E < Volumes ? "?" + std::to_string(E) : std::string(); });
        }
        return Text;
    }

    bool Bo4Zone::ReadMap(Maps::MapScene& Scene, std::map<std::string, uint64_t>& Models)
    {
        const int64_t World = Root("gfxworld");
        if (World < 0) return false;
        const auto& Img = Image();
        Scene.Name = StringAt(At<uint64_t>(Img, World + WorldName));
        if (Scene.Name.empty()) Scene.Name = Name();
        const auto Model = [this](uint64_t Address) { return ModelAt(Address); };

        // ---- world: brush model 0 is the level, the others its moving parts. Surfaces: the first
        // vertex (an index) at 12, the triangle count at 38, the first index at 40; brushes: the
        // surface count at 72, the first at 76.
        const uint32_t VertexCount = At<uint32_t>(Img, World + WorldVertexCount);
        const int64_t Positions = Off(At<uint64_t>(Img, World + WorldPositions)), Data = Off(At<uint64_t>(Img, World + WorldVertexData));
        Maps::WorldLayout L;
        L.Image = &Img;
        L.Surfaces = Off(At<uint64_t>(Img, World + WorldSurfaces));
        L.SurfaceCount = (uint32_t)std::max(At<int32_t>(Img, World + WorldSurfaceCount), 0);
        L.Brushes = Off(At<uint64_t>(Img, World + WorldModels));
        L.BrushCount = (uint32_t)std::max(At<int32_t>(Img, World + WorldModelCount), 0);
        L.Indices = Off(At<uint64_t>(Img, World + WorldIndices));
        L.IndexCount = At<uint32_t>(Img, World + WorldIndexCount);
        L.SurfaceSize = Treyarch::SurfaceSize, L.FirstVertex = 12, L.TriCount = 38, L.BaseIndex = 40, L.Material = Treyarch::SurfaceMaterial;
        L.BrushSize = BrushModelSize, L.FirstSurface = 76, L.SurfaceCountAt = 72;
        if (FILE* Dbg = Maps::DebugFile())
            std::fprintf(Dbg, "[map] %s vertices %u at %llx/%llx indices %u at %llx surfaces %u at %llx brushes %u at %llx\n",
                         Scene.Name.c_str(), VertexCount, (long long)Positions, (long long)Data, L.IndexCount, (long long)L.Indices,
                         L.SurfaceCount, (long long)L.Surfaces, L.BrushCount, (long long)L.Brushes);
        const auto MaterialOf = [&](uint64_t Address) {
            return Address == 0 ? std::string() : Maps::AddMaterial(Scene, GameBlackOps4::ReadXMaterial(Address));
        };
        const auto Undrawn = Treyarch::UndrawnSurfaces(L, [&](uint64_t Address) { return Address == 0 || MaterialDrawn(GameBlackOps4::ReadXMaterial(Address)); });
        if (!Undrawn.empty()) Counter("map_surfaces_undrawn") += Undrawn.size();
        L.Skip = &Undrawn;
        L.Sources = true;
        Treyarch::SourceDecals(Img, L, Scene.WorldSurfaces);
        if (const size_t Bad = Maps::AddWorld(Scene, L, Treyarch::WorldVertices(Img, Positions, Data, VertexCount), MaterialOf))
            Counter("map_triangles_unread") += Bad;

        // ---- static models: the model at +0; their placements beside (64 bytes each: a rotation
        // quaternion, the origin, the scale at 28)
        const uint32_t SModels = At<uint32_t>(Img, World + WorldSModelCount);
        const int64_t SModelArray = Off(At<uint64_t>(Img, World + WorldSModels));
        const int64_t Places = Off(At<uint64_t>(Img, World + WorldSModelPlaces));
        const Maps::SplineBuffers Splines = Treyarch::SplineBuffers(Img, Off(At<uint64_t>(Img, World + WorldSplines)), Off(At<uint64_t>(Img, World + WorldSplineSegments)),
                                                                    [this](uint64_t A) { return Off(A); });
        for (uint32_t K = 0; SModelArray >= 0 && Places >= 0 && K < SModels; K++)
        {
            const uint64_t Address = At<uint64_t>(Img, SModelArray + (int64_t)K * SModelSize);
            const std::string ModelName = ModelAt(Address);
            if (ModelName.empty()) continue;
            Maps::Instance In;
            In.Name = "smodel_" + std::to_string(K);
            In.Model = ModelName;
            const int64_t P = Places + (int64_t)K * 64;
            float Q[4];
            for (int J = 0; J < 4; J++) Q[J] = At<float>(Img, P + J * 4);
            Maps::AxisFromQuat(Q, In.Axis);
            for (int J = 0; J < 3; J++) In.Origin[J] = At<float>(Img, P + 16 + J * 4);
            In.Scale = At<float>(Img, P + 28);
            Treyarch::AddStaticModel(Scene, std::move(In), Img, P, Splines, At<uint16_t>(Img, SModelArray + (int64_t)K * SModelSize + SModelSpline), 0xffff);
            Models.emplace(ModelName, Address);
        }

        // ---- dynamic entities (the clip map's two lists) and primary lights
        if (const int64_t Clip = Root("clipmap"); Clip >= 0)
            for (int List = 0; List < 2; List++)
                Treyarch::DynamicEntities(Img, Off(At<uint64_t>(Img, Clip + ClipDyns + List * 8)), At<uint16_t>(Img, Clip + ClipDynCount + List * 2),
                                          DynSize, "dynent_" + std::to_string(List) + "_", Model, Scene, Models);
        if (const int64_t Com = Root("comworld"); Com >= 0)
            Treyarch::Lights(Img, Off(At<uint64_t>(Img, Com + ComLights)), At<uint32_t>(Img, Com + ComLightCount),
                             { .Size = 600, .Color = 168, .Dir = 84, .CosHalfFov = 188, .Radius = 204, .Origin = 72, .Feather = 192, .DirShines = true,
                               .Unit = Maps::CandelaAtOneInch }, Scene);   // radius 204 (200: cut_on, 0.0001), fov_feather 192

        // ---- the entities as the map_ents text: { "key" "value" ... } per entity; a brush model's
        // its model index as "*N". The trigger_list's entities after them, the first ones each
        // the trigger volume of its number ("?N": mp_frenetic's 61 volumes are its 61 first
        // entities, trigger_hurt's two the sky-sized last; the radius and box triggers after them
        // have none)
        Scene.MapEnts = EntityString();
        if (const size_t Left = Treyarch::PlaceBrushModels(Scene)) Counter("map_brushmodels_unplaced") += Left;
        AddVehicleModels(Scene, Models);   // a vehicle kept as a script_model of its model
        if (Root("trigger_list") >= 0) AddTriggers(Scene, TriggerModelCount, "trigger_list");

        // ---- the clip map's brushes, brush models and collision triangles (Maps::ClipLayout)
        AddCollision(Scene, { "clipmap" }, ClipLayout());

        // ---- the navigation assets' buffers, kept raw (Maps::NavBuffer; decoded by the navmesh
        // writer with map_navmesh on). navmesh (0x78): after its name (an XHash, 16 bytes) six
        // {i32 count, pointer} pairs at 0x10..0x68, the first five byte counts (Havok tagfiles:
        // generation settings, cluster graph, the hkaiNavMesh, a JSON string; the fifth empty in
        // zm_towers), the last a count of 12-byte points (inches); navvolume (0x50): four tagfiles
        // (settings and hkaiNavVolume, twice). The Havok data is in metres, in the world's axes
        // (zm_towers: its faces 0.3 inch above the drawn floors at the median, every path node over a face).
        Scene.NavigationScale = 1.0f / 0.0254f;
        AddNavigation(Scene, "navmesh", 6, 0x10, 8, 0x10, true);
        AddNavigation(Scene, "navvolume", 4, 0x10, 8, 0x10);

        // ---- the sky: the first lighting state's first sky model but the black default; the sun and the baked light
        // (TreyarchProbeLight.h)
        if (const int64_t Lit = Root("lighting"); Lit >= 0 && At<uint32_t>(Img, Lit + LightingStateCount) > 0)
            if (const int64_t State = Off(At<uint64_t>(Img, Lit + LightingStates)); State >= 0)
            {
                Treyarch::ProbeLight::Source Light{ Img, [this](int64_t Field) { return Off(PointerAt(Field)); },
                                                    [Cache = Pkg](const std::string&, uint64_t Key, uint64_t Bytes, std::string& Why) {
                                                        return Treyarch::ProbeLight::Packaged(Cache.get(), Key, Bytes, Why);
                                                    } };
                Treyarch::ProbeLight::Sun(Treyarch::ProbeLight::BlackOps4, Light, Lit, 0, Scene.Sky);
                if (Pkg != nullptr) Scene.Lighting = Treyarch::ProbeLight::Read(Treyarch::ProbeLight::BlackOps4, std::move(Light), Lit, Scene.MapEnts);
                int Found = -1;
                for (int K = 0; K < 4; K++)
                {
                    const uint64_t Address = At<uint64_t>(Img, State + StateSky + K * StateSkyStride);
                    const std::string Sky = ModelAt(Address);
                    if (Sky.empty() || Sky == "skybox_default_black") continue;
                    Scene.Sky.Model = Sky;
                    Models.emplace(Sky, Address);
                    Found = K;
                    Scene.Sky.Atmosphere = At<uint64_t>(Img, State + StateSky + K * StateSkyStride + SkyImage) == 0;
                    break;
                }
                Treyarch::AirOf(Img, State, { .SunYaw = StateSunYaw, .Skies = StateSky, .Fog = 0x38c, .Sea = 0x338, .FogLeast = true }, Found, Scene);
            }
        Bo4MapLook::Read({ Img, [this](int64_t Field) { return Off(PointerAt(Field)); }, &Assets, Pkg.get() }, Root("lighting"), World, Scene);
        if (Scene.Sky.SunBrightness <= 0.0f) Scene.Sky.SunBrightness = Treyarch::UsualSun;
        Treyarch::Decals(Img, World, { .Count = 0x590, .List = 0x598, .Size = 0xd8, .Axis = 0xc, .Half = 0x6c, .Feather = 0x78, .Reveal = 0x84, .Uv = 0x94, .Placed = false,
                                       .Facing = 0xd0, .Material = 0xb8, .Paint = 0x5a8, .PaintPixels = 0x18, .PaintWidth = 0x70 },
                         [this](int64_t P) { return PointerAt(P); }, [this](uint64_t A) { return Off(A); },
                         [&](uint64_t Address) { return Off(Address) < 0 ? std::string() : Treyarch::DecalMaterial(Scene, GameBlackOps4::ReadXMaterial(Address)); }, Scene);
        // without --install, a placed model whose mesh is in the packages is not read (ExportMap's
        // map_models_unread, counted under models_need_install too)
        if (Pkg == nullptr)
            for (auto It = Models.begin(); It != Models.end();)
            {
                const int64_t Pos = Off(It->second);
                if (Pos < 0 || IsReference(DiskGame::Kind::Model, AssetName(DiskGame::Kind::Model, Pos), Pos) || !MeshInPackages(Pos))
                {
                    ++It;
                    continue;
                }
                Counter(NeedInstall)++;
                Counter("map_models_unread")++;
                It = Models.erase(It);
            }
        return true;
    }

    class Bo4Game final : public DiskGame::IDiskGame
    {
    public:
        // an asset named since the install index was built (hash-slinging-slasher's, cod-name-db's):
        // the index keeps it under the <prefix>_<60-bit hash> its readers gave it then
        std::vector<std::string> IndexAliases(DiskGame::Kind K, const std::string& Name) const override
        {
            return Treyarch::HashedAliases(K, Name);
        }
        const char* Id() const override { return "bo4"; }
        const char* Title() const override { return "Call of Duty: Black Ops 4"; }
        const char* Engine() const override { return "T8"; }
        std::vector<std::string> Aliases() const override { return { "bo4-disk-export" }; }
        // the game's own bytes: no BC decode or PNG encode, half the disk
        const char* DefaultImageFormat() const override { return "DDS"; }
        const std::vector<DiskGame::Setting>& Settings() const override
        {
            static const std::vector<DiskGame::Setting> All = { UiRes, DiskGame::CharacterHeads, DiskGame::ModelHitboxes, DiskGame::MapLighting, DiskGame::MapLightingState };
            return All;
        }
        std::unique_ptr<DiskGame::IDiskZone> Unopened() const override
        {
            return std::make_unique<Bo4Zone>(std::string(), nullptr,
                                             std::vector<std::shared_ptr<const Treyarch::MaterialBook>>());
        }

        // en_core_common's strings, their keys hashed (Treyarch::HashedLocalizeKey): multiplayer
        // maps by mpui/ (mp_frenetic "Frequency"), zombies by zmui/ (zm_zodt8 "Voyage of Despair"),
        // Blackout's by mpui/ or presence/; a texture pack's or a censored set's copy of a level
        // (4k_, arasafe_...) by the level's. English, of the text languages an install may hold.
        const LevelNaming* LevelNames() const override
        {
            static const LevelNaming Naming = [] {
                LevelNaming N;
                N.From = { "en_core_common" };
                N.Keys = { { "mp_*", { "MPUI/{REST}", "PRESENCE/{NAME}" } },
                           { "zm_*", { "ZMUI/{REST}" } },
                           { "wz_*", { "MPUI/{NAME}", "PRESENCE/{NAME}" } },
                           { "*_mp_*", { "MPUI/{REST2}", "PRESENCE/MP_{REST2}" } },
                           { "*_zm_*", { "ZMUI/{REST2}" } },
                           { "*_wz_*", { "MPUI/WZ_{REST2}", "PRESENCE/WZ_{REST2}" } } };
                N.Hashed = Treyarch::HashedLocalizeKey;
                return N;
            }();
            return &Naming;
        }

        bool Zones(const std::string& Input, const ExportOptions& Options, std::vector<std::string>& Out,
                   std::string& Error) const override
        {
            size_t Skipped = 0;
            return Bo4DiskExport::Zones(Input, Packages(Options).get(), CacheDir(Options, "greyhound_bo4ff"), UiRes.Of(Options),
                                        Out, Skipped, Error);
        }

        // the fast files in CASC, the UI resolution's set only (ui_res)
        bool ListZones(const std::string& Install, const ExportOptions& Options, std::vector<std::string>& Names,
                       std::string& Error) const override
        {
            const auto P = TreyarchPackages::Open<XPAKCache>(Install);
            if (P == nullptr)
            {
                Error = "cannot open the packages under " + Install;
                return false;
            }
            for (auto& N : TreyarchPackages::ListFastFiles(P.get()))
                if (Bo4DiskExport::KeepZoneForUiRes(N, UiRes.Of(Options))) Names.push_back(std::move(N));
            if (Names.empty()) Error = "no fast file in " + Install;
            return !Names.empty();
        }

        // each picked fast file pulled from CASC (with its .fd patch) into the cache
        bool ResolveZones(const std::string& Install, const std::vector<std::string>& Names, const ExportOptions& Options,
                          std::vector<std::string>& Out, std::string& Error) const override
        {
            return TreyarchPackages::ExtractZones(TreyarchPackages::Open<XPAKCache>(Install).get(), Install, Names, CacheDir(Options, "greyhound_bo4ff"), Out, Error);
        }

        // its zones open on the index's workers: before its session a zone only decompresses its fast file
        // and is walked (ZonekitZone); its weights, parts and its sounds' dry run (the banks in the packages;
        // the common zones Open pulls under the package lock, under the package lock too) hold the session
        // lock
        bool IndexInParallel() const override { return true; }
        // the zones holding weapon_camo: core_common (its tables name them all: Bo4Zone::DefinesAt), and those
        // of the zombies' own weapons (core_frontend, the modes' common zones, the maps' zm_<map>), which an
        // index of before them reads again, and the camos' book is made of (Treyarch::CamoBook)
        bool IndexRereads(DiskGame::Kind K, const std::string& Zone) const override
        {
            if (K != DiskGame::Kind::Camo) return true;
            const std::string S = ExportNaming::Lower(std::filesystem::path(Zone).stem().string());
            static const std::set<std::string> Holding = { "core_common", "core_frontend", "mp_common", "wz_common", "zm_common", "zm_escape", "zm_office", "zm_orange", "zm_white" };
            return Holding.count(S) != 0;
        }
        // the camos' book (Treyarch::CamoBook), its parts not kept yet read behind the GUI
        bool CamosKept(const DiskGame::ExportOptions& Options) const override { return Treyarch::CamoBook::Missing(*this, Options).empty(); }
        void KeepCamos(const DiskGame::ExportOptions& Options, const std::function<void(size_t, size_t)>& Step, const std::atomic<bool>* Cancel) const override
        {
            Treyarch::CamoBook::KeepAll(*this, Options, Step, Cancel);
        }
        bool IndexWeighsSounds() const override { return true; }
        // the weapons' models and their attachments' (wpn_t8_ar_accurate_view)
        bool MayWearCamo(const std::string& Model) const override { return ExportNaming::Lower(Model).rfind("wpn_t8_", 0) == 0; }

        std::unique_ptr<DiskGame::IDiskZone> Open(const std::string& Path, const ExportOptions& Options,
                                                  std::string& Error) const override
        {
            // the common zones' materials first, each read alone (and once: kept in the cache); while
            // the install index reads zones in parallel, a common zone not extracted yet is pulled
            // from the packages one worker at a time, as ResolveZones pulls the zones
            std::unique_lock<std::mutex> Pulling;
            if (Options.Indexing) Pulling = std::unique_lock<std::mutex>(DiskGame::IndexPackageLock());
            auto Common = Bo4DiskExport::CommonMaterials(Path, Packages(Options).get(), CacheDir(Options, "greyhound_bo4ff"),
                                                         CacheDir(Options, "greyhound_bo4mat"));
            if (Pulling.owns_lock()) Pulling.unlock();
            auto Zone = std::make_unique<Bo4Zone>(Path, Packages(Options), std::move(Common));
            if (!Options.Profile.empty()) Zone->SetProfile(Options.Profile);
            if (!Zone->Open(Error)) return nullptr;
            Zone->SetIndex(this, Options);
            if (Options.Indexing) Treyarch::CamoBook::Keep(*Zone, fs::path(Path).filename().string(), *this, Options);
            return Zone;
        }

        // the AI types, characters, anim maps and weapons of the zone, then of the zones loaded with
        // it: zm_common holds the zombies' anims, the maps their AI types (one in zm_common)
        std::vector<std::string> AnimOwnerDocuments() const override { return { TreyarchAnimOwners::DocumentName }; }
        void AnimOwners(const ExportOptions& Options, const std::vector<AnimZone>& Zones, ::AnimOwners::Book& Out) const override
        {
            static const TreyarchAnimOwners::Family Shared = {
                { "zm_*", { "zm_common", "zm_*", "core_common", "!*_all", "!*_script", "!*_patch" } },
                { "mp_*", { "mp_common", "core_common" } },
                { "wz_*", { "wz_common", "core_common" } },
                { "core_*", { "core_common" } } };
            TreyarchAnimOwners::Fill(*this, Options, Shared, Zones, Out);
        }
    };

    const Bo4Game Game;
    const DiskGame::Registration Registered(Game);
}
